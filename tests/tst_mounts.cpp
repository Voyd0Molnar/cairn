// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "mounts.h"

#include <QTest>

class TstMounts : public QObject {
    Q_OBJECT
private slots:
    void stackedAndEscaped()
    {
        const QByteArray info =
            "22 1 0:21 / / rw,relatime shared:1 - btrfs /dev/nvme0n1p2 rw,subvol=/@\n"
            "30 22 0:21 /@home /home rw,relatime shared:2 - btrfs /dev/nvme0n1p2 rw,subvol=/@home\n"
            "40 22 0:40 / /mnt/data rw,relatime shared:3 - autofs systemd-1 rw,fd=1\n"
            "41 40 8:1 / /mnt/data rw,relatime shared:4 - btrfs /dev/sda1 rw,subvol=/\n"
            "50 22 8:17 / /mnt/my\\040disk rw shared:5 - ext4 /dev/sdb1 rw\n";
        const slc::MountTable t = slc::MountTable::fromMountInfo(info);
        QCOMPARE(t.mounts().size(), 5);

        slc::Mount m = t.find(QStringLiteral("/mnt/data/SteamLibrary"));
        QCOMPARE(m.fsType, QStringLiteral("btrfs"));
        QCOMPARE(m.source, QStringLiteral("/dev/sda1"));

        m = t.find(QStringLiteral("/mnt/my disk/Steam"));
        QCOMPARE(m.mountPoint, QStringLiteral("/mnt/my disk"));
        QCOMPARE(m.fsType, QStringLiteral("ext4"));
        QVERIFY(!m.supportsReflink());

        m = t.find(QStringLiteral("/home/user/.local/share/Steam"));
        QCOMPARE(m.subvolume(), QStringLiteral("/@home"));
        QVERIFY(m.supportsReflink());
        QVERIFY(m.describe().contains(QStringLiteral("subvol /@home")));

        // /homework is not under /home.
        QCOMPARE(t.find(QStringLiteral("/homework")).mountPoint, QStringLiteral("/"));
    }
};

QTEST_GUILESS_MAIN(TstMounts)
#include "tst_mounts.moc"
