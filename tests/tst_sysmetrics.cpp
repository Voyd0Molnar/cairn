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
        QCOMPARE(mon.recordingNames(), QStringList{QStringLiteral("AppID 1086940 (bg3.exe)")});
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
        {
            // The monitor knew the tool; the frame log (an old one) did not.
            QFile m(metrics + QStringLiteral("/10_a.exe_2026-12-03_20-00-00.metrics.csv"));
            QVERIFY(m.open(QIODevice::ReadOnly));
            QByteArray body = m.readAll();
            m.close();
            body.replace("# program=x.exe\n", "# program=x.exe\n# tool=GE-Proton11-12\n");
            write(m.fileName(), body);
        }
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
        QCOMPARE(all[1].tool, QStringLiteral("GE-Proton11-12"));
    }

    void waitsForTheGamesProgram()
    {
        QTemporaryDir t;
        qputenv("XDG_STATE_HOME", t.path().toUtf8() + "/state");
        // Only the runtime's helper is up yet: not the game, so not sure.
        write(t.path() + QStringLiteral("/proc/300/environ"), QByteArray("SteamAppId=19680\0", 17));
        write(t.path() + QStringLiteral("/proc/300/cmdline"), QByteArray("/usr/lib/pressure-vessel/i386-linux-gnu-capsule-capture-libs\0"));
        QList<RunningGame> g = runningSteamGames(t.path() + QStringLiteral("/proc"));
        QCOMPARE(g.size(), 1);
        QVERIFY(!g[0].sure);
        QVERIFY(g[0].program.isEmpty());
        GameMonitor mon;
        MetricSample s;
        s.when = QDateTime(QDate(2026, 12, 3), QTime(5, 21, 50));
        mon.feed(s, g);
        QVERIFY(!mon.recording()); // waiting for the game's own program
        // Then the game: a Windows .exe under Wine.
        write(t.path() + QStringLiteral("/proc/301/environ"), QByteArray("SteamAppId=19680\0", 17));
        write(t.path() + QStringLiteral("/proc/301/cmdline"), QByteArray("Z:\\games\\Alice\\Binaries\\Win32\\AliceMadness.exe\0"));
        g = runningSteamGames(t.path() + QStringLiteral("/proc"));
        // Wine's own Windows programs come with the game and are not it.
        write(t.path() + QStringLiteral("/proc/302/environ"), QByteArray("SteamAppId=19680\0", 17));
        write(t.path() + QStringLiteral("/proc/302/cmdline"), QByteArray("C:\\windows\\system32\\lsass.exe\0"));
        write(t.path() + QStringLiteral("/proc/303/environ"), QByteArray("SteamAppId=19680\0", 17));
        write(t.path() + QStringLiteral("/proc/303/cmdline"), QByteArray("C:\\windows\\syswow64\\someservice.exe\0"));
        g = runningSteamGames(t.path() + QStringLiteral("/proc"));
        QVERIFY(g[0].sure);
        QCOMPARE(g[0].program, QStringLiteral("AliceMadness.exe"));
        // Another .exe outside the game's folder loses to one inside it.
        write(t.path() + QStringLiteral("/proc/304/environ"), QByteArray("SteamAppId=19680\0", 17));
        write(t.path() + QStringLiteral("/proc/304/cmdline"), QByteArray("C:\\Program Files\\EA\\launcher.exe\0"));
        write(t.path() + QStringLiteral("/proc/301/cmdline"), QByteArray("Z:\\home\\u\\steamapps\\common\\Alice\\Binaries\\Win32\\AliceMadness.exe\0"));
        g = runningSteamGames(t.path() + QStringLiteral("/proc"));
        QCOMPARE(g[0].program, QStringLiteral("AliceMadness.exe"));
        g[0].name = QStringLiteral("Alice: Madness Returns");
        s.when = s.when.addSecs(5);
        mon.feed(s, g);
        QVERIFY(mon.recording());
        QCOMPARE(mon.recordingNames(), QStringList{QStringLiteral("Alice: Madness Returns")});
        mon.stopAll();

        // A game whose program never shows still gets its log after 30 s.
        GameMonitor late;
        RunningGame unsure;
        unsure.appid = 7;
        unsure.key = QStringLiteral("steam-7");
        unsure.sure = false;
        late.feed(s, {unsure});
        s.when = s.when.addSecs(20);
        late.feed(s, {unsure});
        QVERIFY(!late.recording());
        s.when = s.when.addSecs(15);
        late.feed(s, {unsure});
        QVERIFY(late.recording());
        QCOMPARE(late.recordingNames(), QStringList{QStringLiteral("AppID 7")});
    }

    void cleaningUpRecordings()
    {
        QTemporaryDir t;
        const QString frames = t.path() + QStringLiteral("/frames"), metrics = t.path() + QStringLiteral("/metrics");
        write(frames + QStringLiteral("/19680_AliceMadness.exe_2026-12-03_05-45-54_1.csv"), QByteArray(1000, 'x'));
        write(metrics + QStringLiteral("/19680_AliceMadness.exe_2026-12-03_05-45-54.metrics.csv"), QByteArray(200, 'y'));
        write(metrics + QStringLiteral("/manual_2026-12-03_04-15-56.csv"), QByteArray(50, 'z'));
        write(metrics + QStringLiteral("/notes.txt"), "keep");
        write(t.path() + QStringLiteral("/elsewhere/precious.csv"), "keep");
        const QList<RecordingFile> all = recordingFiles(frames, metrics);
        QCOMPARE(all.size(), 3);
        qint64 total = 0;
        int alice = 0, manual = 0;
        for (const RecordingFile &f : all) {
            total += f.size;
            alice += f.appid == 19680;
            manual += f.manual;
        }
        QCOMPARE(total, 1250);
        QCOMPARE(alice, 2);
        QCOMPARE(manual, 1);
        // Only CAIRN's own: a file elsewhere, or not a .csv, stays even when asked for.
        qint64 freed = 0;
        QStringList failed;
        const int n = deleteRecordings({all[0].path, all[1].path, t.path() + QStringLiteral("/elsewhere/precious.csv"),
                                        metrics + QStringLiteral("/notes.txt"), frames + QStringLiteral("/../elsewhere/precious.csv")},
                                       frames, metrics, &freed, &failed);
        QCOMPARE(n, 2);
        QCOMPARE(failed.size(), 3);
        QVERIFY(QFileInfo::exists(t.path() + QStringLiteral("/elsewhere/precious.csv")));
        QVERIFY(QFileInfo::exists(metrics + QStringLiteral("/notes.txt")));
        QCOMPARE(recordingFiles(frames, metrics).size(), 1);
        QVERIFY(freed > 0);
    }

    void keepingRunsForAWhile()
    {
        QTemporaryDir t;
        const QString frames = t.path() + QStringLiteral("/frames"), metrics = t.path() + QStringLiteral("/metrics");
        const QString old = frames + QStringLiteral("/19680_Alice.exe_2026-10-01_10-00-00_1.csv");
        const QString oldMetrics = metrics + QStringLiteral("/19680_Alice.exe_2026-10-01_10-00-00.metrics.csv");
        const QString oldManual = metrics + QStringLiteral("/manual_2026-10-01_10-00-00.csv");
        const QString fresh = metrics + QStringLiteral("/19680_Alice.exe_2026-12-02_10-00-00.metrics.csv");
        for (const QString &f : {old, oldMetrics, oldManual, fresh})
            write(f, "x");
        const QDateTime now = QDateTime::currentDateTime();
        for (const QString &f : {old, oldMetrics, oldManual}) {
            QFile file(f);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(now.addDays(-60), QFileDevice::FileModificationTime));
        }
        QCOMPARE(pruneRecordings(frames, metrics, 0, now), 0);       // 0: kept for good
        QCOMPARE(pruneRecordings(frames, metrics, 90, now), 0);
        qint64 freed = 0;
        QCOMPARE(pruneRecordings(frames, metrics, 30, now, &freed), 2);
        QCOMPARE(freed, 2);
        QVERIFY(!QFileInfo::exists(old) && !QFileInfo::exists(oldMetrics));
        QVERIFY(QFileInfo::exists(oldManual));  // made with Record: stays
        QVERIFY(QFileInfo::exists(fresh));
    }

    void slowerThanBefore()
    {
        auto run = [](int daysAgo, double fps, double low, const QString &tool, double seconds = 600) {
            Session s;
            s.appid = 1422450;
            s.hasFrames = true;
            s.started = QDateTime(QDate(2026, 12, 3), QTime(12, 0)).addDays(-daysAgo);
            s.seconds = seconds;
            s.stats.avgFps = fps;
            s.stats.low1Fps = low;
            s.tool = tool;
            return s;
        };
        const QString ge = QStringLiteral("GE-Proton11-12"), valve = QStringLiteral("Proton 10.0");
        QList<Session> runs{run(4, 120, 60, ge), run(3, 126, 62, ge), run(2, 118, 58, ge)};
        QVERIFY(!slowdownOf(runs, 1422450));                     // nothing new yet
        runs.prepend(run(0, 115, 57, ge));
        QVERIFY(!slowdownOf(runs, 1422450));                     // within the usual spread
        runs.prepend(run(0, 120, 30, valve, 30));
        QVERIFY(!slowdownOf(runs, 1422450));                     // too short to say
        runs.removeFirst();
        runs.prepend(run(0, 90, 55, valve));
        const auto d = slowdownOf(runs, 1422450);
        QVERIFY(d);
        QCOMPARE(d->baseRuns, 4);
        QCOMPARE(d->toolBefore, ge);
        QVERIFY(d->fpsChange < -0.2 && d->fpsChange > -0.3);
        QCOMPARE(slowdowns(runs).size(), 1);
        runs.prepend(run(0, 119, 25, valve));                     // the lows alone can tell
        QVERIFY(slowdownOf(runs, 1422450));
        QVERIFY(!slowdownOf(runs, 19680));
        // A tie between tools goes to the one used last, every time.
        const QList<Session> tie{run(0, 80, 40, ge), run(1, 120, 60, valve), run(2, 120, 60, ge), run(3, 121, 60, valve),
                                 run(4, 119, 60, ge)};
        QCOMPARE(slowdownOf(tie, 1422450)->toolBefore, valve);
    }

    void tools()
    {
        QCOMPARE(toolFromPaths(QStringLiteral("/s/steamapps/common/Proton - Experimental:/s/steamapps/common/SteamLinuxRuntime_sniper")),
                 QStringLiteral("Proton - Experimental"));
        QCOMPARE(toolFromPaths(QStringLiteral("/s/steamapps/common/SteamLinuxRuntime_soldier/")), QStringLiteral("native"));
        QCOMPARE(toolFromPaths(QString()), QStringLiteral("native"));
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
        pid(101, "SteamAppId=1086940|STEAM_COMPAT_TOOL_PATHS=/c/compatibilitytools.d/GE-Proton11-12:/s/common/SteamLinuxRuntime_sniper|", "C:\\Games\\bg3\\bin\\bg3.exe");
        pid(102, "SteamAppId=1086940|", "C:\\windows\\system32\\services.exe");
        pid(200, "SteamAppId=0|SteamGameId=" + QByteArray::number((quint64(3000000001u) << 32) | 0x02000000u) + "|", "/opt/game/run");
        pid(300, "PATH=/bin|", "/usr/bin/firefox");
        QList<RunningGame> g = runningSteamGames(proc);
        std::sort(g.begin(), g.end(), [](const RunningGame &a, const RunningGame &b) { return a.appid < b.appid; });
        QCOMPARE(g.size(), 2);
        QCOMPARE(g[0].appid, 1086940u);
        QCOMPARE(g[0].program, QStringLiteral("bg3.exe"));    // the game, not Steam's or Wine's helpers
        QCOMPARE(g[0].tool, QStringLiteral("GE-Proton11-12"));
        QCOMPARE(g[1].tool, QStringLiteral("native"));
        QCOMPARE(g[1].appid, 3000000001u);                      // a non-Steam shortcut
        QCOMPARE(g[1].program, QStringLiteral("run"));
    }
};

QTEST_GUILESS_MAIN(TstSysMetrics)
#include "tst_sysmetrics.moc"
