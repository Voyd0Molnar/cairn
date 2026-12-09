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
    QString file;              // the frame log; empty for a session with metrics only
    QString metricsFile;       // CPU/GPU while it ran, if recorded
    bool hasFrames = true;     // false: CAIRN saw the game run but its frames were not recorded
    QString program;           // e.g. Cyberpunk2077.exe
    QString tool;              // what ran it: "GE-Proton11-12", "Proton - Experimental", "native"; empty if not recorded
    QDateTime started;
    double seconds = 0;
    int samples = 0;           // frames: the log has every one
    FrameStats stats;
    quint32 appid = 0;         // from Steam (SteamAppId), else matched by program name; 0 = unknown
    QString error;
};

// CAIRN records frame times itself, with a Vulkan layer (libcairn_frames.so)
// that is active only for programs started with CAIRN_FRAMES=1. In Steam:
// Launch Options "CAIRN_FRAMES=1 %command%". Proton games present through
// Vulkan (DXVK, VKD3D-Proton), so they are covered; OpenGL games are not.
QString frameLogFolder();          // $XDG_STATE_HOME/cairn/frames
QString frameLaunchOption();       // CAIRN_FRAMES=1 %command%
QString frameLayerManifest();      // its implicit_layer.d JSON, empty if not installed

Session parseFrameLog(const QString &csvPath);
// (seconds since start, frame time in ms), at most `maxPoints`: the slowest frame of each stretch.
QVector<QPointF> readFrametimes(const QString &csvPath, int maxPoints = 4000);
// (seconds since start, FPS over that stretch of time), at most `maxPoints`: how the game ran,
// as a line. A stretch the game spent frozen shows as a drop towards zero.
QVector<QPointF> readFpsOverTime(const QString &csvPath, int maxPoints = 300);
// Newest first; sessions shorter than `minSeconds` (launchers, splash screens) are left out.
QList<Session> readFrameLogs(const QString &folder, double minSeconds = 10);

// Ties each session to an installed game: by the game's name, its install
// folder, or a matching .exe inside it.
void matchSessions(QList<Session> &sessions, const ScanResult &scan);

QString formatMinutes(qint64 minutes);

} // namespace slc
