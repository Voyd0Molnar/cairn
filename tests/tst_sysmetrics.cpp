// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "sysmetrics.h"
#include "telemetry.h"
#include "watcher.h"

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

void link(const QString &target, const QString &name)
{
    QDir().mkpath(QFileInfo(name).path());
    QVERIFY(QFile::link(target, name));
}

// A fake /sys with an awake AMD card and a sleeping one, and a fake /proc.
void fakeSystem(const QString &root, int idleTicks)
{
    const QString sys = root + QStringLiteral("/sys"), proc = root + QStringLiteral("/proc");
    for (const char *card : {"card0", "card1"}) {
        const QString pci = sys + QStringLiteral("/devices/pci/0000:0%1:00.0").arg(QLatin1String(card).right(1));
        write(pci + QStringLiteral("/vendor"), "0x1002");
        link(sys + QStringLiteral("/bus/drivers/amdgpu"), pci + QStringLiteral("/driver"));
        QDir().mkpath(sys + QStringLiteral("/bus/drivers/amdgpu"));
        write(pci + QStringLiteral("/gpu_busy_percent"), "73");
        write(pci + QStringLiteral("/mem_info_vram_used"), QByteArray::number(2048LL * 1048576));
        write(pci + QStringLiteral("/mem_info_vram_total"), QByteArray::number(8192LL * 1048576));
        write(pci + QStringLiteral("/hwmon/hwmon3/temp1_input"), "61000");
        write(pci + QStringLiteral("/hwmon/hwmon3/power1_average"), "123000000");
        write(pci + QStringLiteral("/hwmon/hwmon3/freq1_input"), "2400000000");
        write(pci + QStringLiteral("/power/control"), "auto");
        write(pci + QStringLiteral("/power/runtime_status"), QLatin1String(card) == QLatin1String("card1") ? "suspended" : "active");
        link(pci, sys + QStringLiteral("/class/drm/%1/device").arg(QLatin1String(card)));
    }
    write(sys + QStringLiteral("/class/hwmon/hwmon5/name"), "k10temp");
    write(sys + QStringLiteral("/class/hwmon/hwmon5/temp1_input"), "70500");
    write(sys + QStringLiteral("/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"), "3000000");
    write(sys + QStringLiteral("/devices/system/cpu/cpu1/cpufreq/scaling_cur_freq"), "4000000");
    // user nice system idle iowait ...; core 1 busy, core 0 idle
    write(proc + QStringLiteral("/stat"), QStringLiteral("cpu  %1 0 0 %2 0 0 0 0\ncpu0 0 0 0 %3 0 0 0 0\ncpu1 %1 0 0 %4 0 0 0 0\nintr 1\n")
                                             .arg(100 + idleTicks * 0).arg(100 + idleTicks).arg(50 + idleTicks).arg(50)
                                             .toLatin1());
    write(proc + QStringLiteral("/meminfo"), "MemTotal:       32768000 kB\nMemFree: 1 kB\nMemAvailable:   16384000 kB\n");
}

} // namespace

