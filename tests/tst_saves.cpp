// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "saves.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QLockFile>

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

QStringList labels(const QList<SaveSource> &s)
{
    QStringList out;
    for (const SaveSource &x : s)
        out << x.label;
    return out;
}

} // namespace

class TstSaves : public QObject {
    Q_OBJECT
private slots:
    void discover()
    {
        QTemporaryDir t;
        const QString home = t.path() + QStringLiteral("/home");
        const QString prefix = t.path() + QStringLiteral("/compatdata/1145360");
        const QString user = prefix + QStringLiteral("/pfx/drive_c/users/steamuser");
        write(user + QStringLiteral("/Documents/Saved Games/Hades/Profile1.sav"), "run 42");
        write(user + QStringLiteral("/Documents/My Games/Skyrim/Saves/a.ess"), "dragon");
        write(user + QStringLiteral("/AppData/Local/Larian Studios/save.lsv"), "bg3");
        write(user + QStringLiteral("/AppData/Local/Temp/junk.tmp"), "x");
        write(user + QStringLiteral("/AppData/Roaming/Microsoft/x"), "x");
        QDir().mkpath(user + QStringLiteral("/Documents/Music"));
        QDir().mkpath(user + QStringLiteral("/AppData/LocalLow/Empty Studio"));
        const QString steam = t.path() + QStringLiteral("/Steam");
        write(steam + QStringLiteral("/userdata/123/1145360/remote/cloud.sav"), "cloud");
        write(home + QStringLiteral("/.local/share/Supergiant/Hades/native.sav"), "linux");
        write(home + QStringLiteral("/.config/unity3d/Studio/Unrelated Game/x"), "x");

        SaveGame g;
        g.key = steamSaveKey(1145360);
        g.name = QStringLiteral("Hades");
        g.appid = 1145360;
        g.prefix = prefix;
        g.installDir = QStringLiteral("Hades");
        const QList<SaveSource> s = discoverSaveSources(g, {SteamRoot{steam, steam, QStringLiteral("native")}}, home);
        const QStringList l = labels(s);
        QVERIFY2(l.contains(QStringLiteral("C:\\users\\steamuser\\Documents\\Saved Games\\Hades")), qPrintable(l.join(", ")));
        QVERIFY(l.contains(QStringLiteral("C:\\users\\steamuser\\Documents\\My Games\\Skyrim")));
        QVERIFY(l.contains(QStringLiteral("C:\\users\\steamuser\\AppData\\Local\\Larian Studios")));
        for (const QString &x : l) {
            QVERIFY2(!x.contains(QStringLiteral("Temp")) && !x.contains(QStringLiteral("Microsoft"))
                         && !x.contains(QStringLiteral("Music")) && !x.contains(QStringLiteral("Empty Studio"))
                         && !x.contains(QStringLiteral("Unrelated")),
                     qPrintable(x));
        }
        bool cloud = false, native = false;
        for (const SaveSource &x : s) {
            if (x.origin == QLatin1String("steam-cloud")) {
                cloud = true;
                QVERIFY(x.enabled);
            }
            if (x.origin == QLatin1String("suggested")) {
                native = x.path.endsWith(QStringLiteral("Supergiant/Hades"));
                QVERIFY(!x.enabled); // a guess waits for the user
            }
        }
        QVERIFY(cloud);
        QVERIFY(native);

        // With a Linux build, a folder named exactly like the game is taken as its saves.
        g.hasLinuxBuild = true;
        bool on = false;
        for (const SaveSource &x : discoverSaveSources(g, {SteamRoot{steam, steam, QStringLiteral("native")}}, home))
            if (x.path.endsWith(QStringLiteral("Supergiant/Hades")))
                on = x.enabled;
        QVERIFY(on);
        QCOMPARE(steamSaveKey(0x80000001u), QStringLiteral("shortcut-2147483649"));
    }

