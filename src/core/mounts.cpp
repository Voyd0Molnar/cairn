// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "mounts.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <sys/statvfs.h>

namespace slc {

namespace {

// mountinfo escapes space, tab, newline and backslash as \ooo.
QString unescape(const QByteArray &field)
{
    QByteArray out;
    out.reserve(field.size());
    for (qsizetype i = 0; i < field.size(); ++i) {
        if (field[i] == '\\' && i + 3 < field.size()) {
            bool ok = false;
            const int v = field.mid(i + 1, 3).toInt(&ok, 8);
            if (ok) {
                out.append(char(v));
                i += 3;
                continue;
            }
        }
        out.append(field[i]);
    }
    return QString::fromUtf8(out);
}

bool isUnder(const QString &path, const QString &mountPoint)
{
    if (mountPoint == QLatin1String("/"))
        return path.startsWith(QLatin1Char('/'));
    return path == mountPoint || path.startsWith(mountPoint + QLatin1Char('/'));
}

} // namespace

QString Mount::subvolume() const
{
    for (const QString &o : options.split(QLatin1Char(','))) {
        if (o.startsWith(QLatin1String("subvol=")))
            return o.mid(7);
    }
    return {};
}

bool Mount::supportsReflink() const
{
    // ZFS clones blocks only with OpenZFS >= 2.2 and block cloning enabled;
    // 0.2 checks that with a real FICLONE attempt before relying on it.
    static const QStringList types = {QStringLiteral("btrfs"), QStringLiteral("xfs"),
                                      QStringLiteral("bcachefs"), QStringLiteral("zfs")};
    return types.contains(fsType);
}

QString Mount::describe() const
{
    if (!valid)
        return QCoreApplication::translate("slc", "unknown filesystem");
    QString s = QCoreApplication::translate("slc", "%1 on %2").arg(fsType, source);
    const QString sv = subvolume();
    if (!sv.isEmpty() && sv != QLatin1String("/"))
        s += QCoreApplication::translate("slc", " (subvol %1)").arg(sv);
    else if (!root.isEmpty() && root != QLatin1String("/"))
        s += QCoreApplication::translate("slc", " (%1)").arg(root);
    return s;
}

MountTable MountTable::fromSystem()
{
    QFile f(QStringLiteral("/proc/self/mountinfo"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return fromMountInfo(f.readAll());
}

MountTable MountTable::fromMountInfo(const QByteArray &text)
{
    MountTable t;
    for (const QByteArray &line : text.split('\n')) {
        // id parent major:minor root mountpoint options [optional...] - fstype source superoptions
        const QList<QByteArray> f = line.split(' ');
        if (f.size() < 10)
            continue;
        const qsizetype dash = f.indexOf("-", 6);
        if (dash < 0 || dash + 2 >= f.size())
            continue;
        Mount m;
        const QList<QByteArray> mm = f[2].split(':');
        if (mm.size() == 2) {
            m.major = mm[0].toUInt();
            m.minor = mm[1].toUInt();
        }
        m.root = unescape(f[3]);
        m.mountPoint = unescape(f[4]);
        m.fsType = QString::fromUtf8(f[dash + 1]);
        m.source = unescape(f[dash + 2]);
        m.options = QString::fromUtf8(f[5]);
        if (dash + 3 < f.size())
            m.options += QLatin1Char(',') + QString::fromUtf8(f[dash + 3]);
        m.valid = true;
        t.m_mounts.append(m);
    }
    return t;
}

Mount MountTable::find(const QString &path) const
{
    const QString p = resolvePath(path);
    const Mount *best = nullptr;
    for (const Mount &m : m_mounts) {
        if (!isUnder(p, m.mountPoint))
            continue;
        // >= : a later entry on the same mount point is stacked on top.
        if (!best || m.mountPoint.size() >= best->mountPoint.size())
            best = &m;
    }
    return best ? *best : Mount{};
}

SpaceInfo spaceFor(const QString &path)
{
    struct statvfs s {};
    if (statvfs(QFile::encodeName(path).constData(), &s) != 0)
        return {};
    return {qint64(s.f_blocks) * qint64(s.f_frsize), qint64(s.f_bavail) * qint64(s.f_frsize)};
}

QString resolvePath(const QString &path)
{
    QString existing = QDir::cleanPath(QDir(path).absolutePath());
    QString rest;
    while (!existing.isEmpty() && !QFileInfo::exists(existing)) {
        const qsizetype slash = existing.lastIndexOf(QLatin1Char('/'));
        if (slash <= 0) {
            existing = QStringLiteral("/");
            break;
        }
        rest.prepend(existing.mid(slash));
        existing.truncate(slash);
    }
    const QString canon = QFileInfo(existing).canonicalFilePath();
    return QDir::cleanPath((canon.isEmpty() ? existing : canon) + rest);
}

} // namespace slc
