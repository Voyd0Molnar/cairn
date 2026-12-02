// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"
#include "telemetry.h"

#include <QWidget>

class QLabel;
class QTableWidget;

// The "Telemetry" tab: Steam's own playtime per game and MangoHud sessions,
// each with where the numbers come from. Shows nothing it cannot back up.
class TelemetryPanel : public QWidget {
    Q_OBJECT
public:
    explicit TelemetryPanel(QWidget *parent = nullptr);

    void setData(const slc::ScanResult *scan, const QList<slc::Playtime> &playtime,
                 const QList<slc::LogSource> &sources, const QList<slc::Session> &sessions);
    void showApp(quint32 appid);

    // Summed over Steam users on this machine.
    qint64 minutesFor(quint32 appid) const;
    QList<slc::Session> sessionsFor(quint32 appid) const;

private:
    void fillGames();
    void fillSessions(quint32 appid, bool unassigned);

    const slc::ScanResult *m_scan = nullptr;
    QList<slc::Playtime> m_playtime;
    QList<slc::LogSource> m_sources;
    QList<slc::Session> m_sessions;
    QLabel *m_sourceLabel = nullptr;
    QTableWidget *m_games = nullptr;
    QTableWidget *m_sessionTable = nullptr;
    QLabel *m_sessionTitle = nullptr;
};
