// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "fsops.h"
#include "scanner.h"

#include <QList>
#include <QString>

namespace slc {

// Moving an installed game to another Steam library, with what Steam leaves behind
// when it moves a game itself: the Proton prefix (saves, settings), the shader
// cache and the workshop content. Steam finds the game in its new library by the
// manifest when it starts next.
//
// On one filesystem each folder is renamed (instant); across disks it is first
// copied next to its new place as <name>.cairn-moving, then renamed into place, and
// the old one is deleted only once everything is in place. A journal in the new
// library (steamapps/.cairn-move-<appid>.json), written before anything changes,
// lets an interrupted move be finished (or undone, if nothing was switched yet).

struct MoveItem {
    ItemKind kind = ItemKind::Install;
    QString from;
    QString to;
    qint64 bytes = -1;        // measured size, -1 if not known yet
};

struct MovePlan {
    quint32 appid = 0;
    QString name;
    QString fromLibrary, toLibrary;    // library paths
    QList<MoveItem> items;
    QStringList manifestsFrom, manifestsTo;  // appmanifest_<id>.acf and workshop/appworkshop_<id>.acf
    bool sameFilesystem = false;       // every folder can simply be renamed
    qint64 bytes = 0;                  // what has to be copied (0 when renamed)
    qint64 freeAtTarget = -1;
    QString journal() const;           // <toLibrary>/steamapps/.cairn-move-<appid>.json
};

// What moving `app` to library `target` would do, or why it cannot be done: the game
// must be fully installed (no update pending), not use game variants, the target an
// available library with room, and nothing of the game already there.
MovePlan planMove(const ScanResult &scan, const AppEntry &app, int target, QString *why);

struct MoveResult {
    bool ok = false;
    bool changed = false;     // false: everything is where it was
    QString error;
    QString warning;          // done, but something was left (e.g. an old folder that would not go)
};

// Does it. The caller checks first that Steam and the game are not running.
MoveResult moveGame(const MovePlan &plan, const std::atomic_bool *cancel = nullptr, const CopyProgress &progress = {});

// Moves that stopped half-way (a journal left in a library).
QStringList interruptedMoves(const ScanResult &scan);
// Finishes the move a journal describes: undone if it stopped while copying, completed
// if it stopped later. Removes the journal when done.
MoveResult finishMove(const QString &journal);

} // namespace slc
