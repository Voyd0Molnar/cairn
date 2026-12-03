// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "telemetry.h"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QList>
#include <QString>

#include <optional>
#include <QStringList>
#include <QVector>

#include <cmath>
#include <limits>
#include <memory>

namespace slc {

// What the computer is doing right now: CPU, memory, each GPU, and the frame
// rate of a game CAIRN is recording. Read from /proc and /sys; NVIDIA cards
// through NVML (libnvidia-ml, loaded only if present). Values it cannot read
// are NaN.
//
// Laptops: a discrete GPU that has gone to sleep is not read (reading wakes
// it), and CAIRN lets go of an NVIDIA card again when it idles, so watching
// does not keep it awake.

constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
inline bool has(double v) { return !std::isnan(v); }

struct GpuSample {
    QString name;
    QString driver;          // amdgpu, nvidia, i915, xe
    bool asleep = false;     // runtime-suspended: not read
    double util = kNoValue;          // %
    double clockMHz = kNoValue;
    double memClockMHz = kNoValue;
    double vramUsedMiB = kNoValue;
    double vramTotalMiB = kNoValue;
    double tempC = kNoValue;
    double powerW = kNoValue;
    double fanRpm = kNoValue;
    double fanPercent = kNoValue;
};

struct MetricSample {
    QDateTime when;
    double cpuUtil = kNoValue;       // % over all cores
    double cpuCoreMax = kNoValue;    // % of the busiest core
    double cpuClockMHz = kNoValue;   // average over cores
    double cpuTempC = kNoValue;
    double ramUsedMiB = kNoValue;
    double ramTotalMiB = kNoValue;
    QList<GpuSample> gpus;
    // From the frame log of a game being recorded right now (CAIRN_FRAMES=1).
    QString liveFrameLog;            // its path, empty when no game is recorded
    quint32 liveAppId = 0;
    QString liveProgram;
    double fps = kNoValue;           // over the last second of frames
    double frameMs = kNoValue;       // average of the last second
    double frameMsMax = kNoValue;    // slowest frame of the last second
    double low1Fps = kNoValue;       // 1% low over the last ~30 s
};

class SystemSampler {
public:
    // `frameFolder`: where the frame layer writes; `sysRoot`/`procRoot` for tests.
    explicit SystemSampler(const QString &frameFolder = {}, const QString &sysRoot = QStringLiteral("/sys"),
                           const QString &procRoot = QStringLiteral("/proc"));
    ~SystemSampler();
    SystemSampler(const SystemSampler &) = delete;
    SystemSampler &operator=(const SystemSampler &) = delete;

    // The first call only primes the CPU counters (cpuUtil is NaN then).
    MetricSample sample();
    QStringList gpuNames() const;

