// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "mapmodel.h"
#include "telemetry.h"
#include "watcher.h"

#include <QHash>
#include <QSet>
#include <QImage>
#include <QDateTime>
#include <QFutureWatcher>
#include <QWidget>

class BarChart;
class Histogram;
class LineChart;
class PerformancePanel;
class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;
class StatTile;
class TimelineChart;

// The "Telemetry" tab, in two pages: Performance (live CPU, GPU and FPS) and
// Games (Steam's playtime, and every game run CAIRN recorded: frame times and
// the CPU and GPU while it ran). Follows the app's theme.
class TelemetryPanel : public QWidget {
    Q_OBJECT
public:
    explicit TelemetryPanel(QWidget *parent = nullptr);

    void setData(const slc::ScanResult *scan, const QList<slc::Playtime> &playtime,
                 const QList<slc::Session> &sessions);
    void setPlatforms(const QHash<quint32, Platform> &platforms) { m_platforms = platforms; }
    void setWatchGames(const QList<slc::WatchGame> &games);
    void setNames(const QHash<quint32, QString> &names);
    // Apps the store does not know either (looked up, removed from Steam).
    void setGone(const QSet<quint32> &gone) { m_gone = gone; }
    // Names were added to the scan's appNames: draw again.
    void refreshNames();
    // Opens the Games page on this game.
    void showApp(quint32 appid);
    // Fewer cards and words in the simple view; everything stays one click away.
    void setSimple(bool simple);

    // Summed over Steam users on this machine.
    qint64 minutesFor(quint32 appid) const;
    QList<slc::Session> sessionsFor(quint32 appid) const;

signals:
    // The user asked to look these up on Steam's store.
    void lookUpNames(const QList<quint32> &appids);

protected:
    void changeEvent(QEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    struct GameRow {
        quint32 appid = 0;
        QString name;
        bool named = true;       // false: Steam's files have no name for it
        qint64 minutes = 0;
        qint64 twoWeeks = 0;
        QDateTime last;
        int runs = 0;            // recorded runs (with or without frames)
        double avgFps = -1;      // over runs with frames, weighted by length
        bool installed = false;
    };
    void restyle();
    void buildRows();
    void fillTiles();
    void fillGameChart();
    void fillTimeline();
    void focusGame(quint32 appid);
    void showSession(int index);
    QString nameOf(quint32 appid) const;
    QImage coverOf(quint32 appid);

    PerformancePanel *m_perf = nullptr;
    QStackedWidget *m_stack = nullptr;
    QButtonGroup *m_pages = nullptr;
    QWidget *m_nav = nullptr;
    const slc::ScanResult *m_scan = nullptr;
    QList<slc::Playtime> m_playtime;
    QList<slc::Session> m_sessions;
    QHash<quint32, Platform> m_platforms;
    QSet<quint32> m_gone;
    QList<GameRow> m_rows;
    QHash<quint32, QImage> m_covers;
    quint32 m_focus = 0;
    bool m_simple = false;

    QLabel *m_sourceLabel = nullptr;
    StatTile *m_tTotal = nullptr, *m_tGames = nullptr, *m_tRecent = nullptr, *m_tSessions = nullptr;
    QLineEdit *m_search = nullptr;
    QComboBox *m_sort = nullptr;
    QComboBox *m_filter = nullptr;
    QComboBox *m_count = nullptr;
    QLabel *m_gamesTitle = nullptr;
    QWidget *m_namesBar = nullptr;
    QLabel *m_namesText = nullptr;
    class QPushButton *m_namesButton = nullptr;
    BarChart *m_top = nullptr;
    QLabel *m_timelineTitle = nullptr;
    TimelineChart *m_timeline = nullptr;
    QLabel *m_focusTitle = nullptr;
    QComboBox *m_sessionPick = nullptr;
    LineChart *m_frametime = nullptr;
    Histogram *m_fpsHist = nullptr;
    QLabel *m_sessionStats = nullptr;
    QWidget *m_sysBox = nullptr;          // CPU/GPU during the session, when recorded
    QLabel *m_sysTitle = nullptr;
    QList<LineChart *> m_sysCharts;
    QList<slc::Session> m_focusSessions;
    // Proton A/B: the game's runs by compatibility tool, and two runs side by side.
    void fillCompare();
    void showAB();
    QWidget *m_compareBox = nullptr;
    QLabel *m_byToolTitle = nullptr;
    BarChart *m_byTool = nullptr;
    QComboBox *m_runA = nullptr;
    QComboBox *m_runB = nullptr;
    QLabel *m_ab = nullptr;
    QList<slc::Session> m_frameRuns;
    // Recorded logs take room after long sessions: how much, and cleaning them up.
    void updateStorage();
    void cleanUp();
    void deleteRun();
    void reloadSessions();
    QLabel *m_storage = nullptr;
    QComboBox *m_keep = nullptr;
    bool m_reloadAgain = false;
    QString m_cleaned;          // what the last clean-up did
    QDateTime m_cleanedAt;
    // Games whose last run went clearly worse than the ones before.
    void fillSlowdowns();
    // The basic view shows a run as a chart and a few numbers; "Details" brings the rest
    // (FPS spread, CPU/GPU charts, run-to-run comparison), as the advanced view always has it.
    bool detailed() const { return !m_simple || m_detailsOn; }
    void applyDetail();
    bool m_detailsOn = false;
    class QToolButton *m_details = nullptr;
    class QPushButton *m_copyLaunch = nullptr;
    QLabel *m_sysSummary = nullptr;
    QWidget *m_abBox = nullptr;
    class QGridLayout *m_chartsGrid = nullptr;
    QLabel *m_slowAll = nullptr;
    QLabel *m_slowOne = nullptr;
    class QPushButton *m_cleanUp = nullptr;
    class QPushButton *m_deleteRun = nullptr;     // the focused game's runs with frame times, newest first
    // Runs recorded since the scan (by the game monitor or the frame layer) show when the tab opens.
    QFutureWatcher<QList<slc::Session>> *m_reload = nullptr;
    QDateTime m_sessionsRead;
};
