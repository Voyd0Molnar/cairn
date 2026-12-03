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
};
const QList<LaunchToggle> &launchToggles();
bool toggleOn(const QString &options, const LaunchToggle &t);
// The options with the switch on or off; everything else in them stays as it was.
QString setToggle(const QString &options, const LaunchToggle &t, bool on);

// The LaunchOptions of `appid` in a localconfig.vdf's text ("" if none).
QString launchOptionsIn(const QByteArray &localConfigText, quint32 appid, QString *error = nullptr);
QString readLaunchOptions(const QString &localConfig, quint32 appid, QString *error = nullptr);

// Sets (or, when empty, removes) the LaunchOptions of `appid`, touching nothing else.
// The result is parsed again and checked before it is returned.
ConfigEdit editLaunchOptions(const QByteArray &localConfigText, quint32 appid, const QString &options);

// Writes it after saving a copy in `backupDir`. Refuses while Steam runs.
ApplyResult applyLaunchOptions(const QString &localConfig, quint32 appid, const QString &options,
                               const QString &backupDir, const QString &procRoot = QStringLiteral("/proc"));

} // namespace slc
