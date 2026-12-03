// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0

#include "launchopts.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace slc;

namespace {

const QByteArray kConfig = R"("UserLocalConfigStore"
{
	"Software"
	{
		"Valve"
		{
			"Steam"
			{
				"apps"
				{
					"19680"
					{
						"LastPlayed"		"1764736000"
						"Playtime"		"312"
						"LaunchOptions"		"-nostartupmovies"
					}
					"1422450"
					{
						"LastPlayed"		"1764737000"
						"Playtime"		"90"
					}
				}
				"FriendsUI"		"1"
			}
		}
	}
	"WebStorage"
	{
		"x"		"y"
	}
}
)";

const LaunchToggle &toggle(const QString &id)
{
    for (const LaunchToggle &t : launchToggles())
        if (t.id == id)
            return t;
    qFatal("no toggle %s", qPrintable(id));
}

} // namespace

class TestLaunchOpts : public QObject {
    Q_OBJECT
private slots:
    void switches()
    {
        const LaunchToggle &frames = toggle(QStringLiteral("frames")), &gm = toggle(QStringLiteral("gamemode")),
                           &log = toggle(QStringLiteral("protonlog"));
        QString o;
        o = setToggle(o, frames, true);
        QCOMPARE(o, QStringLiteral("CAIRN_FRAMES=1 %command%"));
        QVERIFY(toggleOn(o, frames));
        o = setToggle(o, gm, true);
        QCOMPARE(o, QStringLiteral("CAIRN_FRAMES=1 gamemoderun %command%"));
        o = setToggle(o, log, true);
        QCOMPARE(o, QStringLiteral("CAIRN_FRAMES=1 PROTON_LOG=1 gamemoderun %command%"));
        o = setToggle(setToggle(setToggle(o, frames, false), gm, false), log, false);
        QCOMPARE(o, QString());
        // Plain arguments are the game's: they stay after %command%.
        o = setToggle(QStringLiteral("-nostartupmovies -dx11"), frames, true);
        QCOMPARE(o, QStringLiteral("CAIRN_FRAMES=1 %command% -nostartupmovies -dx11"));
        QVERIFY(!toggleOn(QStringLiteral("-nostartupmovies CAIRN_FRAMES=1"), frames));
        QCOMPARE(setToggle(o, frames, false), QStringLiteral("-nostartupmovies -dx11"));
        // Someone else's words, quoted ones too, stay as written.
        const QString mixed = QStringLiteral("WINEDLLOVERRIDES=\"dinput8=n,b\" mangohud %command% --name \"A B\"");
        o = setToggle(mixed, log, true);
        QCOMPARE(o, QStringLiteral("WINEDLLOVERRIDES=\"dinput8=n,b\" PROTON_LOG=1 mangohud %command% --name \"A B\""));
        QCOMPARE(setToggle(o, log, false), mixed);
        // A switch of two variables: on only with both, off removes both.
        const LaunchToggle &hdr = toggle(QStringLiteral("hdr"));
        QVERIFY(!toggleOn(QStringLiteral("PROTON_ENABLE_HDR=1 %command%"), hdr));
        o = setToggle(QStringLiteral("PROTON_ENABLE_HDR=1 gamemoderun %command%"), hdr, true);
        QCOMPARE(o, QStringLiteral("PROTON_ENABLE_HDR=1 DXVK_HDR=1 gamemoderun %command%"));
        QVERIFY(toggleOn(o, hdr));
        QCOMPARE(setToggle(o, hdr, false), QStringLiteral("gamemoderun %command%"));
        // Another value of the same variable is replaced, not doubled.
        QCOMPARE(setToggle(QStringLiteral("PROTON_LOG=0 %command%"), log, true), QStringLiteral("PROTON_LOG=1 %command%"));
    }

