// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "localdb.h"
#include "saves.h"
#include "scanner.h"
#include "watcher.h"

#include <QFutureWatcher>
#include <QSet>

#include <atomic>
#include <functional>
#include <memory>
#include <QWidget>

class QAction;
class QLabel;
class QStackedWidget;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

// The "Saves" tab: backups of game saves kept by CAIRN itself, apart from
// Steam Cloud, for Steam games, non-Steam shortcuts and games added by hand.
class SavesPanel : public QWidget {
    Q_OBJECT
public:
    // What the page is for, shown behind the "?" in its header.
    static QString helpText();
    explicit SavesPanel(slc::LocalDb *db, QWidget *parent = nullptr);
    ~SavesPanel() override;

    // The manifest may be null (not downloaded); it is shared with background jobs.
    void setScan(const slc::ScanResult *r, std::shared_ptr<const slc::SaveManifest> manifest = {});
    void showApp(quint32 appid);
    // Backs up every game whose saves changed. `quiet`: no dialogs, a line in the status bar.
    void backUpAll(bool quiet);
    QString store() const;

    // One click from the game's panel: back up now (skipped if nothing changed),
    // put the newest backup back, and switch automatic backups on or off.
    void quickBackup(quint32 appid);
    void restoreLatest(quint32 appid);
    bool isAuto(quint32 appid) const;
    void setAuto(quint32 appid, bool on);
    bool hasBackups(quint32 appid) const;
    bool knows(quint32 appid) const { return rowFor(appid) != nullptr; }

signals:
    void status(const QString &message);
    void manifestChanged(std::shared_ptr<const slc::SaveManifest> manifest);

private:
    using Row = slc::WatchGame;
    const Row *rowFor(quint32 appid) const;
    void backUpGames(const QStringList &keys, bool quiet, const QString &kind);
    void restoreBackup(const slc::SaveGame &g, const slc::SaveBackup &b);
    void watchGames();
    void rebuildGames();
    void fillGames();
    void select(int row);
    void loadSources();
    void fillSources();
    void fillBackups();
    const slc::SaveGame *current() const;
    QList<slc::SaveSource> sourcesFor(const slc::SaveGame &g) const;
    void backUpNow();
    void restoreSelected();
    void deleteSelected();
    void addFolder();
    void removeFolder();
    void addGame();
    void removeGame();
    void pickProgram();
    bool downloadManifest(QWidget *parent);   // asks nothing; the caller already did
    QString manifestStatus() const;
    void options();
    void scheduleAuto();
    void prune(const slc::SaveGame &g);
    void log(const QString &action, const slc::SaveGame &g, const QString &source, const QString &target, bool ok,
             const QString &message, qint64 bytes = -1, const QString &method = {});

    const slc::ScanResult *m_r = nullptr;
    slc::LocalDb *m_db = nullptr;
    QList<Row> m_games;
    int m_current = -1;
    QList<slc::SaveSource> m_sources;
    QList<slc::SaveBackup> m_backups;

    QLineEdit *m_filter = nullptr;
    QTableWidget *m_gameTable = nullptr;
    QLabel *m_title = nullptr;
    QStackedWidget *m_rightStack = nullptr;   // a hint until a game is picked
    QLabel *m_info = nullptr;
    QTableWidget *m_sourceTable = nullptr;
    QTableWidget *m_backupTable = nullptr;
    QPushButton *m_backup = nullptr;
    QAction *m_restore = nullptr;
    QAction *m_delete = nullptr;
    QAction *m_removeFolder = nullptr;
    QAction *m_removeGame = nullptr;
    QAction *m_program = nullptr;
    QPushButton *m_playCustom = nullptr;   // games added by hand start from here
    std::shared_ptr<const slc::SaveManifest> m_manifest;
    QTimer *m_timer = nullptr;
    QTimer *m_watch = nullptr;
    QSet<QString> m_running;          // auto-backup games seen running at the last look
    QStringList m_queued;             // games that closed while a background backup was running
    QStringList m_autoKeys;
    class QCheckBox *m_autoCheck = nullptr;
    QPushButton *m_restoreLatest = nullptr;
    QFutureWatcher<QString> m_auto;
    std::function<void()> m_autoDone;              // runs on the GUI thread when the background backup ends
    std::shared_ptr<std::atomic_bool> m_autoCancel;
};
