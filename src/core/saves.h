// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "fsops.h"
#include "steamlocator.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace slc {

class SaveManifest;

// A game whose saves can be backed up: a Steam game, a non-Steam shortcut,
// or a game the user added by hand.
struct SaveGame {
    QString key;          // "steam-<appid>", "shortcut-<appid>", "custom-<id>"
    QString name;
    quint32 appid = 0;
    QString prefix;       // compatdata/<id>, if it has one
    QString installDir;   // steamapps/common/<dir> folder name, for guessing native save folders
    bool custom = false;
    bool hasLinuxBuild = false;  // a folder named exactly like it is then most likely its native saves
    bool backupsOnly = false;    // gone from this computer, only its backups are left
};

// One folder (or one file) with saves in it.
struct SaveSource {
    QString path;
    QString label;        // how to show it, e.g. C:\users\steamuser\Saved Games\Hades
    QString origin;       // "manifest", "prefix", "steam-cloud", "suggested", "manual"
    bool enabled = true;
};

QString steamSaveKey(quint32 appid);       // steam-<appid> or shortcut-<appid>

// Folders that most likely hold the game's saves:
//  - inside its Proton prefix: steamuser's Documents, Saved Games, My Games and
//    AppData folders, minus Windows' own (Temp, Microsoft, D3DSCache, ...);
//  - Steam's local copy of its Cloud files (userdata/<account>/<appid>);
//  - folders in ~/.local/share, ~/.config, unity3d and godot named like the game.
//    Switched on when the name matches exactly and the game has a Linux build;
//    looser matches are offered switched off.
QList<SaveSource> discoverSaveSources(const SaveGame &game, const QList<SteamRoot> &roots, const QString &home);

// Where to look, and what is known about the game.
struct SaveContext {
    QList<SteamRoot> roots;
    QString home;
    QString xdgData;                        // empty: <home>/.local/share
    QString xdgConfig;                      // empty: <home>/.config
    QString installPath;                    // the game's folder, for <base>
    const SaveManifest *manifest = nullptr; // Ludusavi's save locations, if downloaded
};

// As above, and when the manifest knows the game its exact save paths come
// first (inside the prefix for Windows paths, in the home folder for Linux
// ones). The guessed folders are then still offered, but switched off, and a
// guess that holds a known save folder is dropped for the exact one.
QList<SaveSource> discoverSaveSources(const SaveGame &game, const SaveContext &ctx);

// Expands `pattern` (an absolute path with *, ? and ** in it) to what exists.
// `caseless` matches names like Windows does, for paths inside a prefix.
QStringList globPaths(const QString &pattern, bool caseless, int limit = 200);

struct SaveBackup {
    struct Entry {
        int index = 0;
        QString path;
        QString label;
        QString origin;
        qint64 files = 0;
        qint64 bytes = 0;
    };
    QString id;           // folder name, yyyyMMdd-HHmmss
    QString dir;
    QString store;
    QString key;
    QString name;
    QString kind;         // "manual", "auto", "before-restore"
    QString note;
    QDateTime created;
    QString method;
    QString fingerprint;
    qint64 files = 0;
    qint64 bytes = 0;
    QList<Entry> entries;

    QString dataDir(int index) const { return dir + QStringLiteral("/data/") + QString::number(index); }
};

QString defaultSaveStore();                         // ~/.local/share/cairn/save-backups

// A cheap summary of the files under the enabled sources (paths, sizes, times):
// equal fingerprints mean nothing changed since the last backup.
QString saveFingerprint(const QList<SaveSource> &sources);

struct SaveBackupResult {
    bool ok = false;
    bool skipped = false;   // nothing changed since the newest backup
    QString error;
    SaveBackup backup;
};

SaveBackupResult backupSaves(const SaveGame &game, const QList<SaveSource> &sources, const QString &store,
                             const QString &kind, const QString &note, bool skipIfUnchanged,
                             const std::atomic_bool *cancel = nullptr, const CopyProgress &progress = {});

// Backups and restores of one game wait for each other (also across processes), up to
// this long (60 s by default), then give up with an error.
void setSavesLockWait(int ms);

QList<SaveBackup> listSaveBackups(const QString &store, const QString &key = {});
bool deleteSaveBackup(const SaveBackup &b, QString *error = nullptr);

// Deletes the oldest manual and automatic backups of `key` beyond `keepLast`
// (0 = keep all). Backups made before a restore are kept. Returns what went.
QList<SaveBackup> pruneSaveBackups(const QString &store, const QString &key, int keepLast, QString *error = nullptr);

struct SaveRestoreResult {
    bool ok = false;
    QString error;
    QString warning;
    SaveBackup safety;      // the state just before restoring
    QStringList restored;   // folders put back
};

// Puts every folder of `backup` back where it came from. The current state of
// those folders is backed up first; each folder is rebuilt next to itself and
// swapped in with one rename.
SaveRestoreResult restoreSaves(const SaveBackup &backup, const SaveGame &game, const QString &store,
                               const std::atomic_bool *cancel = nullptr, const CopyProgress &progress = {});

} // namespace slc
