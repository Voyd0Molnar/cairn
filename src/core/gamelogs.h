// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace slc {

// Logs that say why a game did not start or misbehaved: Proton's (PROTON_LOG=1),
// DXVK's and VKD3D-Proton's next to the game, Steam's own, and CAIRN's services.
struct LogFile {
    enum Kind { Proton, Graphics, Steam, Service };
    Kind kind = Proton;
    QString path;            // a file, or "journal:<unit>" for a service's journal
    quint32 appid = 0;       // 0: not about one game
    QString title;           // what to call it: the file name, or Steam's log's purpose
    QDateTime modified;
    qint64 size = -1;
};

// Where Proton writes logs when asked for every game (see protonLogEnvFile()).
QString protonLogFolder();   // $XDG_STATE_HOME/cairn/proton-logs

// Every log there is now. Proton's: steam-<appid>.log in the home folder and in
// protonLogFolder(); DXVK/VKD3D: *_d3d11.log, *_dxgi.log, … up to three folders
// into each installed game; Steam: its logs folder; services: their journals
// (systemd) or log files (OpenRC). Newest first within each kind.
QList<LogFile> findGameLogs(const ScanResult &scan, const QString &home);

// What a log line is about.
enum class LineLevel { Plain, Fixme, Warning, Error };
LineLevel lineLevel(const QByteArray &line);

// The lines of a Proton log that most often explain a failure.
struct ProtonSummary {
    QString proton;               // "proton-9.0-4", from the header
    quint32 appid = 0;
    int errors = 0, warnings = 0, fixmes = 0;
    QStringList missingDlls;      // libraries a program needed and Wine did not find
    QStringList crashes;          // unhandled exceptions, page faults
    QStringList graphics;         // Vulkan, DXVK and VKD3D errors
    QStringList other;            // other errors, most frequent first
};
ProtonSummary summarizeProtonLog(const QByteArray &text);

// Reads the end of a log (all of it when smaller than `maxBytes`). A service's
// journal is read with journalctl.
QByteArray readLogTail(const LogFile &log, qint64 maxBytes, bool *cut = nullptr);

// --- launching -----------------------------------------------------------------------------

// steam://rungameid/<id> for a Steam game, or the 64-bit ID of a non-Steam shortcut.
QUrl steamRunUrl(quint32 appid);

// How to start a game added by hand: natively, or a Windows program through
// umu-run (Proton outside Steam) or else Wine. With `recordFrames`,
// CAIRN_FRAMES=1 is set so the frame layer records it.
struct LaunchPlan {
    QString program;
    QStringList args;
    QStringList env;             // KEY=value added to the environment
    QString workingDir;
    QString how;                 // "native", "umu-run", "wine", empty = cannot start
};
LaunchPlan planCustomLaunch(const QString &program, bool recordFrames);

} // namespace slc