class TstSysMetrics : public QObject {
    Q_OBJECT
private slots:
    void sampleAndRecord()
    {
        QTemporaryDir t;
        qputenv("XDG_STATE_HOME", t.path().toUtf8() + "/state");
        fakeSystem(t.path(), 0);
        SystemSampler s(frameLogFolder(), t.path() + QStringLiteral("/sys"), t.path() + QStringLiteral("/proc"));
        QCOMPARE(s.gpuNames().size(), 2);
        MetricSample a = s.sample();
        QVERIFY(!has(a.cpuUtil)); // first call primes the counters
        QCOMPARE(a.cpuClockMHz, 3500.0);
        QCOMPARE(a.cpuTempC, 70.5);
        QCOMPARE(a.ramTotalMiB, 32000.0);
        QCOMPARE(a.ramUsedMiB, 16000.0);
        QCOMPARE(a.gpus.size(), 2);
        QCOMPARE(a.gpus[0].util, 73.0);
        QCOMPARE(a.gpus[0].vramUsedMiB, 2048.0);
        QCOMPARE(a.gpus[0].tempC, 61.0);
        QCOMPARE(a.gpus[0].powerW, 123.0);
        QCOMPARE(a.gpus[0].clockMHz, 2400.0);
        QVERIFY(a.gpus[1].asleep);              // not read: it would wake up
        QVERIFY(!has(a.gpus[1].util));
        QVERIFY(a.liveFrameLog.isEmpty());

        // Core 1 works 100 ticks, core 0 idles 100: half the CPU, one core full.
        write(t.path() + QStringLiteral("/proc/stat"),
              "cpu  200 0 0 200 0 0 0 0\ncpu0 0 0 0 150 0 0 0 0\ncpu1 200 0 0 50 0 0 0 0\n");
        // A game being recorded: 60 frames of 16 ms, one of 50 ms.
        QByteArray frames = "# cairn-frames 1\n# appid=1086940\n# program=bg3.exe\n# started=2026-12-03T20:00:00\nframe_ms\n";
        for (int i = 0; i < 60; ++i)
            frames += i == 30 ? "50.000\n" : "16.000\n";
        const QString live = frameLogFolder() + QStringLiteral("/1086940_bg3.exe_2026-12-03_20-00-00_9.csv");
        write(live, frames);
        MetricSample b = s.sample();
        QCOMPARE(b.cpuUtil, 50.0);
        QCOMPARE(b.cpuCoreMax, 100.0);
        QCOMPARE(b.liveFrameLog, live);
        QCOMPARE(b.liveAppId, 1086940u);
        QCOMPARE(b.liveProgram, QStringLiteral("bg3.exe"));
        QVERIFY(b.fps > 55 && b.fps < 63);
        QCOMPARE(b.frameMsMax, 50.0);
        QVERIFY(qAbs(b.low1Fps - 20.0) < 0.001); // the slowest 1 %: the 50 ms frame

        // A metrics log for the running game, closed when it ends.
        GameMonitor mon;
        mon.feed(b, {gameOfFrameLog(b)});
        QVERIFY(mon.recording());
        QCOMPARE(mon.recordingNames(), QStringList{QStringLiteral("bg3.exe")});
        b.when = b.when.addSecs(1);
        mon.feed(b, {gameOfFrameLog(b)});
        mon.feed(b, {});
        QVERIFY(!mon.recording());
        const QStringList logs = QDir(metricsLogFolder()).entryList({QStringLiteral("*.metrics.csv")});
        QCOMPARE(logs.size(), 1);
        const MetricsLog m = readMetricsLog(metricsLogFolder() + QLatin1Char('/') + logs.first());
        QVERIFY2(m.error.isEmpty(), qPrintable(m.error));
        QCOMPARE(m.appid, 1086940u);
        QCOMPARE(m.program, QStringLiteral("bg3.exe"));
        QCOMPARE(m.gpuNames.size(), 2);
        QCOMPARE(m.t.size(), 2);
        QCOMPARE(m.series(QStringLiteral("gpu0_util")).size(), 2);
        QCOMPARE(m.series(QStringLiteral("gpu1_util")).size(), 0); // asleep: empty cells
        QCOMPARE(m.series(QStringLiteral("cpu_util")).first().y(), 50.0);
    }

