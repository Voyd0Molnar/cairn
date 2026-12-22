// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "proton.h"
#include "steamlocator.h"

#include <QList>
#include <QString>

namespace slc {

// A game's Steam Launch Options (Properties → General), as switches: CAIRN writes
// them into userdata/<account>/config/localconfig.vdf, the file Steam keeps them in.
// Steam rewrites that file when it exits, so it is changed only while Steam is closed,
// and a copy is kept first.

struct SteamAccount {
    QString root;          // the Steam root
    QString id;            // userdata/<id>: the account ID (SteamID64 minus the base)
    QString persona;       // its name in loginusers.vdf, if known
    QString localConfig;   // userdata/<id>/config/localconfig.vdf
    bool mostRecent = false;
};
// Accounts that have a localconfig.vdf, the one Steam used last first.
QList<SteamAccount> steamAccounts(const QList<SteamRoot> &roots);

// One switch. `env` is one or more KEY=VALUE (space-separated) put before %command%; `wrapper` a program put
// right before %command% (gamemoderun).
struct LaunchToggle {
    QString id;
    QString env;
    QString wrapper;
    bool protonOnly = false;   // means nothing to a native Linux game
    bool nativeOnly = false;   // means nothing to a Windows game
    bool upscaling = false;    // read only by some Protons (GE-Proton, proton-cachyos): see protonReads()
};
const QList<LaunchToggle> &launchToggles();
bool toggleOn(const QString &options, const LaunchToggle &t);
// The options with the switch on or off; everything else in them stays as it was.
QString setToggle(const QString &options, const LaunchToggle &t, bool on);

// Whether the Proton in `protonDir` knows every variable of `env`: its start script names them.
// Valve's Proton passes the upscaling ones on to nobody.
bool protonReads(const QString &protonDir, const QString &env);

// Steam from Flatpak or Snap runs in a sandbox: its games find only the programs inside it.
enum class SteamHome { System, Flatpak, Snap };
SteamHome steamHomeOf(const QString &localConfig);
// Whether a game started by that Steam finds `program` (gamemoderun, gamescope). For Flatpak
// the installed Steam, its extensions and its runtime are looked through.
bool steamFinds(const QString &program, const QString &localConfig, const QStringList &flatpakDirs = {},
                const QString &snapDir = QStringLiteral("/snap/steam/current"));

// Libraries the game's programs in `gameDir` need that neither this system nor the game's
// folder has: what it would miss outside the Steam Runtime.
QStringList missingLibraries(const QString &gameDir);

// The system's own 64-bit SDL2 ("" if there is none), for games that bring an old one.
QString systemSdl();

// gamescope in the launch options: a small compositor that gives the game a screen of its own.
//   gamescope -W 2560 -H 1440 -r 165 --force-grab-cursor -f -- %command%
struct Gamescope {
    bool on = false;
    int width = 0, height = 0;          // the screen (-W -H); 0: not given
    int refresh = 0;                    // -r
    int gameWidth = 0, gameHeight = 0;  // what the game renders at (-w -h); 0: the screen's size
    QString filter;                     // -F: how a smaller picture is scaled up, e.g. "fsr"
    bool grabCursor = false;            // --force-grab-cursor
    bool vrr = false;                   // --adaptive-sync
    bool hdr = false;                   // --hdr-enabled
    QString device;                     // --prefer-vk-device: the card gamescope itself draws with, not the game
};
Gamescope gamescopeIn(const QString &options);
// The options with gamescope as in `g` (or without it). Options of gamescope that the struct
// does not know, and everything outside it, stay as written. Newly added, it goes full screen
// and in front of the other wrappers, so gamemoderun and the like apply to the game.
QString setGamescope(const QString &options, const Gamescope &g);

// The LaunchOptions of `appid` in a localconfig.vdf's text ("" if none).
QString launchOptionsIn(const QByteArray &localConfigText, quint32 appid, QString *error = nullptr);
QString readLaunchOptions(const QString &localConfig, quint32 appid, QString *error = nullptr);

// Sets (or, when empty, removes) the LaunchOptions of `appid`, touching nothing else.
// The result is parsed again and checked before it is returned.
ConfigEdit editLaunchOptions(const QByteArray &localConfigText, quint32 appid, const QString &options);

// Writes it after saving a copy in `backupDir`. Refuses while Steam runs.
ApplyResult applyLaunchOptions(const QString &localConfig, quint32 appid, const QString &options,
                               const QString &backupDir, const QString &procRoot = QStringLiteral("/proc"));

// Launch options to be written once Steam is closed: chosen while it ran. The window and the
// cairn-watch service both look after the list, whichever sees Steam closed first.
struct PendingOptions {
    QString localConfig;
    quint32 appid = 0;
    QString name;      // the game's
    QString before;    // what the file held when they were chosen
    QString options;
};
QString pendingOptionsFile();
QList<PendingOptions> readPendingOptions(const QString &file);
// Adds or replaces the entry of that game and account; nothing to change (options = before) drops it.
bool queueOptions(const QString &file, const PendingOptions &p, QString *error = nullptr);
bool dropPendingOptions(const QString &file, const QString &localConfig, quint32 appid);

struct PendingResult {
    PendingOptions entry;
    bool ok = false;
    QString error;
    QString backup;
};
// Writes what waits, if Steam is closed and has finished with its files (untouched for
// `settleSeconds`). Options changed in Steam since they were chosen are left alone, and said
// so. What cannot be done now stays in the list.
QList<PendingResult> applyPendingOptions(const QString &file, const QString &backupDir,
                                         const QString &procRoot = QStringLiteral("/proc"), int settleSeconds = 2);

} // namespace slc
