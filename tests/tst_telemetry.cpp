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

    void frameLog()
    {
        QTemporaryDir t;
        QByteArray csv = "# cairn-frames 1\n# appid=0\n# program=Cyberpunk2077.exe\n# tool=Proton 10.0\n# started=2026-11-30T21:15:02\nframe_ms\n";
        // 999 frames at 10 ms and one at 100 ms.
        for (int i = 0; i < 1000; ++i)
            csv += i == 500 ? "100.000\n" : "10.000\n";
        const QString file = t.path() + QStringLiteral("/frames/0_Cyberpunk2077.exe_2026-11-30_21-15-02_77.csv");
        write(file, csv);
        Session s = parseFrameLog(file);
        QVERIFY2(s.error.isEmpty(), qPrintable(s.error));
        QCOMPARE(s.program, QStringLiteral("Cyberpunk2077.exe"));
        QCOMPARE(s.tool, QStringLiteral("Proton 10.0"));
        QCOMPARE(s.started, QDateTime(QDate(2026, 11, 30), QTime(21, 15, 2)));
        QCOMPARE(s.samples, 1000);
        QVERIFY(qAbs(s.seconds - 10.09) < 0.001);
        QVERIFY(qAbs(s.stats.avgFrametimeMs - 10.09) < 0.001);
        QCOMPARE(s.stats.medianFrametimeMs, 10.0);
        QVERIFY(qAbs(s.stats.low01Fps - 10.0) < 0.001);           // the one 100 ms frame
        QVERIFY(qAbs(s.stats.low1Fps - 1000.0 / 19.0) < 0.001);   // it and nine 10 ms frames

        // The chart gets at most maxPoints, and a stutter is not averaged away.
        // FPS over time: about one point a second here, each near what the frames say.
        const QVector<QPointF> fps = readFpsOverTime(file, 300);
        QVERIFY(!fps.isEmpty());
        for (const QPointF &pt : fps)
            QVERIFY(pt.y() > 0 && pt.y() < 100000);
        const QVector<QPointF> pts = readFrametimes(file, 100);
        QCOMPARE(pts.size(), 100);
        double worst = 0;
        for (const QPointF &p : pts)
            worst = qMax(worst, p.y());
        QCOMPARE(worst, 100.0);

        // A launcher's few frames, a broken file and someone else's CSV.
        write(t.path() + QStringLiteral("/frames/1_launcher.exe_2026-11-30_21-14-00_70.csv"),
              "# cairn-frames 1\n# appid=1091500\n# program=launcher.exe\nframe_ms\n16.6\n16.6\n");
        write(t.path() + QStringLiteral("/frames/broken.csv"), "nothing here\n");
        const QList<Session> all = readFrameLogs(t.path() + QStringLiteral("/frames"));
        QCOMPARE(all.size(), 2);
        int broken = 0;
        for (const Session &x : all)
            broken += !x.error.isEmpty();
        QCOMPARE(broken, 1);
        Session withId = parseFrameLog(t.path() + QStringLiteral("/frames/1_launcher.exe_2026-11-30_21-14-00_70.csv"));
        QCOMPARE(withId.appid, 1091500u);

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

};

QTEST_GUILESS_MAIN(TstTelemetry)
#include "tst_telemetry.moc"