    void sessionsJoinFramesAndMetrics()
    {
        QTemporaryDir t;
        const QString frames = t.path() + QStringLiteral("/frames"), metrics = t.path() + QStringLiteral("/metrics");
        QByteArray f = "# cairn-frames 1\n# appid=10\n# program=a.exe\n# started=2026-12-03T20:00:05\nframe_ms\n";
        for (int i = 0; i < 1200; ++i)
            f += "16.000\n";
        write(frames + QStringLiteral("/10_a.exe_2026-12-03_20-00-05_1.csv"), f);
        auto log = [&](const QString &name, int appid, const char *start, int secs) {
            QByteArray m = "# cairn-metrics 1\n# started=" + QByteArray(start) + "\n# appid=" + QByteArray::number(appid)
                + "\n# program=x.exe\nt_s,cpu_util\n";
            for (int i = 0; i <= secs; ++i)
                m += QByteArray::number(i) + ",10\n";
            write(metrics + QLatin1Char('/') + name, m);
        };
        log(QStringLiteral("10_a.exe_2026-12-03_20-00-00.metrics.csv"), 10, "2026-12-03T20:00:00", 30);  // with the frames
        log(QStringLiteral("20_b.exe_2026-12-03_21-00-00.metrics.csv"), 20, "2026-12-03T21:00:00", 600); // no frames
        log(QStringLiteral("30_c.exe_2026-12-03_22-00-00.metrics.csv"), 30, "2026-12-03T22:00:00", 3);   // too short
        log(QStringLiteral("manual_2026-12-03_23-00-00.csv"), 0, "2026-12-03T23:00:00", 100);              // not a game
        const QList<Session> all = readGameSessions(frames, metrics);
        QCOMPARE(all.size(), 2);
        QCOMPARE(all[0].appid, 20u);           // newest first
        QVERIFY(!all[0].hasFrames);
        QCOMPARE(all[0].seconds, 600.0);
        QCOMPARE(all[1].appid, 10u);
        QVERIFY(all[1].hasFrames);
        QVERIFY(all[1].metricsFile.endsWith(QLatin1String("10_a.exe_2026-12-03_20-00-00.metrics.csv")));
    }

    void sharedFolders()
    {
        QVERIFY(sharedFolder(QStringLiteral("/usr/bin")));
        QVERIFY(sharedFolder(QStringLiteral("/usr/bin/")));
        QVERIFY(sharedFolder(QDir::homePath()));
        QVERIFY(sharedFolder(QStringLiteral("/")));
        QVERIFY(!sharedFolder(QDir::homePath() + QStringLiteral("/Games/Hollow Knight")));
    }

    void steamGamesFromProc()
    {
        QTemporaryDir t;
        const QString proc = t.path();
        auto pid = [&](int n, const QByteArray &env, const QByteArray &argv0) {
            write(proc + QStringLiteral("/%1/environ").arg(n), QByteArray(env).replace('|', '\0')); // '|' stands for NUL
            write(proc + QStringLiteral("/%1/cmdline").arg(n), argv0 + '\0');
        };
        pid(100, "HOME=/h|SteamAppId=1086940|", "/usr/bin/pressure-vessel-wrap");
        pid(101, "SteamAppId=1086940|", "C:\\Games\\bg3\\bin\\bg3.exe");
        pid(102, "SteamAppId=1086940|", "C:\\windows\\system32\\services.exe");
        pid(200, "SteamAppId=0|SteamGameId=" + QByteArray::number((quint64(3000000001u) << 32) | 0x02000000u) + "|", "/opt/game/run");
        pid(300, "PATH=/bin|", "/usr/bin/firefox");
        QList<RunningGame> g = runningSteamGames(proc);
        std::sort(g.begin(), g.end(), [](const RunningGame &a, const RunningGame &b) { return a.appid < b.appid; });
        QCOMPARE(g.size(), 2);
        QCOMPARE(g[0].appid, 1086940u);
        QCOMPARE(g[0].program, QStringLiteral("bg3.exe"));    // the game, not Steam's or Wine's helpers
        QCOMPARE(g[1].appid, 3000000001u);                      // a non-Steam shortcut
        QCOMPARE(g[1].program, QStringLiteral("run"));
    }
};

QTEST_GUILESS_MAIN(TstSysMetrics)
#include "tst_sysmetrics.moc"
