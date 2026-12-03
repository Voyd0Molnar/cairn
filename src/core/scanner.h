// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "mounts.h"
#include "sizes.h"
#include "steamlocator.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>

#include <atomic>
#include <functional>

namespace slc {

struct Library {
    QString path;            // as written in libraryfolders.vdf
    QString resolved;        // symlinks resolved
    QString steamRoot;       // which Steam installation lists it
    QString label;
    bool available = false;
    QString unavailableReason;
    Mount mount;
    SpaceInfo space;
    QList<quint32> listedApps;   // the "apps" block: what Steam believes lives here

    QString steamapps() const { return path + QStringLiteral("/steamapps"); }
};

enum class ItemKind { Install, Prefix, ShaderCache, Workshop, Download };

// Why a piece of data is not the one Steam currently uses for an installed game.
enum class Leftover {
    None,
    OtherLibrary,        // the game is installed elsewhere; Steam uses the copy next to it
    NotInstalled,        // no manifest for this AppID in any available library
    UnknownShortcut,     // a non-Steam shortcut ID that no shortcuts.vdf lists any more
    NoManifest,          // a folder in common/ that no manifest claims
    StaleManifest,       // a second manifest for the app that Steam's library list does not point to
};

struct DataItem {
    ItemKind kind = ItemKind::Install;
    QString path;
    int library = -1;            // index into ScanResult::libraries
    bool exists = false;
    Leftover leftover = Leftover::None;
    QString protonVersion;       // prefixes: compatdata/<id>/version
    // Filled by measureSizes(); -1 until measured.
    qint64 bytes = -1;
    qint64 apparentBytes = -1;
    qint64 files = -1;           // entries below the folder, the folder itself not counted
    bool sizePartial = false;
    QString sizeNote;
};

enum class AppKind { Game, Tool, Shortcut, SteamInternal, Unknown };

enum class AppStatus {
    Installed,             // manifest in an available library
    Unverifiable,          // not found, but an unavailable library lists it
    NotInstalled,          // only leftover data
    Unmanaged,             // a folder in common/ without a manifest
};

struct AppEntry {
    quint32 appid = 0;
    QString name;
    AppKind kind = AppKind::Unknown;
    AppStatus status = AppStatus::NotInstalled;
    int library = -1;              // where the game is installed (-1 if not)
    QString installDir;
    qint64 sizeOnDisk = -1;        // manifest's own figure
    quint32 stateFlags = 0;
    QString buildId;
    QDateTime lastUpdated;
    QDateTime lastPlayed;
    QString oslist;                // from Steam's app cache: "windows", "windows,linux", ...
    QList<DataItem> items;
    QStringList notes;

    qint64 totalBytes() const;     // sum of measured items, -1 if none measured
    bool hasLeftovers() const;
};

struct Problem {
    enum Severity { Info, Warning, Error };
    Severity severity = Info;
    QString category;
    QString message;
    QString path;
    quint32 appid = 0;
    QString code;   // stable id for code to match on, e.g. "proton-missing"; the texts are translated
};

// Stays the same from one scan to the next (and in any language): what a dismissed
// problem is remembered by.
QString problemKey(const Problem &p);

struct ScanOptions {
    QString home;                  // defaults to $HOME
    QStringList extraRoots;
    QByteArray mountInfo;          // for tests; empty = read /proc/self/mountinfo
};

struct ScanResult {
    QList<SteamRoot> roots;
    QList<Library> libraries;
    QList<AppEntry> apps;
    QList<Problem> problems;
    QHash<quint32, QString> appNames;   // every app in Steam's cache, for apps not on disk
    QDateTime finished;
};

// Reads Steam's files; never writes. Sizes are not measured here.
ScanResult scanSteam(const ScanOptions &opt = {});

// Measures every existing item in place. `progress(done, total, path)` is called
// before each item; `cancel` stops the walk early (items keep partial sizes).
void measureSizes(ScanResult &r, const std::atomic_bool *cancel = nullptr,
                  const std::function<void(int, int, const QString &)> &progress = {});

QString stateFlagsText(quint32 flags);
QString itemKindText(ItemKind k);
QString leftoverText(Leftover l);
QString appKindText(AppKind k);
QString appStatusText(AppStatus s);
QString severityText(Problem::Severity s);

} // namespace slc