    // Cheap: is a game writing a frame log right now? (newest log changed in the last few seconds)
    QString liveFrameLog() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// --- metric logs ----------------------------------------------------------------------------
//
// One row per sample:
//   # cairn-metrics 1
//   # started=2026-12-03T21:15:02
//   # frames=<frame log file name, when recorded alongside a game>
//   # gpu0=AMD Radeon 780M (amdgpu)
//   t_s,cpu_util,cpu_core_max,cpu_mhz,cpu_temp,ram_used_mib,fps,frame_ms,gpu0_util,gpu0_mhz,...

struct RunningGame;
struct Session;

QString metricsLogFolder();                       // $XDG_STATE_HOME/cairn/metrics
// The metrics log recorded alongside a frame log, if any.
QString metricsLogFor(const QString &frameLog);

class MetricsRecorder {
public:
    ~MetricsRecorder();
    bool start(const QString &path, const MetricSample &first, const QString &frameLog = {}, QString *error = nullptr,
               const RunningGame *game = nullptr);
    void append(const MetricSample &s);
    void stop();
    bool recording() const { return m_file.isOpen(); }
    QString path() const { return m_file.fileName(); }
    QDateTime started() const { return m_started; }

private:
    QFile m_file;
    QDateTime m_started;
    int m_gpus = 0;
};

// Records a metrics log next to each frame log while a game is being recorded.
// Run by `cairn --watch`, or by the window when the service does not run.
// A game running now.
struct RunningGame {
    quint32 appid = 0;         // Steam AppID (also a non-Steam shortcut's), 0 for a game added by hand
    QString key;               // what identifies it across looks: "steam-<appid>" or a custom game's key
    QString name;              // a custom game's name; Steam games are named by the caller
    QString program;           // the game's own program, e.g. bg3.exe
    QString tool;              // the compatibility tool running it, "native" without one
    bool sure = true;          // the program is the game's own (an .exe, or from steamapps/common), not a guess
};

// The compatibility tool in STEAM_COMPAT_TOOL_PATHS (the first that is not a Steam Linux
// Runtime), "native" when there is none.
QString toolFromPaths(const QString &paths);

// Games Steam started: every process of this user with SteamAppId/SteamGameId
// in its environment (Steam passes it to the whole game, Proton and Wine
// included). The program is the game's own: a Windows .exe, or a program from
// the game's folder, not Steam's helpers.
QList<RunningGame> runningSteamGames(const QString &procRoot = QStringLiteral("/proc"));

// Records a metrics log for every game while it runs:
//   ~/.local/state/cairn/metrics/<appid>_<program>_<start>.metrics.csv
// Run by `cairn --watch`, or by the window when the service does not run.
// Games are given to it (Steam games, custom games seen running, and any game
// whose frame log is live); it opens and closes logs as they come and go.
class GameMonitor {
public:
    // `running`: the games running now. Call with every sample while anything runs.
    void feed(const MetricSample &s, const QList<RunningGame> &running);
    bool recording() const { return !m_logs.isEmpty(); }
    QStringList recordingNames() const;
    void stopAll();

private:
    struct Log {
        RunningGame game;
        std::shared_ptr<MetricsRecorder> rec;
    };
    QHash<QString, Log> m_logs;
    QHash<QString, QDateTime> m_waiting;   // games seen, waiting for their own program to show
};

// The running game a live frame log belongs to (appid and program from its header).
RunningGame gameOfFrameLog(const MetricSample &s);

struct MetricsLog {
    QString file;
    QDateTime started;
    QString frameLog;
    quint32 appid = 0;
    QString program;
    QString tool;
    QString gameName;
    QStringList gpuNames;
    QVector<double> t;                          // seconds since start
    QHash<QString, QVector<double>> columns;    // by column name; NaN where empty
    QString error;
    QVector<QPointF> series(const QString &column) const;   // (t, value), NaN rows left out
};
MetricsLog readMetricsLog(const QString &path);

// What CAIRN has recorded and keeps on disk: frame logs, metrics logs and manual recordings.
struct RecordingFile {
    QString path;
    QDateTime modified;
    qint64 size = 0;
    quint32 appid = 0;      // from the file name; 0 when not a game's (manual recordings)
    bool manual = false;    // made with the Record button
};
QList<RecordingFile> recordingFiles(const QString &frameFolder, const QString &metricsFolder);

// Deletes recorded logs for good (to free the space). Only .csv files lying directly in one
// of the two folders are touched; anything else is refused. Returns how many went.
int deleteRecordings(const QStringList &paths, const QString &frameFolder, const QString &metricsFolder,
                     qint64 *freed = nullptr, QStringList *failed = nullptr);

// Keeping recorded runs for a while only (Telemetry → Games, "Keep runs"): 0 = for good.
// The game monitor and the window both apply it. Recordings made with Record stay.
int recordingKeepDays();
void setRecordingKeepDays(int days);
// Deletes the game logs last written more than `days` ago. Returns how many went.
int pruneRecordings(const QString &frameFolder, const QString &metricsFolder, int days,
                    const QDateTime &now = QDateTime::currentDateTime(), qint64 *freed = nullptr);

// Every recorded game session, newest first: frame logs (with the metrics
// recorded while they ran, matched by game and time) and metrics logs of games
// whose frames were not recorded. Manual recordings are not sessions.
QList<Session> readGameSessions(const QString &frameFolder, const QString &metricsFolder, double minSeconds = 10);

// A game's last run went clearly worse than the runs before it: average FPS down by 15 %
// or more, or the 1% low by 25 % or more, against the median of up to 5 earlier runs
// (at least 2). Only runs with frame times, 2 minutes or longer, count: menus and
// loading screens say little.
struct Slowdown {
    quint32 appid = 0;
    Session run;                 // the last run
    int baseRuns = 0;
    double baseFps = 0, baseLow = 0;
    double fpsChange = 0, lowChange = 0;   // fractions, negative = worse
    QString toolBefore;          // the tool most of the earlier runs used, if it was recorded
};
std::optional<Slowdown> slowdownOf(const QList<Session> &sessions, quint32 appid);
// "average 90 FPS, 121 in the 4 runs before (−26 %) …", translated.
QString slowdownText(const Slowdown &d);
// Every game whose last run is such a run.
QList<Slowdown> slowdowns(const QList<Session> &sessions);

} // namespace slc