    void editsInPlace()
    {
        QCOMPARE(launchOptionsIn(kConfig, 19680), QStringLiteral("-nostartupmovies"));
        QCOMPARE(launchOptionsIn(kConfig, 1422450), QString());
        // Change one, add one, add a whole game, remove one: the rest of the file stays byte for byte.
        ConfigEdit e = editLaunchOptions(kConfig, 19680, QStringLiteral("CAIRN_FRAMES=1 %command% -nostartupmovies"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QCOMPARE(e.before, QStringLiteral("-nostartupmovies"));
        QCOMPARE(launchOptionsIn(e.newText, 19680), QStringLiteral("CAIRN_FRAMES=1 %command% -nostartupmovies"));
        QByteArray expect = kConfig;
        expect.replace("\"-nostartupmovies\"", "\"CAIRN_FRAMES=1 %command% -nostartupmovies\"");
        QCOMPARE(e.newText, expect);

        e = editLaunchOptions(kConfig, 1422450, QStringLiteral("WINEDLLOVERRIDES=\"a=n\" %command%"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QCOMPARE(launchOptionsIn(e.newText, 1422450), QStringLiteral("WINEDLLOVERRIDES=\"a=n\" %command%"));
        QVERIFY(e.newText.contains("\t\t\t\t\t\t\"LaunchOptions\"\t\t\"WINEDLLOVERRIDES=\\\"a=n\\\" %command%\"\n\t\t\t\t\t}"));
        QCOMPARE(launchOptionsIn(e.newText, 19680), QStringLiteral("-nostartupmovies"));

        e = editLaunchOptions(kConfig, 2344520, QStringLiteral("PROTON_LOG=1 %command%"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QCOMPARE(launchOptionsIn(e.newText, 2344520), QStringLiteral("PROTON_LOG=1 %command%"));
        QCOMPARE(launchOptionsIn(e.newText, 1422450), QString());

        e = editLaunchOptions(kConfig, 19680, QString());
        QVERIFY2(e.ok, qPrintable(e.error));
        QVERIFY(!e.newText.contains("LaunchOptions"));
        QVERIFY(e.newText.contains("\"Playtime\"\t\t\"312\"\n\t\t\t\t\t}"));

        QVERIFY(!editLaunchOptions("\"x\" {", 1, QStringLiteral("a")).ok);
        QVERIFY(!editLaunchOptions("\"UserLocalConfigStore\" { }", 1, QStringLiteral("a")).ok);
    }

    void writesWithACopy()
    {
        QTemporaryDir t;
        const QString file = t.path() + QStringLiteral("/userdata/12345/config/localconfig.vdf");
        QDir().mkpath(QFileInfo(file).path());
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(kConfig);
        f.close();
        const QString proc = t.path() + QStringLiteral("/proc");
        QDir().mkpath(proc + QStringLiteral("/4242"));
        // Steam running: refused, nothing written.
        QFile comm(proc + QStringLiteral("/4242/comm"));
        QVERIFY(comm.open(QIODevice::WriteOnly));
        comm.write("steam\n");
        comm.close();
        ApplyResult r = applyLaunchOptions(file, 19680, QStringLiteral("x"), t.path() + QStringLiteral("/bak"), proc);
        QVERIFY(!r.ok);
        QCOMPARE(readLaunchOptions(file, 19680), QStringLiteral("-nostartupmovies"));
        QVERIFY(QFile::remove(proc + QStringLiteral("/4242/comm")));
        r = applyLaunchOptions(file, 19680, QStringLiteral("PROTON_LOG=1 %command%"), t.path() + QStringLiteral("/bak"), proc);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(readLaunchOptions(file, 19680), QStringLiteral("PROTON_LOG=1 %command%"));
        QVERIFY(r.backup.contains(QStringLiteral("localconfig-12345.vdf.")));
        QFile b(r.backup);
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), kConfig);
    }

    void accounts()
    {
        QTemporaryDir t;
        auto write = [](const QString &p, const QByteArray &d) {
            QDir().mkpath(QFileInfo(p).path());
            QFile f(p);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(d);
        };
        write(t.path() + QStringLiteral("/config/loginusers.vdf"),
              "\"users\" { \"76561198000000001\" { \"PersonaName\" \"Ann\" \"MostRecent\" \"0\" }"
              " \"76561198000000002\" { \"PersonaName\" \"Bo\" \"MostRecent\" \"1\" } }");
        const quint64 base = 76561197960265728ull;
        const QString a1 = QString::number(76561198000000001ull - base), a2 = QString::number(76561198000000002ull - base);
        write(t.path() + QStringLiteral("/userdata/") + a1 + QStringLiteral("/config/localconfig.vdf"), kConfig);
        write(t.path() + QStringLiteral("/userdata/") + a2 + QStringLiteral("/config/localconfig.vdf"), kConfig);
        write(t.path() + QStringLiteral("/userdata/0/config/localconfig.vdf"), kConfig); // not an account
        write(t.path() + QStringLiteral("/userdata/ac/config/localconfig.vdf"), kConfig); // nor this
        const QList<SteamAccount> list = steamAccounts({SteamRoot{t.path(), t.path(), QStringLiteral("native")}});
        QCOMPARE(list.size(), 2);
        QCOMPARE(list[0].persona, QStringLiteral("Bo"));
        QVERIFY(list[0].mostRecent);
        QCOMPARE(list[1].id, a1);
    }
};

QTEST_GUILESS_MAIN(TestLaunchOpts)
#include "tst_launchopts.moc"
