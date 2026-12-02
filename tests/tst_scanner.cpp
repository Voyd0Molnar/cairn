// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "scanner.h"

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

QByteArray manifest(quint32 appid, const char *name, const char *dir, quint64 updated = 1700000000)
{
    return QStringLiteral("\"AppState\"\n{\n\"appid\" \"%1\"\n\"name\" \"%2\"\n\"installdir\" \"%3\"\n"
                          "\"StateFlags\" \"4\"\n\"SizeOnDisk\" \"1000\"\n\"LastUpdated\" \"%4\"\n}\n")
        .arg(appid).arg(QLatin1String(name), QLatin1String(dir)).arg(updated).toUtf8();
}

const AppEntry *find(const ScanResult &r, const QString &name)
{
    for (const AppEntry &a : r.apps)
        if (a.name == name)
            return &a;
    return nullptr;
}

} // namespace

class TstScanner : public QObject {
    Q_OBJECT
private slots:
    void layout()
    {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const QString root = home.path() + QStringLiteral("/.local/share/Steam");
        const QString lib2 = home.path() + QStringLiteral("/lib2");
        const QString gone = home.path() + QStringLiteral("/unmounted");
        const QString sa = root + QStringLiteral("/steamapps");
        const QString sa2 = lib2 + QStringLiteral("/steamapps");

        write(sa + QStringLiteral("/libraryfolders.vdf"),
              QStringLiteral("\"libraryfolders\"\n{\n"
                             "\"0\" { \"path\" \"%1\" \"apps\" { \"10\" \"1\" } }\n"
                             "\"1\" { \"path\" \"%2\" \"apps\" { \"20\" \"1\" \"30\" \"1\" } }\n"
                             "\"2\" { \"path\" \"%3\" \"apps\" { \"40\" \"1\" } }\n"
                             "\"contentstatsid\" \"123\"\n}\n")
                  .arg(root, lib2, gone).toUtf8());

        // 10: installed in root. 20: installed in lib2, old prefix left in root.
        write(sa + QStringLiteral("/appmanifest_10.acf"), manifest(10, "Ten", "Ten"));
        QDir().mkpath(sa + QStringLiteral("/common/Ten"));
        write(sa2 + QStringLiteral("/appmanifest_20.acf"), manifest(20, "Twenty", "Twenty"));
        QDir().mkpath(sa2 + QStringLiteral("/common/Twenty"));
        write(sa2 + QStringLiteral("/compatdata/20/version"), "GE-Proton10-26\n");
        QDir().mkpath(sa + QStringLiteral("/compatdata/20/pfx"));
        QDir().mkpath(sa2 + QStringLiteral("/shadercache/20"));
        // 30: manifests in both; Steam's list says lib2. Root copy is newer but stale.
        write(sa + QStringLiteral("/appmanifest_30.acf"), manifest(30, "Thirty", "Thirty", 1800000000));
        QDir().mkpath(sa + QStringLiteral("/common/Thirty"));
        write(sa2 + QStringLiteral("/appmanifest_30.acf"), manifest(30, "Thirty", "Thirty"));
        QDir().mkpath(sa2 + QStringLiteral("/common/Thirty"));
        // 40: listed in the unmounted library; prefix here may still be used.
        QDir().mkpath(sa + QStringLiteral("/compatdata/40"));
        // 50: uninstalled long ago.
        QDir().mkpath(sa + QStringLiteral("/compatdata/50"));
        QDir().mkpath(sa + QStringLiteral("/workshop/content/50"));
        // Steam's own prefix, a live shortcut, a removed shortcut.
        QDir().mkpath(sa + QStringLiteral("/compatdata/0"));
        QDir().mkpath(sa + QStringLiteral("/compatdata/4294967294"));
        QDir().mkpath(sa + QStringLiteral("/compatdata/3000000000"));
        QByteArray sc;
        sc.append('\0').append("shortcuts").append('\0').append('\0').append("0").append('\0');
        sc.append('\x02').append("appid").append('\0').append("\xfe\xff\xff\xff", 4);
        sc.append('\x01').append("AppName").append('\0').append("My Emulator").append('\0');
        sc.append("\x08\x08\x08", 3);
        write(root + QStringLiteral("/userdata/123/config/shortcuts.vdf"), sc);
        // A folder no manifest claims, and one Steam manages itself.
        QDir().mkpath(sa2 + QStringLiteral("/common/Old Game"));
        QDir().mkpath(sa2 + QStringLiteral("/common/Steam Controller Configs"));

        ScanOptions opt;
        opt.home = home.path();
        ScanResult r = scanSteam(opt);

        QCOMPARE(r.roots.size(), 1);
        QCOMPARE(r.libraries.size(), 3);
        QVERIFY(r.libraries[0].available);
        QVERIFY(r.libraries[1].available);
        QVERIFY(!r.libraries[2].available);
        QCOMPARE(r.libraries[2].listedApps, QList<quint32>{40});

        const AppEntry *ten = find(r, QStringLiteral("Ten"));
        QVERIFY(ten);
        QCOMPARE(ten->status, AppStatus::Installed);
        QCOMPARE(ten->library, 0);
        QVERIFY(!ten->hasLeftovers());

        const AppEntry *twenty = find(r, QStringLiteral("Twenty"));
        QVERIFY(twenty);
        QCOMPARE(twenty->library, 1);
        int active = 0, leftover = 0;
        for (const DataItem &d : twenty->items) {
            if (d.kind == ItemKind::Prefix && d.library == 1) {
                QCOMPARE(d.leftover, Leftover::None);
                QCOMPARE(d.protonVersion, QStringLiteral("GE-Proton10-26"));
                ++active;
            }
            if (d.kind == ItemKind::Prefix && d.library == 0) {
                QCOMPARE(d.leftover, Leftover::OtherLibrary);
                ++leftover;
            }
        }
        QCOMPARE(active, 1);
        QCOMPARE(leftover, 1);

        const AppEntry *thirty = find(r, QStringLiteral("Thirty"));
        QVERIFY(thirty);
        QCOMPARE(thirty->library, 1);
        int stale = 0;
        for (const DataItem &d : thirty->items)
            if (d.leftover == Leftover::StaleManifest) {
                QCOMPARE(d.library, 0);
                ++stale;
            }
        QCOMPARE(stale, 1);

        const AppEntry *forty = find(r, QStringLiteral("AppID 40"));
        QVERIFY(forty);
        QCOMPARE(forty->status, AppStatus::Unverifiable);
        QVERIFY(!forty->hasLeftovers());

        const AppEntry *fifty = find(r, QStringLiteral("AppID 50"));
        QVERIFY(fifty);
        QCOMPARE(fifty->status, AppStatus::NotInstalled);
        QCOMPARE(fifty->items.size(), 2);
        for (const DataItem &d : fifty->items)
            QCOMPARE(d.leftover, Leftover::NotInstalled);

        const AppEntry *steam = find(r, QStringLiteral("Steam internal prefix"));
        QVERIFY(steam);
        QVERIFY(!steam->hasLeftovers());

        const AppEntry *emu = find(r, QStringLiteral("My Emulator"));
        QVERIFY(emu);
        QCOMPARE(emu->kind, AppKind::Shortcut);
        QVERIFY(!emu->hasLeftovers());

        const AppEntry *removed = find(r, QStringLiteral("Removed shortcut"));
        QVERIFY(removed);
        QCOMPARE(removed->items.first().leftover, Leftover::UnknownShortcut);

        const AppEntry *old = find(r, QStringLiteral("Old Game"));
        QVERIFY(old);
        QCOMPARE(old->status, AppStatus::Unmanaged);
        QVERIFY(!find(r, QStringLiteral("Steam Controller Configs")));

        measureSizes(r);
        for (const AppEntry &a : r.apps)
            for (const DataItem &d : a.items)
                if (d.exists)
                    QVERIFY2(d.bytes >= 0, qPrintable(d.path));
    }

    void noSteam()
    {
        QTemporaryDir home;
        ScanOptions opt;
        opt.home = home.path();
        const ScanResult r = scanSteam(opt);
        QVERIFY(r.roots.isEmpty());
        QCOMPARE(r.problems.size(), 1);
        QCOMPARE(r.problems.first().severity, Problem::Error);
    }

    void brokenLibraryFile()
    {
        QTemporaryDir home;
        const QString sa = home.path() + QStringLiteral("/.local/share/Steam/steamapps");
        write(sa + QStringLiteral("/libraryfolders.vdf"), "\"libraryfolders\" { \"0\" {");
        write(sa + QStringLiteral("/appmanifest_7.acf"), "garbage");
        ScanOptions opt;
        opt.home = home.path();
        const ScanResult r = scanSteam(opt);
        QCOMPARE(r.libraries.size(), 1); // the root still counts
        int errors = 0;
        for (const Problem &p : r.problems)
            errors += p.severity == Problem::Error;
        QCOMPARE(errors, 2);
    }
};

QTEST_GUILESS_MAIN(TstScanner)
#include "tst_scanner.moc"
