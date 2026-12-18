// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "gamelogs.h"

#include "mapmodel.h"
#include "restorepanel.h"
#include "telemetrypanel.h"
#include "variantspanel.h"
#include "libraryview.h"
#include "savespanel.h"
#include "overviewpanel.h"
#include "localdb.h"
#include "proton.h"
#include "protondb.h"

#include <QFutureWatcher>
#include <QMainWindow>
#include <QToolButton>
#include <QHash>

#include <atomic>
#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QTabWidget;
class QToolBar;
class QTableWidget;
class QTextBrowser;
class QTimer;
class QTreeView;
class QTableView;
class QAction;
class QPushButton;
class QMenu;
class QNetworkAccessManager;
class QUrl;

// Everything read in the background on a rescan.
namespace slc { class SaveManifest; }

struct ScanBundle {
    ScanResult scan;
    QList<ProtonInfo> proton;
    QList<Playtime> playtime;
    QList<Session> sessions;
    QStringList gamesWithSaves;   // save keys of games where save folders were found
    std::shared_ptr<const slc::SaveManifest> manifest;  // Ludusavi save locations, if downloaded
    QList<slc::LogFile> gameLogs;                        // Proton, DXVK, Steam and service logs
};
class QAbstractItemView;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QStringList &extraRoots, QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;

private:
    void buildUi();
    void rescan();
    void scanFinished();
    void startMeasuring();
    void stopMeasuring();
    void applyMeasurement(int app, int item, const DirSize &s);
    void measuringDone();
    void applyFilter();
    void fillFilterCombos();
    void fillProblems();
    void updateSummary();
    void fitSizeColumns();
    void showDetails(const QModelIndex &proxyIndex);
    QString selectedPath() const;
    void openSelected();
    void copySelected();
    void contextMenu(QAbstractItemView *view, const QPoint &pos);
    void createRestorePoint();
    QPair<int, int> currentAppItem() const;
    void updateActions();
    void computeExtras();
    const ProtonInfo *protonFor(const AppEntry &a) const;
    QString protonHtml(const AppEntry &a) const;
    void changeProton(int app);
    void moveToLibrary(int app);       // to another Steam library, with its prefix and caches
    void offerToFinishMoves();         // a move that stopped half-way
    bool m_movesOffered = false;
    void fetchProtonDb(quint32 appid, bool quiet);
    void fetchProtonDbAll();
    void lookUpNames(QList<quint32> appids, int named = 0, int gone = 0);
    void toggleFavourite(const QString &prefixPath, quint32 appid);
    void openSettings();
    void detailsLink(const QUrl &url);
    void logOp(const Operation &op);
    void addSideProblems();
    void fillThemeMenu(QMenu *menu);
    void editCustomTheme();
    void openFontDialog();
    void fontChanged();
    // The page list on the left (in place of a row of tabs) and the page's title and help.
    void syncNav();
    void styleNav();
    void downloadCovers();
    void fetchNextCover();
    void columnMenu(const QPoint &pos);
    void setAdvanced(bool on);
    void showTab(QWidget *w);
    void openCleanup(bool quick);
    void updateOverview();
    void updateGameButtons();
    void browsePrefix(const QString &prefixPath, quint32 appid, const QString &appName);

    QStringList m_extraRoots;
    std::unique_ptr<ScanResult> m_result;
    MapModels m_models;
    MapFilter *m_treeFilter = nullptr;
    MapFilter *m_tableFilter = nullptr;

    QFutureWatcher<ScanBundle> m_scanWatcher;
    QFutureWatcher<void> m_measureWatcher;
    std::shared_ptr<std::atomic_bool> m_cancel;
    int m_measureTotal = 0;
    int m_measureDone = 0;
    QTimer *m_totalsTimer = nullptr;

    QAction *m_rescanAct = nullptr;
    QAction *m_stopAct = nullptr;
    QAction *m_createPointAct = nullptr;
    RestorePanel *m_restore = nullptr;
    TelemetryPanel *m_telemetry = nullptr;
    class PlayPanel *m_play = nullptr;          // the side panel's Play page
    class RecentStrip *m_recent = nullptr;      // "Continue playing" above the library
    QWidget *m_libraryPage = nullptr;           // the Library tab: the strip and the grid
    QWidget *m_sideNav = nullptr;               // Play | Manage
    class QButtonGroup *m_sidePages = nullptr;
    class QStackedWidget *m_sideStack = nullptr;
    void setSidePage(int page);                 // 0 Play, 1 Manage
    void pickInLibrary(quint32 appid);
    class GameLogsPanel *m_gameLogs = nullptr;
    VariantsPanel *m_variants = nullptr;
    LibraryView *m_library = nullptr;
    SavesPanel *m_saves = nullptr;
    OverviewPanel *m_overview = nullptr;
    QList<QAction *> m_advancedActions;   // toolbar items only shown with all tools
    QList<QWidget *> m_advancedTabs;
    QAction *m_advancedAct = nullptr;
    QStringList m_gamesWithSaves;
    // Buttons under the details panel, for the selected game.
    QPushButton *m_bSaves = nullptr, *m_bRestoreSaves = nullptr, *m_bPoint = nullptr, *m_bProton = nullptr,
                *m_bPrefix = nullptr, *m_bSteam = nullptr, *m_bOpen = nullptr, *m_bCopy = nullptr,
                *m_bMove = nullptr;
    QCheckBox *m_bAuto = nullptr;
    bool m_startupBackupDone = false;
    MapFilter *m_gridFilter = nullptr;
    QList<quint32> m_coverQueue;
    int m_coverFetched = 0;
    LocalDb m_db;
    QList<ProtonInfo> m_proton;
    AppExtras m_extras;
    QNetworkAccessManager *m_net = nullptr;
    QSet<quint32> m_protonDbPending;
    QList<quint32> m_protonDbQueue;
    QModelIndex m_lastDetails;
    int m_curApp = -1;
    int m_curItem = -1;
    QLineEdit *m_search = nullptr;
    QComboBox *m_libraryCombo = nullptr;
    QComboBox *m_fsCombo = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QCheckBox *m_toolsCheck = nullptr;
    QComboBox *m_platformCombo = nullptr;
    QAction *m_platformAct = nullptr;   // shown only on the Library tab
    QToolBar *m_filterBar = nullptr;    // search and filters: only where there is a list to filter
    QWidget *m_detailBox = nullptr;     // the side panel: only next to the views it describes
    void updateChrome();
    QTabWidget *m_tabs = nullptr;
    QTreeView *m_tree = nullptr;
    QTableView *m_table = nullptr;
    QTableWidget *m_problems = nullptr;
    QWidget *m_problemsPage = nullptr;      // the list with its bar
    class QPushButton *m_dismiss = nullptr;
    class QPushButton *m_undismiss = nullptr;
    QLabel *m_problemsNote = nullptr;
    void dismissProblems();
    QTextBrowser *m_details = nullptr;
    QLabel *m_summary = nullptr;
    class QListWidget *m_nav = nullptr;
    QLabel *m_pageTitle = nullptr;
    QToolButton *m_help = nullptr;
    QHash<QWidget *, QString> m_pageHelp;
    bool m_navSync = false;
    QStringList m_navShape; // what the list shows now: rebuilt only when this changes
    QProgressBar *m_progress = nullptr;
    QString m_selectedPath;
};
