// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"

#include <QList>
#include <QString>

namespace slc {

// One leftover that could go, with a plain-words reason and whether it is
// safe enough to be ticked by default.
struct CleanupItem {
    int app = -1;             // index into ScanResult::apps
    int item = -1;            // index into AppEntry::items
    quint32 appid = 0;
    QString appName;
    QString path;
    QString manifest;         // stale appmanifest_<id>.acf that goes with it, if any
    ItemKind kind = ItemKind::Install;
    Leftover leftover = Leftover::None;
    qint64 bytes = -1;        // -1 until measured
    qint64 files = -1;
    bool recommended = false; // ticked by default
    bool mayHoldSaves = false;
    QString reason;
};

// Leftovers from a scan, biggest first. Never offers anything that belongs to
// an installed app, sits in a library Steam cannot reach now, or belongs to an
// app listed in such a library.
QList<CleanupItem> cleanupSuggestions(const ScanResult &scan);

struct CleanupResult {
    bool ok = false;
    QString error;
    QString trashedTo;        // where the trash put it, when trashed
};

// Moves the leftover to the trash, or deletes it for good. Refuses anything
// that is not directly inside one of Steam's own leftover folders.
CleanupResult removeLeftover(const CleanupItem &item, bool toTrash);

} // namespace slc
