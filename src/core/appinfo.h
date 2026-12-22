// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

namespace vdf {
struct Node;
}

namespace slc {

struct AppInfo {
    QString name;
    QString type;        // "game", "tool", "config", "application", ... (lower case)
    QString installDir;  // folder name under steamapps/common
    QString oslist;      // every OS the app ships for, e.g. "windows,macos,linux" (see platformsOf)
};

// The files of Steam's app info cache under a Steam root: appcache/appinfo.vdf, or since
// December 2026 the 256 shards appcache/appinfo/appinfo_00.vdf ... _ff.vdf. When both are
// there, the kind written last. Empty when Steam has written neither.
QStringList appInfoFiles(const QString &steamRoot);

// Reads names and types from files of Steam's cache (formats v27-v29 and the shards, v42)
// for the AppIDs in `wanted` (all apps when `wanted` is empty). Best effort: an unknown format gives an empty result
// and a message in `error`.
QHash<quint32, AppInfo> readAppInfo(const QStringList &files, const QSet<quint32> &wanted, QString *error = nullptr);
QHash<quint32, AppInfo> readAppInfo(const QByteArray &data, const QSet<quint32> &wanted, QString *error = nullptr);

// Every OS an app ships for. common/oslist alone is not enough: some games
// (Baldur's Gate 3) list only windows,macos there and add their Linux build
// as a launch option or a depot with its own oslist.
QString platformsOf(const vdf::Node &appinfoRoot);

// Calls `fn(appid, tree)` for each wanted entry (all when `wanted` is empty);
// the tree's root holds the "appinfo" block. Returns false on an unknown format.
bool forEachAppInfo(const QByteArray &data, const QSet<quint32> &wanted,
                    const std::function<void(quint32, const vdf::Node &)> &fn, QString *error = nullptr);

} // namespace slc
