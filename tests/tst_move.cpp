// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "move.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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

// Two libraries; a game in the first with its prefix, shader cache and workshop content.
struct Fixture {
    QTemporaryDir t;
    ScanResult scan;
    QString a, b;

    Fixture()
    {
        a = t.path() + QStringLiteral("/libA");
        b = t.path() + QStringLiteral("/libB");
        write(a + QStringLiteral("/steamapps/common/Game/game.exe"), "MZ");
        write(a + QStringLiteral("/steamapps/compatdata/70/pfx/drive_c/save.sav"), "save");
        write(a + QStringLiteral("/steamapps/shadercache/70/cache.bin"), "cache");
        write(a + QStringLiteral("/steamapps/workshop/content/70/mod/mod.pak"), "mod");
        write(a + QStringLiteral("/steamapps/appmanifest_70.acf"), "\"AppState\" { \"appid\" \"70\" }");
        write(a + QStringLiteral("/steamapps/workshop/appworkshop_70.acf"), "\"AppWorkshop\" { }");
        QDir().mkpath(b + QStringLiteral("/steamapps"));
        for (const QString &l : {a, b}) {
            Library lib;
            lib.path = l;
            lib.available = true;
            scan.libraries << lib;
        }
        AppEntry app;
        app.appid = 70;
        app.name = QStringLiteral("Game");
        app.kind = AppKind::Game;
        app.status = AppStatus::Installed;
        app.library = 0;
        app.stateFlags = 4;
        const QList<QPair<ItemKind, QString>> items{{ItemKind::Install, QStringLiteral("common/Game")},
                                                    {ItemKind::Prefix, QStringLiteral("compatdata/70")},
                                                    {ItemKind::ShaderCache, QStringLiteral("shadercache/70")},
                                                    {ItemKind::Workshop, QStringLiteral("workshop/content/70")}};
        for (const auto &[kind, rel] : items) {
            DataItem d;
            d.kind = kind;
            d.path = a + QStringLiteral("/steamapps/") + rel;
            d.library = 0;
            d.exists = true;
            app.items << d;
        }
        scan.apps << app;
    }
    QString in(const QString &lib, const QString &rel) const { return lib + QStringLiteral("/steamapps/") + rel; }
    void checkMoved()
    {
        QCOMPARE(read(in(b, QStringLiteral("common/Game/game.exe"))), QByteArray("MZ"));
        QCOMPARE(read(in(b, QStringLiteral("compatdata/70/pfx/drive_c/save.sav"))), QByteArray("save"));
        QCOMPARE(read(in(b, QStringLiteral("shadercache/70/cache.bin"))), QByteArray("cache"));
        QCOMPARE(read(in(b, QStringLiteral("workshop/content/70/mod/mod.pak"))), QByteArray("mod"));
        QVERIFY(QFileInfo::exists(in(b, QStringLiteral("appmanifest_70.acf"))));
        QVERIFY(QFileInfo::exists(in(b, QStringLiteral("workshop/appworkshop_70.acf"))));
        for (const char *rel : {"common/Game", "compatdata/70", "shadercache/70", "workshop/content/70", "appmanifest_70.acf",
                                "workshop/appworkshop_70.acf"})
            QVERIFY2(!QFileInfo::exists(in(a, QLatin1String(rel))), rel);
        QVERIFY(interruptedMoves(scan).isEmpty());
    }
};

} // namespace

class TstMove : public QObject {
    Q_OBJECT
private slots:
    void sameDisk()
    {
        Fixture f;
        QString why;
        const MovePlan p = planMove(f.scan, f.scan.apps.first(), 1, &why);
        QVERIFY2(!p.items.isEmpty(), qPrintable(why));
        QVERIFY(p.sameFilesystem);
        const MoveResult r = moveGame(p);
        QVERIFY2(r.ok, qPrintable(r.error));
        f.checkMoved();
    }

    void otherDisk()
    {
        qputenv("CAIRN_MOVE_FORCE_COPY", "1");
        Fixture f;
        QString why;
        const MovePlan p = planMove(f.scan, f.scan.apps.first(), 1, &why);
        QVERIFY2(!p.items.isEmpty(), qPrintable(why));
        QVERIFY(!p.sameFilesystem);
        const MoveResult r = moveGame(p);
        qunsetenv("CAIRN_MOVE_FORCE_COPY");
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY2(r.warning.isEmpty(), qPrintable(r.warning));
        f.checkMoved();
        QVERIFY(!QFileInfo::exists(f.in(f.b, QStringLiteral("common/Game.cairn-moving"))));
    }

