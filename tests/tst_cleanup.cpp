// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "cleanup.h"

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

DataItem item(ItemKind k, const QString &path, Leftover l, qint64 bytes, qint64 files)
{
    DataItem d;
    d.kind = k;
    d.path = path;
    d.library = 0;
    d.exists = true;
    d.leftover = l;
    d.bytes = bytes;
    d.files = files;
    return d;
}

} // namespace

class TstCleanup : public QObject {
    Q_OBJECT
private slots:
    void suggestions()
    {
        QTemporaryDir t;
        const QString sa = t.path() + QStringLiteral("/lib/steamapps");
        ScanResult s;
        Library lib;
        lib.path = t.path() + QStringLiteral("/lib");
        lib.available = true;
        s.libraries << lib;
        Library gone;
        gone.path = QStringLiteral("/nowhere");
        s.libraries << gone;

        AppEntry uninstalled;
        uninstalled.appid = 1245620;
        uninstalled.name = QStringLiteral("ELDEN RING");
        uninstalled.status = AppStatus::NotInstalled;
        uninstalled.items << item(ItemKind::Prefix, sa + QStringLiteral("/compatdata/1245620"), Leftover::NotInstalled, 55 << 20, 40)
                          << item(ItemKind::ShaderCache, sa + QStringLiteral("/shadercache/1245620"), Leftover::NotInstalled, 10 << 20, 3);
        AppEntry moved;
        moved.appid = 397540;
        moved.name = QStringLiteral("Borderlands 3");
        moved.status = AppStatus::Installed;
        moved.library = 0;
        moved.items << item(ItemKind::Install, sa + QStringLiteral("/common/Borderlands 3"), Leftover::None, 100LL << 30, 9000)
                    << item(ItemKind::Prefix, sa + QStringLiteral("/compatdata/0empty"), Leftover::OtherLibrary, 0, 0)
                    << item(ItemKind::Install, sa + QStringLiteral("/common/BL3 copy"), Leftover::StaleManifest, 2LL << 30, 100);
        AppEntry offline;
        offline.appid = 40;
        offline.status = AppStatus::Unverifiable;
        offline.items << item(ItemKind::Prefix, sa + QStringLiteral("/compatdata/40"), Leftover::None, 1, 1);
        AppEntry manual;
        manual.name = QStringLiteral("Old Game");
        manual.status = AppStatus::Unmanaged;
        manual.items << item(ItemKind::Install, sa + QStringLiteral("/common/Old Game"), Leftover::NoManifest, 5 << 20, 7);
        s.apps << uninstalled << moved << offline << manual;

        const QList<CleanupItem> c = cleanupSuggestions(s);
        QCOMPARE(c.size(), 5);
        QCOMPARE(c.first().path, sa + QStringLiteral("/common/BL3 copy")); // biggest first
        QVERIFY(c.first().recommended);
        QCOMPARE(c.first().manifest, sa + QStringLiteral("/appmanifest_397540.acf"));
        for (const CleanupItem &x : c) {
            QVERIFY(!x.path.endsWith(QStringLiteral("/compatdata/40")));       // unverifiable app
            QVERIFY(!x.path.endsWith(QStringLiteral("Borderlands 3")));        // in use
            if (x.path.endsWith(QStringLiteral("/compatdata/1245620"))) {
                QVERIFY(x.mayHoldSaves);
                QVERIFY(!x.recommended);
            }
            if (x.kind == ItemKind::ShaderCache)
                QVERIFY(x.recommended);
            if (x.path.endsWith(QStringLiteral("0empty")))
                QVERIFY(x.recommended && !x.mayHoldSaves);
            if (x.path.endsWith(QStringLiteral("Old Game")))
                QVERIFY(!x.recommended); // not empty: may be a game copied in by hand
        }
    }

    void removal()
    {
        QTemporaryDir t;
        const QString sa = t.path() + QStringLiteral("/lib/steamapps");
        const QString outside = t.path() + QStringLiteral("/keep");
        write(outside + QStringLiteral("/precious"), "x");
        write(sa + QStringLiteral("/shadercache/70/cache.bin"), "y");
        QDir().mkpath(sa + QStringLiteral("/compatdata/70/pfx/dosdevices"));
        QVERIFY(QFile::link(outside, sa + QStringLiteral("/compatdata/70/pfx/dosdevices/z:")));
        write(sa + QStringLiteral("/common/Copy/game.exe"), "MZ");
        write(sa + QStringLiteral("/appmanifest_70.acf"), "\"AppState\" { }");

        CleanupItem c;
        c.path = sa + QStringLiteral("/compatdata/70");
        QVERIFY(removeLeftover(c, false).ok);
        QVERIFY(!QFileInfo::exists(c.path));
        QVERIFY(QFileInfo::exists(outside + QStringLiteral("/precious"))); // links not followed

        c.path = sa + QStringLiteral("/common/Copy");
        c.manifest = sa + QStringLiteral("/appmanifest_70.acf");
        QVERIFY(removeLeftover(c, false).ok);
        QVERIFY(!QFileInfo::exists(c.manifest));

        c.path = outside; // not in a Steam leftover folder
        c.manifest.clear();
        const CleanupResult bad = removeLeftover(c, false);
        QVERIFY(!bad.ok);
        QVERIFY(QFileInfo::exists(outside + QStringLiteral("/precious")));

        c.path = sa + QStringLiteral("/shadercache"); // the folder itself, not an app's entry
        QVERIFY(!removeLeftover(c, false).ok);
    }
};

QTEST_GUILESS_MAIN(TstCleanup)
#include "tst_cleanup.moc"
