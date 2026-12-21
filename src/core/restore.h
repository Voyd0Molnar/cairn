// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "fsops.h"
#include "mounts.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace slc {

// A saved copy of one compatdata/<appid> folder:
//   <store>/<appid>/<id>/point.json
//   <store>/<appid>/<id>/data/        the prefix as it was
struct RestorePoint {
    QString id;              // folder name, e.g. 20261202-213005
    QString dir;             // <store>/<appid>/<id>
    QString store;
    quint32 appid = 0;
    QString appName;
    QString label;
    QString kind;            // "manual" or "before-restore"
    QDateTime created;
    QString method;          // "reflink", "copy", "reflink+copy"
    QString protonVersion;   // compatdata/<appid>/version at the time
    QString configInfo;      // compatdata/<appid>/config_info at the time
    QString sourcePath;
    qint64 files = 0;
    qint64 bytes = 0;        // file contents (apparent size)
    qint64 reflinked = 0;
    qint64 copied = 0;
    qint64 skipped = 0;

    QString dataDir() const { return dir + QStringLiteral("/data"); }
};

struct StoreChoice {
    QString store;
    bool reflinkLikely = false;  // same filesystem as the prefix and it can clone
    QString reason;              // why this place, in plain words
};

// Where restore points of `prefixPath` go: the user's data folder
// ($XDG_DATA_HOME/cairn/restore-points) when it is on the same
// filesystem as the prefix, otherwise <library>/.cairn/restore-points,
// so reflinks stay possible and nothing crosses disks.
StoreChoice storeFor(const QString &prefixPath, const QString &libraryPath, const MountTable &mounts,
                     const QString &userStore = {});
QString defaultUserStore();

QList<RestorePoint> listRestorePoints(const QStringList &stores);

struct CreateResult {
    bool ok = false;
    QString error;
    RestorePoint point;
};

CreateResult createRestorePoint(const QString &prefixPath, quint32 appid, const QString &appName,
                                const QString &label, const QString &kind, const QString &store,
                                const std::atomic_bool *cancel = nullptr, const CopyProgress &progress = {});

bool deleteRestorePoint(const RestorePoint &p, QString *error = nullptr);

// What a copy of `src` into `dst` (a path that may not exist yet) takes on dst's disk:
// nothing when both lie on one filesystem that clones (btrfs, XFS, ...) and a trial clone
// does not fail, the size of the files otherwise (ext4: a full copy). `knownBytes` saves measuring `src` again.
qint64 copyCost(const QString &src, const QString &dst, const MountTable &mounts, qint64 knownBytes = -1);

// An error text when the disk holding `dir` has less than `bytes` free plus a margin
// (a full disk breaks more than the copy); empty when it fits or nothing is needed.
QString spaceShortage(const QString &dir, qint64 bytes);

struct PruneResult {
    QList<RestorePoint> deleted;
    QStringList errors;
};

// Deletes the oldest automatic ("before-restore") points of `appid` beyond `keepLast`
// (0 = keep all). Points made by hand are never touched, nor those whose folder is in
// `protect`: the point just restored and the safety point just made, which a clock set back
// would otherwise make look old.
PruneResult pruneRestorePoints(const QStringList &stores, quint32 appid, int keepLast, const QStringList &protect = {});

// What pruneRestorePoints() would delete, once `upcoming` more automatic points exist.
QList<RestorePoint> restorePointsToPrune(const QStringList &stores, quint32 appid, int keepLast,
                                         const QStringList &protect = {}, int upcoming = 0);

struct ProcessUse {
    int pid = 0;
    QString name;
    QString reason;
};

struct UseCheck {
    QList<ProcessUse> users;   // processes running in or from the prefix: restore must wait
    QList<int> steamPids;      // Steam itself: worth a warning, not a blocker
    bool inUse() const { return !users.isEmpty(); }
};

// Looks through /proc for processes whose WINEPREFIX, STEAM_COMPAT_DATA_PATH or
// working folder points into the prefix. Only processes of this user are visible.
UseCheck checkPrefixUse(const QString &prefixPath, const QString &procRoot = QStringLiteral("/proc"));

struct RestoreResult {
    bool ok = false;
    QString error;
    bool prefixChanged = false;  // false: the prefix is exactly as before
    RestorePoint safetyPoint;    // the state just before restoring (if there was a prefix)
    QString warning;             // something the user should know, e.g. leftover temp folder
};

// Puts `point` back as `prefixPath`. First saves the current prefix as a
// "before-restore" point in `safetyStore`, then builds the restored copy next to
// the prefix and swaps the two in one rename, then deletes the swapped-out copy
// (its contents are in the safety point). The caller checks checkPrefixUse() first.
RestoreResult restorePoint(const RestorePoint &point, const QString &prefixPath, const QString &appName,
                           const QString &safetyStore, const std::atomic_bool *cancel = nullptr,
                           const CopyProgress &progress = {});

QString readPrefixVersion(const QString &prefixPath);

} // namespace slc
