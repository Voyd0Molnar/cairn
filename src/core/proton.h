// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

namespace slc {

// A compatibility tool Steam can run a game with.
struct CompatTool {
    QString name;          // internal name used in config.vdf, e.g. proton_experimental, GE-Proton10-26
    QString displayName;   // what Steam shows
    quint32 appid = 0;     // Valve's tools are apps; 0 for tools in compatibilitytools.d
    QString path;          // install folder, empty if not installed
    QString source;        // "Steam" or the compatibilitytools.d folder
    QStringList aliases;   // older names Steam maps to this tool
    bool installed = false;
    bool legacy = false;
};

// One row of CompatToolMapping in config/config.vdf. AppID 0 is the default
// for every game ("Enable Steam Play for all other titles").
struct ToolChoice {
    quint32 appid = 0;
    QString name;
    QString config;
    QString priority;
};

struct ProtonInfo {
    QString steamRoot;
    QString configFile;                    // <root>/config/config.vdf
    QList<CompatTool> tools;
    QHash<quint32, ToolChoice> mapping;    // per game, plus 0 for the default
    QString error;                         // config.vdf could not be read

    const CompatTool *tool(const QString &nameOrAlias) const;
    // The tool is set but not on this computer. Not for the Linux runtimes, which are not Proton
    // and which Steam fetches by itself, nor while Steam's own list of tools could not be read.
    bool missing(const QString &nameOrAlias) const;
    static bool isLinuxRuntime(const QString &name);
    // The tool set for this game, or the default; empty name = Steam decides.
    ToolChoice choiceFor(quint32 appid, bool *isDefault = nullptr) const;
    QString displayName(const QString &nameOrAlias) const;
};

// Valve's tools from appinfo app 891390 (installed when the scan found their app),
// custom tools from compatibilitytools.d of the root and system folders.
ProtonInfo readProtonInfo(const ScanResult &scan, const SteamRoot &root);

QList<int> steamPids(const QString &procRoot = QStringLiteral("/proc"));

struct ConfigEdit {
    bool ok = false;
    QString error;
    QByteArray newText;
    QString before;     // tool name before ("" = none)
    QString after;
};

// Changes or removes (toolName empty) the CompatToolMapping entry of `appid` in
// the text of config.vdf, touching nothing else in the file. The result is
// parsed again and checked before it is returned.
ConfigEdit editCompatMapping(const QByteArray &configText, quint32 appid, const QString &toolName);

struct ApplyResult {
    bool ok = false;
    QString error;
    QString backup;     // copy of config.vdf taken before writing
};

// Writes the edit to `configFile` after saving a copy in `backupDir`. Refuses
// while Steam runs: Steam rewrites config.vdf on exit and would undo the change.
ApplyResult applyCompatMapping(const QString &configFile, quint32 appid, const QString &toolName,
                               const QString &backupDir, const QString &procRoot = QStringLiteral("/proc"));

QString defaultConfigBackupDir();

} // namespace slc
