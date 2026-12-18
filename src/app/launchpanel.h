// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "launchopts.h"
#include "localdb.h"
#include "mapmodel.h"
#include "telemetry.h"
#include "watcher.h"

#include <QImage>
#include <QSet>
#include <QWidget>

#include <functional>

class QCheckBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QTimer;

// The big picture of the chosen game, its logo on top.
class HeroBanner : public QWidget {
public:
    explicit HeroBanner(QWidget *parent = nullptr);
    void setArt(const QImage &hero, const QImage &logo, const QString &name);
    QSize sizeHint() const override { return {420, 200}; }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QImage m_hero, m_logo;
    QString m_name;
};

// "Continue playing": the games played last, as wide banners, above the library.
class RecentStrip : public QWidget {
    Q_OBJECT
public:
    struct Entry {
        quint32 appid = 0;
        QString name;
        qint64 minutes = 0;
        QDateTime last;
    };
    explicit RecentStrip(QWidget *parent = nullptr);
    void setGames(const QList<slc::SteamRoot> &roots, const QList<Entry> &games);
    // One tile wide at least: the tiles that do not fit are hidden, not squeezed.
    QSize minimumSizeHint() const override;

signals:
    void picked(quint32 appid);

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    void fitTiles();
    QHBoxLayout *m_row = nullptr;
    QList<QWidget *> m_tiles;
};

// A game's Steam Launch Options as switches (frame times, Proton log, GameMode,
// Wayland, …), written into the account's localconfig.vdf while Steam is closed.
class LaunchOptionsBox : public QWidget {
    Q_OBJECT
public:
    explicit LaunchOptionsBox(QWidget *parent = nullptr);
    void setRoots(const QList<slc::SteamRoot> &roots);
    void showApp(quint32 appid, bool proton);   // 0: none
    void steamStateChanged();                   // look whether Steam runs again

signals:
    void status(const QString &message);

private:
    void load();
    void syncChecks();
    void apply();
    void updateState();

    QList<slc::SteamAccount> m_accounts;
    quint32 m_appid = 0;
    bool m_proton = false;
    QString m_saved;           // what the file holds now
    bool m_steamRunning = false;
    class QToolButton *m_head = nullptr;
    QWidget *m_body = nullptr;
    class QComboBox *m_account = nullptr;
    QList<QCheckBox *> m_checks;   // as launchToggles()
    class QLineEdit *m_line = nullptr;
    QLabel *m_note = nullptr;
    QPushButton *m_apply = nullptr;
};

// The "Play" page of the side panel: the game's artwork, a Play button, and what is
// worth knowing before playing: size, how it runs, its saves, its last recorded run.
// Steam games and non-Steam shortcuts start through Steam (steam://rungameid).
class PlayPanel : public QWidget {
    Q_OBJECT
public:
    explicit PlayPanel(slc::LocalDb *db, QWidget *parent = nullptr);

    void setData(const slc::ScanResult *scan, const QHash<quint32, Platform> &platforms,
                 const QList<slc::Playtime> &playtime, const QList<slc::Session> &sessions);
    void showApp(quint32 appid);    // 0: nothing chosen
    // Installed Steam games and shortcuts can be played from here.
    static bool playable(const slc::AppEntry &a);
    QList<RecentStrip::Entry> recent(int count) const;

signals:
    void openSaves(quint32 appid);
    void openLogs(quint32 appid);
    void openTelemetry(quint32 appid);
    void status(const QString &message);

protected:
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;

private:
    void refresh();
    void play();
    void lookForRunning();

    slc::LocalDb *m_db = nullptr;
    const slc::ScanResult *m_scan = nullptr;
    QHash<quint32, Platform> m_platforms;
    QHash<quint32, QPair<qint64, QDateTime>> m_played;
    QList<slc::Session> m_sessions;
    QSet<quint32> m_running;
    quint32 m_appid = 0;

    HeroBanner *m_hero = nullptr;
    QLabel *m_name = nullptr;
    QLabel *m_meta = nullptr;
    QLabel *m_state = nullptr;
    QPushButton *m_play = nullptr;
    QLabel *m_facts = nullptr;
    QPushButton *m_saves = nullptr;
    QPushButton *m_logs = nullptr;
    QPushButton *m_stats = nullptr;
    QPushButton *m_steamPage = nullptr;
    LaunchOptionsBox *m_options = nullptr;
    QTimer *m_poll = nullptr;
};

// Starts a game added by hand: natively, or a Windows program through umu-run or
// Wine; with `recordFrames`, with CAIRN_FRAMES=1. Shows a message when it cannot.
// Returns a line for the status bar, empty when it did not start.
QString startCustomGame(QWidget *parent, const QString &name, const QString &program, bool recordFrames);
