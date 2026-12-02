// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "cleanup.h"

#include "fsops.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace slc {

namespace {

// Folders inside steamapps whose children Steam creates per app.
bool insideLeftoverFolder(const QString &path)
{
    const QString parent = QFileInfo(QDir::cleanPath(path)).path();
    const QString name = QFileInfo(parent).fileName();
    const QString grand = QFileInfo(QFileInfo(parent).path()).fileName();
    if (grand == QLatin1String("steamapps"))
        return name == QLatin1String("compatdata") || name == QLatin1String("shadercache")
            || name == QLatin1String("downloading") || name == QLatin1String("common");
    // steamapps/workshop/content/<appid>
    return name == QLatin1String("content") && grand == QLatin1String("workshop");
}

} // namespace

QList<CleanupItem> cleanupSuggestions(const ScanResult &scan)
{
    QList<CleanupItem> out;
    for (int ai = 0; ai < scan.apps.size(); ++ai) {
        const AppEntry &a = scan.apps[ai];
        if (a.status == AppStatus::Unverifiable)
            continue; // the game may be on a disk that is not mounted now
        for (int ii = 0; ii < a.items.size(); ++ii) {
            const DataItem &d = a.items[ii];
            if (d.leftover == Leftover::None || !d.exists || d.library < 0 || !scan.libraries[d.library].available)
                continue;
            CleanupItem c;
            c.app = ai;
            c.item = ii;
            c.appid = a.appid;
            c.appName = a.name;
            c.path = d.path;
            c.kind = d.kind;
            c.leftover = d.leftover;
            c.bytes = d.bytes;
            c.files = d.files;
            const bool empty = d.files == 0;
            switch (d.kind) {
            case ItemKind::Prefix:
                c.mayHoldSaves = !empty;
                c.recommended = empty;
                c.reason = empty ? QCoreApplication::translate("slc", "Empty Proton prefix.")
                                 : QCoreApplication::translate("slc", "Proton prefix Steam no longer uses. It may hold saves: they are backed up first.");
                break;
            case ItemKind::ShaderCache:
                c.recommended = true;
                c.reason = QCoreApplication::translate("slc", "Shader cache Steam no longer uses; it is rebuilt if the game comes back.");
                break;
            case ItemKind::Download:
                c.recommended = true;
                c.reason = QCoreApplication::translate("slc", "Leftover of a download or update that did not finish here.");
                break;
            case ItemKind::Workshop:
                c.recommended = true;
                c.reason = QCoreApplication::translate("slc", "Workshop items of a game that is not here; Steam downloads them again if needed.");
                break;
            case ItemKind::Install:
                if (d.leftover == Leftover::StaleManifest) {
                    c.recommended = true;
                    c.manifest = scan.libraries[d.library].steamapps() + QStringLiteral("/appmanifest_%1.acf").arg(a.appid);
                    c.reason = QCoreApplication::translate("slc", "Second copy of the game; Steam uses the one in its library list. Its old manifest goes too.");
                } else {
                    c.recommended = empty;
                    c.reason = empty ? QCoreApplication::translate("slc", "Empty game folder no manifest claims.")
                                     : QCoreApplication::translate("slc", "Game folder no manifest claims. Check it: it may be a game copied in by hand.");
                }
                break;
            }
            out.append(c);
        }
    }
    std::sort(out.begin(), out.end(), [](const CleanupItem &x, const CleanupItem &y) { return x.bytes > y.bytes; });
    return out;
}

CleanupResult removeLeftover(const CleanupItem &item, bool toTrash)
{
    CleanupResult r;
    const QString path = QDir::cleanPath(item.path);
    if (!insideLeftoverFolder(path)) {
        r.error = QCoreApplication::translate("slc", "%1 is not in one of Steam's own folders; not touching it").arg(path);
        return r;
    }
    if (!QFileInfo::exists(path)) {
        r.ok = true; // already gone
        return r;
    }
    if (toTrash) {
        QString where;
        if (!QFile::moveToTrash(path, &where)) {
            r.error = QCoreApplication::translate("slc", "the trash did not take %1 (a disk without a trash folder?)").arg(path);
            return r;
        }
        r.trashedTo = where;
        if (!item.manifest.isEmpty() && QFileInfo::exists(item.manifest))
            QFile::moveToTrash(item.manifest);
    } else {
        QString err;
        if (!removeTree(path, QFileInfo(path).path(), &err)) {
            r.error = err;
            return r;
        }
        if (!item.manifest.isEmpty() && QFileInfo::exists(item.manifest))
            QFile::remove(item.manifest);
    }
    r.ok = true;
    return r;
}

} // namespace slc
