// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "fsops.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QPair>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace slc {

namespace {

QString errnoText(const char *what, const QByteArray &path, int err)
{
    return QStringLiteral("%1 %2: %3")
        .arg(QCoreApplication::translate("slc", what), QFile::decodeName(path), QString::fromLocal8Bit(strerror(err)));
}

// Closes a file descriptor when it goes out of scope.
struct Fd {
    int fd = -1;
    explicit Fd(int f = -1) : fd(f) {}
    ~Fd()
    {
        if (fd >= 0)
            ::close(fd);
    }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    int release()
    {
        const int f = fd;
        fd = -1;
        return f;
    }
};

class Copier {
public:
    CopyResult res;
    const std::atomic_bool *cancel = nullptr;
    CopyProgress progress;
    int dstRoot = -1;
    QHash<QPair<quint64, quint64>, QByteArray> links; // (dev, ino) -> path relative to dstRoot
    qint64 sinceReport = 0;

    bool cancelled()
    {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            res.error = QStringLiteral("cancelled");
            return true;
        }
        return false;
    }

    bool fail(const char *what, const QByteArray &rel, int err)
    {
        res.error = errnoText(what, rel, err);
        return false;
    }

    void keepTimes(int dirfd, const char *name, const struct stat &st, int flags)
    {
        const struct timespec t[2] = {st.st_atim, st.st_mtim};
        utimensat(dirfd, name, t, flags);
    }

