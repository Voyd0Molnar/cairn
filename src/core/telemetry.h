// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QPointF>
#include <QString>
#include <QVector>

namespace slc {

struct SteamUser {
    QString accountId;     // folder name under userdata/
    QString persona;       // from config/loginusers.vdf, may be empty
};

struct Playtime {
    quint32 appid = 0;
    qint64 minutes = 0;
    qint64 minutesTwoWeeks = 0;
    QDateTime lastPlayed;
    SteamUser user;
    QString source;        // localconfig.vdf it came from
    QDateTime sourceTime;  // when Steam last wrote that file
};

// Playtime Steam keeps on disk, per user, from userdata/<id>/config/localconfig.vdf.
QList<Playtime> readPlaytime(const QList<SteamRoot> &roots);

struct FrameStats {
    double avgFrametimeMs = -1;
    double medianFrametimeMs = -1;
    double avgFps = -1;
    double low1Fps = -1;       // 1% low
    double low01Fps = -1;      // 0.1% low
};

struct Session {
    QString file;              // the CSV
    QString summaryFile;       // MangoHud's *_summary.csv, if written
    QString program;           // name in the file name, e.g. Cyberpunk2077.exe
    QDateTime started;
    double seconds = 0;
    int samples = 0;
    int sampleIntervalMs = 0;  // estimated from the log
    FrameStats stats;
    bool fromSummary = false;  // stats from MangoHud's own per-frame summary
    quint32 appid = 0;         // 0 = could not tie it to a game
    QString error;
};

struct LogSource {
    QString folder;
    QString origin;            // "output_folder in ~/.config/MangoHud/MangoHud.conf", ...
    bool exists = false;
};

// Where MangoHud writes logs: output_folder from its config files, plus
// folders the user added.
QList<LogSource> mangoHudLogFolders(const QString &home, const QStringList &extra = {});

Session parseMangoHudLog(const QString &csvPath);
// The log's samples as (seconds since start, frametime in ms), for charts.
QVector<QPointF> readFrametimes(const QString &csvPath);
QList<Session> readMangoHudLogs(const QList<LogSource> &folders);

// Ties each session to an installed game: by the game's name, its install
// folder, or a matching .exe inside it.
void matchSessions(QList<Session> &sessions, const ScanResult &scan);

QString formatMinutes(qint64 minutes);

} // namespace slc
