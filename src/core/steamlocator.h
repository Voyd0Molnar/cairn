// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QList>
#include <QString>

namespace slc {

struct SteamRoot {
    QString path;        // as found (may be a symlink)
    QString canonical;   // symlinks resolved; used to drop duplicates
    QString flavour;     // "native", "flatpak", "snap", "custom"
};

// Known Steam client locations under `home`, plus `extra` paths given by the
// user. Only directories that look like a Steam root (have steamapps/) are kept.
QList<SteamRoot> locateSteamRoots(const QString &home, const QStringList &extra = {});

} // namespace slc