    void backupSkipRestorePrune()
    {
        QTemporaryDir t;
        const QString saves = t.path() + QStringLiteral("/game/saves");
        const QString config = t.path() + QStringLiteral("/game/config");
        write(saves + QStringLiteral("/slot1.sav"), "level 1");
        write(config + QStringLiteral("/settings.ini"), "fov=90");
        const QString store = t.path() + QStringLiteral("/store");
        SaveGame g;
        g.key = QStringLiteral("custom-abc");
        g.name = QStringLiteral("Some Game");
        g.custom = true;
        const QList<SaveSource> src{{saves, QStringLiteral("saves"), QStringLiteral("manual"), true},
                                    {config, QStringLiteral("config"), QStringLiteral("manual"), true},
                                    {t.path() + QStringLiteral("/nope"), QStringLiteral("missing"), QStringLiteral("manual"), true}};

        SaveBackupResult b1 = backupSaves(g, src, store, QStringLiteral("manual"), QStringLiteral("first"), true);
        QVERIFY2(b1.ok, qPrintable(b1.error));
        QVERIFY(!b1.skipped);
        QCOMPARE(b1.backup.entries.size(), 2); // the missing folder is left out
        QCOMPARE(read(b1.backup.dataDir(0) + QStringLiteral("/slot1.sav")), QByteArray("level 1"));

        SaveBackupResult same = backupSaves(g, src, store, QStringLiteral("auto"), {}, true);
        QVERIFY(same.ok);
        QVERIFY(same.skipped);

        QThread::msleep(20);
        write(saves + QStringLiteral("/slot1.sav"), "level 9, cursed");
        write(saves + QStringLiteral("/slot2.sav"), "new");
        SaveBackupResult b2 = backupSaves(g, src, store, QStringLiteral("manual"), {}, true);
        QVERIFY(b2.ok);
        QVERIFY(!b2.skipped);
        QCOMPARE(listSaveBackups(store, g.key).size(), 2);

        // Back to the first backup.
        SaveRestoreResult r = restoreSaves(b1.backup, g, store);
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.warning.isEmpty());
        QCOMPARE(r.restored.size(), 2);
        QCOMPARE(read(saves + QStringLiteral("/slot1.sav")), QByteArray("level 1"));
        QVERIFY(!QFileInfo::exists(saves + QStringLiteral("/slot2.sav")));
        QCOMPARE(r.safety.kind, QStringLiteral("before-restore"));
        QCOMPARE(read(r.safety.dataDir(0) + QStringLiteral("/slot1.sav")), QByteArray("level 9, cursed"));
        QVERIFY(!QFileInfo::exists(saves + QStringLiteral(".cairn-restoring")));

        // A folder deleted by the game (or by hand) comes back too.
        QDir(config).removeRecursively();
        r = restoreSaves(b1.backup, g, store);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(read(config + QStringLiteral("/settings.ini")), QByteArray("fov=90"));

