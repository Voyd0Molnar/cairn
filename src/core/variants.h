// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "fsops.h"
#include "restore.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace slc {

// Game variants: named versions of one game's install folder (steamapps/common/<dir>),
// e.g. "Original" and "Modded". Exactly one is live, in the place Steam knows; the
// others wait in <library>/.cairn/variants/<appid>/data-<id>. Switching swaps
// two folders with one rename, so Steam always sees a plain folder, never a link.
struct Variant {
    QString id;
    QString name;
    QDateTime created;
    QDateTime savedAt;    // when it last stopped being live (or was copied)
    QString buildId;      // Steam's build of these files when they were last live
    qint64 files = 0;
    qint64 bytes = 0;
    QString method;       // how the copy was made: reflink, copy, or "live" for the first one
    bool live = false;
};

struct VariantSet {
    quint32 appid = 0;
    QString appName;
    QString installPath;  // steamapps/common/<dir>
    QString store;        // <library>/.cairn/variants
    QString liveId;
    QList<Variant> variants;
    QString note;         // e.g. an interrupted switch that was completed on load
    // A switch stopped half-way and could not be finished on load: the game folder holds the
    // new variant, the old live files still sit under the new one's name. The journal stays in
    // the index so the next load tries again; until then nothing else may change.
    bool pending = false;

    QString appDir() const { return store + QLatin1Char('/') + QString::number(appid); }
    QString dataDir(const QString &id) const { return appDir() + QStringLiteral("/data-") + id; }
    const Variant *find(const QString &id) const;
    const Variant *live() const { return find(liveId); }
    bool started() const { return !liveId.isEmpty(); }
};

QString variantStoreFor(const QString &libraryPath);

// Loads the variants of one game, finishing a switch that was interrupted
// half-way (the result says so in `note`).
VariantSet loadVariants(const QString &store, quint32 appid, const QString &appName, const QString &installPath,
                        QString *error = nullptr);

// Can folders be swapped by rename between the store and the install folder?
// Needs the same filesystem and, on Btrfs, the same subvolume.
bool canSwap(const VariantSet &s, QString *why = nullptr);

// Names the files that are in place now: no copy is made.
bool startVariants(VariantSet &s, const QString &name, const QString &buildId, QString *error = nullptr);

struct VariantCopyResult {
    bool ok = false;
    QString error;
    Variant variant;
};

// Copies the live files into a new stored variant (reflink where possible).
VariantCopyResult duplicateLive(VariantSet &s, const QString &name, const QString &buildId,
                                const std::atomic_bool *cancel = nullptr, const CopyProgress &progress = {});

struct SwitchResult {
    bool ok = false;
    QString error;
    bool changed = false;
};

// Puts variant `id` in place and stores the live one. `buildId` is the build
// Steam records now, saved with the variant that leaves. The caller checks that
// the game is closed and Steam is not updating it.
SwitchResult switchVariant(VariantSet &s, const QString &id, const QString &buildId);

bool renameVariant(VariantSet &s, const QString &id, const QString &name, QString *error = nullptr);
bool deleteVariant(VariantSet &s, const QString &id, QString *error = nullptr);

// Processes running from inside `path`: working folder, executable or an
// argument there. Only this user's processes are visible.
UseCheck checkPathUse(const QString &path, const QString &procRoot = QStringLiteral("/proc"));

// Processes of this user whose program is called `fileName` (case-insensitive):
// by /proc/<pid>/exe, by the first argument (also a Windows path, as Wine shows
// it) and by the 15-character comm.
QList<int> processesNamed(const QString &fileName, const QString &procRoot = QStringLiteral("/proc"));

} // namespace slc
