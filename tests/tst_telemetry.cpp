// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "telemetry.h"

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

} // namespace

class TstTelemetry : public QObject {
    Q_OBJECT
private slots:
    void playtime()
    {
        QTemporaryDir t;
        const QString root = t.path() + QStringLiteral("/Steam");
        write(root + QStringLiteral("/config/loginusers.vdf"),
              "\"users\" { \"76561197960265829\" { \"PersonaName\" \"Tester\" } }");
        write(root + QStringLiteral("/userdata/101/config/localconfig.vdf"),
              "\"UserLocalConfigStore\" { \"Software\" { \"Valve\" { \"Steam\" { \"apps\" {"
              " \"440\" { \"LastPlayed\" \"1556734140\" \"Playtime\" \"1038\" }"
              " \"760\" { \"cloud\" { \"x\" \"y\" } }"
              " \"70\" { \"Playtime\" \"30\" \"Playtime2wks\" \"12\" }"
              " } } } } }");
        const QList<Playtime> p = readPlaytime({SteamRoot{root, root, QStringLiteral("native")}});
        QCOMPARE(p.size(), 2);
        for (const Playtime &x : p) {
            QCOMPARE(x.user.persona, QStringLiteral("Tester"));
            if (x.appid == 440) {
                QCOMPARE(x.minutes, qint64(1038));
                QCOMPARE(x.lastPlayed.toSecsSinceEpoch(), qint64(1556734140));
            } else {
                QCOMPARE(x.appid, 70u);
                QCOMPARE(x.minutesTwoWeeks, qint64(12));
                QVERIFY(!x.lastPlayed.isValid());
            }
        }
        QCOMPARE(formatMinutes(30), QStringLiteral("30 min"));
        QCOMPARE(formatMinutes(1038), QStringLiteral("17 h"));
        QCOMPARE(formatMinutes(90), QStringLiteral("1.5 h"));
    }

    void mangoLog()
    {
        QTemporaryDir t;
        QByteArray csv = "os,cpu,gpu,ram,kernel,driver,cpuscheduler\n"
                         "Arch,Ryzen,Radeon,32GB,6.18,Mesa,\n"
                         "--------------------FRAME METRICS--------------------\n"
                         "fps,frametime,cpu_load,gpu_load,elapsed\n";
        // 99 samples at 10 ms and one at 100 ms, 100 ms apart.
        for (int i = 0; i < 100; ++i) {
            const double ft = i == 50 ? 100.0 : 10.0;
            csv += QByteArray::number(1000.0 / ft) + ',' + QByteArray::number(ft) + ",10,90,"
                + QByteArray::number(qint64(i) * 100000000LL) + '\n';
        }
        const QString file = t.path() + QStringLiteral("/logs/Cyberpunk2077.exe_2026-11-30_21-15-02.csv");
        write(file, csv);
        Session s = parseMangoHudLog(file);
        QVERIFY2(s.error.isEmpty(), qPrintable(s.error));
        QCOMPARE(s.program, QStringLiteral("Cyberpunk2077.exe"));
        QCOMPARE(s.started, QDateTime(QDate(2026, 11, 30), QTime(21, 15, 2)));
        QCOMPARE(s.samples, 100);
        QCOMPARE(s.sampleIntervalMs, 100);
        QVERIFY(qAbs(s.seconds - 9.9) < 0.01);
        QVERIFY(qAbs(s.stats.avgFrametimeMs - 10.9) < 0.001);
        QCOMPARE(s.stats.medianFrametimeMs, 10.0);
        QVERIFY(qAbs(s.stats.low1Fps - 10.0) < 0.001); // the one 100 ms sample
        QVERIFY(!s.fromSummary);

        write(t.path() + QStringLiteral("/logs/Cyberpunk2077.exe_2026-11-30_21-15-02_summary.csv"),
              "0.1% Min FPS,1% Min FPS,97% Percentile FPS,Average FPS,GPU Load,CPU Load,Average Frame Time\n"
              "8.5,41.2,120,88.0,90,20,11.36\n");
        s = parseMangoHudLog(file);
        QVERIFY(s.fromSummary);
        QCOMPARE(s.stats.low1Fps, 41.2);
        QCOMPARE(s.stats.avgFrametimeMs, 11.36);

        write(t.path() + QStringLiteral("/logs/broken_2026-11-30_21-15-02.csv"), "nothing here\n");
        const QList<Session> all = readMangoHudLogs({{t.path() + QStringLiteral("/logs"), {}, true}});
        QCOMPARE(all.size(), 2);
        int broken = 0;
        for (const Session &x : all)
            broken += !x.error.isEmpty();
        QCOMPARE(broken, 1);

        // Matching by install folder and by an executable inside it.
        ScanResult scan;
        scan.libraries.append(Library{});
        AppEntry game;
        game.appid = 1091500;
        game.name = QStringLiteral("Cyberpunk 2077");
        game.installDir = QStringLiteral("Cyberpunk 2077");
        game.kind = AppKind::Game;
        game.status = AppStatus::Installed;
        DataItem inst;
        inst.kind = ItemKind::Install;
        inst.exists = true;
        inst.path = t.path() + QStringLiteral("/common/Cyberpunk 2077");
        write(inst.path + QStringLiteral("/bin/x64/Cyberpunk2077.exe"), "MZ");
        game.items.append(inst);
        scan.apps.append(game);
        QList<Session> ss{s};
        matchSessions(ss, scan);
        QCOMPARE(ss.first().appid, 1091500u);
    }

    void logFolders()
    {
        QTemporaryDir t;
        write(t.path() + QStringLiteral("/.config/MangoHud/MangoHud.conf"),
              "# comment\noutput_folder=~/mangologs\nlog_interval=100\n");
        write(t.path() + QStringLiteral("/.config/MangoHud/Game.conf"), "output_folder=/nonexistent/x\n");
        QDir().mkpath(t.path() + QStringLiteral("/mangologs"));
        const QList<LogSource> f = mangoHudLogFolders(t.path(), {t.path() + QStringLiteral("/extra")});
        QCOMPARE(f.size(), 3);
        QCOMPARE(f[0].folder, t.path() + QStringLiteral("/mangologs"));
        QVERIFY(f[0].exists);
        QCOMPARE(f[1].folder, QStringLiteral("/nonexistent/x"));
        QVERIFY(!f[1].exists);
        QCOMPARE(f[2].origin, QStringLiteral("added by you"));
    }
};

QTEST_GUILESS_MAIN(TstTelemetry)
#include "tst_telemetry.moc"
