// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "localdb.h"
#include "restore.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <sys/stat.h>
#include <unistd.h>

using namespace slc;

namespace {

void write(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

QByteArray read(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}

ino_t inode(const QString &p)
{
    struct stat st {};
    lstat(QFile::encodeName(p).constData(), &st);
    return st.st_ino;
}

// A small stand-in for compatdata/<appid>: files, a hardlink, dosdevices-style
// links to / and to a folder outside, a read-only folder.
void makePrefix(const QString &prefix, const QString &outside)
{
    write(prefix + QStringLiteral("/version"), "GE-Proton10-26\n");
    write(prefix + QStringLiteral("/config_info"), "10.26\n/some/path\n");
    write(prefix + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat"), "level 1");
    write(prefix + QStringLiteral("/pfx/drive_c/windows/system32/a.dll"), QByteArray(70000, 'd'));
    QVERIFY(::link(QFile::encodeName(prefix + QStringLiteral("/pfx/drive_c/windows/system32/a.dll")).constData(),
                   QFile::encodeName(prefix + QStringLiteral("/pfx/drive_c/windows/system32/b.dll")).constData()) == 0);
    QDir().mkpath(prefix + QStringLiteral("/pfx/dosdevices"));
    QVERIFY(QFile::link(QStringLiteral("/"), prefix + QStringLiteral("/pfx/dosdevices/z:")));
    QVERIFY(QFile::link(outside, prefix + QStringLiteral("/pfx/dosdevices/s:")));
    QVERIFY(QFile::link(QStringLiteral("../drive_c"), prefix + QStringLiteral("/pfx/dosdevices/c:")));
    write(prefix + QStringLiteral("/pfx/ro/file.txt"), "read only");
    QFile::setPermissions(prefix + QStringLiteral("/pfx/ro"), QFile::ReadOwner | QFile::ExeOwner);
}

// Lets QTemporaryDir clean up the read-only folders the tests create.
void makeWritable(const QString &root)
{
    QDirIterator it(root, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext())
        QFile::setPermissions(it.next(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

} // namespace

class TstRestore : public QObject {
    Q_OBJECT
private slots:
    void copyAndRemove()
    {
        QTemporaryDir t;
        QVERIFY(t.isValid());
        const QString outside = t.path() + QStringLiteral("/game");
        write(outside + QStringLiteral("/keep.bin"), "must survive");
        const QString src = t.path() + QStringLiteral("/compatdata/42");
        makePrefix(src, outside);

        const QString dst = t.path() + QStringLiteral("/copy");
        const CopyResult c = copyTree(src, dst);
        QVERIFY2(c.ok, qPrintable(c.error));
        QCOMPARE(c.files, qint64(5));
        QCOMPARE(c.hardlinks, qint64(1));
        QCOMPARE(c.symlinks, qint64(3));
        QCOMPARE(read(dst + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat")), QByteArray("level 1"));
        QCOMPARE(QFile::symLinkTarget(dst + QStringLiteral("/pfx/dosdevices/z:")), QStringLiteral("/"));
        QCOMPARE(inode(dst + QStringLiteral("/pfx/drive_c/windows/system32/a.dll")),
                 inode(dst + QStringLiteral("/pfx/drive_c/windows/system32/b.dll")));
        QVERIFY(!(QFile::permissions(dst + QStringLiteral("/pfx/ro")) & QFile::WriteOwner));
        QVERIFY(!copyTree(src, dst).ok); // destination must not exist

        QString err;
        QVERIFY(!removeTree(dst, dst, &err));                        // not strictly inside
        QVERIFY(!removeTree(t.path() + QStringLiteral("/../x"), t.path(), &err));
        QVERIFY2(removeTree(dst, t.path(), &err), qPrintable(err));
        QVERIFY(!QFileInfo::exists(dst));
        QCOMPARE(read(outside + QStringLiteral("/keep.bin")), QByteArray("must survive")); // links not followed
        QVERIFY(QFileInfo::exists(src + QStringLiteral("/pfx/ro/file.txt")));
        makeWritable(t.path());
    }

    void cancelledCopy()
    {
        QTemporaryDir t;
        const QString src = t.path() + QStringLiteral("/src");
        write(src + QStringLiteral("/a"), "x");
        std::atomic_bool stop{true};
        const CopyResult c = copyTree(src, t.path() + QStringLiteral("/dst"), &stop);
        QVERIFY(!c.ok);
        QCOMPARE(c.error, QStringLiteral("cancelled"));
    }

    void reflinkWhereSupported()
    {
        // The build folder usually sits on the user's real filesystem (Btrfs here).
        QTemporaryDir t(QDir::currentPath() + QStringLiteral("/reflink-XXXXXX"));
        QVERIFY(t.isValid());
        write(t.path() + QStringLiteral("/src/big"), QByteArray(1 << 20, 'r'));
        const CopyResult c = copyTree(t.path() + QStringLiteral("/src"), t.path() + QStringLiteral("/dst"));
        QVERIFY2(c.ok, qPrintable(c.error));
        const Mount m = MountTable::fromSystem().find(t.path());
        qInfo("%s: method %s", qPrintable(m.fsType), qPrintable(c.method()));
        if (m.fsType == QLatin1String("btrfs") || m.fsType == QLatin1String("xfs"))
            QCOMPARE(c.method(), QStringLiteral("reflink"));
    }

    void createListRestoreDelete()
    {
        QTemporaryDir t;
        const QString outside = t.path() + QStringLiteral("/game");
        QDir().mkpath(outside);
        const QString prefix = t.path() + QStringLiteral("/lib/steamapps/compatdata/42");
        makePrefix(prefix, outside);
        const QString store = t.path() + QStringLiteral("/store");

        const CreateResult cr = createRestorePoint(prefix, 42, QStringLiteral("Game"), QStringLiteral("clean"),
                                                   QStringLiteral("manual"), store);
        QVERIFY2(cr.ok, qPrintable(cr.error));
        QCOMPARE(cr.point.protonVersion, QStringLiteral("GE-Proton10-26"));
        QVERIFY(cr.point.configInfo.startsWith(QStringLiteral("10.26")));

        QList<RestorePoint> pts = listRestorePoints({store, store + QStringLiteral("/../store")});
        QCOMPARE(pts.size(), 1);
        QCOMPARE(pts.first().label, QStringLiteral("clean"));
        QCOMPARE(pts.first().appid, 42u);

        // The game changes the prefix.
        write(prefix + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat"), "level 9 broken");
        write(prefix + QStringLiteral("/pfx/drive_c/new.txt"), "new");

        const RestoreResult rr = restorePoint(pts.first(), prefix, QStringLiteral("Game"), store);
        QVERIFY2(rr.ok, qPrintable(rr.error));
        QVERIFY(rr.warning.isEmpty());
        QVERIFY(rr.prefixChanged);
        QCOMPARE(read(prefix + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat")), QByteArray("level 1"));
        QVERIFY(!QFileInfo::exists(prefix + QStringLiteral("/pfx/drive_c/new.txt")));
        QCOMPARE(QFile::symLinkTarget(prefix + QStringLiteral("/pfx/dosdevices/s:")), outside);
        QVERIFY(!QFileInfo::exists(prefix + QStringLiteral(".cairn-restoring")));

        pts = listRestorePoints({store});
        QCOMPARE(pts.size(), 2);
        const RestorePoint safety = pts.first(); // newest first
        QCOMPARE(safety.kind, QStringLiteral("before-restore"));
        QCOMPARE(read(safety.dataDir() + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat")),
                 QByteArray("level 9 broken"));

        // A leftover staging folder blocks the next restore and nothing changes.
        QDir().mkpath(prefix + QStringLiteral(".cairn-restoring"));
        const RestoreResult blocked = restorePoint(safety, prefix, QStringLiteral("Game"), store);
        QVERIFY(!blocked.ok);
        QVERIFY(!blocked.prefixChanged);
        QCOMPARE(read(prefix + QStringLiteral("/pfx/drive_c/users/steamuser/save.dat")), QByteArray("level 1"));
        QDir().rmdir(prefix + QStringLiteral(".cairn-restoring"));

        QString err;
        for (const RestorePoint &p : pts)
            QVERIFY2(deleteRestorePoint(p, &err), qPrintable(err));
        QVERIFY(listRestorePoints({store}).isEmpty());
        QVERIFY(QDir(outside).exists());
        makeWritable(t.path());
    }

    void restoreIntoMissingPrefix()
    {
        QTemporaryDir t;
        const QString prefix = t.path() + QStringLiteral("/compatdata/7");
        write(prefix + QStringLiteral("/pfx/a.txt"), "a");
        const QString store = t.path() + QStringLiteral("/store");
        const CreateResult cr = createRestorePoint(prefix, 7, {}, {}, QStringLiteral("manual"), store);
        QVERIFY(cr.ok);
        QString err;
        QVERIFY(removeTree(prefix, t.path(), &err));
        const RestoreResult rr = restorePoint(cr.point, prefix, {}, store);
        QVERIFY2(rr.ok, qPrintable(rr.error));
        QVERIFY(rr.safetyPoint.id.isEmpty());
        QCOMPARE(read(prefix + QStringLiteral("/pfx/a.txt")), QByteArray("a"));
    }

    void useCheck()
    {
        QTemporaryDir t;
        const QString prefix = t.path() + QStringLiteral("/compatdata/42");
        QDir().mkpath(prefix + QStringLiteral("/pfx"));
        const QString proc = t.path() + QStringLiteral("/proc");
        write(proc + QStringLiteral("/100/comm"), "Game.exe\n");
        write(proc + QStringLiteral("/100/environ"), QByteArrayLiteral("HOME=/x\0WINEPREFIX=") + QFile::encodeName(prefix) + QByteArrayLiteral("/pfx\0"));
        write(proc + QStringLiteral("/200/comm"), "steam\n");
        write(proc + QStringLiteral("/200/environ"), QByteArrayLiteral("HOME=/x\0"));
        write(proc + QStringLiteral("/300/comm"), "other\n");
        write(proc + QStringLiteral("/300/environ"), "WINEPREFIX=" + QFile::encodeName(prefix) + "-other/pfx\0");
        write(proc + QStringLiteral("/self/comm"), "x\n");

        const UseCheck u = checkPrefixUse(prefix, proc);
        QCOMPARE(u.users.size(), 1);
        QCOMPARE(u.users.first().pid, 100);
        QCOMPARE(u.users.first().name, QStringLiteral("Game.exe"));
        QCOMPARE(u.steamPids, QList<int>{200});
    }

    void storeChoice()
    {
        const MountTable m = MountTable::fromMountInfo(
            "1 0 0:1 / / rw - ext4 /dev/root rw\n"
            "2 1 0:2 /@home /home rw - btrfs /dev/nvme0n1p2 rw,subvol=/@home\n"
            "3 1 8:1 / /mnt/data rw - btrfs /dev/sda1 rw\n");
        StoreChoice c = storeFor(QStringLiteral("/home/u/.local/share/Steam/steamapps/compatdata/1"),
                                 QStringLiteral("/home/u/.local/share/Steam"), m,
                                 QStringLiteral("/home/u/.local/share/cairn/restore-points"));
        QCOMPARE(c.store, QStringLiteral("/home/u/.local/share/cairn/restore-points"));
        QVERIFY(c.reflinkLikely);
        c = storeFor(QStringLiteral("/mnt/data/SteamLibrary/steamapps/compatdata/1"),
                     QStringLiteral("/mnt/data/SteamLibrary"), m,
                     QStringLiteral("/home/u/.local/share/cairn/restore-points"));
        QCOMPARE(c.store, QStringLiteral("/mnt/data/SteamLibrary/.cairn/restore-points"));
    }

    void copyCostAndSpace()
    {
        const MountTable m = MountTable::fromMountInfo(
            "1 0 0:1 / / rw - ext4 /dev/root rw\n"
            "2 1 0:2 /@home /home rw - btrfs /dev/nvme0n1p2 rw,subvol=/@home\n");
        // One filesystem that clones: the copy shares blocks and costs nothing.
        QCOMPARE(copyCost(QStringLiteral("/home/a/compatdata/1"), QStringLiteral("/home/b/store"), m, 1000), 0);
        // ext4: a full copy.
        QCOMPARE(copyCost(QStringLiteral("/usr/share/x"), QStringLiteral("/var/store"), m, 1000), 1000);
        // Another filesystem: a full copy even from btrfs.
        QCOMPARE(copyCost(QStringLiteral("/home/a/compatdata/1"), QStringLiteral("/var/store"), m, 1000), 1000);
        // Without a known size the source is measured.
        QTemporaryDir t;
        write(t.path() + QStringLiteral("/src/a.bin"), QByteArray(5000, 'x'));
        const MountTable none = MountTable::fromMountInfo("1 0 0:1 / / rw - ext4 /dev/root rw\n");
        const qint64 measured = copyCost(t.path() + QStringLiteral("/src"), QStringLiteral("/var/store"), none);
        QVERIFY2(measured >= 5000 && measured < 5000 + 65536, qPrintable(QString::number(measured))); // + the folders

        QVERIFY(spaceShortage(t.path(), 0).isEmpty());
        QVERIFY(spaceShortage(t.path(), 1).isEmpty());
        const QString no = spaceShortage(t.path() + QStringLiteral("/not/yet"), qint64(1) << 62);
        QVERIFY(no.contains(QStringLiteral("not enough space")));
        QVERIFY(no.contains(t.path()));
    }

    void pruneKeepsManualAndNewest()
    {
        QTemporaryDir t;
        const QString prefix = t.path() + QStringLiteral("/compatdata/9");
        write(prefix + QStringLiteral("/pfx/a.txt"), "a");
        const QString store = t.path() + QStringLiteral("/store");
        QVERIFY(createRestorePoint(prefix, 9, {}, QStringLiteral("mine"), QStringLiteral("manual"), store).ok);
        for (int i = 1; i <= 4; ++i)
            QVERIFY(createRestorePoint(prefix, 9, {}, QStringLiteral("auto %1").arg(i), QStringLiteral("before-restore"), store).ok);
        // Another game's automatic points stay.
        write(t.path() + QStringLiteral("/compatdata/8/pfx/b.txt"), "b");
        QVERIFY(createRestorePoint(t.path() + QStringLiteral("/compatdata/8"), 8, {}, {}, QStringLiteral("before-restore"), store).ok);

        QVERIFY(pruneRestorePoints({store}, 9, 0).deleted.isEmpty()); // 0 = keep all
        const PruneResult r = pruneRestorePoints({store}, 9, 2);
        QVERIFY(r.errors.isEmpty());
        QCOMPARE(r.deleted.size(), 2);
        QStringList left;
        for (const RestorePoint &p : listRestorePoints({store}))
            left << QStringLiteral("%1:%2").arg(p.appid).arg(p.label);
        left.sort();
        QCOMPARE(left, (QStringList{QStringLiteral("8:"), QStringLiteral("9:auto 3"), QStringLiteral("9:auto 4"),
                                    QStringLiteral("9:mine")}));
        QVERIFY(pruneRestorePoints({store}, 9, 2).deleted.isEmpty());

        // The point just restored stays, however old; the forecast agrees with what goes.
        QStringList autos;
        for (const RestorePoint &p : listRestorePoints({store}))
            if (p.appid == 9 && p.kind == QLatin1String("before-restore"))
                autos << p.dir; // newest first
        QCOMPARE(restorePointsToPrune({store}, 9, 1, {autos.last()}, 1).size(), 1);
        QCOMPARE(restorePointsToPrune({store}, 9, 1, {autos.last()}, 1).first().dir, autos.first());
        QVERIFY(restorePointsToPrune({store}, 9, 0, {}, 1).isEmpty());
        QVERIFY(pruneRestorePoints({store}, 9, 1, {autos.last()}).deleted.isEmpty());
        QCOMPARE(pruneRestorePoints({store}, 9, 1).deleted.size(), 1);
        QVERIFY(QFileInfo::exists(autos.first()));
    }

    void cloneProbeAgreesWithCopy()
    {
        QTemporaryDir t;
        const QString src = t.path() + QStringLiteral("/src");
        write(src + QStringLiteral("/tiny"), "x");
        QCOMPARE(probeClone(src, t.path()), CloneProbe::Unknown);
        write(src + QStringLiteral("/big"), QByteArray(200000, 'x'));
        const CloneProbe probe = probeClone(src, t.path());
        const CopyResult c = copyTree(src, t.path() + QStringLiteral("/dst"));
        QVERIFY(c.ok);
        if (probe != CloneProbe::Unknown)
            QCOMPARE(probe == CloneProbe::Works, c.reflinked > 0);
        QCOMPARE(QDir(t.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 2);
    }

    void opLog()
    {
        QTemporaryDir t;
        LocalDb log;
        QVERIFY2(log.open(t.path() + QStringLiteral("/sub/ops.sqlite")), qPrintable(log.error()));
        Operation o;
        o.action = QStringLiteral("restore");
        o.appid = 42;
        o.app = QStringLiteral("Game");
        o.ok = true;
        o.bytes = 123;
        QVERIFY(log.add(o));
        o.ok = false;
        o.message = QStringLiteral("disk full");
        QVERIFY(log.add(o));
        const QList<Operation> ops = log.recent();
        QCOMPARE(ops.size(), 2);
        QCOMPARE(ops.first().message, QStringLiteral("disk full"));
        QVERIFY(!ops.first().ok);
        QCOMPARE(ops.last().bytes, qint64(123));
    }
};

QTEST_GUILESS_MAIN(TstRestore)
#include "tst_restore.moc"
