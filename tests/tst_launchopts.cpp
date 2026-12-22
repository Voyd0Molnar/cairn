// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0

#include "displays.h"
#include "launchopts.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <tuple>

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

    void gamescope()
    {
        Gamescope g;
        g.on = true;
        g.width = 2560;
        g.height = 1440;
        g.refresh = 165;
        g.grabCursor = true;
        const QString plain = setGamescope(QString(), g);
        QCOMPARE(plain, QStringLiteral("gamescope -W 2560 -H 1440 -r 165 --force-grab-cursor -f -- %command%"));
        const Gamescope back = gamescopeIn(plain);
        QVERIFY(back.on && back.grabCursor && !back.vrr && !back.hdr);
        QCOMPARE(back.width, 2560);
        QCOMPARE(back.height, 1440);
        QCOMPARE(back.refresh, 165);
        QCOMPARE(back.gameWidth, 0);
        QCOMPARE(setGamescope(plain, back), plain);
        QCOMPARE(setGamescope(plain, Gamescope{}), QString());

        // After the variables, before the other wrappers; the game's arguments stay the game's.
        QString o = setGamescope(QStringLiteral("CAIRN_FRAMES=1 gamemoderun %command% -dx11"), g);
        QCOMPARE(o, QStringLiteral("CAIRN_FRAMES=1 gamescope -W 2560 -H 1440 -r 165 --force-grab-cursor -f -- gamemoderun %command% -dx11"));
        QCOMPARE(setGamescope(o, Gamescope{}), QStringLiteral("CAIRN_FRAMES=1 gamemoderun %command% -dx11"));
        QCOMPARE(setGamescope(QStringLiteral("-w 1280"), g), plain + QStringLiteral(" -w 1280"));
        QVERIFY(!gamescopeIn(QStringLiteral("-gamescope gamescope")).on);
        QVERIFY(!gamescopeIn(QStringLiteral("%command% gamescope -W 1")).on);
        QCOMPARE(setGamescope(QStringLiteral("-dx11"), Gamescope{}), QStringLiteral("-dx11"));

        // The other switches still work around it.
        o = setToggle(setToggle(plain, toggle(QStringLiteral("gamemode")), true), toggle(QStringLiteral("protonlog")), true);
        QCOMPARE(o, QStringLiteral("PROTON_LOG=1 gamescope -W 2560 -H 1440 -r 165 --force-grab-cursor -f -- gamemoderun %command%"));
        QCOMPARE(setToggle(setToggle(o, toggle(QStringLiteral("gamemode")), false), toggle(QStringLiteral("protonlog")), false), plain);

        // Smaller picture, scaled up.
        Gamescope s = back;
        s.gameWidth = 1706;
        s.gameHeight = 960;
        s.filter = QStringLiteral("fsr");
        s.vrr = s.hdr = true;
        QCOMPARE(setGamescope(plain, s), QStringLiteral("gamescope -W 2560 -H 1440 -w 1706 -h 960 -F fsr -r 165 --force-grab-cursor "
                                                        "--adaptive-sync --hdr-enabled -f -- %command%"));

        s = back;
        s.device = QStringLiteral("1002:15bf");
        o = setGamescope(plain, s);
        QCOMPARE(o, QStringLiteral("gamescope -W 2560 -H 1440 -r 165 --force-grab-cursor --prefer-vk-device 1002:15bf -f -- %command%"));
        QCOMPARE(gamescopeIn(o).device, s.device);

        // Written by hand: other spellings are read, unknown options and their values are kept.
        const QString hand = QStringLiteral("/usr/bin/gamescope --output-width=1920 -H1080 --nested-refresh 60 -b -S integer "
                                            "--cursor -W --mangoapp mangohud %command% +map \"a b\"");
        Gamescope h = gamescopeIn(hand);
        QVERIFY(h.on);
        QCOMPARE(h.width, 1920);
        QCOMPARE(h.height, 1080);
        QCOMPARE(h.refresh, 60);
        QVERIFY(!h.grabCursor);
        h.grabCursor = true;
        QCOMPARE(setGamescope(hand, h), QStringLiteral("/usr/bin/gamescope -W 1920 -H 1080 -r 60 --force-grab-cursor -b -S integer "
                                                       "--cursor -W --mangoapp -- mangohud %command% +map \"a b\""));
        QCOMPARE(setGamescope(hand, Gamescope{}), QStringLiteral("mangohud %command% +map \"a b\""));
        // Cut short or odd: no crash, still removable.
        for (const char *odd : {"gamescope %command%", "gamescope -W %command%", "gamescope -- %command%", "gamescope -W x -H -5 -- %command%"}) {
            QVERIFY(gamescopeIn(QString::fromLatin1(odd)).on);
            QCOMPARE(setGamescope(QString::fromLatin1(odd), Gamescope{}), QString());
            QCOMPARE(gamescopeIn(setGamescope(QString::fromLatin1(odd), g)).width, 2560);
        }
    }

    void upscalingAndNative()
    {
        // Every switch goes on and off cleanly, alone and on top of all the others.
        QString all;
        for (const LaunchToggle &t : launchToggles()) {
            QVERIFY(!(t.protonOnly && t.nativeOnly));
            const QString on = setToggle(QStringLiteral("-x"), t, true);
            QVERIFY2(toggleOn(on, t), qPrintable(t.id));
            QCOMPARE(setToggle(on, t, false), QStringLiteral("-x"));
            all = setToggle(all, t, true);
        }
        for (const LaunchToggle &t : launchToggles()) {
            QVERIFY2(toggleOn(all, t), qPrintable(t.id));
            all = setToggle(all, t, false);
            QVERIFY2(!toggleOn(all, t), qPrintable(t.id));
        }
        QCOMPARE(all, QString());
        QCOMPARE(setToggle(QStringLiteral("SDL_VIDEODRIVER=x11 %command%"), toggle(QStringLiteral("sdlwayland")), true),
                 QStringLiteral("SDL_VIDEODRIVER=wayland,x11 %command%"));

        // Only a Proton whose script names the variables can use them.
        QTemporaryDir t;
        QVERIFY(!protonReads(QString(), QStringLiteral("PROTON_DLSS_UPGRADE=1")));
        QVERIFY(!protonReads(t.path(), QStringLiteral("PROTON_DLSS_UPGRADE=1")));
        QFile f(t.path() + QStringLiteral("/proton"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("check_environment(\"PROTON_DLSS_UPGRADE\", \"dlss\")\ncheck_environment(\"PROTON_DLSS_INDICATOR\", \"hud\")\n# PROTON_XESS_UPGRADE\n");
        f.close();
        QVERIFY(protonReads(t.path(), QStringLiteral("PROTON_DLSS_UPGRADE=1")));
        QVERIFY(!protonReads(t.path(), QStringLiteral("PROTON_XESS_UPGRADE=1")));
        QVERIFY(!protonReads(t.path(), toggle(QStringLiteral("upscalehud")).env)); // knows one of the two
    }

    void librariesOutsideTheRuntime()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("ldd")).isEmpty())
            QSKIP("no ldd");
        QTemporaryDir t;
        const QString program = t.path() + QStringLiteral("/bin/game");
        QDir().mkpath(t.path() + QStringLiteral("/bin"));
        QFile self(QCoreApplication::applicationFilePath());
        QVERIFY(self.open(QIODevice::ReadOnly));
        QByteArray elf = self.readAll();
        const auto put = [&](const QByteArray &data) {
            QFile f(program);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(data);
            f.close();
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        };
        put(elf);
        QCOMPARE(missingLibraries(t.path()), QStringList());
        // The same program, needing a library nobody has.
        QVERIFY(elf.contains("libQt6Core.so.6"));
        put(elf.replace("libQt6Core.so.6", "libNoSuch.so.66"));
        QCOMPARE(missingLibraries(t.path()), QStringList{QStringLiteral("libNoSuch.so.66")});
        QFile lib(t.path() + QStringLiteral("/libNoSuch.so.66")); // the game brings it
        QVERIFY(lib.open(QIODevice::WriteOnly));
        QCOMPARE(missingLibraries(t.path()), QStringList());
        QVERIFY(missingLibraries(t.path() + QStringLiteral("/none")).isEmpty());
    }

    void sandboxedSteam()
    {
        const QString flat = QStringLiteral("/home/u/.var/app/com.valvesoftware.Steam/data/Steam/userdata/1/config/localconfig.vdf");
        const QString snap = QStringLiteral("/home/u/snap/steam/common/.local/share/Steam/userdata/1/config/localconfig.vdf");
        const QString plain = QStringLiteral("/home/u/.local/share/Steam/userdata/1/config/localconfig.vdf");
        QCOMPARE(steamHomeOf(flat), SteamHome::Flatpak);
        QCOMPARE(steamHomeOf(snap), SteamHome::Snap);
        QCOMPARE(steamHomeOf(plain), SteamHome::System);
        QVERIFY(steamFinds(QStringLiteral("sh"), plain));
        QTemporaryDir t;
        const auto program = [&t](const QString &path) {
            QDir().mkpath(QFileInfo(t.path() + path).path());
            QFile f(t.path() + path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        };
        const QStringList dirs{t.path() + QStringLiteral("/none"), t.path()};
        QVERIFY(!steamFinds(QStringLiteral("sh"), flat, dirs)); // the system's does not count
        QVERIFY(!steamFinds(QStringLiteral("gamescope"), flat, dirs));
        program(QStringLiteral("/runtime/org.kde.Platform/x86_64/6/active/files/bin/gamescope")); // not Steam's
        QVERIFY(!steamFinds(QStringLiteral("gamescope"), flat, dirs));
        program(QStringLiteral("/runtime/org.freedesktop.Platform.VulkanLayer.gamescope/x86_64/25.08/active/files/bin/gamescope"));
        QVERIFY(steamFinds(QStringLiteral("gamescope"), flat, dirs));
        program(QStringLiteral("/app/com.valvesoftware.Steam/current/active/files/bin/gamemoderun"));
        QVERIFY(steamFinds(QStringLiteral("gamemoderun"), flat, dirs));
        QVERIFY(!steamFinds(QStringLiteral("gamemoderun"), snap, dirs, t.path() + QStringLiteral("/snap")));
        program(QStringLiteral("/snap/usr/games/gamemoderun"));
        QVERIFY(steamFinds(QStringLiteral("gamemoderun"), snap, dirs, t.path() + QStringLiteral("/snap")));
    }

    void waitsForSteam()
    {
        QTemporaryDir t;
        const QString cfg = t.path() + QStringLiteral("/userdata/5/config/localconfig.vdf"), list = t.path() + QStringLiteral("/data/waiting.json"),
                      bak = t.path() + QStringLiteral("/bak"), proc = t.path() + QStringLiteral("/proc");
        const auto put = [](const QString &path, const QByteArray &data) {
            QDir().mkpath(QFileInfo(path).path());
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(data);
        };
        put(cfg, kConfig);
        put(proc + QStringLiteral("/77/comm"), "steam\n");
        const auto apply = [&](int settle = 0) { return applyPendingOptions(list, bak, proc, settle); };
        const PendingOptions a{cfg, 19680, QStringLiteral("Alice"), QStringLiteral("-nostartupmovies"), QStringLiteral("PROTON_LOG=1 %command%")};
        const PendingOptions b{cfg, 1422450, QStringLiteral("Bee \"2\""), QString(), QStringLiteral("gamemoderun %command% -x \"a b\"")};
        QVERIFY(apply().isEmpty()); // nothing waits, no list
        QVERIFY(queueOptions(list, a));
        QVERIFY(queueOptions(list, b));
        QCOMPARE(readPendingOptions(list).size(), 2);
        QCOMPARE(readPendingOptions(list)[1].options, b.options);

        // Steam runs: everything stays, the file too.
        QVERIFY(apply().isEmpty());
        QCOMPARE(readPendingOptions(list).size(), 2);
        QCOMPARE(readLaunchOptions(cfg, 19680), a.before);

        // Closed a moment ago: it may still be writing.
        QVERIFY(QFile::remove(proc + QStringLiteral("/77/comm")));
        QVERIFY(apply(3600).isEmpty());
        QCOMPARE(readPendingOptions(list).size(), 2);

        // Both games of one file, each with its own copy of the settings.
        QList<PendingResult> r = apply();
        QCOMPARE(r.size(), 2);
        QVERIFY2(r[0].ok && r[1].ok, qPrintable(r[0].error + r[1].error));
        QVERIFY(r[0].backup != r[1].backup && QFileInfo::exists(r[0].backup) && QFileInfo::exists(r[1].backup));
        QCOMPARE(readLaunchOptions(cfg, 19680), a.options);
        QCOMPARE(readLaunchOptions(cfg, 1422450), b.options);
        QVERIFY(!QFileInfo::exists(list));
        QVERIFY(apply().isEmpty());

        // Changed in Steam meanwhile: Steam's stays, and it is said.
        PendingOptions c{cfg, 19680, QStringLiteral("Alice"), QStringLiteral("something else"), QStringLiteral("gamemoderun %command%")};
        QVERIFY(queueOptions(list, c));
        r = apply();
        QCOMPARE(r.size(), 1);
        QVERIFY(!r[0].ok && r[0].error.contains(a.options));
        QCOMPARE(readLaunchOptions(cfg, 19680), a.options);
        QVERIFY(!QFileInfo::exists(list));

        // Already as wished, whatever they were before: fine.
        c.options = a.options;
        QVERIFY(queueOptions(list, c));
        r = apply();
        QVERIFY(r.size() == 1 && r[0].ok && r[0].backup.isEmpty());

        // A second wish replaces the first; back to the old options, or taken back, is none.
        c.before = a.options;
        c.options = QStringLiteral("one");
        QVERIFY(queueOptions(list, c));
        c.options = QString();
        QVERIFY(queueOptions(list, c));
        QCOMPARE(readPendingOptions(list).size(), 1);
        QCOMPARE(readPendingOptions(list)[0].options, QString());
        QVERIFY(queueOptions(list, b));
        QVERIFY(dropPendingOptions(list, cfg, b.appid));
        QCOMPARE(readPendingOptions(list).size(), 1);
        r = apply(); // removes the options
        QVERIFY(r.size() == 1 && r[0].ok);
        QCOMPARE(readLaunchOptions(cfg, 19680), QString());
        c.options = c.before;
        QVERIFY(queueOptions(list, c));
        QVERIFY(!QFileInfo::exists(list));

        // The account is gone, or the list is damaged: said or skipped, never stuck.
        PendingOptions gone = a;
        gone.localConfig = t.path() + QStringLiteral("/nobody/localconfig.vdf");
        QVERIFY(queueOptions(list, gone));
        r = apply();
        QVERIFY(r.size() == 1 && !r[0].ok && !r[0].error.isEmpty());
        QVERIFY(!QFileInfo::exists(list));
        put(list, "[{\"appid\": 1}, 3, {\"localConfig\": \"x\"");
        QVERIFY(readPendingOptions(list).isEmpty());
        QVERIFY(apply().isEmpty());
        QVERIFY(queueOptions(list, a));
        QCOMPARE(readPendingOptions(list).size(), 1);
    }

    void displaysFromSysfs()
    {
        QTemporaryDir t;
        const auto screen = [&t](const QString &name, const QByteArray &status, const QByteArray &enabled, const QByteArray &modes) {
            const QString d = t.path() + QLatin1Char('/') + name;
            QDir().mkpath(d);
            const QList<QPair<QString, QByteArray>> files{{QStringLiteral("status"), status}, {QStringLiteral("enabled"), enabled},
                                                          {QStringLiteral("modes"), modes}, {QStringLiteral("connector_id"), "7"}};
            for (const auto &[n, v] : files) {
                QFile f(d + QLatin1Char('/') + n);
                QVERIFY(f.open(QIODevice::WriteOnly));
                f.write(v + '\n');
            }
        };
        screen(QStringLiteral("card0-DP-1"), "disconnected", "disabled", "");
        screen(QStringLiteral("card1-eDP-1"), "connected", "enabled", "2560x1600\n1920x1200");
        screen(QStringLiteral("card1-HDMI-A-1"), "connected", "enabled", "3840x2160");
        screen(QStringLiteral("card1-DP-2"), "connected", "disabled", "1920x1080"); // lid closed, switched off
        screen(QStringLiteral("card2-DP-3"), "connected", "enabled", "1920x1080i");
        for (const auto &[card, vendor, device] : {std::tuple{"card0", "0x10de", "0x28a1"}, std::tuple{"card1", "0x1002", "0x15bf"}}) {
            const QString dir = t.path() + QLatin1Char('/') + QString::fromLatin1(card) + QStringLiteral("/device");
            QDir().mkpath(dir);
            QFile v(dir + QStringLiteral("/vendor")), p(dir + QStringLiteral("/device"));
            QVERIFY(v.open(QIODevice::WriteOnly) && p.open(QIODevice::WriteOnly));
            v.write(vendor);
            p.write(device);
        }
        QCOMPARE(graphicsCards(t.path()), (QStringList{QStringLiteral("10de:28a1"), QStringLiteral("1002:15bf")}));
        const QList<DisplayMode> d = activeDisplays(t.path(), t.path() + QStringLiteral("/no-dev"));
        QCOMPARE(d.size(), 2);
        QCOMPARE(d[0].connector, QStringLiteral("HDMI-A-1"));
        QCOMPARE(d[0].width, 3840);
        QCOMPARE(d[1].connector, QStringLiteral("eDP-1"));
        QCOMPARE(d[1].height, 1600);
        QCOMPARE(d[1].refresh, 0);
        QCOMPARE(d[1].gpu, QStringLiteral("1002:15bf"));
        QVERIFY(activeDisplays(t.path() + QStringLiteral("/none")).isEmpty());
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
