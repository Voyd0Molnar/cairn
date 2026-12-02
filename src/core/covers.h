// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "steamlocator.h"

#include <QList>
#include <QString>
#include <QUrl>

namespace slc {

struct GameArt {
    QString capsule;   // portrait cover, 600x900 or 300x450
    QString header;    // wide banner
    QString hero;      // large background
    QString logo;
};

// Looks for a game's artwork in Steam's own cache (appcache/librarycache, both
// the old flat layout and the newer <appid>/<hash>/ one), then in CAIRN's
// download folder. Reads only; never downloads.
GameArt findGameArt(const QList<SteamRoot> &roots, quint32 appid);

QString coverCacheDir();                       // ~/.cache/cairn/covers
QString cachedCoverPath(quint32 appid);        // where a downloaded cover is kept
QList<QUrl> coverUrls(quint32 appid);          // Steam's image servers, newest layout first

} // namespace slc
