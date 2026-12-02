// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "covers.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace slc {

namespace {

// Newest first: Steam keeps old copies around in other hash folders.
QString newest(const QStringList &paths)
{
    QString best;
    QDateTime bestTime;
    for (const QString &p : paths) {
        const QDateTime t = QFileInfo(p).lastModified();
        if (best.isEmpty() || t > bestTime) {
            best = p;
            bestTime = t;
        }
    }
    return best;
}

QString findIn(const QString &appDir, const QStringList &names)
{
    QStringList hits;
    for (const QString &n : names)
        if (QFileInfo::exists(appDir + QLatin1Char('/') + n))
            hits << appDir + QLatin1Char('/') + n;
    if (!hits.isEmpty())
        return newest(hits);
    const QDir d(appDir);
    for (const QString &sub : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        for (const QString &n : names)
            if (QFileInfo::exists(d.filePath(sub + QLatin1Char('/') + n)))
                hits << d.filePath(sub + QLatin1Char('/') + n);
    return newest(hits);
}

} // namespace

GameArt findGameArt(const QList<SteamRoot> &roots, quint32 appid)
{
    GameArt a;
    const QString id = QString::number(appid);
    // Artwork the user picked in Steam (and the only kind non-Steam shortcuts have).
    for (const SteamRoot &r : roots) {
        const QDir ud(r.path + QStringLiteral("/userdata"));
        for (const QString &user : ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString grid = ud.filePath(user + QStringLiteral("/config/grid/"));
            for (const QString &ext : {QStringLiteral(".png"), QStringLiteral(".jpg")}) {
                if (a.capsule.isEmpty() && QFileInfo::exists(grid + id + QLatin1Char('p') + ext))
                    a.capsule = grid + id + QLatin1Char('p') + ext;
                if (a.header.isEmpty() && QFileInfo::exists(grid + id + ext))
                    a.header = grid + id + ext;
                if (a.hero.isEmpty() && QFileInfo::exists(grid + id + QStringLiteral("_hero") + ext))
                    a.hero = grid + id + QStringLiteral("_hero") + ext;
                if (a.logo.isEmpty() && QFileInfo::exists(grid + id + QStringLiteral("_logo") + ext))
                    a.logo = grid + id + QStringLiteral("_logo") + ext;
            }
        }
    }
    for (const SteamRoot &r : roots) {
        const QString cache = r.path + QStringLiteral("/appcache/librarycache");
        const QString appDir = cache + QLatin1Char('/') + id;
        auto pick = [&](QString &slot, const QStringList &inDir, const QString &flat) {
            if (!slot.isEmpty())
                return;
            slot = findIn(appDir, inDir);
            if (slot.isEmpty() && QFileInfo::exists(cache + QLatin1Char('/') + flat))
                slot = cache + QLatin1Char('/') + flat;
        };
        pick(a.capsule, {QStringLiteral("library_600x900.jpg"), QStringLiteral("library_capsule.jpg"),
                         QStringLiteral("library_600x900_2x.jpg")},
             id + QStringLiteral("_library_600x900.jpg"));
        pick(a.header, {QStringLiteral("library_header.jpg"), QStringLiteral("header.jpg")}, id + QStringLiteral("_header.jpg"));
        pick(a.hero, {QStringLiteral("library_hero.jpg")}, id + QStringLiteral("_library_hero.jpg"));
        pick(a.logo, {QStringLiteral("logo.png")}, id + QStringLiteral("_logo.png"));
    }
    if (a.capsule.isEmpty() && QFileInfo::exists(cachedCoverPath(appid)))
        a.capsule = cachedCoverPath(appid);
    return a;
}

QString coverCacheDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/cairn/covers");
}

QString cachedCoverPath(quint32 appid)
{
    return coverCacheDir() + QLatin1Char('/') + QString::number(appid) + QStringLiteral(".jpg");
}

QList<QUrl> coverUrls(quint32 appid)
{
    const QString id = QString::number(appid);
    return {QUrl(QStringLiteral("https://shared.steamstatic.com/store_item_assets/steam/apps/%1/library_600x900.jpg").arg(id)),
            QUrl(QStringLiteral("https://cdn.cloudflare.steamstatic.com/steam/apps/%1/library_600x900.jpg").arg(id))};
}

} // namespace slc
