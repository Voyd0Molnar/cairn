// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "steamlocator.h"

#include <QDir>
#include <QFileInfo>

namespace slc {

QList<SteamRoot> locateSteamRoots(const QString &home, const QStringList &extra)
{
    struct Candidate {
        QString path;
        QString flavour;
    };
    QList<Candidate> candidates;
    for (const QString &e : extra)
        candidates.append({e, QStringLiteral("custom")});
    // $XDG_DATA_HOME belongs to the real home only (tests pass a fake one).
    if (QDir(home).canonicalPath() == QDir::home().canonicalPath()) {
        const QString xdgData = qEnvironmentVariable("XDG_DATA_HOME");
        if (!xdgData.isEmpty())
            candidates.append({xdgData + QStringLiteral("/Steam"), QStringLiteral("native")});
    }
    candidates.append({home + QStringLiteral("/.local/share/Steam"), QStringLiteral("native")});
    candidates.append({home + QStringLiteral("/.steam/root"), QStringLiteral("native")});
    candidates.append({home + QStringLiteral("/.steam/steam"), QStringLiteral("native")});
    candidates.append({home + QStringLiteral("/.steam/debian-installation"), QStringLiteral("native")});
    candidates.append({home + QStringLiteral("/.var/app/com.valvesoftware.Steam/.local/share/Steam"),
                       QStringLiteral("flatpak")});
    candidates.append({home + QStringLiteral("/.var/app/com.valvesoftware.Steam/.steam/root"),
                       QStringLiteral("flatpak")});
    candidates.append({home + QStringLiteral("/snap/steam/common/.local/share/Steam"), QStringLiteral("snap")});

    QList<SteamRoot> roots;
    for (const Candidate &c : candidates) {
        const QFileInfo fi(c.path);
        if (!fi.isDir() || !QFileInfo(c.path + QStringLiteral("/steamapps")).isDir())
            continue;
        const QString canon = fi.canonicalFilePath();
        bool dup = false;
        for (const SteamRoot &r : roots)
            dup = dup || r.canonical == canon;
        if (!dup)
            roots.append({QDir::cleanPath(c.path), canon, c.flavour});
    }
    return roots;
}

} // namespace slc