        // Keep the newest manual one; before-restore backups stay.
        const int before = int(listSaveBackups(store, g.key).size());
        QString err;
        const QList<SaveBackup> gone = pruneSaveBackups(store, g.key, 1, &err);
        QVERIFY(err.isEmpty());
        QCOMPARE(gone.size(), 1);
        QCOMPARE(gone.first().id, b1.backup.id);
        QCOMPARE(int(listSaveBackups(store, g.key).size()), before - 1);
        for (const SaveBackup &b : listSaveBackups(store, g.key))
            QVERIFY(b.kind == QLatin1String("before-restore") || b.id == b2.backup.id);
    }

    void sameSizeSameTimeIsStillAChange()
    {
        QTemporaryDir t;
        const QString dir = t.path() + QStringLiteral("/saves");
        write(dir + QStringLiteral("/slot.sav"), "AAAA");
        const QList<SaveSource> src{{dir, QStringLiteral("saves"), QStringLiteral("manual"), true}};
        const QString before = saveFingerprint(src);
        QCOMPARE(saveFingerprint(src), before); // stable while nothing changes
        // Other content, same size, and the modification time put back as a game or cp -p would.
        const QDateTime mtime = QFileInfo(dir + QStringLiteral("/slot.sav")).lastModified();
        QThread::msleep(20);
        write(dir + QStringLiteral("/slot.sav"), "BBBB");
        QFile f(dir + QStringLiteral("/slot.sav"));
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(mtime, QFileDevice::FileModificationTime));
        f.close();
        QCOMPARE(QFileInfo(dir + QStringLiteral("/slot.sav")).lastModified(), mtime);
        QVERIFY(saveFingerprint(src) != before);
    }

    void linkedSaveFolder()
    {
        // The save folder is a link to another disk: back up what it points at, and restore there.
        QTemporaryDir t;
        const QString real = t.path() + QStringLiteral("/otherdisk/Saves");
        write(real + QStringLiteral("/slot.sav"), "one");
        const QString link = t.path() + QStringLiteral("/home/Game/Saves");
        QDir().mkpath(QFileInfo(link).path());
        QVERIFY(QFile::link(real, link));
        SaveGame g;
        g.key = QStringLiteral("custom-link");
        g.name = QStringLiteral("Linked");
        g.custom = true;
        const QString store = t.path() + QStringLiteral("/store");
        const QList<SaveSource> src{{link, QStringLiteral("Saves"), QStringLiteral("manual"), true}};
        const SaveBackupResult b = backupSaves(g, src, store, QStringLiteral("manual"), {}, false);
        QVERIFY2(b.ok, qPrintable(b.error));
        QCOMPARE(b.backup.files, 1);
        write(real + QStringLiteral("/slot.sav"), "two");
        const SaveRestoreResult r = restoreSaves(b.backup, g, store);
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(QFileInfo(link).isSymLink());                  // the link is still a link
        QCOMPARE(read(real + QStringLiteral("/slot.sav")), QByteArray("one"));
    }

    void oneAtATime()
    {
        QTemporaryDir t;
        write(t.path() + QStringLiteral("/s/slot.sav"), "x");
        SaveGame g;
        g.key = QStringLiteral("steam-42");
        g.name = QStringLiteral("G");
        const QString store = t.path() + QStringLiteral("/store");
        const QList<SaveSource> src{{t.path() + QStringLiteral("/s"), QStringLiteral("s"), QStringLiteral("manual"), true}};
        // Another backup or restore of this game holds the lock (here: by hand, as another process would).
        QDir().mkpath(store + QStringLiteral("/.locks"));
        QLockFile other(store + QStringLiteral("/.locks/steam-42.lock"));
        QVERIFY(other.tryLock(0));
        setSavesLockWait(200);
        const SaveBackupResult busy = backupSaves(g, src, store, QStringLiteral("manual"), {}, false);
        QVERIFY(!busy.ok);
        QVERIFY(!busy.error.isEmpty());
        other.unlock();
        const SaveBackupResult b = backupSaves(g, src, store, QStringLiteral("manual"), {}, false);
        QVERIFY2(b.ok, qPrintable(b.error));
        // A restore makes its own safety backup under the same lock, without waiting on itself.
        const SaveRestoreResult r = restoreSaves(b.backup, g, store);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(listSaveBackups(store, g.key).size(), 2); // the backup and the one made before restoring
        setSavesLockWait(60 * 1000);
    }

    void nothingSelected()
    {
        QTemporaryDir t;
        SaveGame g;
        g.key = QStringLiteral("custom-x");
        const SaveBackupResult r = backupSaves(g, {{t.path(), {}, {}, false}}, t.path() + QStringLiteral("/s"),
                                               QStringLiteral("manual"), {}, true);
        QVERIFY(!r.ok);
    }
};

QTEST_GUILESS_MAIN(TstSaves)
#include "tst_saves.moc"
