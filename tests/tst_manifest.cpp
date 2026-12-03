// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "manifest.h"
#include "saves.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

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

const QByteArray yaml = R"(---
"Baldur's Gate 3":
  files:
    "<winLocalAppData>/Larian Studios/Baldur's Gate 3/PlayerProfiles/Public/Savegames/Story":
      tags:
        - save
      when:
        - os: windows
    "<xdgData>/Larian Studios/Baldur's Gate 3/PlayerProfiles/Public/Savegames/Story":
      tags:
        - save
      when:
        - os: linux
    "<root>/userdata/<storeUserId>/1086940/remote":
      tags:
        - save
      when:
        - store: steam
    "<winLocalAppData>/Larian Studios/Baldur's Gate 3/PlayerProfiles/Public/profile8.lsf":
      tags: [config]
  installDir:
    Baldurs Gate 3: {}
  steam:
    id: 1086940
Portable Game:
  files:
    <base>/saves/*.sav:
      tags:
        - save
    <base>/*.dat:
      tags:
        - save
    <base>:
      tags:
        - save
  installDir:
    PortableGame: {}
Skyrim Like:
  files:
    "<winDocuments>/My Games/Skyrim Like":
      tags:
        - config
    "<winDocuments>/My Games/Skyrim Like/Saves":
      tags:
        - save
  steam:
    id: 489830
Only Registry:
  registry:
    HKEY_CURRENT_USER/Software/Foo: {}
GOG Only:
  files:
    <home>/gog.sav:
      when:
        - store: gog
)";

} // namespace

class TstManifest : public QObject {
    Q_OBJECT
private slots:
    void parse()
    {
        SaveManifest m;
        QString err;
        QVERIFY2(m.parse(yaml, &err), qPrintable(err));
        QCOMPARE(m.size(), 4); // the registry-only game has nothing to back up
        const SaveManifest::Game *bg3 = m.find(1086940, {}, {});
        QVERIFY(bg3);
        QCOMPARE(bg3->name, QStringLiteral("Baldur's Gate 3"));
        QCOMPARE(bg3->files.size(), 4);
        QCOMPARE(bg3->files[0].tags, QStringList{QStringLiteral("save")});
        QCOMPARE(bg3->files[0].when.value(0).os, QStringLiteral("windows"));
        QCOMPARE(bg3->files[2].when.value(0).store, QStringLiteral("steam"));
        QCOMPARE(bg3->files[3].tags, QStringList{QStringLiteral("config")});
        QVERIFY(m.find(0, QStringLiteral("baldurs gate 3"), {}) == bg3);
        QVERIFY(m.find(0, {}, QStringLiteral("BALDUR'S GATE 3")) == bg3);
        QVERIFY(m.find(0, QStringLiteral("portablegame"), {}));
        QVERIFY(!m.find(42, QStringLiteral("nope"), QStringLiteral("nope")));
        QVERIFY(!m.parse("not: [a manifest", &err));
    }

    void glob()
    {
        QTemporaryDir t;
        write(t.path() + QStringLiteral("/A/Saves/one.sav"), "1");
        write(t.path() + QStringLiteral("/A/Saves/two.sav"), "2");
        write(t.path() + QStringLiteral("/A/Saves/notes.txt"), "x");
        write(t.path() + QStringLiteral("/A/deep/er/three.sav"), "3");
        QCOMPARE(globPaths(t.path() + QStringLiteral("/A/Saves/*.sav"), false).size(), 2);
        QCOMPARE(globPaths(t.path() + QStringLiteral("/a/saves/ONE.sav"), false).size(), 0);
        QCOMPARE(globPaths(t.path() + QStringLiteral("/a/saves/ONE.sav"), true),
                 QStringList{t.path() + QStringLiteral("/A/Saves/one.sav")});
        QCOMPARE(globPaths(t.path() + QStringLiteral("/A/**/*.sav"), false).size(), 3);
    }

    void discoverWithManifest()
    {
        SaveManifest m;
        QVERIFY(m.parse(yaml));
        QTemporaryDir t;
        const QString home = t.path() + QStringLiteral("/home");
        const QString steam = t.path() + QStringLiteral("/Steam");
        const QString prefix = steam + QStringLiteral("/steamapps/compatdata/1086940");
        // Case differs from the manifest: Windows does not care, neither may we in a prefix.
        const QString larian = prefix + QStringLiteral("/pfx/drive_c/users/steamuser/AppData/Local/Larian Studios");
        write(larian + QStringLiteral("/Baldur's Gate 3/PlayerProfiles/Public/savegames/story/Tav-1/save.lsv"), "act 1");
        write(larian + QStringLiteral("/Baldur's Gate 3/PlayerProfiles/Public/profile8.lsf"), "cfg");
        write(larian + QStringLiteral("/Baldur's Gate 3/LevelCache/huge.bin"), "cache");
        write(steam + QStringLiteral("/userdata/77/1086940/remote/x"), "cloud");
        write(home + QStringLiteral("/.local/share/Larian Studios/Baldur's Gate 3/PlayerProfiles/Public/Savegames/Story/n.lsv"), "native");

        SaveGame g;
        g.key = steamSaveKey(1086940);
        g.name = QStringLiteral("Baldur's Gate 3");
        g.appid = 1086940;
        g.prefix = prefix;
        g.installDir = QStringLiteral("Baldurs Gate 3");
        g.hasLinuxBuild = true;
        SaveContext ctx;
        ctx.roots = {SteamRoot{steam, steam, {}}};
        ctx.home = home;
        ctx.installPath = steam + QStringLiteral("/steamapps/common/Baldurs Gate 3");
        ctx.manifest = &m;
        const QList<SaveSource> s = discoverSaveSources(g, ctx);

        QHash<QString, SaveSource> by;
        for (const SaveSource &x : s)
            by.insert(x.path, x);
        const QString story = larian + QStringLiteral("/Baldur's Gate 3/PlayerProfiles/Public/savegames/story");
        QVERIFY2(by.contains(story), qPrintable(by.keys().join(QLatin1Char('\n'))));
        QCOMPARE(by[story].origin, QStringLiteral("manifest"));
        QVERIFY(by[story].enabled);
        QVERIFY(by[story].label.startsWith(QStringLiteral("C:\\users\\steamuser\\AppData\\Local\\")));
        const QString native = home + QStringLiteral("/.local/share/Larian Studios/Baldur's Gate 3/PlayerProfiles/Public/Savegames/Story");
        QVERIFY(by.contains(native) && by[native].enabled);
        // A config file is offered, switched off.
        const QString cfg = larian + QStringLiteral("/Baldur's Gate 3/PlayerProfiles/Public/profile8.lsf");
        QVERIFY(by.contains(cfg) && !by[cfg].enabled);
        // The cloud folder holds the manifest's remote/ folder: listed once, as the Cloud copy.
        QVERIFY(by.contains(steam + QStringLiteral("/userdata/77/1086940")));
        QVERIFY(!by.contains(steam + QStringLiteral("/userdata/77/1086940/remote")));
        // The guessed "Larian Studios" folder holds the exact one (and a cache): dropped.
        QVERIFY(!by.contains(larian));
        QCOMPARE(s.first().origin, QStringLiteral("manifest"));
    }

    void saveInsideConfig()
    {
        SaveManifest m;
        QVERIFY(m.parse(yaml));
        QTemporaryDir t;
        const QString prefix = t.path() + QStringLiteral("/compatdata/489830");
        const QString docs = prefix + QStringLiteral("/pfx/drive_c/users/steamuser/Documents/My Games/Skyrim Like");
        write(docs + QStringLiteral("/Skyrim.ini"), "cfg");
        write(docs + QStringLiteral("/Saves/save1.ess"), "dragon");
        SaveGame g;
        g.key = steamSaveKey(489830);
        g.name = QStringLiteral("Skyrim Like");
        g.appid = 489830;
        g.prefix = prefix;
        SaveContext ctx;
        ctx.home = t.path() + QStringLiteral("/home");
        ctx.manifest = &m;
        QHash<QString, bool> on;
        for (const SaveSource &x : discoverSaveSources(g, ctx))
            on.insert(x.path, x.enabled);
        QCOMPARE(on.value(docs + QStringLiteral("/Saves"), false), true);
        QVERIFY(on.contains(docs));
        QCOMPARE(on.value(docs), false);
    }

    void portableFilesAndNoWholeInstall()
    {
        SaveManifest m;
        QVERIFY(m.parse(yaml));
        QTemporaryDir t;
        const QString base = t.path() + QStringLiteral("/games/PortableGame");
        write(base + QStringLiteral("/game.bin"), "exe");
        write(base + QStringLiteral("/saves/a.sav"), "A");
        write(base + QStringLiteral("/saves/b.sav"), "B");
        write(base + QStringLiteral("/saves/readme.txt"), "x");
        write(base + QStringLiteral("/slot1.dat"), "S1");
        write(base + QStringLiteral("/slot2.dat"), "S2");
        SaveGame g;
        g.key = QStringLiteral("custom-1");
        g.name = QStringLiteral("Portable Game");
        g.custom = true;
        SaveContext ctx;
        ctx.home = t.path() + QStringLiteral("/home");
        ctx.installPath = base;
        ctx.manifest = &m;
        const QList<SaveSource> s = discoverSaveSources(g, ctx);
        QStringList paths;
        for (const SaveSource &x : s)
            paths << x.path;
        paths.sort();
        // saves/*.sav is the saves folder; *.dat next to the game's files stays file by file;
        // never the whole game folder (<base> alone).
        QCOMPARE(paths, (QStringList{base + QStringLiteral("/saves"), base + QStringLiteral("/slot1.dat"),
                                     base + QStringLiteral("/slot2.dat")}));
        QVERIFY(s.first().label.startsWith(QStringLiteral("[PortableGame]/")));

        // Single files back up and restore like folders.
        const QString store = t.path() + QStringLiteral("/store");
        SaveBackupResult r = backupSaves(g, s, store, QStringLiteral("manual"), {}, true);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.backup.files, 5);
        QVERIFY(backupSaves(g, s, store, QStringLiteral("manual"), {}, true).skipped);
        write(base + QStringLiteral("/saves/a.sav"), "A2");
        QVERIFY(!backupSaves(g, s, store, QStringLiteral("manual"), {}, true).skipped);
        QFile::remove(base + QStringLiteral("/saves/b.sav"));
        write(base + QStringLiteral("/slot2.dat"), "changed");
        const SaveRestoreResult rr = restoreSaves(r.backup, g, store);
        QVERIFY2(rr.ok, qPrintable(rr.error));
        QCOMPARE(read(base + QStringLiteral("/saves/a.sav")), QByteArray("A"));
        QCOMPARE(read(base + QStringLiteral("/saves/b.sav")), QByteArray("B"));
        QCOMPARE(read(base + QStringLiteral("/slot2.dat")), QByteArray("S2"));
        QVERIFY(QFileInfo(base + QStringLiteral("/game.bin")).exists());
        QVERIFY(!QFileInfo::exists(base + QStringLiteral("/saves/a.sav.cairn-restoring")));
    }
};

QTEST_GUILESS_MAIN(TstManifest)
#include "tst_manifest.moc"