    bool copyData(int s, int d, const struct stat &st, const QByteArray &rel)
    {
        if (st.st_size == 0)
            return true; // nothing to clone or copy; counts toward neither method
        if (ioctl(d, FICLONE, s) == 0) {
            ++res.reflinked;
            return true;
        }
        // copy_file_range may still share blocks (ZFS block cloning, NFS server side copy).
        off_t left = st.st_size;
        while (left > 0) {
            const ssize_t n = copy_file_range(s, nullptr, d, nullptr, size_t(qMin<off_t>(left, 1 << 30)), 0);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EXDEV || errno == ENOSYS || errno == EINVAL || errno == EOPNOTSUPP)
                    break; // fall back to read/write below
                return fail("copy", rel, errno);
            }
            if (n == 0)
                break;
            left -= n;
        }
        if (left > 0) {
            if (lseek(s, st.st_size - left, SEEK_SET) < 0 || lseek(d, st.st_size - left, SEEK_SET) < 0)
                return fail("seek", rel, errno);
            char buf[1 << 16];
            while (true) {
                const ssize_t n = ::read(s, buf, sizeof buf);
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    return fail("read", rel, errno);
                }
                if (n == 0)
                    break;
                for (ssize_t off = 0; off < n;) {
                    const ssize_t w = ::write(d, buf + off, size_t(n - off));
                    if (w < 0) {
                        if (errno == EINTR)
                            continue;
                        return fail("write", rel, errno);
                    }
                    off += w;
                }
            }
        }
        ++res.copied;
        return true;
    }

    bool copyDir(int sfd, int dfd, const QByteArray &rel, int depth)
    {
        if (depth > 256)
            return fail("copy", rel, ELOOP);
        const int iterFd = ::dup(sfd);
        if (iterFd < 0)
            return fail("open", rel, errno);
        DIR *dir = fdopendir(iterFd);
        if (!dir) {
            ::close(iterFd);
            return fail("open", rel, errno);
        }
        bool ok = true;
        while (ok) {
            errno = 0;
            dirent *e = readdir(dir);
            if (!e) {
                if (errno)
                    ok = fail("read folder", rel, errno);
                break;
            }
            const char *n = e->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
                continue;
            if (cancelled()) {
                ok = false;
                break;
            }
            const QByteArray childRel = rel.isEmpty() ? QByteArray(n) : rel + '/' + n;
            struct stat st {};
            if (fstatat(sfd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                ok = fail("stat", childRel, errno);
                break;
            }
            if (S_ISDIR(st.st_mode)) {
                if (mkdirat(dfd, n, 0700) != 0) {
                    ok = fail("create folder", childRel, errno);
                    break;
                }
                Fd cs(openat(sfd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
                Fd cd(openat(dfd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
                if (cs.fd < 0 || cd.fd < 0) {
                    ok = fail("open folder", childRel, errno);
                    break;
                }
                ++res.dirs;
                ok = copyDir(cs.fd, cd.fd, childRel, depth + 1);
                fchmod(cd.fd, st.st_mode & 07777);
                keepTimes(dfd, n, st, 0);
            } else if (S_ISREG(st.st_mode)) {
                const QPair<quint64, quint64> key(st.st_dev, st.st_ino);
                if (st.st_nlink > 1 && links.contains(key)) {
                    if (linkat(dstRoot, links.value(key).constData(), dfd, n, 0) != 0) {
                        ok = fail("link", childRel, errno);
                        break;
                    }
                    ++res.hardlinks;
                    continue;
                }
                Fd s(openat(sfd, n, O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
                if (s.fd < 0) {
                    ok = fail("open", childRel, errno);
                    break;
                }
                Fd d(openat(dfd, n, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
                if (d.fd < 0) {
                    ok = fail("create", childRel, errno);
                    break;
                }
                if (!copyData(s.fd, d.fd, st, childRel)) {
                    ok = false;
                    break;
                }
                fchmod(d.fd, st.st_mode & 07777);
                const struct timespec t[2] = {st.st_atim, st.st_mtim};
                futimens(d.fd, t);
                if (st.st_nlink > 1)
                    links.insert(key, childRel);
                ++res.files;
                res.bytes += st.st_size;
                if (progress && (++sinceReport >= 64 || st.st_size > (8 << 20))) {
                    sinceReport = 0;
                    progress(res.files, res.bytes);
                }
            } else if (S_ISLNK(st.st_mode)) {
                QByteArray target(qMax<qint64>(st.st_size, 255) + 1, '\0');
                const ssize_t len = readlinkat(sfd, n, target.data(), size_t(target.size()));
                if (len < 0) {
                    ok = fail("read link", childRel, errno);
                    break;
                }
                target.truncate(len);
                if (symlinkat(target.constData(), dfd, n) != 0) {
                    ok = fail("create link", childRel, errno);
                    break;
                }
                keepTimes(dfd, n, st, AT_SYMLINK_NOFOLLOW);
                ++res.symlinks;
            } else {
                ++res.skipped;
            }
        }
        closedir(dir);
        return ok;
    }
};

bool removeAt(int parentFd, const char *name, dev_t dev, const QByteArray &rel, QString *error, int depth)
{
    struct stat st {};
    if (fstatat(parentFd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (error)
            *error = errnoText("stat", rel, errno);
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (unlinkat(parentFd, name, 0) != 0) {
            if (error)
                *error = errnoText("delete", rel, errno);
            return false;
        }
        return true;
    }
    if (st.st_dev != dev) {
        if (error)
            *error = QCoreApplication::translate("slc", "%1 is on another filesystem; not touching it").arg(QFile::decodeName(rel));
        return false;
    }
    if (depth > 256) {
        if (error)
            *error = errnoText("delete", rel, ELOOP);
        return false;
    }
    Fd fd(openat(parentFd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (fd.fd < 0) {
        if (error)
            *error = errnoText("open", rel, errno);
        return false;
    }
    if (!(st.st_mode & S_IWUSR))
        fchmod(fd.fd, st.st_mode | S_IRWXU); // read-only folders cannot lose their entries otherwise
    const int iterFd = ::dup(fd.fd);
    DIR *dir = iterFd >= 0 ? fdopendir(iterFd) : nullptr;
    if (!dir) {
        if (iterFd >= 0)
            ::close(iterFd);
        if (error)
            *error = errnoText("open", rel, errno);
        return false;
    }
    bool ok = true;
    while (ok) {
        dirent *e = readdir(dir);
        if (!e)
            break;
        const char *n = e->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
            continue;
        // Deleting entries readdir() already returned does not disturb the walk.
        ok = removeAt(fd.fd, n, dev, rel + '/' + n, error, depth + 1);
    }
    closedir(dir);
    if (!ok)
        return false;
    if (unlinkat(parentFd, name, AT_REMOVEDIR) != 0) {
        if (error)
            *error = errnoText("delete folder", rel, errno);
        return false;
    }
    return true;
}

} // namespace

QString CopyResult::method() const
{
    if (reflinked && copied)
        return QStringLiteral("reflink+copy");
    if (reflinked)
        return QStringLiteral("reflink");
    return QStringLiteral("copy");
}

CopyResult copyTree(const QString &src, const QString &dst, const std::atomic_bool *cancel, const CopyProgress &progress)
{
    Copier c;
    c.cancel = cancel;
    c.progress = progress;
    const QByteArray s = QFile::encodeName(src);
    const QByteArray d = QFile::encodeName(dst);
    struct stat st {};
    if (lstat(s.constData(), &st) != 0 || (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode))) {
        c.res.error = QCoreApplication::translate("slc", "%1 is not a folder").arg(src);
        return c.res;
    }
    if (S_ISREG(st.st_mode)) {
        // A single file (a save source can be one file in a shared folder).
        Fd sf(open(s.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (sf.fd < 0) {
            c.res.error = errnoText("open", s, errno);
            return c.res;
        }
        Fd df(open(d.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
        if (df.fd < 0) {
            c.res.error = errnoText("create", d, errno);
            return c.res;
        }
        if (!c.copyData(sf.fd, df.fd, st, s))
            return c.res;
        fchmod(df.fd, st.st_mode & 07777);
        const struct timespec t[2] = {st.st_atim, st.st_mtim};
        futimens(df.fd, t);
        c.res.files = 1;
        c.res.bytes = st.st_size;
        c.res.ok = true;
        if (progress)
            progress(1, st.st_size);
        return c.res;
    }
    if (mkdir(d.constData(), 0700) != 0) {
        c.res.error = errnoText("create folder", d, errno);
        return c.res;
    }
    Fd sfd(open(s.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    Fd dfd(open(d.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (sfd.fd < 0 || dfd.fd < 0) {
        c.res.error = errnoText("open", sfd.fd < 0 ? s : d, errno);
        return c.res;
    }
    c.dstRoot = dfd.fd;
    c.res.ok = c.copyDir(sfd.fd, dfd.fd, {}, 0);
    fchmod(dfd.fd, st.st_mode & 07777);
    const struct timespec t[2] = {st.st_atim, st.st_mtim};
    futimens(dfd.fd, t);
    if (progress)
        progress(c.res.files, c.res.bytes);
    return c.res;
}

CloneProbe probeClone(const QString &src, const QString &dstDir)
{
    // Tiny files can live inside btrfs metadata and say nothing about the rest.
    constexpr qint64 enough = 64 << 10;
    QDirIterator it(src, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (it.fileInfo().size() < enough)
            continue;
        Fd s(open(QFile::encodeName(it.filePath()).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (s.fd < 0)
            continue;
        Fd d(open(QFile::encodeName(dstDir).constData(), O_TMPFILE | O_WRONLY | O_CLOEXEC, 0600));
        if (d.fd < 0)
            return CloneProbe::Unknown;
        return ioctl(d.fd, FICLONE, s.fd) == 0 ? CloneProbe::Works : CloneProbe::Fails;
    }
    return CloneProbe::Unknown;
}

bool removeTree(const QString &path, const QString &mustBeInside, QString *error)
{
    const QString clean = QDir::cleanPath(path);
    const QString parentDir = QDir::cleanPath(mustBeInside);
    if (parentDir.size() < 2 || !clean.startsWith(parentDir + QLatin1Char('/')) || clean.contains(QLatin1String("/../"))) {
        if (error)
            *error = QCoreApplication::translate("slc", "refusing to delete %1: it is not inside %2").arg(clean, parentDir);
        return false;
    }
    const QByteArray p = QFile::encodeName(clean);
    struct stat st {};
    if (lstat(p.constData(), &st) != 0) {
        if (error)
            *error = errnoText("stat", p, errno);
        return false;
    }
    const qsizetype slash = p.lastIndexOf('/');
    Fd parent(open(p.left(slash).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (parent.fd < 0) {
        if (error)
            *error = errnoText("open", p.left(slash), errno);
        return false;
    }
    return removeAt(parent.fd, p.constData() + slash + 1, st.st_dev, p, error, 0);
}

bool exchangePaths(const QString &a, const QString &b, QString *error)
{
    if (renameat2(AT_FDCWD, QFile::encodeName(a).constData(), AT_FDCWD, QFile::encodeName(b).constData(),
                  RENAME_EXCHANGE) != 0) {
        if (error)
            *error = errnoText("swap", QFile::encodeName(a), errno);
        return false;
    }
    return true;
}

bool renamePath(const QString &from, const QString &to, QString *error, bool *crossDevice)
{
    if (crossDevice)
        *crossDevice = false;
    if (renameat2(AT_FDCWD, QFile::encodeName(from).constData(), AT_FDCWD, QFile::encodeName(to).constData(),
                  RENAME_NOREPLACE) != 0) {
        if (crossDevice)
            *crossDevice = errno == EXDEV;
        if (error)
            *error = errnoText("move", QFile::encodeName(from), errno);
        return false;
    }
    return true;
}

} // namespace slc
