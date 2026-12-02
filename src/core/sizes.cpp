// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "sizes.h"

#include <QFile>
#include <QList>
#include <QLocale>
#include <QSet>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace slc {

namespace {

struct Walker {
    DirSize result;
    dev_t dev = 0;
    QSet<QPair<quint64, quint64>> seenLinks;
    const std::atomic_bool *cancel = nullptr;

    void add(const struct stat &st)
    {
        if (st.st_nlink > 1 && !S_ISDIR(st.st_mode)) {
            const QPair<quint64, quint64> key(quint64(st.st_dev), quint64(st.st_ino));
            if (seenLinks.contains(key))
                return;
            seenLinks.insert(key);
        }
        result.allocated += qint64(st.st_blocks) * 512;
        result.apparent += qint64(st.st_size);
        ++result.files;
    }

    // Takes ownership of dirfd.
    void walk(int dirfd, int depth)
    {
        DIR *d = fdopendir(dirfd);
        if (!d) {
            close(dirfd);
            ++result.unreadable;
            return;
        }
        while (dirent *e = readdir(d)) {
            if (cancel && cancel->load(std::memory_order_relaxed)) {
                result.cancelled = true;
                break;
            }
            const char *n = e->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0)))
                continue;
            struct stat st {};
            if (fstatat(dirfd, n, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                ++result.unreadable;
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                if (st.st_dev != dev) {
                    ++result.otherMounts;
                    continue;
                }
                add(st);
                if (depth > 256) {
                    ++result.unreadable;
                    continue;
                }
                const int fd = openat(dirfd, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                if (fd < 0) {
                    ++result.unreadable;
                    continue;
                }
                walk(fd, depth + 1);
            } else {
                add(st);
            }
        }
        closedir(d);
    }
};

} // namespace

DirSize measureDirectory(const QString &path, const std::atomic_bool *cancel)
{
    Walker w;
    w.cancel = cancel;
    const QByteArray p = QFile::encodeName(path);
    struct stat st {};
    if (lstat(p.constData(), &st) != 0)
        return w.result;
    w.result.exists = true;
    w.dev = st.st_dev;
    w.add(st);
    if (!S_ISDIR(st.st_mode))
        return w.result;
    const int fd = open(p.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        ++w.result.unreadable;
        return w.result;
    }
    w.walk(fd, 0);
    return w.result;
}

QString formatBytes(qint64 bytes)
{
    if (bytes < 0)
        return QStringLiteral("?");
    return QLocale::c().formattedDataSize(bytes, 1, QLocale::DataSizeIecFormat);
}

} // namespace slc
