// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "localdb.h"
#include "saves.h"
#include "scanner.h"
#include "sysmetrics.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

namespace slc {

class SaveManifest;

// A game the saves features know about, with what it takes to tell whether it runs.
struct WatchGame {
    SaveGame game;
    QString installPath;   // Steam games: steamapps/common/<dir>
    QString program;       // games added by hand: their program or folder, if the user gave one
};

// Steam games (installed, or uninstalled with a prefix left), non-Steam shortcuts,
// and games added by hand.
QList<WatchGame> saveGamesFrom(const ScanResult &scan, const LocalDb &db);

// Found folders with the user's on/off choices laid over them, plus folders they added.
QList<SaveSource> mergeSaveSources(const QList<SaveSource> &found, const QList<LocalDb::SaveSourceSetting> &settings);

// Everything to back up for one game, as the Saves tab would show it.
QList<SaveSource> saveSourcesFor(const WatchGame &g, const QList<SteamRoot> &roots,
                                 const QList<LocalDb::SaveSourceSetting> &settings, const SaveManifest *manifest);

bool gameRunning(const WatchGame &g);
// A folder shared by many programs (/, home, /usr, a PATH folder): a process there
// does not mean a game added by hand runs.
bool sharedFolder(const QString &dir);

// Watches the games with automatic backups switched on and backs up their saves
// when they close. Used by the window and by `cairn --watch` alike; only one of
// them watches at a time (see serviceRunning()).
class SaveWatcher {
public:
    struct Event {
        QString game;
        bool ok = false;
        bool skipped = false;   // nothing changed
        SaveBackup backup;
        QString error;
    };

    SaveWatcher(LocalDb *db, const SaveManifest *manifest = nullptr);
    void setGames(const QList<WatchGame> &games, const QList<SteamRoot> &roots);
    const QList<WatchGame> &games() const { return m_games; }
    const SaveManifest *manifest() const { return m_manifest; }
    void setManifest(const SaveManifest *m) { m_manifest = m; }
    // Looks at every auto-backup game; returns a backup event for each that has closed.
    QList<Event> tick(const QString &store, int keepLast);
    // Backs up every game whose saves changed (for "every N hours").
    QList<Event> backUpChanged(const QString &store, int keepLast, bool onlyAuto);

private:
    Event backUp(const WatchGame &g, const QString &store, int keepLast);

    LocalDb *m_db = nullptr;
    const SaveManifest *m_manifest = nullptr;
    QList<WatchGame> m_games;
    QList<SteamRoot> m_roots;
    QSet<QString> m_running;
};

// The background watcher holds a lock file in $XDG_RUNTIME_DIR while it runs.
// Games running now, for the game monitor: with `everyGame`, every game Steam
// started and every game added by hand whose program runs; always, the game
// whose frame log is being written (CAIRN_FRAMES=1).
QList<RunningGame> runningGames(const QList<WatchGame> &games, const MetricSample &s, bool everyGame,
                                const QList<RunningGame> *steamGames = nullptr);
bool monitorEveryGame();   // the setting (on unless switched off)

QString watcherLockPath();         // cairn --watch (save backups)
QString monitorLockPath();         // cairn --monitor (game runs)
bool monitorServiceRunning();
bool serviceRunning();

} // namespace slc
