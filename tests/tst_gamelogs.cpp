// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "gamelogs.h"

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

const QByteArray protonLog =
    "======================\n"
    "Proton: 1734426340 proton-9.0-4\n"
    "SteamGameId: 1086940\n"
    "Command: ['/games/bg3/bin/bg3.exe']\n"
    "======================\n"
    "1234.001:0024:0028:fixme:ntdll:NtQuerySystemInformation info_class SYSTEM_PERFORMANCE_INFORMATION\n"
    "1234.002:0024:0028:warn:module:load_dll Loading L\"x\"\n"
    "1234.003:0024:0028:err:module:import_dll Library MSVCP140.dll (needed by L\"C:\\\\game\\\\bg3.exe\") not found\n"
    "1234.004:0024:0028:err:module:import_dll Library msvcp140.dll (needed by L\"C:\\\\game\\\\other.dll\") not found\n"
    "1234.005:0024:0028:err:module:import_dll Library VCRUNTIME140.dll (needed by L\"C:\\\\game\\\\bg3.exe\") not found\n"
    "1234.006:0024:0030:err:vulkan:wine_vk_instance_load_physical_devices Failed to enumerate physical devices, res=-3.\n"
    "1234.007:0024:0030:err:ole:CoGetClassObject class {deadbeef} not registered\n"
    "1234.008:0024:0034:err:ole:CoGetClassObject class {deadbeef} not registered\n"
    "wine: Unhandled page fault on read access to 0000000000000010 at address 0x140001234 (thread 0024)\n";

} // namespace

class TstGameLogs : public QObject {
    Q_OBJECT
private slots:
    void summary()
    {
        const ProtonSummary s = summarizeProtonLog(protonLog);
        QCOMPARE(s.proton, QStringLiteral("proton-9.0-4"));
        QCOMPARE(s.appid, 1086940u);
        QCOMPARE(s.fixmes, 1);
        QCOMPARE(s.warnings, 1);
        QCOMPARE(s.errors, 7);
        QCOMPARE(s.missingDlls, (QStringList{QStringLiteral("msvcp140.dll"), QStringLiteral("vcruntime140.dll")}));
        QCOMPARE(s.graphics.size(), 1);
        QVERIFY(s.graphics.first().startsWith(QStringLiteral("err:vulkan")));
        QCOMPARE(s.crashes.size(), 1);
        QVERIFY(s.crashes.first().contains(QStringLiteral("0x…"))); // addresses hidden, so repeats count as one
        QCOMPARE(s.other.size(), 1);
        QVERIFY(s.other.first().endsWith(QStringLiteral("×2")));    // the same message from two threads
    }

    void levels()
    {
        QCOMPARE(lineLevel("0024:err:module:x"), LineLevel::Error);
        QCOMPARE(lineLevel("err:   DXVK: Failed to create device"), LineLevel::Error);
        QCOMPARE(lineLevel("warn:  D3D11: unsupported"), LineLevel::Warning);
        QCOMPARE(lineLevel("0024:fixme:x"), LineLevel::Fixme);
        QCOMPARE(lineLevel("[2026-12-03] Update failed: disk full"), LineLevel::Warning);
        QCOMPARE(lineLevel("[2026-12-03] Loaded manifest for tool 1070560."), LineLevel::Plain);
    }

    void findAndRead()
    {
        QTemporaryDir t;
        const QString home = t.path() + QStringLiteral("/home");
        qputenv("XDG_STATE_HOME", (t.path() + QStringLiteral("/state")).toUtf8());
        write(home + QStringLiteral("/steam-1086940.log"), protonLog);
        write(t.path() + QStringLiteral("/state/cairn/proton-logs/steam-730.log"), "x\n");
        const QString install = t.path() + QStringLiteral("/lib/steamapps/common/Game");
        write(install + QStringLiteral("/bin/x64/Game_d3d11.log"), "info:  DXVK: v2.5\n");
        write(install + QStringLiteral("/bin/x64/Game_dxgi.log"), "info:  DXVK: v2.5\n");
        write(t.path() + QStringLiteral("/Steam/logs/compat_log.txt"), "[x] mapping\n");
        ScanResult scan;
        scan.roots << SteamRoot{t.path() + QStringLiteral("/Steam"), t.path() + QStringLiteral("/Steam"), {}};
        AppEntry a;
        a.appid = 42;
        a.kind = AppKind::Game;
        a.status = AppStatus::Installed;
        DataItem d;
        d.kind = ItemKind::Install;
        d.exists = true;
        d.path = install;
        a.items << d;
        scan.apps << a;
        const QList<LogFile> logs = findGameLogs(scan, home);
        int proton = 0, graphics = 0, steam = 0;
        for (const LogFile &l : logs) {
            proton += l.kind == LogFile::Proton;
            graphics += l.kind == LogFile::Graphics && l.appid == 42;
            steam += l.kind == LogFile::Steam;
        }
        QCOMPARE(proton, 2);
        QCOMPARE(graphics, 2);
        QCOMPARE(steam, 1);
        QCOMPARE(logs.first().kind, LogFile::Proton);
        // The end of a big log, starting at a whole line.
        LogFile big;
        big.path = home + QStringLiteral("/steam-1086940.log");
        bool cut = false;
        const QByteArray tail = readLogTail(big, 100, &cut);
        QVERIFY(cut);
        QVERIFY(tail.size() <= 100);
        QVERIFY(tail.endsWith("(thread 0024)\n"));
    }

    void launching()
    {
        QCOMPARE(steamRunUrl(1086940).toString(), QStringLiteral("steam://rungameid/1086940"));
        // A non-Steam shortcut: its 32-bit ID in the top half, 0x02000000 below.
        QCOMPARE(steamRunUrl(3000000001u).toString(),
                 QStringLiteral("steam://rungameid/%1").arg((quint64(3000000001u) << 32) | 0x02000000u));
        QTemporaryDir t;
        const QString sh = t.path() + QStringLiteral("/start.sh");
        write(sh, "#!/bin/sh\n");
        LaunchPlan p = planCustomLaunch(sh, true);
        QCOMPARE(p.how, QStringLiteral("native"));
        QCOMPARE(p.program, QStringLiteral("/bin/sh"));
        QCOMPARE(p.env, QStringList{QStringLiteral("CAIRN_FRAMES=1")});
        QCOMPARE(p.workingDir, t.path());
        QVERIFY(planCustomLaunch(t.path() + QStringLiteral("/missing"), false).how.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TstGameLogs)
#include "tst_gamelogs.moc"
