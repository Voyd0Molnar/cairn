// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QList>
#include <QString>

namespace slc {

struct Mount {
    QString mountPoint;   // where it is mounted, e.g. /mnt/adata
    QString root;         // path inside the filesystem (bind mounts, btrfs subvolumes), e.g. /@home
    QString fsType;       // btrfs, ext4, zfs, ...
    QString source;       // /dev/sdb1, pool/dataset, ...
    QString options;      // per-mount and super options
    quint32 major = 0, minor = 0;
    bool valid = false;

    QString subvolume() const;   // btrfs subvol= option, or {}
    bool supportsReflink() const;  // filesystem types that can clone extents (FICLONE)
    QString describe() const;    // "btrfs on /dev/sdb1 (subvol /@home)"
};

struct SpaceInfo {
    qint64 total = -1;
    qint64 available = -1;
};

class MountTable {
public:
    static MountTable fromSystem();                       // /proc/self/mountinfo
    static MountTable fromMountInfo(const QByteArray &text);

    // The mount that holds `path` (symlinks resolved; for a path that does not
    // exist, its nearest existing parent). For stacked mounts on the same point
    // (autofs + the real filesystem) the topmost one wins.
    Mount find(const QString &path) const;

    const QList<Mount> &mounts() const { return m_mounts; }

private:
    QList<Mount> m_mounts;
};

SpaceInfo spaceFor(const QString &path);

// Resolves symlinks; for a missing path resolves its nearest existing parent and
// appends the rest.
QString resolvePath(const QString &path);

} // namespace slc
