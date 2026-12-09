// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "sysmetrics.h"
#include "watcher.h"

#include <QHash>
#include <QPointF>
#include <QVector>
#include <QWidget>

#include <functional>
#include <memory>

class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QTimer;


// A metric as a card: caption, the value now, a small graph of the last
// minutes and its low, average and high. Click to show it big.
class MetricCard : public QWidget {
    Q_OBJECT
public:
    explicit MetricCard(QWidget *parent = nullptr);
    void setData(const QString &caption, const QString &value, const QString &unit, const QVector<QPointF> &history,
                 double floor, double ceiling, const QString &footer, bool dim, double x0, double x1);
    void setSelected(bool on);
    QSize sizeHint() const override { return {230, 132}; }
    QSize minimumSizeHint() const override { return {180, 120}; }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;

private:
    QString m_caption, m_value, m_unit, m_footer;
    QVector<QPointF> m_points;
    double m_floor = 0, m_ceiling = 1;
    double m_x0 = 0, m_x1 = 60;
    bool m_selected = false, m_dim = false;
};

// The chosen metric over the last minutes, large, with a grid and the time axis.
class MetricGraph : public QWidget {
public:
    explicit MetricGraph(QWidget *parent = nullptr);
    void setData(const QString &caption, const QString &value, const QString &unit, const QVector<QPointF> &history,
                 double now, double span, double floor, double ceiling, const QString &stats, int decimals);
    QSize sizeHint() const override { return {800, 260}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    QRectF plot() const;
    QString m_caption, m_value, m_unit, m_stats;
    QVector<QPointF> m_points;
    double m_now = 0, m_span = 60, m_floor = 0, m_ceiling = 1;
    int m_decimals = 0;
    int m_hoverX = -1;
};

// Live metrics, in the manner of a GPU driver's performance page: what the
// CPU, memory and each GPU do right now, and the frame rate of a game CAIRN
// records. Samples only while shown (or while a game is recorded and the
// background service is not there to do it).
class PerformancePanel : public QWidget {
    Q_OBJECT
public:
    explicit PerformancePanel(QWidget *parent = nullptr);
    ~PerformancePanel() override;
    // Games added by hand, so their runs are monitored too (when the service is not running).
    void setGames(const QList<slc::WatchGame> &games) { m_games = games; }
    void setNames(const QHash<quint32, QString> &names) { m_names = names; }
    // The simple view shows the cards most people look at; "All metrics" shows the rest.
    void setSimple(bool simple);

protected:
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void changeEvent(QEvent *e) override;

private:
    struct Def {
        QString key;
        QString caption;
        QString unit;
        int decimals = 0;
        bool gpu = false;
        std::function<double(const slc::MetricSample &, int)> get;
        std::function<double(const slc::MetricSample &, int)> ceiling;   // fixed top of the scale, NaN = auto
        double scale = 1;                                                  // shown = value * scale
    };
    void buildDefs();
    void restyle();
    void tick();
    void look();
    void updateTimer();
    void refresh();
    void toggleRecord();
    QString historyKey(const Def &d) const;
    QVector<QPointF> history(const Def &d) const;

    std::unique_ptr<slc::SystemSampler> m_sampler;
    slc::GameMonitor m_monitor;
    QList<slc::WatchGame> m_games;
    QList<slc::RunningGame> m_steam;      // Steam games seen at the last look
    QStringList m_runningNames;           // every game running at the last look, for the header
    QHash<quint32, QString> m_names;
    bool m_gamesRunning = false;
    slc::MetricsRecorder m_manual;
    QList<Def> m_defs;
    QHash<QString, QVector<QPointF>> m_hist;
    slc::MetricSample m_last;
    double m_t0 = -1;
    double m_now = 0;
    bool m_visible = false;
    bool m_gameLive = false;
    bool m_serviceOn = false;
    QString m_selected;
    int m_gpu = 0;

    QTimer *m_timer = nullptr;
    QTimer *m_lookTimer = nullptr;
    QLabel *m_live = nullptr;
    QLabel *m_note = nullptr;
    QLabel *m_service = nullptr;
    QPushButton *m_allMetrics = nullptr;
    QPushButton *m_logs = nullptr;
    bool m_simple = false;
    QComboBox *m_gpuPick = nullptr;
    QComboBox *m_interval = nullptr;
    QComboBox *m_span = nullptr;
    QPushButton *m_record = nullptr;
    MetricGraph *m_graph = nullptr;
    QGridLayout *m_grid = nullptr;
    QHash<QString, MetricCard *> m_cards;
};