    void refusals()
    {
        Fixture f;
        QString why;
        AppEntry busy = f.scan.apps.first();
        busy.stateFlags = 6; // an update pending
        QVERIFY(planMove(f.scan, busy, 1, &why).items.isEmpty());
        QVERIFY(!why.isEmpty());
        QVERIFY(planMove(f.scan, f.scan.apps.first(), 0, &why).items.isEmpty()); // its own library
        write(f.in(f.b, QStringLiteral("compatdata/70/old.txt")), "x");          // something already there
        QVERIFY(planMove(f.scan, f.scan.apps.first(), 1, &why).items.isEmpty());
        QVERIFY(why.contains(QStringLiteral("compatdata/70")));
    }

    void interruptedWhileCopying()
    {
        // The journal says "copy": the game is untouched; finishing takes the half copy away.
        qputenv("CAIRN_MOVE_FORCE_COPY", "1");
        Fixture f;
        const MovePlan p = planMove(f.scan, f.scan.apps.first(), 1, nullptr);
        qunsetenv("CAIRN_MOVE_FORCE_COPY");
        QJsonArray items;
        for (const MoveItem &m : p.items)
            items.append(QJsonObject{{QStringLiteral("kind"), int(m.kind)}, {QStringLiteral("from"), m.from},
                                     {QStringLiteral("to"), m.to}, {QStringLiteral("rename"), false}});
        const QJsonObject j{{QStringLiteral("format"), 1}, {QStringLiteral("phase"), QStringLiteral("copy")},
                            {QStringLiteral("appid"), 70}, {QStringLiteral("items"), items},
                            {QStringLiteral("manifestsFrom"), QJsonArray::fromStringList(p.manifestsFrom)},
                            {QStringLiteral("manifestsTo"), QJsonArray::fromStringList(p.manifestsTo)}};
        write(p.journal(), QJsonDocument(j).toJson());
        write(f.in(f.b, QStringLiteral("common/Game.cairn-moving/half.bin")), "half");
        QCOMPARE(interruptedMoves(f.scan), QStringList{p.journal()});
        const MoveResult r = finishMove(p.journal());
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(!r.changed);
        QVERIFY(!QFileInfo::exists(f.in(f.b, QStringLiteral("common/Game.cairn-moving"))));
        QCOMPARE(read(f.in(f.a, QStringLiteral("common/Game/game.exe"))), QByteArray("MZ"));
        QVERIFY(interruptedMoves(f.scan).isEmpty());
    }

    void interruptedWhileSwitching()
    {
        // The journal says "switch": two folders are over, the rest and the manifest are not. Finishing completes it.
        Fixture f;
        const MovePlan p = planMove(f.scan, f.scan.apps.first(), 1, nullptr);
        QJsonArray items;
        for (const MoveItem &m : p.items)
            items.append(QJsonObject{{QStringLiteral("kind"), int(m.kind)}, {QStringLiteral("from"), m.from},
                                     {QStringLiteral("to"), m.to}, {QStringLiteral("rename"), true}});
        const QJsonObject j{{QStringLiteral("format"), 1}, {QStringLiteral("phase"), QStringLiteral("switch")},
                            {QStringLiteral("appid"), 70}, {QStringLiteral("items"), items},
                            {QStringLiteral("manifestsFrom"), QJsonArray::fromStringList(p.manifestsFrom)},
                            {QStringLiteral("manifestsTo"), QJsonArray::fromStringList(p.manifestsTo)}};
        write(p.journal(), QJsonDocument(j).toJson());
        QDir().mkpath(f.in(f.b, QStringLiteral("common")));
        QVERIFY(QDir().rename(p.items[0].from, p.items[0].to));
        QDir().mkpath(f.in(f.b, QStringLiteral("compatdata")));
        QVERIFY(QDir().rename(p.items[1].from, p.items[1].to));
        const MoveResult r = finishMove(p.journal());
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.changed);
        f.checkMoved();
    }
};

QTEST_GUILESS_MAIN(TstMove)
#include "tst_move.moc"
