// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "mainwindow.h"

#include "manifest.h"
#include "gamelogspanel.h"
#include "launchpanel.h"
#include "move.h"
#include "progress.h"
#include <QButtonGroup>
#include <QStackedWidget>
#include <QToolButton>
#include "service.h"
#include "sysmetrics.h"
#include "watcher.h"

#include "prefixbrowser.h"
#include "cleanupdialog.h"
#include "theme.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QRadioButton>
#include <QSpinBox>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QActionGroup>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QWhatsThis>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QScrollArea>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolBar>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QString row(const QString &k, const QString &v)
{
    return QStringLiteral("<tr><td style='padding-right:12px'><b>%1</b></td><td>%2</td></tr>").arg(esc(k), v);
}

QString dateText(const QDateTime &d)
{
    return d.isValid() ? QLocale().toString(d, QLocale::ShortFormat) : QObject::tr("not recorded");
}

} // namespace

MainWindow::MainWindow(const QStringList &extraRoots, QWidget *parent)
    : QMainWindow(parent), m_extraRoots(extraRoots)
{
    setWindowTitle(tr("CAIRN"));
    setWindowIcon(QIcon::fromTheme(QStringLiteral("io.github.re_v0.Cairn"), QIcon(QStringLiteral(":/icon.svg"))));
    if (!m_db.open())
        qWarning("Cannot open %s: %s", qPrintable(m_db.path()), qPrintable(m_db.error()));
    m_net = new QNetworkAccessManager(this);
    buildUi();

    m_totalsTimer = new QTimer(this);
    m_totalsTimer->setInterval(300);
    connect(m_totalsTimer, &QTimer::timeout, this, [this] {
        m_models.refreshTotals();
        updateSummary();
        m_library->view()->viewport()->update(); // sizes under the covers
    });
    connect(&m_scanWatcher, &QFutureWatcher<ScanBundle>::finished, this, &MainWindow::scanFinished);
    connect(&m_measureWatcher, &QFutureWatcher<void>::finished, this, &MainWindow::measuringDone);

    QSettings s;
    restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray());
    QTimer::singleShot(0, this, &MainWindow::rescan);
}

MainWindow::~MainWindow()
{
    stopMeasuring();
    m_scanWatcher.waitForFinished();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    QSettings s;
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    s.setValue(QStringLiteral("window/tree"), m_tree->header()->saveState());
    s.setValue(QStringLiteral("window/table"), m_table->horizontalHeader()->saveState());
    stopMeasuring();
    e->accept();
}

void MainWindow::buildUi()
{
    auto *tb = addToolBar(tr("Main"));
    tb->setObjectName(QStringLiteral("main"));
    tb->setMovable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tb->setIconSize(QSize(18, 18));
    m_rescanAct = tb->addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), tr("Rescan"), this, &MainWindow::rescan);
    m_rescanAct->setShortcut(QKeySequence::Refresh);
    m_stopAct = tb->addAction(QIcon::fromTheme(QStringLiteral("process-stop")), tr("Stop measuring"), this,
                              &MainWindow::stopMeasuring);
    m_stopAct->setEnabled(false);
    m_stopAct->setVisible(false); // shown only while sizes are being measured
    m_createPointAct = tb->addAction(QIcon::fromTheme(QStringLiteral("document-save-as")), tr("Create restore point…"),
                                     this, &MainWindow::createRestorePoint);
    m_createPointAct->setEnabled(false);
    m_createPointAct->setToolTip(tr("Save a copy of the selected game's Proton prefix"));
    m_advancedActions << m_createPointAct;
    auto *more = new QToolButton;
    more->setIcon(QIcon::fromTheme(QStringLiteral("application-menu"), QIcon::fromTheme(QStringLiteral("open-menu"))));
    more->setText(tr("More"));
    more->setPopupMode(QToolButton::InstantPopup);
    auto *moreMenu = new QMenu(more);
    m_advancedAct = moreMenu->addAction(QIcon::fromTheme(QStringLiteral("view-more-symbolic"), QIcon::fromTheme(QStringLiteral("view-list-details"))),
                                        tr("Show all tools"));
    m_advancedAct->setCheckable(true);
    connect(m_advancedAct, &QAction::toggled, this, &MainWindow::setAdvanced);
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("edit-clear-all")), tr("Clean up leftovers…"), this,
                        [this] { openCleanup(false); });
    moreMenu->addSeparator();
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("configure")), tr("Settings…"), this, &MainWindow::openSettings);
    QMenu *themeMenu = moreMenu->addMenu(QIcon::fromTheme(QStringLiteral("preferences-desktop-theme"),
                                                          QIcon::fromTheme(QStringLiteral("color-management"))),
                                         tr("Theme"));
    connect(themeMenu, &QMenu::aboutToShow, this, [this, themeMenu] { fillThemeMenu(themeMenu); });
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("preferences-desktop-font")), tr("Font…"), this,
                        &MainWindow::openFontDialog);
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("download")), tr("Ask ProtonDB about all installed games"), this,
                        &MainWindow::fetchProtonDbAll);
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("image-x-generic")), tr("Download missing covers"), this,
                        &MainWindow::downloadCovers);
    moreMenu->addAction(QIcon::fromTheme(QStringLiteral("folder")), tr("Open CAIRN's data folder"), this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(LocalDb::defaultPath()).path()));
    });
    more->setMenu(moreMenu);
    tb->addWidget(more);
    // Filters get a row of their own under the actions.
    addToolBarBreak();
    tb = addToolBar(tr("Filters"));
    m_filterBar = tb;
    tb->setObjectName(QStringLiteral("filters"));
    tb->setMovable(false);

    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search name, AppID or path"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(QIcon::fromTheme(QStringLiteral("edit-find")), QLineEdit::LeadingPosition);
    m_search->setMinimumWidth(260);
    m_search->setMaximumWidth(380);
    tb->addWidget(m_search);
    m_advancedActions << tb->addSeparator();
    m_libraryCombo = new QComboBox;
    m_libraryCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_libraryCombo->setMaximumWidth(360);
    m_advancedActions << tb->addWidget(m_libraryCombo);
    m_fsCombo = new QComboBox;
    m_fsCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_advancedActions << tb->addWidget(m_fsCombo);
    m_modeCombo = new QComboBox;
    m_modeCombo->addItem(tr("Everything"), int(Filter::All));
    m_modeCombo->addItem(tr("Leftovers only"), int(Filter::Leftovers));
    m_modeCombo->addItem(tr("Installed"), int(Filter::Installed));
    m_modeCombo->addItem(tr("Not installed"), int(Filter::NotInstalled));
    m_modeCombo->addItem(tr("Favourite prefixes"), int(Filter::Favourites));
    m_advancedActions << tb->addWidget(m_modeCombo);
    m_platformCombo = new QComboBox;
    m_platformCombo->addItem(tr("All platforms"), int(Filter::AnyPlatform));
    m_platformCombo->addItem(QIcon::fromTheme(QStringLiteral("tux"), QIcon::fromTheme(QStringLiteral("distributor-logo-linux"))),
                             tr("Linux native"), int(Filter::LinuxOnly));
    m_platformCombo->addItem(QIcon::fromTheme(QStringLiteral("wine")), tr("Windows (Proton)"), int(Filter::WindowsOnly));
    m_platformCombo->setToolTip(tr("Native Linux builds or Windows builds that run through Proton"));
    m_platformAct = tb->addWidget(m_platformCombo);
    m_toolsCheck = new QCheckBox(tr("Proton and runtimes"));
    m_toolsCheck->setChecked(true);
    m_advancedActions << tb->addWidget(m_toolsCheck);

    connect(m_search, &QLineEdit::textChanged, this, &MainWindow::applyFilter);
    connect(m_libraryCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_fsCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_toolsCheck, &QCheckBox::toggled, this, &MainWindow::applyFilter);
    connect(m_platformCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);

    m_treeFilter = new MapFilter(this);
    m_treeFilter->setSourceModel(m_models.tree());
    m_tree = new QTreeView;
    m_tree->setModel(m_treeFilter);
    m_tree->setSortingEnabled(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->sortByColumn(MapModels::TName, Qt::AscendingOrder);

    m_gridFilter = new MapFilter(this);
    m_gridFilter->setSourceModel(m_models.table());
    m_gridFilter->setGamesOnly(true);
    m_library = new LibraryView(m_gridFilter);
    connect(m_library, &LibraryView::downloadCoversRequested, this, &MainWindow::downloadCovers);

    m_tableFilter = new MapFilter(this);
    m_tableFilter->setSourceModel(m_models.table());
    m_table = new QTableView;
    m_table->setModel(m_tableFilter);
    m_table->setSortingEnabled(true);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setAlternatingRowColors(true);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 8);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->sortByColumn(MapModels::CTotal, Qt::DescendingOrder);

    m_problems = new QTableWidget(0, 4);
    m_problems->setHorizontalHeaderLabels({tr("Severity"), tr("Kind"), tr("Message"), tr("Path")});
    m_problems->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_problems->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_problems->setSortingEnabled(true);
    m_problems->setWordWrap(false);
    m_problems->verticalHeader()->hide();
    m_problems->horizontalHeader()->setStretchLastSection(true);
    m_problems->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_problems->setContextMenuPolicy(Qt::ActionsContextMenu);
    // Dismissing takes a problem off the list for good (it stays away after a rescan); it can be brought back.
    m_dismiss = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Dismiss"));
    m_dismiss->setToolTip(tr("Takes the selected problems off the list, also after a rescan. Nothing on disk changes."));
    m_dismiss->setEnabled(false);
    m_undismiss = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-undo")), QString());
    m_undismiss->setToolTip(tr("Puts every dismissed problem back on the list."));
    m_problemsNote = new QLabel;
    m_problemsNote->setWordWrap(true);
    m_problemsNote->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *dismissAction = new QAction(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Dismiss"), m_problems);
    dismissAction->setShortcut(QKeySequence::Delete);
    dismissAction->setShortcutContext(Qt::WidgetShortcut);
    m_problems->addAction(dismissAction);
    connect(dismissAction, &QAction::triggered, this, &MainWindow::dismissProblems);
    connect(m_dismiss, &QPushButton::clicked, this, &MainWindow::dismissProblems);
    connect(m_problems, &QTableWidget::itemSelectionChanged, this,
            [this] { m_dismiss->setEnabled(!m_problems->selectionModel()->selectedRows().isEmpty()); });
    connect(m_undismiss, &QPushButton::clicked, this, [this] {
        m_db.clearDismissedProblems();
        fillProblems();
    });
    m_problemsPage = new QWidget;
    {
        auto *v = new QVBoxLayout(m_problemsPage);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(4);
        auto *bar = new QHBoxLayout;
        bar->setContentsMargins(6, 4, 6, 0);
        bar->addWidget(m_problemsNote, 1);
        bar->addWidget(m_undismiss);
        bar->addWidget(m_dismiss);
        v->addLayout(bar);
        v->addWidget(m_problems, 1);
    }

    m_overview = new OverviewPanel;
    connect(m_overview, &OverviewPanel::cleanUpSafe, this, [this] { openCleanup(true); });
    connect(m_overview, &OverviewPanel::cleanUpReview, this, [this] { openCleanup(false); });
    connect(m_overview, &OverviewPanel::backUpAllSaves, this, [this] { m_saves->backUpAll(false); updateOverview(); });
    connect(m_telemetry, &TelemetryPanel::lookUpNames, this, [this](const QList<quint32> &ids) { lookUpNames(ids); });
    connect(m_overview, &OverviewPanel::status, this, [this](const QString &m) { statusBar()->showMessage(m, 8000); });
    connect(m_overview, &OverviewPanel::openSaves, this, [this] { m_tabs->setCurrentWidget(m_saves); });
    connect(m_overview, &OverviewPanel::changeProton, this, &MainWindow::changeProton);
    connect(m_overview, &OverviewPanel::showLibraryMap, this, [this] {
        m_advancedAct->setChecked(true);
        m_tabs->setCurrentWidget(m_tree);
    });
    connect(m_overview, &OverviewPanel::showAllTools, this, [this] { m_advancedAct->setChecked(true); });
    m_restore = new RestorePanel(&m_db);
    m_telemetry = new TelemetryPanel;
    m_play = new PlayPanel(&m_db);
    m_play->setProtonPath([this](quint32 appid) {
        if (m_result)
            for (const AppEntry &a : m_result->apps)
                if (a.appid == appid)
                    if (const ProtonInfo *p = protonFor(a))
                        if (const CompatTool *t = p->tool(p->choiceFor(appid).name))
                            return t->path;
        return QString();
    });
    m_recent = new RecentStrip;
    m_gameLogs = new GameLogsPanel;
    auto toStatus = [this](const QString &m) { statusBar()->showMessage(m, 8000); };
    connect(m_play, &PlayPanel::status, this, toStatus);
    connect(m_recent, &RecentStrip::picked, this, &MainWindow::pickInLibrary);
    connect(m_gameLogs, &GameLogsPanel::status, this, toStatus);
    connect(m_play, &PlayPanel::openSaves, this, [this](quint32 appid) {
        m_saves->showApp(appid);
        m_tabs->setCurrentWidget(m_saves);
    });
    connect(m_play, &PlayPanel::openLogs, this, [this](quint32 appid) {
        m_gameLogs->showApp(appid);
        m_tabs->setCurrentWidget(m_gameLogs);
    });
    connect(m_play, &PlayPanel::openTelemetry, this, [this](quint32 appid) {
        m_telemetry->showApp(appid);
        m_tabs->setCurrentWidget(m_telemetry);
    });
    m_variants = new VariantsPanel(&m_db);
    m_saves = new SavesPanel(&m_db);
    connect(m_saves, &SavesPanel::status, this, [this](const QString &s) {
        statusBar()->showMessage(s, 10000);
        updateOverview(); // backups changed: the saves card counts them
        updateGameButtons();
    });
    connect(m_variants, &VariantsPanel::gameFilesChanged, this, &MainWindow::rescan);
    connect(m_restore, &RestorePanel::prefixChanged, this, &MainWindow::rescan);

    m_tabs = new QTabWidget;
    m_tabs->setDocumentMode(true);
    m_tabs->addTab(m_overview, QIcon::fromTheme(QStringLiteral("go-home")), tr("Overview"));
    // The Library tab: the games played last, then every game.
    m_libraryPage = new QWidget;
    {
        auto *lv = new QVBoxLayout(m_libraryPage);
        lv->setContentsMargins(0, 0, 0, 0);
        lv->setSpacing(0);
        auto *strip = new QWidget;
        auto *sl = new QVBoxLayout(strip);
        sl->setContentsMargins(12, 10, 12, 0);
        sl->addWidget(m_recent);
        lv->addWidget(strip);
        lv->addWidget(m_library, 1);
    }
    m_tabs->addTab(m_libraryPage, QIcon::fromTheme(QStringLiteral("view-list-icons"), QIcon::fromTheme(QStringLiteral("applications-games"))), tr("Library"));
    m_tabs->addTab(m_saves, QIcon::fromTheme(QStringLiteral("document-save-all"), QIcon::fromTheme(QStringLiteral("document-save"))), tr("Saves"));
    m_tabs->addTab(m_tree, QIcon::fromTheme(QStringLiteral("folder-tree"), QIcon::fromTheme(QStringLiteral("view-list-tree"))), tr("Map"));
    m_tabs->addTab(m_table, QIcon::fromTheme(QStringLiteral("view-list-details")), tr("Table"));
    m_tabs->addTab(m_restore, QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore points"));
    m_tabs->addTab(m_variants, QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Game variants"));
    m_tabs->addTab(m_telemetry, QIcon::fromTheme(QStringLiteral("office-chart-line"), QIcon::fromTheme(QStringLiteral("utilities-system-monitor"))), tr("Telemetry"));
    m_tabs->addTab(m_gameLogs, QIcon::fromTheme(QStringLiteral("text-x-log"), QIcon::fromTheme(QStringLiteral("text-plain"))), tr("Game logs"));
    m_tabs->addTab(m_problemsPage, QIcon::fromTheme(QStringLiteral("dialog-warning")), tr("Problems"));
    m_tabs->addTab(m_restore->logWidget(), QIcon::fromTheme(QStringLiteral("view-history"), QIcon::fromTheme(QStringLiteral("document-open-recent"))), tr("History"));
    m_advancedTabs = {m_tree, m_table, m_restore, m_variants, m_problemsPage, m_restore->logWidget()};
    // The tabs' own bar gives way to the page list on the left.
    m_tabs->tabBar()->hide();
    m_pageHelp = {{m_saves, SavesPanel::helpText()},
                  {m_restore, RestorePanel::helpText()},
                  {m_variants, VariantsPanel::helpText()},
                  {m_gameLogs, GameLogsPanel::helpText()}};
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int i) {
        syncNav();
        updateChrome();
        if (m_tabs->widget(i) == m_restore->logWidget() || m_tabs->widget(i) == m_restore || m_tabs->widget(i) == m_saves)
            m_restore->refresh(); // other panels write to the log too
    });
    updateChrome();

    m_table->horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table->horizontalHeader(), &QWidget::customContextMenuRequested, this, &MainWindow::columnMenu);
    m_table->horizontalHeader()->setToolTip(tr("Right-click to choose columns"));
    connect(m_library->view()->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &cur) { showDetails(cur); });
    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_library->view()), static_cast<QAbstractItemView *>(m_tree),
                                 static_cast<QAbstractItemView *>(m_table)}) {
        v->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(v, &QWidget::customContextMenuRequested, this, [this, v](const QPoint &pos) { contextMenu(v, pos); });
    }

    m_details = new QTextBrowser;
    m_details->setOpenLinks(false);
    connect(m_details, &QTextBrowser::anchorClicked, this, &MainWindow::detailsLink);
    // The usual things to do with the selected game, one click each.
    auto button = [](const QString &icon, const QString &text) {
        auto *b = new QPushButton(QIcon::fromTheme(icon), text);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        return b;
    };
    m_bSaves = button(QStringLiteral("document-save"), tr("Back up saves"));
    m_bRestoreSaves = button(QStringLiteral("document-revert"), tr("Restore latest saves"));
    m_bAuto = new QCheckBox(tr("Back up saves when the game closes"));
    m_bPoint = button(QStringLiteral("document-save-as"), tr("Prefix restore point"));
    m_bProton = button(QStringLiteral("run-build-configure"), tr("Proton version…"));
    m_bPrefix = button(QStringLiteral("drive-harddisk"), tr("Browse C:\\"));
    m_bSteam = button(QStringLiteral("applications-games"), tr("Show in Steam"));
    m_bOpen = button(QStringLiteral("document-open-folder"), tr("Open folder"));
    m_bCopy = button(QStringLiteral("edit-copy"), tr("Copy path"));
    m_bMove = button(QStringLiteral("go-jump"), tr("Move to another disk…"));
    m_bMove->setToolTip(tr("Moves the game to another Steam library together with its Proton prefix (saves, settings), "
                           "shader cache and workshop content, which Steam's own move leaves behind"));
    auto *btns = new QGridLayout;
    btns->addWidget(m_bSaves, 0, 0);
    btns->addWidget(m_bRestoreSaves, 0, 1);
    btns->addWidget(m_bAuto, 1, 0, 1, 2);
    btns->addWidget(m_bPoint, 2, 0);
    btns->addWidget(m_bProton, 2, 1);
    btns->addWidget(m_bPrefix, 3, 0);
    btns->addWidget(m_bSteam, 3, 1);
    btns->addWidget(m_bOpen, 4, 0);
    btns->addWidget(m_bCopy, 4, 1);
    btns->addWidget(m_bMove, 5, 0, 1, 2);
    auto currentId = [this]() -> quint32 {
        return m_result && m_curApp >= 0 && m_curApp < m_result->apps.size() ? m_result->apps[m_curApp].appid : 0;
    };
    connect(m_bSaves, &QPushButton::clicked, this, [this, currentId] { m_saves->quickBackup(currentId()); updateGameButtons(); });
    connect(m_bRestoreSaves, &QPushButton::clicked, this, [this, currentId] { m_saves->restoreLatest(currentId()); });
    connect(m_bAuto, &QCheckBox::toggled, this, [this, currentId](bool on) { m_saves->setAuto(currentId(), on); });
    connect(m_bPoint, &QPushButton::clicked, this, &MainWindow::createRestorePoint);
    connect(m_bProton, &QPushButton::clicked, this, [this] { changeProton(m_curApp); });
    connect(m_bPrefix, &QPushButton::clicked, this, [this] {
        if (!m_result || m_curApp < 0)
            return;
        const AppEntry &a = m_result->apps[m_curApp];
        for (const DataItem &d : a.items)
            if (d.kind == ItemKind::Prefix && d.leftover == Leftover::None && d.exists)
                browsePrefix(d.path, a.appid, a.name);
    });
    connect(m_bSteam, &QPushButton::clicked, this, [currentId] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("steam://nav/games/details/%1").arg(currentId())));
    });
    connect(m_bMove, &QPushButton::clicked, this, [this] { moveToLibrary(m_curApp); });
    connect(m_bOpen, &QPushButton::clicked, this, &MainWindow::openSelected);
    connect(m_bCopy, &QPushButton::clicked, this, &MainWindow::copySelected);
    auto *manage = new QWidget;
    auto *ml = new QVBoxLayout(manage);
    ml->setContentsMargins(0, 0, 0, 0);
    ml->addWidget(m_details, 1);
    ml->addLayout(btns);
    // Play | Manage over the side panel, for a game that can be played.
    m_sideNav = new QWidget;
    m_sideNav->setObjectName(QStringLiteral("sideNav"));
    auto *nl = new QHBoxLayout(m_sideNav);
    nl->setContentsMargins(6, 0, 6, 0);
    nl->setSpacing(0);
    m_sidePages = new QButtonGroup(this);
    int page = 0;
    for (const QString &name : {tr("Play"), tr("Manage")}) {
        auto *b = new QToolButton;
        b->setText(name);
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_sidePages->addButton(b, page++);
        nl->addWidget(b);
    }
    m_sideStack = new QStackedWidget;
    auto *playScroll = new QScrollArea; // launch options make the page long on small screens
    playScroll->setWidget(m_play);
    playScroll->setWidgetResizable(true);
    playScroll->setFrameShape(QFrame::NoFrame);
    playScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sideStack->addWidget(playScroll);
    m_sideStack->addWidget(manage);
    connect(m_sidePages, &QButtonGroup::idClicked, this, [this](int id) {
        QSettings().setValue(QStringLiteral("side/page"), id);
        setSidePage(id);
    });
    auto *detailBox = new QWidget;
    m_detailBox = detailBox;
    auto *dl = new QVBoxLayout(detailBox);
    dl->setContentsMargins(0, 0, 0, 0);
    dl->setSpacing(0);
    dl->addWidget(m_sideNav);
    dl->addWidget(m_sideStack, 1);
    m_sideNav->hide();
    m_sideStack->setCurrentIndex(1);

    // Details on the right, like a game library's side panel.
    // The page: a title with its help, then the page itself.
    auto *pageBox = new QWidget;
    {
        auto *pl = new QVBoxLayout(pageBox);
        pl->setContentsMargins(0, 0, 0, 0);
        pl->setSpacing(0);
        auto *head = new QHBoxLayout;
        head->setContentsMargins(14, 10, 10, 2);
        m_pageTitle = new QLabel;
        Theme::heading(m_pageTitle, 1);
        m_help = new QToolButton;
        m_help->setText(QStringLiteral("?"));
        m_help->setFixedSize(26, 26);
        m_help->setObjectName(QStringLiteral("pageHelp"));
        m_help->setCursor(Qt::PointingHandCursor);
        m_help->setToolTip(tr("What is this page for?"));
        connect(m_help, &QToolButton::clicked, this, [this] {
            const QString text = m_pageHelp.value(m_tabs->currentWidget());
            if (!text.isEmpty())
                QWhatsThis::showText(m_help->mapToGlobal(QPoint(0, m_help->height())),
                                     QStringLiteral("<p>%1</p>").arg(text), m_help);
        });
        head->addWidget(m_pageTitle, 1);
        head->addWidget(m_help);
        pl->addLayout(head);
        pl->addWidget(m_tabs, 1);
    }
    m_nav = new QListWidget;
    m_nav->setObjectName(QStringLiteral("nav"));
    m_nav->setFrameShape(QFrame::NoFrame);
    m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_nav->setTextElideMode(Qt::ElideRight);
    m_nav->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_navSync)
            return;
        // Switched after the list's own signal is done: switching may rebuild the list.
        if (const QListWidgetItem *it = m_nav->item(row); it && it->data(Qt::UserRole).isValid())
            QMetaObject::invokeMethod(this, [this, tab = it->data(Qt::UserRole).toInt()] { m_tabs->setCurrentIndex(tab); },
                                      Qt::QueuedConnection);
    });

    auto *split = new QSplitter(Qt::Horizontal);
    split->setObjectName(QStringLiteral("mainSplit"));
    split->addWidget(pageBox);
    split->addWidget(detailBox);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    detailBox->setMinimumWidth(320);
    split->setSizes({1100, 400});
    m_details->document()->setDocumentMargin(10);
    updateChrome();
    fontChanged();
    m_details->setFrameShape(QFrame::NoFrame);
    auto *central = new QWidget;
    auto *cl = new QHBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(0);
    cl->addWidget(m_nav);
    cl->addWidget(split, 1);
    setCentralWidget(central);
    styleNav();
    split->restoreState(QSettings().value(QStringLiteral("window/split")).toByteArray());
    connect(split, &QSplitter::splitterMoved, this, [split] {
        QSettings().setValue(QStringLiteral("window/split"), split->saveState());
    });

    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &cur) { showDetails(cur); });
    connect(m_table->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &cur) { showDetails(cur); });
    connect(m_problems, &QTableWidget::currentCellChanged, this, [this](int r) {
        const QTableWidgetItem *p = r >= 0 ? m_problems->item(r, 3) : nullptr;
        m_selectedPath = p ? p->text() : QString();
        const QTableWidgetItem *msg = r >= 0 ? m_problems->item(r, 2) : nullptr;
        m_details->setHtml(msg ? QStringLiteral("<p>%1</p><p><code>%2</code></p>").arg(esc(msg->text()), esc(m_selectedPath))
                               : QString());
    });

    m_summary = new QLabel;
    // A long summary is cut at the window's edge, never widens the window; the whole text is in the tooltip.
    m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_summary->setMinimumWidth(0);
    m_progress = new QProgressBar;
    m_progress->setMinimumWidth(200);
    m_progress->setMaximumWidth(260);
    m_progress->setTextVisible(true);
    m_progress->hide();
    statusBar()->addWidget(m_summary, 1);
    statusBar()->addPermanentWidget(m_progress);
    resize(1280, 820);

    QSettings s;
    m_tree->header()->restoreState(s.value(QStringLiteral("window/tree")).toByteArray());
    m_table->horizontalHeader()->restoreState(s.value(QStringLiteral("window/table")).toByteArray());
    setAdvanced(s.value(QStringLiteral("ui/advanced"), false).toBool());
    updateGameButtons();
}

void MainWindow::rescan()
{
    if (m_scanWatcher.isRunning())
        return;
    stopMeasuring();
    m_rescanAct->setEnabled(false);
    m_summary->setText(tr("Reading Steam's files…"));
    ScanOptions opt;
    opt.extraRoots = m_extraRoots;
    m_scanWatcher.setFuture(QtConcurrent::run([opt] {
        ScanBundle b;
        b.scan = scanSteam(opt);
        for (const SteamRoot &root : b.scan.roots)
            b.proton << readProtonInfo(b.scan, root);
        b.playtime = readPlaytime(b.scan.roots);
        pruneRecordings(frameLogFolder(), metricsLogFolder(), recordingKeepDays()); // the days the user keeps them
        b.sessions = readGameSessions(frameLogFolder(), metricsLogFolder());
        b.gameLogs = findGameLogs(b.scan, QDir::homePath());
        matchSessions(b.sessions, b.scan);
        // Exact save locations, when the user has downloaded them.
        if (QFileInfo::exists(SaveManifest::defaultPath())) {
            auto m = std::make_shared<SaveManifest>();
            if (m->load(SaveManifest::defaultPath()))
                b.manifest = m;
        }
        // Which games have save folders: for the overview's save card.
        for (const AppEntry &a : b.scan.apps) {
            if ((a.kind != AppKind::Game && a.kind != AppKind::Shortcut) || a.status == AppStatus::Unmanaged)
                continue;
            SaveGame g;
            g.key = steamSaveKey(a.appid);
            g.name = a.name;
            g.appid = a.appid;
            g.installDir = a.installDir;
            g.hasLinuxBuild = a.oslist.contains(QLatin1String("linux"));
            for (const DataItem &d : a.items)
                if (d.kind == ItemKind::Prefix && d.exists && (g.prefix.isEmpty() || d.leftover == Leftover::None))
                    g.prefix = d.path;
            if (a.status != AppStatus::Installed && g.prefix.isEmpty())
                continue;
            SaveContext ctx;
            ctx.roots = b.scan.roots;
            ctx.home = QDir::homePath();
            ctx.manifest = b.manifest.get();
            for (const DataItem &d : a.items)
                if (d.kind == ItemKind::Install && d.leftover == Leftover::None)
                    ctx.installPath = d.path;
            for (const SaveSource &s : discoverSaveSources(g, ctx))
                if (s.enabled) {
                    b.gamesWithSaves << g.key;
                    break;
                }
        }
        return b;
    }));
}

void MainWindow::scanFinished()
{
    m_rescanAct->setEnabled(true);
    m_library->setData(nullptr, nullptr);
    m_gridFilter->setScan(nullptr);
    m_models.build(nullptr);
    m_restore->setScan(nullptr);
    m_variants->setScan(nullptr);
    m_saves->setScan(nullptr);
    m_telemetry->setData(nullptr, {}, {});
    m_play->setData(nullptr, {}, {}, {});
    m_gameLogs->setScan(nullptr, {});
    m_curApp = m_curItem = -1;
    ScanBundle b = m_scanWatcher.result();
    m_result = std::make_unique<ScanResult>(std::move(b.scan));
    m_proton = b.proton;
    // Names looked up on Steam's store earlier, for apps Steam's files no longer name.
    QSet<quint32> gone;
    const QHash<quint32, QString> stored = m_db.appNames();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        if (it->isEmpty())
            gone.insert(it.key());
        else if (m_result->appNames.value(it.key()).isEmpty())
            m_result->appNames.insert(it.key(), it.value());
    }
    m_gamesWithSaves = b.gamesWithSaves;
    computeExtras();
    m_telemetry->setPlatforms(m_extras.platform);
    m_telemetry->setGone(gone);
    m_telemetry->setData(m_result.get(), b.playtime, b.sessions);
    const QList<WatchGame> watchGames = saveGamesFrom(*m_result, m_db);
    m_telemetry->setWatchGames(watchGames); // games added by hand get monitored too
    {
        QHash<quint32, QString> names = m_result->appNames;
        for (const AppEntry &a : m_result->apps)
            if (!a.name.isEmpty())
                names.insert(a.appid, a.name);
        m_telemetry->setNames(names);
    }
    m_play->setData(m_result.get(), m_extras.platform, b.playtime, b.sessions);
    m_recent->setGames(m_result->roots, m_play->recent(4));
    m_gameLogs->setScan(m_result.get(), b.gameLogs);
    addSideProblems();
    m_treeFilter->setScan(m_result.get(), &m_extras);
    m_tableFilter->setScan(m_result.get(), &m_extras);
    m_gridFilter->setScan(m_result.get(), &m_extras);
    m_models.build(m_result.get(), &m_extras);
    m_restore->setScan(m_result.get());
    m_variants->setScan(m_result.get());
    m_saves->setScan(m_result.get(), b.manifest);
    updateOverview();
    updateGameButtons();
    QTimer::singleShot(0, this, &MainWindow::offerToFinishMoves);
    if (!m_startupBackupDone) {
        m_startupBackupDone = true;
        if (QSettings().value(QStringLiteral("saves/onStart"), false).toBool())
            m_saves->backUpAll(true); // in the background; one line in the status bar when done
    }
    m_gridFilter->invalidate();
    m_library->setData(m_result.get(), &m_extras);
    updateActions();
    fillFilterCombos();
    fillProblems();
    applyFilter();
    m_tree->expandToDepth(1);
    for (int c = 0; c < MapModels::TPath; ++c)
        m_tree->resizeColumnToContents(c);
    m_table->resizeColumnsToContents();
    fitSizeColumns();
    m_details->setHtml(tr("<p>Select a game or folder to see where it lives.</p>"));
    updateSummary();
    startMeasuring();
}

void MainWindow::startMeasuring()
{
    struct Job {
        int app, item;
        QString path;
    };
    QList<Job> jobs;
    for (int a = 0; a < m_result->apps.size(); ++a)
        for (int i = 0; i < m_result->apps[a].items.size(); ++i)
            if (m_result->apps[a].items[i].exists)
                jobs.append({a, i, m_result->apps[a].items[i].path});
    // Small folders first: prefixes and caches show up at once, big installs last.
    std::stable_sort(jobs.begin(), jobs.end(), [this](const Job &x, const Job &y) {
        auto rank = [this](const Job &j) { return m_result->apps[j.app].items[j.item].kind == ItemKind::Install ? 1 : 0; };
        return rank(x) < rank(y);
    });
    m_measureTotal = int(jobs.size());
    m_measureDone = 0;
    if (jobs.isEmpty())
        return;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_progress->setRange(0, m_measureTotal);
    m_progress->setValue(0);
    m_progress->setFormat(tr("Measuring %v/%m"));
    m_progress->show();
    m_stopAct->setEnabled(true);
    m_stopAct->setVisible(true);
    m_totalsTimer->start();
    auto cancel = m_cancel;
    QPointer<MainWindow> self(this);
    m_measureWatcher.setFuture(QtConcurrent::run([jobs, cancel, self] {
        for (const Job &j : jobs) {
            if (cancel->load())
                return;
            const DirSize s = measureDirectory(j.path, cancel.get());
            QMetaObject::invokeMethod(
                qApp, [self, j, s, cancel] {
                    if (self && !cancel->load())
                        self->applyMeasurement(j.app, j.item, s);
                },
                Qt::QueuedConnection);
        }
    }));
}

void MainWindow::stopMeasuring()
{
    if (m_cancel)
        m_cancel->store(true);
    m_measureWatcher.waitForFinished();
}

void MainWindow::applyMeasurement(int app, int item, const DirSize &s)
{
    if (!m_result || app >= m_result->apps.size() || item >= m_result->apps[app].items.size())
        return;
    DataItem &d = m_result->apps[app].items[item];
    d.bytes = s.allocated;
    d.apparentBytes = s.apparent;
    d.files = qMax<qint64>(0, s.files - 1);
    d.sizePartial = s.partial();
    QStringList notes;
    if (s.unreadable)
        notes << tr("%n entries could not be read", nullptr, int(s.unreadable));
    if (s.otherMounts)
        notes << tr("%n folder(s) on another filesystem not counted", nullptr, int(s.otherMounts));
    d.sizeNote = notes.join(QStringLiteral("; "));
    if (s.unreadable) {
        m_result->problems.append({Problem::Warning, tr("Size incomplete"),
                                   tr("Size is incomplete: %1.").arg(d.sizeNote), d.path, m_result->apps[app].appid, QStringLiteral("size-incomplete")});
        fillProblems();
    }
    m_models.itemMeasured(app, item);
    m_progress->setValue(++m_measureDone);
}

void MainWindow::measuringDone()
{
    m_totalsTimer->stop();
    m_stopAct->setEnabled(false);
    m_stopAct->setVisible(false);
    m_progress->hide();
    // Queued results may still be in flight; refresh once they have landed.
    QTimer::singleShot(0, this, [this] {
        m_models.refreshTotals();
        updateSummary();
        if (m_tableFilter)
            m_tableFilter->invalidate();
        fitSizeColumns();
        updateOverview(); // leftover sizes are known now
    });
}

void MainWindow::fillFilterCombos()
{
    const QSignalBlocker b1(m_libraryCombo), b2(m_fsCombo);
    const int oldLib = m_libraryCombo->currentData().isValid() ? m_libraryCombo->currentData().toInt() : -1;
    const QString oldFs = m_fsCombo->currentData().toString();
    m_libraryCombo->clear();
    m_libraryCombo->addItem(tr("All libraries"), -1);
    QStringList fs;
    for (int i = 0; i < m_result->libraries.size(); ++i) {
        const Library &l = m_result->libraries[i];
        if (!l.available)
            continue;
        m_libraryCombo->addItem(QIcon::fromTheme(QStringLiteral("folder")), l.path, i);
        if (!fs.contains(l.mount.fsType))
            fs << l.mount.fsType;
    }
    m_fsCombo->clear();
    m_fsCombo->addItem(tr("All filesystems"), QString());
    for (const QString &f : fs)
        m_fsCombo->addItem(f, f);
    m_libraryCombo->setCurrentIndex(qMax(0, m_libraryCombo->findData(oldLib)));
    m_fsCombo->setCurrentIndex(qMax(0, m_fsCombo->findData(oldFs)));
}

void MainWindow::fillProblems()
{
    const QSet<QString> dismissed = m_db.dismissedProblems();
    QList<const Problem *> shown;
    int hidden = 0;
    for (const Problem &p : m_result->problems) {
        if (dismissed.contains(problemKey(p)))
            ++hidden;
        else
            shown << &p;
    }
    m_problems->setSortingEnabled(false);
    m_problems->clearSelection(); // rows move up: a kept selection would point at other problems
    m_problems->clearContents();
    m_problems->setRowCount(int(shown.size()));
    for (int i = 0; i < shown.size(); ++i) {
        const Problem &p = *shown[i];
        static const QHash<int, QString> icons{{Problem::Info, QStringLiteral("dialog-information")},
                                               {Problem::Warning, QStringLiteral("dialog-warning")},
                                               {Problem::Error, QStringLiteral("dialog-error")}};
        auto *sev = new QTableWidgetItem(QIcon::fromTheme(icons.value(p.severity)), severityText(p.severity));
        sev->setData(Qt::UserRole, int(p.severity));
        sev->setData(Qt::UserRole + 1, problemKey(p));
        m_problems->setItem(i, 0, sev);
        m_problems->setItem(i, 1, new QTableWidgetItem(p.category));
        auto *msg = new QTableWidgetItem(p.message);
        msg->setToolTip(p.message);
        m_problems->setItem(i, 2, msg);
        m_problems->setItem(i, 3, new QTableWidgetItem(p.path));
    }
    m_problems->setSortingEnabled(true);
    m_problems->resizeColumnsToContents();
    m_problems->setColumnWidth(2, qMin(m_problems->columnWidth(2), 640));
    m_dismiss->setEnabled(!m_problems->selectionModel()->selectedRows().isEmpty());
    m_undismiss->setText(tr("Bring back dismissed (%1)").arg(hidden));
    m_undismiss->setVisible(hidden > 0);
    m_problemsNote->setText(shown.isEmpty() ? tr("Nothing to look at.")
                                            : tr("Select problems and press Dismiss (or Delete) to take them off the list."));
    int warnings = 0;
    for (const Problem *p : std::as_const(shown))
        warnings += p->severity != Problem::Info;
    m_tabs->setTabText(m_tabs->indexOf(m_problemsPage), warnings ? tr("Problems (%1 · %2 need attention)").arg(shown.size()).arg(warnings)
                                   : tr("Problems (%1)").arg(shown.size()));
    syncNav();
}

void MainWindow::dismissProblems()
{
    QStringList keys, lines;
    for (const QModelIndex &row : m_problems->selectionModel()->selectedRows()) {
        const QTableWidgetItem *sev = m_problems->item(row.row(), 0);
        const QTableWidgetItem *msg = m_problems->item(row.row(), 2);
        if (!sev)
            continue;
        keys << sev->data(Qt::UserRole + 1).toString();
        if (msg)
            lines << msg->text();
    }
    if (keys.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("Dismiss problems"),
                    tr("Take %n problem(s) off the list? They stay away after a rescan until you bring them back; "
                       "nothing on disk changes.", nullptr, int(keys.size())),
                    QMessageBox::Cancel, this);
    QPushButton *yes = box.addButton(tr("Dismiss"), QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.setDetailedText(lines.join(QLatin1Char('\n')));
    box.exec();
    if (box.clickedButton() != yes)
        return;
    if (!m_db.dismissProblems(keys)) {
        QMessageBox::warning(this, tr("Dismiss problems"), tr("Could not remember them: %1").arg(m_db.error()));
        return;
    }
    fillProblems();
}

void MainWindow::applyFilter()
{
    Filter f;
    f.text = m_search->text().trimmed();
    f.library = m_libraryCombo->currentData().isValid() ? m_libraryCombo->currentData().toInt() : -1;
    f.fsType = m_fsCombo->currentData().toString();
    f.mode = Filter::Mode(m_modeCombo->currentData().toInt());
    f.showTools = m_toolsCheck->isChecked();
    m_treeFilter->setFilter(f);
    m_tableFilter->setFilter(f);
    f.platform = Filter::PlatformFilter(m_platformCombo->currentData().toInt()); // the Library tab only
    m_gridFilter->setFilter(f);
    m_library->updateCount();
    if (m_treeFilter->active())
        m_tree->expandAll();
    else
        m_tree->expandToDepth(1);
}

void MainWindow::updateSummary()
{
    if (!m_result)
        return;
    int unavailable = 0;
    for (const Library &l : m_result->libraries)
        unavailable += !l.available;
    int installed = 0;
    qint64 total = 0, leftovers = 0;
    for (const AppEntry &a : m_result->apps) {
        installed += a.status == AppStatus::Installed && a.kind == AppKind::Game;
        for (const DataItem &d : a.items) {
            if (d.bytes < 0)
                continue;
            total += d.bytes;
            if (d.leftover != Leftover::None)
                leftovers += d.bytes;
        }
    }
    if (!m_advancedAct->isChecked()) {
        // The simple view: what most people want to know, in a few words.
        QString shortText = tr("%n game(s) installed", nullptr, installed) + tr(" · %1 on disk").arg(formatBytes(total));
        if (leftovers > 0)
            shortText += tr(" · %1 left behind").arg(formatBytes(leftovers));
        shortText += tr(" · scanned %1").arg(QLocale().toString(m_result->finished.time(), QLocale::ShortFormat));
        m_summary->setText(shortText);
        m_summary->setToolTip(shortText);
        return;
    }
    QString s = tr("%n library(ies)", nullptr, int(m_result->libraries.size()));
    if (unavailable)
        s += tr(" (%1 unavailable)").arg(unavailable);
    s += tr(" · %n installed game(s)", nullptr, installed);
    int nativeCount = 0, protonCount = 0;
    for (auto it = m_extras.platform.constBegin(); it != m_extras.platform.constEnd(); ++it) {
        nativeCount += it.value() == Platform::Linux;
        protonCount += it.value() == Platform::Windows || it.value() == Platform::WindowsByChoice;
    }
    if (nativeCount || protonCount)
        s += tr(" (%1 Linux native, %2 through Proton)").arg(nativeCount).arg(protonCount);
    s += tr(" · %1 measured").arg(formatBytes(total));
    s += tr(" · leftovers %1").arg(formatBytes(leftovers));
    s += tr(" · scanned %1").arg(QLocale().toString(m_result->finished.time(), QLocale::ShortFormat));
    m_summary->setText(s);
    m_summary->setToolTip(s);
}

void MainWindow::showDetails(const QModelIndex &proxyIndex)
{
    m_lastDetails = proxyIndex;
    m_selectedPath.clear();
    m_curApp = proxyIndex.isValid() ? proxyIndex.data(Role::App).toInt() : -1;
    m_curItem = proxyIndex.isValid() ? proxyIndex.data(Role::Item).toInt() : -1;
    updateActions();
    // A game that can be played gets the Play page too.
    {
        const bool game = m_result && m_curApp >= 0 && m_curApp < m_result->apps.size()
            && PlayPanel::playable(m_result->apps[m_curApp]) && NodeType(proxyIndex.data(Role::Node).toInt()) == NodeType::App;
        m_play->showApp(game ? m_result->apps[m_curApp].appid : 0);
        m_sideNav->setVisible(game);
        const bool inLibrary = m_tabs->currentWidget() == m_libraryPage;
        setSidePage(game && inLibrary ? QSettings().value(QStringLiteral("side/page"), 0).toInt() : 1);
    }
    if (!m_result || !proxyIndex.isValid()) {
        m_details->clear();
        return;
    }
    const auto type = NodeType(proxyIndex.data(Role::Node).toInt());
    const int app = proxyIndex.data(Role::App).toInt();
    const int item = proxyIndex.data(Role::Item).toInt();
    const int lib = proxyIndex.data(Role::Library).toInt();
    QString html;

    if (type == NodeType::Device) {
        const QModelIndex first = proxyIndex.model()->index(0, 0, proxyIndex);
        const int l = first.data(Role::Library).toInt();
        if (l >= 0 && m_result->libraries[l].available) {
            const Mount &m = m_result->libraries[l].mount;
            m_selectedPath = m.mountPoint;
            html = QStringLiteral("<h3>%1</h3><table>").arg(esc(m.source)) + row(tr("Filesystem"), esc(m.fsType))
                + row(tr("Mounted at"), esc(m.mountPoint)) + row(tr("Mount options"), esc(m.options))
                + row(tr("Reflink copies (0.2)"), m.supportsReflink() ? tr("possible on this filesystem") : tr("no — plain copies only"))
                + QStringLiteral("</table>");
        } else {
            html = tr("<h3>Unavailable libraries</h3><p>Steam still lists these folders, but they cannot be read "
                      "now. Usually a disk that is not mounted, or a library removed by hand.</p>");
        }
    } else if (type == NodeType::Library && lib >= 0) {
        const Library &l = m_result->libraries[lib];
        m_selectedPath = l.path;
        html = QStringLiteral("<h3>%1</h3><table>").arg(esc(l.path));
        if (l.resolved != l.path)
            html += row(tr("Real path"), esc(l.resolved));
        html += row(tr("Listed by"), esc(l.steamRoot));
        if (!l.available) {
            html += row(tr("Status"), tr("<b>unavailable</b>: %1").arg(esc(l.unavailableReason)));
        } else {
            html += row(tr("Filesystem"), esc(l.mount.describe())) + row(tr("Mounted at"), esc(l.mount.mountPoint));
            if (l.space.total >= 0)
                html += row(tr("Free space"), tr("%1 of %2").arg(formatBytes(l.space.available), formatBytes(l.space.total)));
        }
        html += row(tr("Apps Steam lists here"), QString::number(l.listedApps.size()));
        html += QStringLiteral("</table>");
        if (!l.available && !l.listedApps.isEmpty()) {
            QStringList ids;
            for (quint32 a : l.listedApps)
                ids << QString::number(a);
            html += QStringLiteral("<p><small>%1</small></p>").arg(esc(ids.join(QStringLiteral(", "))));
        }
    } else if (app >= 0 && app < m_result->apps.size()) {
        const AppEntry &a = m_result->apps[app];
        html.clear();
        if (a.status != AppStatus::Unmanaged) {
            const GameArt art = findGameArt(m_result->roots, a.appid);
            if (!art.header.isEmpty())
                html += QStringLiteral("<p><img src='%1' width='%2'></p>")
                            .arg(QUrl::fromLocalFile(art.header).toString(),
                                 QString::number(qMin(460, m_details->viewport()->width() - 24)));
            else if (!art.capsule.isEmpty())
                html += QStringLiteral("<p><img src='%1' height='180'></p>").arg(QUrl::fromLocalFile(art.capsule).toString());
        }
        html += QStringLiteral("<h3>%1</h3><table>").arg(esc(a.name));
        if (a.status != AppStatus::Unmanaged)
            html += row(tr("AppID"), QString::number(a.appid));
        html += row(tr("Kind"), appKindText(a.kind)) + row(tr("Status"), appStatusText(a.status));
        if (a.library >= 0) {
            html += row(tr("Installed in"), esc(m_result->libraries[a.library].path))
                + row(tr("Steam state"), esc(stateFlagsText(a.stateFlags)))
                + row(tr("Build"), esc(a.buildId))
                + row(tr("Size by manifest"), formatBytes(a.sizeOnDisk))
                + row(tr("Last updated"), dateText(a.lastUpdated))
                + row(tr("Last played"), dateText(a.lastPlayed));
        }
        html += QStringLiteral("</table>");
        // One block per piece of data: name and size, then where it is, then notes.
        // Stacked rather than in columns so it reads well in a narrow side panel.
        for (int i = 0; i < a.items.size(); ++i) {
            const DataItem &d = a.items[i];
            QStringList notes;
            if (!d.exists)
                notes << tr("missing");
            if (!d.protonVersion.isEmpty())
                notes << tr("Proton %1").arg(esc(d.protonVersion));
            if (d.leftover != Leftover::None)
                notes << QStringLiteral("<b>%1</b> %2").arg(tr("Leftover:"), esc(leftoverText(d.leftover)));
            if (d.files == 0)
                notes << tr("empty folder");
            if (!d.sizeNote.isEmpty())
                notes << esc(d.sizeNote);
            if (d.library >= 0)
                notes << esc(m_result->libraries[d.library].mount.describe());
            if (d.apparentBytes >= 0 && d.apparentBytes != d.bytes)
                notes << tr("%1 apparent").arg(formatBytes(d.apparentBytes));
            const QString size = d.bytes >= 0 ? formatBytes(d.bytes) : (d.exists ? QStringLiteral("…") : QString());
            const bool sel = type == NodeType::Item && i == item;
            const QString colour = d.leftover != Leftover::None ? Theme::leftover().name() : QString();
            html += QStringLiteral("<table width='100%' cellspacing='0' cellpadding='0' style='margin-top:8px%1'>"
                                   "<tr><td><b%2>%3</b></td><td align='right'><b>%4</b></td></tr></table>")
                        .arg(sel ? QStringLiteral("; background-color:palette(alternate-base)") : QString(),
                             colour.isEmpty() ? QString() : QStringLiteral(" style='color:%1'").arg(colour),
                             esc(itemKindText(d.kind)), size);
            html += QStringLiteral("<div style='font-size:small'><code>%1</code><br>%2</div>")
                        .arg(esc(d.path), notes.join(QStringLiteral(" · ")));
        }
        for (const QString &n : a.notes)
            html += QStringLiteral("<p><i>%1</i></p>").arg(esc(n));
        if (a.status != AppStatus::Unmanaged) {
            html += protonHtml(a);
            const qint64 minutes = m_telemetry->minutesFor(a.appid);
            const QList<Session> sessions = m_telemetry->sessionsFor(a.appid);
            if (minutes > 0 || !sessions.isEmpty()) {
                html += QStringLiteral("<p>");
                if (minutes > 0)
                    html += tr("<b>Playtime:</b> %1 (Steam's local record). ").arg(formatMinutes(minutes));
                if (!sessions.isEmpty())
                    html += tr("<b>Frame times:</b> %n session(s) recorded, last %1 with %2 ms average. ", nullptr, int(sessions.size()))
                                .arg(QLocale().toString(sessions.first().started, QLocale::ShortFormat))
                                .arg(QString::number(sessions.first().stats.avgFrametimeMs, 'f', 2));
                html += QStringLiteral("<a href='slc:telemetry:%1'>%2</a></p>").arg(a.appid).arg(tr("Telemetry…"));
            }
            for (const DataItem &d : a.items)
                if (d.kind == ItemKind::Prefix && d.exists) {
                    const bool fav = m_extras.favPaths.contains(d.path);
                    html += QStringLiteral("<p>%1 <a href='slc:fav:%2:%3'>%4</a> · <a href='slc:drivec:%3'>%5</a></p>")
                                // One multi-arg call: the encoded path is full of "%2F", which a
                                // chained .arg() would treat as a placeholder.
                                .arg(fav ? QStringLiteral("★") : QString(), QString::number(a.appid),
                                     QString::fromLatin1(QUrl::toPercentEncoding(d.path)),
                                     fav ? tr("Remove prefix from favourites") : tr("Add prefix to favourites"),
                                     tr("Browse prefix (C:\\)"))
                        + (d.leftover != Leftover::None ? QStringLiteral(" <small>(%1)</small>").arg(esc(d.path)) : QString());
                }
            const QString variants = m_variants->summaryFor(a.appid);
            if (!variants.isEmpty())
                html += QStringLiteral("<p>%1 <a href='slc:variants:%2'>%3</a></p>").arg(variants).arg(a.appid).arg(tr("Variants…"));
            const QList<RestorePoint> pts = m_restore->pointsFor(a.appid);
            if (!pts.isEmpty())
                html += tr("<p><b>Restore points:</b> %n, newest from %1 (see the Restore points tab).</p>", nullptr,
                           int(pts.size()))
                            .arg(QLocale().toString(pts.first().created, QLocale::ShortFormat));
        }
        html += tr("<p><small>Sizes are blocks in use. On Btrfs, XFS and ZFS, blocks shared between copies "
                   "(reflinks, snapshots) are counted in each copy.</small></p>");
        if (type == NodeType::Item && item >= 0 && item < a.items.size())
            m_selectedPath = a.items[item].path;
        else if (!a.items.isEmpty())
            m_selectedPath = a.items.first().path;
    }
    m_details->setHtml(html);
}

// Size columns are filled while measuring; give them room for the widest value.
void MainWindow::fitSizeColumns()
{
    const int w = fontMetrics().horizontalAdvance(QStringLiteral("9999.9 MiB +")) + 16;
    if (m_tree->columnWidth(MapModels::TSize) < w)
        m_tree->setColumnWidth(MapModels::TSize, w);
    for (int c : {MapModels::CGame, MapModels::CPrefix, MapModels::CCache, MapModels::CWorkshop,
                  MapModels::CDownload, MapModels::CLeftover, MapModels::CTotal})
        if (m_table->columnWidth(c) < w)
            m_table->setColumnWidth(c, w);
}

QString MainWindow::selectedPath() const { return m_selectedPath; }

QPair<int, int> MainWindow::currentAppItem() const { return {m_curApp, m_curItem}; }

static bool hasPrefix(const AppEntry &a, int item)
{
    if (item >= 0 && item < a.items.size())
        return a.items[item].kind == ItemKind::Prefix;
    for (const DataItem &d : a.items)
        if (d.kind == ItemKind::Prefix && d.leftover == Leftover::None)
            return true;
    return false;
}

void MainWindow::updateActions()
{
    const bool ok = m_result && m_curApp >= 0 && m_curApp < m_result->apps.size()
        && hasPrefix(m_result->apps[m_curApp], m_curItem);
    m_createPointAct->setEnabled(ok);
    updateGameButtons();
}

void MainWindow::updateGameButtons()
{
    if (!m_bSaves)
        return;
    const AppEntry *a = m_result && m_curApp >= 0 && m_curApp < m_result->apps.size() ? &m_result->apps[m_curApp] : nullptr;
    const bool game = a && a->status != AppStatus::Unmanaged && (a->kind == AppKind::Game || a->kind == AppKind::Shortcut);
    bool prefix = false;
    if (a)
        for (const DataItem &d : a->items)
            prefix = prefix || (d.kind == ItemKind::Prefix && d.leftover == Leftover::None && d.exists);
    for (QWidget *w : {static_cast<QWidget *>(m_bSaves), static_cast<QWidget *>(m_bRestoreSaves), static_cast<QWidget *>(m_bAuto),
                       static_cast<QWidget *>(m_bPoint), static_cast<QWidget *>(m_bProton), static_cast<QWidget *>(m_bPrefix),
                       static_cast<QWidget *>(m_bSteam)})
        w->setVisible(game);
    // A Steam game that is installed, and somewhere to move it to.
    int otherLibraries = 0;
    if (m_result)
        for (int i = 0; i < m_result->libraries.size(); ++i)
            otherLibraries += m_result->libraries[i].available && a && i != a->library;
    m_bMove->setVisible(a && a->kind == AppKind::Game && a->status == AppStatus::Installed && otherLibraries > 0);
    if (!game)
        return;
    const bool saves = m_saves->knows(a->appid);
    m_bSaves->setVisible(saves);
    m_bRestoreSaves->setVisible(saves);
    m_bAuto->setVisible(saves);
    m_bRestoreSaves->setEnabled(saves && m_saves->hasBackups(a->appid));
    {
        const QSignalBlocker b(m_bAuto);
        m_bAuto->setChecked(m_saves->isAuto(a->appid));
    }
    m_bPoint->setEnabled(prefix);
    m_bPrefix->setEnabled(prefix);
    m_bProton->setEnabled(a->status == AppStatus::Installed);
    m_bSteam->setEnabled(a->kind == AppKind::Game);
}

// Opens a tab, showing all tools first if the tab is one of the hidden ones.
void MainWindow::showTab(QWidget *w)
{
    if (!m_tabs->isTabVisible(m_tabs->indexOf(w)))
        m_advancedAct->setChecked(true);
    m_tabs->setCurrentWidget(w);
}

// Search, filters and the side panel only where they do something: next to the
// lists of games and folders. Overview, Saves and Telemetry get the whole width.
void MainWindow::updateChrome()
{
    if (!m_filterBar || !m_detailBox || !m_platformAct)
        return; // still being built
    QWidget *w = m_tabs->currentWidget();
    const bool browsing = w == m_libraryPage || w == m_tree || w == m_table || w == m_problemsPage;
    m_filterBar->setVisible(browsing);
    m_detailBox->setVisible(browsing);
    // Linux native / Proton is a way to browse the library; the other tabs show everything.
    m_platformAct->setVisible(w == m_libraryPage);
    // In the library a game is there to be played first; in the map and the table, to be managed.
    if (m_sidePages)
        setSidePage(w == m_libraryPage && !m_sideNav->isHidden() ? QSettings().value(QStringLiteral("side/page"), 0).toInt() : 1);
}

void MainWindow::setAdvanced(bool on)
{
    QSettings().setValue(QStringLiteral("ui/advanced"), on);
    for (QAction *a : m_advancedActions)
        a->setVisible(on);
    for (QWidget *w : m_advancedTabs)
        m_tabs->setTabVisible(m_tabs->indexOf(w), on);
    m_telemetry->setSimple(!on);
    syncNav();
    if (m_result)
        updateOverview();
    updateSummary();
    if (m_advancedAct->isChecked() != on) {
        const QSignalBlocker b(m_advancedAct);
        m_advancedAct->setChecked(on);
    }
    if (!on && !m_tabs->isTabVisible(m_tabs->currentIndex()))
        m_tabs->setCurrentWidget(m_overview);
    if (!on) {
        // Filters that only the hidden views use go back to showing everything.
        m_libraryCombo->setCurrentIndex(0);
        m_fsCombo->setCurrentIndex(0);
        m_modeCombo->setCurrentIndex(0);
        m_toolsCheck->setChecked(true);
    }
}

void MainWindow::updateOverview()
{
    OverviewPanel::Data d;
    d.scan = m_result.get();
    d.allTools = m_advancedAct && m_advancedAct->isChecked();
    d.extras = &m_extras;
    d.gamesWithSaves = m_gamesWithSaves;
    d.saveStore = m_saves->store();
    d.measuring = m_measureWatcher.isRunning();
    m_overview->setData(d);
}

void MainWindow::openCleanup(bool quick)
{
    if (!m_result)
        return;
    if (m_measureWatcher.isRunning()
        && QMessageBox::question(this, tr("Clean up"),
                                 tr("Sizes are still being measured, so some items show no size yet. Continue anyway?"))
               != QMessageBox::Yes)
        return;
    CleanupDialog dlg(m_result.get(), &m_db, m_saves->store(), this);
    if (quick)
        dlg.runRecommended();
    if (!dlg.changedDisk())
        dlg.exec();
    if (dlg.changedDisk())
        rescan();
}

void MainWindow::createRestorePoint()
{
    if (m_result && m_curApp >= 0)
        m_restore->createFor(m_curApp, m_curItem);
}

void MainWindow::contextMenu(QAbstractItemView *view, const QPoint &pos)
{
    const QModelIndex idx = view->indexAt(pos);
    if (!idx.isValid() || !m_result)
        return;
    view->setCurrentIndex(idx);
    QMenu menu(this);
    const int app = idx.data(Role::App).toInt();
    const int item = idx.data(Role::Item).toInt();
    if (app >= 0 && app < m_result->apps.size()) {
        const AppEntry &a = m_result->apps[app];
        // Saves first: the thing people reach for most.
        if (m_saves->knows(a.appid)) {
            const quint32 id = a.appid;
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-save")), tr("Back up saves now"), this, [this, id] {
                m_saves->quickBackup(id);
                updateGameButtons();
                updateOverview();
            });
            QAction *restore = menu.addAction(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore latest saves…"),
                                              this, [this, id] { m_saves->restoreLatest(id); });
            restore->setEnabled(m_saves->hasBackups(id));
            QAction *autoAct = menu.addAction(tr("Back up saves when the game closes"));
            autoAct->setCheckable(true);
            autoAct->setChecked(m_saves->isAuto(id));
            connect(autoAct, &QAction::toggled, this, [this, id](bool on) {
                m_saves->setAuto(id, on);
                updateGameButtons();
            });
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-save-all")), tr("Saves…"), this, [this, id] {
                m_saves->showApp(id);
                showTab(m_saves);
            });
            menu.addSeparator();
        }
        int others = 0;
        for (int i = 0; i < m_result->libraries.size(); ++i)
            others += m_result->libraries[i].available && i != a.library;
        if (a.kind == AppKind::Game && a.status == AppStatus::Installed && others > 0) {
            menu.addAction(QIcon::fromTheme(QStringLiteral("go-jump")), tr("Move to another disk…"), this,
                           [this, app] { moveToLibrary(app); });
            menu.addSeparator();
        }
        QAction *create = menu.addAction(QIcon::fromTheme(QStringLiteral("document-save-as")), tr("Create restore point…"),
                                         this, [this, app, item] { m_restore->createFor(app, item); });
        create->setEnabled(hasPrefix(a, item));
        if (a.status != AppStatus::Unmanaged && !m_restore->pointsFor(a.appid).isEmpty()) {
            const quint32 id = a.appid;
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Show restore points"), this, [this, id] {
                m_restore->showApp(id);
                showTab(m_restore);
            });
        }
        // The prefix this row is about: the item itself, or the app's active one.
        const DataItem *prefix = nullptr;
        if (item >= 0 && item < a.items.size() && a.items[item].kind == ItemKind::Prefix)
            prefix = &a.items[item];
        for (int i = 0; !prefix && i < a.items.size(); ++i)
            if (a.items[i].kind == ItemKind::Prefix && a.items[i].leftover == Leftover::None)
                prefix = &a.items[i];
        if (prefix && prefix->exists) {
            const QString path = prefix->path;
            const quint32 id = a.appid;
            const bool fav = m_extras.favPaths.contains(path);
            menu.addAction(QIcon::fromTheme(fav ? QStringLiteral("starred") : QStringLiteral("non-starred")),
                           fav ? tr("Remove prefix from favourites") : tr("Add prefix to favourites"), this,
                           [this, path, id] { toggleFavourite(path, id); });
            const QString name = a.name;
            menu.addAction(QIcon::fromTheme(QStringLiteral("drive-harddisk")), tr("Browse prefix (C:\\)…"), this,
                           [this, path, id, name] { browsePrefix(path, id, name); });
        }
        if (a.kind == AppKind::Game && a.status != AppStatus::Unmanaged) {
            const quint32 id = a.appid;
            menu.addAction(QIcon::fromTheme(QStringLiteral("steam"), QIcon::fromTheme(QStringLiteral("applications-games"))),
                           tr("Show in Steam"), this, [id] {
                               QDesktopServices::openUrl(QUrl(QStringLiteral("steam://nav/games/details/%1").arg(id)));
                           });
        }
        if (a.status == AppStatus::Installed && (a.kind == AppKind::Game || a.kind == AppKind::Shortcut)) {
            menu.addSeparator();
            menu.addAction(QIcon::fromTheme(QStringLiteral("run-build-configure"), QIcon::fromTheme(QStringLiteral("configure"))),
                           tr("Change Proton version…"), this, [this, app] { changeProton(app); });
            if (a.kind == AppKind::Game) {
                const quint32 id = a.appid;
                menu.addAction(QIcon::fromTheme(QStringLiteral("download")), tr("Ask ProtonDB"), this,
                               [this, id] { fetchProtonDb(id, false); });
                menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Game variants…"), this, [this, id] {
                    m_variants->showApp(id);
                    showTab(m_variants);
                });
            }
        }
        menu.addSeparator();
    }
    menu.addAction(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"), this, &MainWindow::openSelected);
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy path"), this, &MainWindow::copySelected);
    menu.exec(view->viewport()->mapToGlobal(pos));
}

void MainWindow::openSelected()
{
    const QString p = selectedPath();
    if (!p.isEmpty() && QFileInfo(p).isDir())
        QDesktopServices::openUrl(QUrl::fromLocalFile(p));
}

void MainWindow::copySelected()
{
    if (!selectedPath().isEmpty())
        QApplication::clipboard()->setText(selectedPath());
}

// ---- 0.3: Proton, ProtonDB, favourites, settings -------------------------------------------

const ProtonInfo *MainWindow::protonFor(const AppEntry &a) const
{
    if (!m_result || m_proton.isEmpty())
        return nullptr;
    int lib = a.library;
    if (lib < 0)
        for (const DataItem &d : a.items)
            if (d.library >= 0)
                lib = d.library;
    if (lib >= 0)
        for (const ProtonInfo &p : m_proton)
            if (resolvePath(p.steamRoot) == resolvePath(m_result->libraries[lib].steamRoot))
                return &p;
    return &m_proton.first();
}

void MainWindow::computeExtras()
{
    m_extras = AppExtras();
    if (!m_result)
        return;
    for (const AppEntry &a : m_result->apps) {
        if (a.status == AppStatus::Unmanaged)
            continue;
        const qint64 min = m_telemetry->minutesFor(a.appid);
        if (min >= 0)
            m_extras.minutes.insert(a.appid, min);
        if (a.status != AppStatus::Installed || (a.kind != AppKind::Game && a.kind != AppKind::Shortcut))
            continue;
        const ProtonInfo *p = protonFor(a);
        if (!p)
            continue;
        bool isDefault = false;
        const ToolChoice c = p->choiceFor(a.appid, &isDefault);
        if (a.kind == AppKind::Game && a.oslist.isEmpty() && !isDefault && !c.name.isEmpty()) {
            // Steam's cache does not say what it ships for; the tool set for it does.
            m_extras.platform.insert(a.appid, ProtonInfo::isLinuxRuntime(c.name) ? Platform::Linux : Platform::Windows);
        } else if (a.kind == AppKind::Game && !a.oslist.isEmpty()) {
            const bool hasLinux = a.oslist.contains(QLatin1String("linux"));
            // A Steam Linux Runtime set for the game is not Proton: the Linux build still runs.
            const bool forced = !isDefault && !c.name.isEmpty() && !ProtonInfo::isLinuxRuntime(c.name);
            m_extras.platform.insert(a.appid, !hasLinux ? Platform::Windows
                                                        : forced ? Platform::WindowsByChoice : Platform::Linux);
        }
        QString text;
        if (!isDefault) {
            text = p->displayName(c.name);
        } else if (a.oslist.contains(QLatin1String("linux"))) {
            text = tr("native");
        } else if (!c.name.isEmpty()) {
            text = tr("%1 (default)").arg(p->displayName(c.name));
        }
        m_extras.tool.insert(a.appid, text);
        if ((!isDefault || !a.oslist.contains(QLatin1String("linux"))) && p->missing(c.name))
            m_extras.toolMissing.insert(a.appid);
    }
    m_extras.favPaths = QSet<QString>();
    const QHash<QString, quint32> favs = m_db.favourites();
    for (auto it = favs.constBegin(); it != favs.constEnd(); ++it)
        m_extras.favPaths.insert(it.key());
}

void MainWindow::addSideProblems()
{
    for (const ProtonInfo &p : m_proton)
        if (!p.error.isEmpty())
            m_result->problems.append({Problem::Warning, tr("Unreadable file"),
                                       tr("Cannot read Steam's Proton settings: %1").arg(p.error), p.configFile, 0, QStringLiteral("unreadable-file")});
    for (const AppEntry &a : m_result->apps) {
        // A Linux runtime set for a game that has no Linux build cannot start it.
        if (a.status == AppStatus::Installed && a.kind == AppKind::Game && !a.oslist.isEmpty()
            && !a.oslist.contains(QLatin1String("linux"))) {
            if (const ProtonInfo *p = protonFor(a)) {
                bool isDefault = false;
                const ToolChoice c = p->choiceFor(a.appid, &isDefault);
                if (!isDefault && ProtonInfo::isLinuxRuntime(c.name))
                    m_result->problems.append({Problem::Warning, tr("Wrong tool"),
                                               tr("%1 has no Linux version but is set to run with %2, a Linux runtime, "
                                                  "not Proton. Pick a Proton version for it.")
                                                   .arg(a.name, p->displayName(c.name)),
                                               p->configFile, a.appid, QStringLiteral("wrong-tool")});
            }
        }
        if (!m_extras.toolMissing.contains(a.appid))
            continue;
        const ProtonInfo *p = protonFor(a);
        bool isDefault = false;
        const QString name = p ? p->choiceFor(a.appid, &isDefault).name : QString();
        m_result->problems.append({Problem::Warning, tr("Proton missing"),
                                   tr("%1 is set to run with %2, which is not installed. Steam may fall back to "
                                      "another version or refuse to start the game.")
                                       .arg(a.name, name),
                                   p ? p->configFile : QString(), a.appid, QStringLiteral("proton-missing")});
    }
}

QString MainWindow::protonHtml(const AppEntry &a) const
{
    if (a.status != AppStatus::Installed || (a.kind != AppKind::Game && a.kind != AppKind::Shortcut))
        return {};
    const ProtonInfo *p = protonFor(a);
    if (!p)
        return {};
    bool isDefault = false;
    const ToolChoice c = p->choiceFor(a.appid, &isDefault);
    QString s = QStringLiteral("<p><b>%1</b> ").arg(tr("Runs with:"));
    if (!isDefault) {
        s += esc(p->displayName(c.name)) + QStringLiteral(" <small>(%1)</small>").arg(tr("set for this game in Steam"));
        if (p->missing(c.name))
            s += QStringLiteral(" — <b>%1</b>").arg(tr("not installed"));
    } else if (a.oslist.contains(QLatin1String("linux"))) {
        s += tr("native Linux version (no Proton unless you pick one)");
    } else if (!c.name.isEmpty()) {
        s += tr("%1 <small>(Steam's default for all games)</small>").arg(esc(p->displayName(c.name)));
    } else {
        s += tr("Steam decides <small>(no setting found)</small>");
    }
    for (const DataItem &d : a.items)
        if (d.kind == ItemKind::Prefix && d.leftover == Leftover::None && !d.protonVersion.isEmpty())
            s += QStringLiteral("<br>") + tr("The prefix was last used by Proton %1.").arg(esc(d.protonVersion));
    s += QStringLiteral(" <a href='slc:proton:%1'>%2</a></p>").arg(a.appid).arg(tr("Change…"));

    if (a.kind == AppKind::Game) {
        const QPair<QByteArray, QDateTime> cached = m_db.protonDb(a.appid);
        const bool enabled = QSettings().value(QStringLiteral("protondb/enabled"), false).toBool();
        s += QStringLiteral("<p>");
        if (!cached.second.isValid()) {
            s += enabled ? tr("ProtonDB: not asked yet. <a href='slc:protondb:%1'>Ask ProtonDB</a>").arg(a.appid)
                         : tr("ProtonDB is off. <a href='slc:settings'>Turn it on in Settings</a> to see what players "
                              "report (sends the AppID to protondb.com).");
        } else {
            const ProtonDbSummary sum = parseProtonDbSummary(cached.first, cached.second);
            s += esc(sum.verdict());
            s += QStringLiteral(" <small>%1</small>").arg(tr("Fetched %1 from ProtonDB; it reports how players fared, "
                                                              "not which version will work for you.")
                                                               .arg(QLocale().toString(cached.second, QLocale::ShortFormat)));
            if (enabled)
                s += QStringLiteral(" <a href='slc:protondb:%1'>%2</a>").arg(a.appid).arg(tr("Refresh"));
        }
        s += QStringLiteral(" · <a href='%1'>%2</a></p>").arg(protonDbPageUrl(a.appid).toString(), tr("Open on protondb.com"));
    }
    return s;
}

void MainWindow::detailsLink(const QUrl &url)
{
    if (url.scheme() != QLatin1String("slc")) {
        QDesktopServices::openUrl(url);
        return;
    }
    const QStringList parts = url.path().split(QLatin1Char(':'));
    const QString what = parts.value(0);
    const quint32 id = parts.value(1).toUInt();
    auto appIndex = [this](quint32 appid) {
        for (int i = 0; m_result && i < m_result->apps.size(); ++i)
            if (m_result->apps[i].appid == appid && m_result->apps[i].status != AppStatus::Unmanaged)
                return i;
        return -1;
    };
    if (what == QLatin1String("proton")) {
        changeProton(appIndex(id));
    } else if (what == QLatin1String("protondb")) {
        fetchProtonDb(id, false);
    } else if (what == QLatin1String("settings")) {
        openSettings();
    } else if (what == QLatin1String("telemetry")) {
        m_telemetry->showApp(id);
        showTab(m_telemetry);
    } else if (what == QLatin1String("fav")) {
        toggleFavourite(QUrl::fromPercentEncoding(parts.mid(2).join(QLatin1Char(':')).toUtf8()), id);
    } else if (what == QLatin1String("drivec")) {
        const QString path = QUrl::fromPercentEncoding(parts.mid(1).join(QLatin1Char(':')).toUtf8());
        QString name;
        quint32 appid = 0;
        for (const AppEntry &a : m_result->apps)
            for (const DataItem &d : a.items)
                if (d.path == path) {
                    name = a.name;
                    appid = a.appid;
                }
        browsePrefix(path, appid, name);
    } else if (what == QLatin1String("variants")) {
        m_variants->showApp(id);
        showTab(m_variants);
    }
}

void MainWindow::toggleFavourite(const QString &path, quint32 appid)
{
    const bool on = !m_extras.favPaths.contains(path);
    if (!m_db.setFavourite(path, appid, on)) {
        QMessageBox::warning(this, tr("Favourites"), tr("Could not save: %1").arg(m_db.error()));
        return;
    }
    if (on)
        m_extras.favPaths.insert(path);
    else
        m_extras.favPaths.remove(path);
    m_models.favouritesChanged();
    m_treeFilter->invalidate();
    m_tableFilter->invalidate();
    m_gridFilter->invalidate();
    showDetails(m_lastDetails);
}

void MainWindow::logOp(const Operation &op)
{
    if (!m_db.add(op))
        qWarning("Cannot write the operation log: %s", qPrintable(m_db.error()));
    m_restore->refresh();
}

void MainWindow::changeProton(int appIdx)
{
    if (!m_result || appIdx < 0 || appIdx >= m_result->apps.size())
        return;
    const AppEntry &a = m_result->apps[appIdx];
    const ProtonInfo *p = protonFor(a);
    if (!p)
        return;
    bool isDefault = false;
    const ToolChoice current = p->choiceFor(a.appid, &isDefault);

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Change Proton version"));
    auto *form = new QFormLayout;
    form->addRow(tr("Game:"), new QLabel(QStringLiteral("<b>%1</b> (%2)").arg(esc(a.name), QString::number(a.appid))));
    form->addRow(tr("Now:"), new QLabel(isDefault ? tr("no setting for this game (Steam's default: %1)")
                                                         .arg(esc(p->displayName(current.name).isEmpty() ? tr("none") : p->displayName(current.name)))
                                                   : esc(p->displayName(current.name))));
    auto *combo = new QComboBox;
    combo->addItem(tr("No setting for this game (Steam decides)"), QString());
    for (const CompatTool &t : p->tools) {
        if (!t.installed)
            continue;
        combo->addItem(t.displayName + (t.appid ? QString() : QStringLiteral("  — %1").arg(QFileInfo(t.source).fileName())), t.name);
    }
    if (!isDefault) {
        const int i = combo->findData(current.name);
        if (i < 0)
            combo->addItem(tr("%1 (not installed)").arg(current.name), current.name);
        combo->setCurrentIndex(i >= 0 ? i : combo->count() - 1);
    }
    form->addRow(tr("Run with:"), combo);
    auto *preview = new QLabel;
    preview->setWordWrap(true);
    preview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("Change:"), preview);
    const bool steamRunning = !steamPids().isEmpty();
    auto *note = new QLabel(steamRunning
                                ? tr("<b>Steam is running.</b> Close Steam first: it rewrites config.vdf when it exits and "
                                     "would undo this change.")
                                : tr("A copy of config.vdf is saved to %1 first. Only this game's entry changes.")
                                      .arg(esc(defaultConfigBackupDir())));
    note->setWordWrap(true);
    form->addRow(QString(), note);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Cancel);
    QPushButton *apply = box->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    QPushButton *recheck = steamRunning ? box->addButton(tr("Check again"), QDialogButtonBox::ActionRole) : nullptr;
    auto update = [&] {
        const QString to = combo->currentData().toString();
        const QString from = isDefault ? QString() : current.name;
        preview->setText(QStringLiteral("<code>%1</code><br>CompatToolMapping / %2 / name: <code>%3</code> → <code>%4</code>")
                             .arg(esc(p->configFile), QString::number(a.appid),
                                  from.isEmpty() ? tr("(none)") : esc(from), to.isEmpty() ? tr("(removed)") : esc(to)));
        apply->setEnabled(to != from && steamPids().isEmpty());
    };
    connect(combo, &QComboBox::currentIndexChanged, &dlg, update);
    if (recheck)
        connect(recheck, &QPushButton::clicked, &dlg, [&] {
            const bool running = !steamPids().isEmpty();
            note->setText(running ? tr("<b>Steam is still running.</b> Close it (Steam → Exit), then check again.")
                                  : tr("Steam is closed. A copy of config.vdf is saved to %1 first.").arg(esc(defaultConfigBackupDir())));
            update();
        });
    update();
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.setMinimumWidth(620);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString to = combo->currentData().toString();
    const ApplyResult res = applyCompatMapping(p->configFile, a.appid, to, defaultConfigBackupDir());
    Operation op;
    op.action = QStringLiteral("set-proton");
    op.appid = a.appid;
    op.app = a.name;
    op.source = isDefault ? QString() : current.name;
    op.target = to;
    op.ok = res.ok;
    op.message = res.ok ? (res.backup.isEmpty() ? QString() : tr("backup: %1").arg(res.backup)) : res.error;
    logOp(op);
    if (!res.ok) {
        QMessageBox::warning(this, tr("Proton not changed"), res.error);
        return;
    }
    QMessageBox::information(this, tr("Proton changed"),
                             tr("%1 will run with %2 the next time Steam starts it.%3")
                                 .arg(a.name, to.isEmpty() ? tr("Steam's choice") : p->displayName(to),
                                      res.backup.isEmpty() ? QString() : QStringLiteral("\n\n") + tr("Previous config.vdf: %1").arg(res.backup)));
    rescan();
}

void MainWindow::fetchProtonDb(quint32 appid, bool quiet)
{
    if (!QSettings().value(QStringLiteral("protondb/enabled"), false).toBool()) {
        if (!quiet)
            openSettings();
        if (!QSettings().value(QStringLiteral("protondb/enabled"), false).toBool())
            return;
    }
    if (m_protonDbPending.contains(appid))
        return;
    m_protonDbPending.insert(appid);
    QNetworkRequest req(protonDbSummaryUrl(appid));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cairn/%1").arg(QStringLiteral(SLC_VERSION)));
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_net->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, appid, quiet] {
        reply->deleteLater();
        m_protonDbPending.remove(appid);
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError || status == 404) {
            // 404: ProtonDB has no reports for this game; remember that too.
            m_db.storeProtonDb(appid, status == 404 ? QByteArray("{}") : reply->readAll(), QDateTime::currentDateTime());
        } else if (!quiet) {
            QMessageBox::warning(this, tr("ProtonDB"), tr("Could not reach ProtonDB: %1").arg(reply->errorString()));
        }
        if (!m_protonDbQueue.isEmpty()) {
            const quint32 next = m_protonDbQueue.takeFirst();
            statusBar()->showMessage(tr("Asking ProtonDB… %n left", nullptr, int(m_protonDbQueue.size())), 3000);
            QTimer::singleShot(400, this, [this, next] { fetchProtonDb(next, true); }); // be gentle with the site
        }
        showDetails(m_lastDetails);
    });
}

void MainWindow::fetchProtonDbAll()
{
    if (!m_result)
        return;
    if (!QSettings().value(QStringLiteral("protondb/enabled"), false).toBool()) {
        openSettings();
        if (!QSettings().value(QStringLiteral("protondb/enabled"), false).toBool())
            return;
    }
    m_protonDbQueue.clear();
    for (const AppEntry &a : m_result->apps)
        if (a.status == AppStatus::Installed && a.kind == AppKind::Game && !a.oslist.contains(QLatin1String("linux")))
            m_protonDbQueue << a.appid;
    if (m_protonDbQueue.isEmpty())
        return;
    fetchProtonDb(m_protonDbQueue.takeFirst(), true);
}

void MainWindow::openSettings()
{
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Settings"));
    auto *protonDb = new QCheckBox(tr("Ask ProtonDB about games"));
    protonDb->setChecked(s.value(QStringLiteral("protondb/enabled"), false).toBool());
    auto *pdbNote = new QLabel(tr("Only when you ask (per game, or for all installed games). Each request sends the "
                                  "game's AppID to protondb.com; nothing else leaves this computer. Answers are kept "
                                  "locally with their date."));
    pdbNote->setWordWrap(true);
    auto *covers = new QCheckBox(tr("Download missing covers from Steam's image server"));
    covers->setChecked(s.value(QStringLiteral("covers/download"), false).toBool());
    auto *coverNote = new QLabel(tr("Most covers come from Steam's own cache on this computer. Only covers missing there "
                                    "are downloaded, when you ask, and only the AppID is sent."));
    coverNote->setWordWrap(true);
    auto *language = new QComboBox;
    language->addItem(tr("Same as the desktop"), QString());
    language->addItem(QStringLiteral("English"), QStringLiteral("en"));
    language->addItem(QStringLiteral("Dansk"), QStringLiteral("da"));
    language->addItem(QStringLiteral("Deutsch"), QStringLiteral("de"));
    language->addItem(QStringLiteral("Polski"), QStringLiteral("pl"));
    language->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    language->setCurrentIndex(qMax(0, language->findData(s.value(QStringLiteral("ui/language")).toString())));
    auto *form = new QFormLayout;
    form->addRow(tr("Language:"), language);
    form->addRow(new QLabel(tr("<small>A new language shows after CAIRN is restarted.</small>")));
    form->addRow(protonDb);
    form->addRow(pdbNote);
    form->addRow(covers);
    form->addRow(coverNote);
    auto *svcTitle = new QLabel(tr("<b>Background service</b>"));
    form->addRow(svcTitle);
    auto *svc = new ServiceSettings;
    connect(svc, &ServiceSettings::changed, this, [this](const QString &m) { statusBar()->showMessage(m, 8000); });
    form->addRow(svc);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.setMinimumWidth(520);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString oldLang = s.value(QStringLiteral("ui/language")).toString();
    s.setValue(QStringLiteral("ui/language"), language->currentData().toString());
    if (oldLang != language->currentData().toString())
        statusBar()->showMessage(tr("Restart CAIRN to switch the language."), 8000);
    s.setValue(QStringLiteral("protondb/enabled"), protonDb->isChecked());
    s.setValue(QStringLiteral("covers/download"), covers->isChecked());
    s.remove(QStringLiteral("telemetry/logFolders")); // MangoHud folders, before 0.10
    svc->apply(this, [this](const QString &m) { statusBar()->showMessage(m, 10000); });
    showDetails(m_lastDetails);
}

void MainWindow::browsePrefix(const QString &prefixPath, quint32 appid, const QString &appName)
{
    if (!QFileInfo(prefixPath + QStringLiteral("/pfx")).isDir()) {
        QMessageBox::information(this, tr("Browse prefix"), tr("%1 has no pfx folder yet.").arg(prefixPath));
        return;
    }
    auto *b = new PrefixBrowser(prefixPath, appid, appName, &m_db, this);
    b->show();
}

void MainWindow::fillThemeMenu(QMenu *menu)
{
    menu->clear();
    auto *group = new QActionGroup(menu);
    for (const QString &name : Theme::names()) {
        QAction *a = menu->addAction(name == Theme::kNative ? tr("Native (follow the desktop)") : name);
        a->setCheckable(true);
        a->setChecked(name == Theme::current());
        group->addAction(a);
        connect(a, &QAction::triggered, this, [name] { Theme::apply(name); });
        if (name == Theme::kNative)
            menu->addSeparator();
    }
    menu->addSeparator();
    menu->addAction(QIcon::fromTheme(QStringLiteral("document-edit")), tr("Edit custom theme…"), this,
                    &MainWindow::editCustomTheme);
}

void MainWindow::editCustomTheme()
{
    const QString file = Theme::customFile();
    if (!QFileInfo::exists(file)) {
        // Start from the colours on screen now, in B.LAIR_QT's format.
        static const QList<QPair<const char *, QPalette::ColorRole>> roles{
            {"window", QPalette::Window}, {"windowText", QPalette::WindowText}, {"base", QPalette::Base},
            {"alternateBase", QPalette::AlternateBase}, {"text", QPalette::Text}, {"button", QPalette::Button},
            {"buttonText", QPalette::ButtonText}, {"brightText", QPalette::BrightText},
            {"highlight", QPalette::Highlight}, {"highlightedText", QPalette::HighlightedText},
            {"link", QPalette::Link}, {"linkVisited", QPalette::LinkVisited},
            {"placeholderText", QPalette::PlaceholderText}, {"toolTipBase", QPalette::ToolTipBase},
            {"toolTipText", QPalette::ToolTipText}, {"light", QPalette::Light}, {"midlight", QPalette::Midlight},
            {"dark", QPalette::Dark}, {"mid", QPalette::Mid}, {"shadow", QPalette::Shadow}};
        QJsonObject colors;
        for (const auto &r : roles)
            colors[QLatin1String(r.first)] = QApplication::palette().color(r.second).name();
        QDir().mkpath(QFileInfo(file).path());
        QSaveFile f(file);
        if (!f.open(QIODevice::WriteOnly)) {
            QMessageBox::warning(this, tr("Custom theme"), tr("Cannot create %1.").arg(file));
            return;
        }
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("colors"), colors}}).toJson());
        f.commit();
    }
    QMessageBox::information(this, tr("Custom theme"),
                             tr("Edit the colours in\n%1\nthen pick \"Custom\" in the Theme menu (pick it again to reload "
                                "after changes). A theme.json from B.LAIR_QT works here too.").arg(file));
    QDesktopServices::openUrl(QUrl::fromLocalFile(file));
}

void MainWindow::columnMenu(const QPoint &pos)
{
    QMenu menu(this);
    QHeaderView *h = m_table->horizontalHeader();
    for (int c = 0; c < m_models.table()->columnCount(); ++c) {
        const QString name = m_models.table()->horizontalHeaderItem(c)->text();
        QAction *a = menu.addAction(c == MapModels::CFav ? tr("★ Favourite") : name);
        a->setCheckable(true);
        a->setChecked(!h->isSectionHidden(c));
        a->setEnabled(c != MapModels::CName);
        connect(a, &QAction::toggled, this, [h, c](bool on) { h->setSectionHidden(c, !on); });
    }
    menu.exec(h->mapToGlobal(pos));
}

void MainWindow::downloadCovers()
{
    if (!m_result)
        return;
    QSettings s;
    if (!s.value(QStringLiteral("covers/download"), false).toBool()) {
        QMessageBox mb(QMessageBox::Question, tr("Download covers"),
                       tr("Covers Steam has not cached on this computer can be fetched from Steam's image server "
                          "(shared.steamstatic.com). Each request sends one AppID; nothing else leaves this computer. "
                          "Covers are kept in %1.").arg(coverCacheDir()),
                       QMessageBox::Cancel, this);
        QPushButton *allow = mb.addButton(tr("Download"), QMessageBox::AcceptRole);
        mb.exec();
        if (mb.clickedButton() != allow)
            return;
        s.setValue(QStringLiteral("covers/download"), true);
    }
    m_coverQueue.clear();
    m_coverFetched = 0;
    for (const quint32 id : m_library->covers()->missingIds())
        for (const AppEntry &a : m_result->apps)
            if (a.appid == id && a.kind == AppKind::Game && a.status != AppStatus::Unmanaged && a.appid < 0x80000000u) {
                m_coverQueue << id;
                break;
            }
    if (m_coverQueue.isEmpty()) {
        statusBar()->showMessage(tr("No covers missing."), 3000);
        return;
    }
    QDir().mkpath(coverCacheDir());
    fetchNextCover();
}

void MainWindow::fetchNextCover()
{
    if (m_coverQueue.isEmpty()) {
        statusBar()->showMessage(tr("Downloaded %n cover(s).", nullptr, m_coverFetched), 5000);
        m_library->updateCount();
        return;
    }
    const quint32 appid = m_coverQueue.takeFirst();
    statusBar()->showMessage(tr("Downloading covers… %n left", nullptr, int(m_coverQueue.size()) + 1));
    const QList<QUrl> urls = coverUrls(appid);
    auto tryUrl = std::make_shared<std::function<void(int)>>();
    // Weak inside, so the function does not keep itself alive after the last try.
    std::weak_ptr<std::function<void(int)>> weak = tryUrl;
    *tryUrl = [this, appid, urls, weak](int i) {
        if (i >= urls.size()) {
            QTimer::singleShot(250, this, &MainWindow::fetchNextCover);
            return;
        }
        QNetworkRequest req(urls[i]);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cairn/%1").arg(QStringLiteral(SLC_VERSION)));
        req.setTransferTimeout(15000);
        QNetworkReply *reply = m_net->get(req);
        auto self = weak.lock();
        connect(reply, &QNetworkReply::finished, this, [this, reply, appid, i, self] {
            reply->deleteLater();
            const QByteArray data = reply->readAll();
            QImage img;
            if (reply->error() == QNetworkReply::NoError && img.loadFromData(data) && !img.isNull()) {
                QSaveFile f(cachedCoverPath(appid));
                if (f.open(QIODevice::WriteOnly)) {
                    f.write(data);
                    if (f.commit()) {
                        ++m_coverFetched;
                        m_library->covers()->reload(appid);
                    }
                }
                QTimer::singleShot(250, this, &MainWindow::fetchNextCover); // be gentle with the server
            } else {
                (*self)(i + 1);
            }
        });
    };
    (*tryUrl)(0);
}

void MainWindow::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::FontChange) {
        fontChanged();
        // The list's width follows the font: measured once the list has the new font too.
        QTimer::singleShot(0, this, [this] {
            // Widgets with a style sheet of their own keep the font they had: they get the new one here.
            for (QWidget *w : {static_cast<QWidget *>(m_nav), m_sideNav, static_cast<QWidget *>(m_help)})
                if (w)
                    w->setFont(font());
            for (QAbstractButton *b : m_sideNav->findChildren<QAbstractButton *>())
                b->setFont(font());
            m_navShape.clear();
            syncNav();
        });
    }
    if (e->type() == QEvent::PaletteChange)
        styleNav();
    QMainWindow::changeEvent(e);
}

void MainWindow::syncNav()
{
    if (!m_nav || !m_tabs)
        return;
    // The everyday pages first, then the tools of the full view under a heading of their own.
    struct Row {
        QString text;
        int tab = -1; // -1: the heading
    };
    QList<Row> rows;
    QStringList shape;
    for (const bool tools : {false, true}) {
        bool headed = false;
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (!m_tabs->isTabVisible(i) || m_advancedTabs.contains(m_tabs->widget(i)) != tools)
                continue;
            if (tools && !headed) {
                rows.append({tr("Tools").toUpper(), -1});
                headed = true;
            }
            rows.append({m_tabs->tabText(i).remove(QLatin1Char('&')), i});
        }
    }
    for (const Row &r : rows)
        shape << QString::number(r.tab) + QLatin1Char('|') + r.text;

    m_navSync = true;
    if (shape != m_navShape) {
        // Rebuilt only when pages or their names change, never from inside the list's own signal
        // for a click (which only switches the page, and so only moves the selection below).
        m_navShape = shape;
        m_nav->clear();
        int widest = 0;
        const QFontMetrics fm(m_nav->font());
        for (const Row &r : rows) {
            auto *it = new QListWidgetItem(r.text, m_nav);
            if (r.tab < 0) {
                it->setFlags(Qt::NoItemFlags);
                QFont f = m_nav->font();
                f.setPointSizeF(f.pointSizeF() * 0.85);
                f.setBold(true);
                it->setFont(f);
                continue;
            }
            it->setData(Qt::UserRole, r.tab);
            it->setToolTip(r.text);
            // The count after Problems may grow; the list does not widen for it.
            widest = qMax(widest, fm.horizontalAdvance(m_tabs->widget(r.tab) == m_problemsPage
                                                           ? r.text.section(QLatin1Char('('), 0, 0) + QStringLiteral("(00)")
                                                           : r.text));
        }
        m_nav->setFixedWidth(qMin(widest + 44, 260));
    }
    for (int row = 0; row < m_nav->count(); ++row)
        if (m_nav->item(row)->data(Qt::UserRole).toInt() == m_tabs->currentIndex() && m_nav->item(row)->data(Qt::UserRole).isValid()) {
            if (m_nav->currentRow() != row)
                m_nav->setCurrentRow(row);
            break;
        }
    m_navSync = false;
    QWidget *cur = m_tabs->currentWidget();
    // Only the page on show sets how narrow the window may get, not the widest page of all.
    for (int i = 0; i < m_tabs->count(); ++i) {
        QWidget *w = m_tabs->widget(i);
        const QSizePolicy::Policy h = w == cur ? QSizePolicy::Preferred : QSizePolicy::Ignored;
        if (w->sizePolicy().horizontalPolicy() != h)
            w->setSizePolicy(h, w->sizePolicy().verticalPolicy());
    }
    if (m_pageTitle)
        m_pageTitle->setText(m_tabs->tabText(m_tabs->currentIndex()).remove(QLatin1Char('&')).section(QLatin1Char('('), 0, 0).trimmed());
    if (m_help)
        m_help->setVisible(!m_pageHelp.value(cur).isEmpty());
}

void MainWindow::styleNav()
{
    if (!m_nav)
        return;
    // Colours from the theme, like the Play | Manage bar: an accent mark beside the current page.
    const QPalette p = palette();
    const QColor win = p.color(QPalette::Window), text = p.color(QPalette::WindowText), accent = p.color(QPalette::Highlight);
    auto mixed = [](const QColor &a, const QColor &b, double t) {
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t);
    };
    m_nav->setStyleSheet(QStringLiteral(
        "QListWidget#nav { background: %1; border: none; border-right: 1px solid %2; padding: 8px 0; outline: 0; }"
        "QListWidget#nav::item { padding: 7px 14px 7px 11px; border: none; border-left: 3px solid transparent; color: %3; }"
        "QListWidget#nav::item:disabled { color: %4; padding: 16px 14px 4px 14px; border-left: none; }"
        "QListWidget#nav::item:hover:enabled { color: %5; background: %6; }"
        "QListWidget#nav::item:selected { color: %5; background: %6; border-left: 3px solid %7; }")
                             .arg(mixed(win, text, 0.04).name(), mixed(win, text, 0.12).name(), mixed(win, text, 0.7).name(),
                                  mixed(win, text, 0.45).name(), text.name(), mixed(win, text, 0.09).name(), accent.name()));
    if (m_help)
        m_help->setStyleSheet(QStringLiteral(
            "QToolButton { border: 1px solid %1; border-radius: 13px; color: %2; font-weight: 600; background: transparent; }"
            "QToolButton:hover { border-color: %3; color: %4; }")
                                  .arg(mixed(win, text, 0.35).name(), mixed(win, text, 0.7).name(), accent.name(), text.name()));
}

void MainWindow::fontChanged()
{
    if (!m_details)
        return;
    // Paths in the details panel use the chosen fixed-width font.
    m_details->document()->setDefaultStyleSheet(
        QStringLiteral("code { font-family: '%1'; }").arg(Theme::monoFont().family()));
    if (m_library)
        m_library->view()->doItemsLayout();
    if (m_lastDetails.isValid())
        showDetails(m_lastDetails);
}

void MainWindow::openFontDialog()
{
    const Theme::FontChoice before = Theme::fontChoice();
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Font"));

    const QFont sys = Theme::systemFont();
    auto *useSystem = new QRadioButton(tr("Desktop font (%1, %2 pt)").arg(sys.family(), QString::number(sys.pointSize())));
    auto *useCustom = new QRadioButton(tr("This font:"));
    auto *family = new QFontComboBox;
    family->setFontFilters(QFontComboBox::ScalableFonts | QFontComboBox::ProportionalFonts);
    auto *size = new QSpinBox;
    size->setRange(7, 24);
    size->setSuffix(tr(" pt"));
    auto *customRow = new QHBoxLayout;
    customRow->addWidget(useCustom);
    customRow->addWidget(family, 1);
    customRow->addWidget(size);

    const QFont sysMono = Theme::systemMonoFont();
    auto *monoSystem = new QRadioButton(tr("Desktop fixed-width font (%1)").arg(sysMono.family()));
    auto *monoCustom = new QRadioButton(tr("This font:"));
    auto *mono = new QFontComboBox;
    mono->setFontFilters(QFontComboBox::MonospacedFonts);
    auto *monoRow = new QHBoxLayout;
    monoRow->addWidget(monoCustom);
    monoRow->addWidget(mono, 1);

    auto *preview = new QLabel;
    preview->setWordWrap(true);
    preview->setFrameShape(QFrame::StyledPanel);
    preview->setMargin(10);

    auto *form = new QVBoxLayout;
    auto *uiTitle = new QLabel(tr("<b>Interface</b>"));
    form->addWidget(uiTitle);
    form->addWidget(useSystem);
    form->addLayout(customRow);
    form->addSpacing(8);
    form->addWidget(new QLabel(tr("<b>Paths</b>")));
    form->addWidget(monoSystem);
    form->addLayout(monoRow);
    form->addSpacing(8);
    form->addWidget(new QLabel(tr("<b>Preview</b>")));
    form->addWidget(preview);

    (before.family.isEmpty() ? useSystem : useCustom)->setChecked(true);
    family->setCurrentFont(QFont(before.family.isEmpty() ? sys.family() : before.family));
    size->setValue(before.pointSize > 0 ? before.pointSize : sys.pointSize());
    (before.monoFamily.isEmpty() ? monoSystem : monoCustom)->setChecked(true);
    mono->setCurrentFont(QFont(before.monoFamily.isEmpty() ? sysMono.family() : before.monoFamily));

    auto current = [=] {
        Theme::FontChoice c;
        if (useCustom->isChecked()) {
            c.family = family->currentFont().family();
            c.pointSize = size->value();
        }
        if (monoCustom->isChecked())
            c.monoFamily = mono->currentFont().family();
        return c;
    };
    // Applied live, so the whole window is the preview; Cancel puts it back.
    auto update = [=] {
        family->setEnabled(useCustom->isChecked());
        size->setEnabled(useCustom->isChecked());
        mono->setEnabled(monoCustom->isChecked());
        Theme::applyFont(current(), false);
        preview->setText(tr("Cyberpunk 2077 · 79.0 GiB · 84 h · Proton 11.0-3<br>"
                            "<code style='font-family:\"%1\"'>/mnt/adata/SteamLibrary/steamapps/compatdata/1091500</code>")
                             .arg(Theme::monoFont().family()));
    };
    for (QRadioButton *b : {useSystem, useCustom, monoSystem, monoCustom})
        connect(b, &QRadioButton::toggled, &dlg, update);
    connect(family, &QFontComboBox::currentFontChanged, &dlg, update);
    connect(size, &QSpinBox::valueChanged, &dlg, update);
    connect(mono, &QFontComboBox::currentFontChanged, &dlg, update);
    update();

    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.setMinimumWidth(520);
    if (dlg.exec() == QDialog::Accepted)
        Theme::applyFont(current(), true);
    else
        Theme::applyFont(before, false);
}

// Names of apps Steam's files no longer have, from Steam's store, one at a time and only
// when asked: each request sends one AppID to store.steampowered.com.
void MainWindow::lookUpNames(QList<quint32> appids, int named, int gone)
{
    if (appids.isEmpty() || !m_result) {
        QSet<quint32> goneSet;
        const QHash<quint32, QString> stored = m_db.appNames();
        for (auto it = stored.constBegin(); it != stored.constEnd(); ++it)
            if (it->isEmpty())
                goneSet.insert(it.key());
        m_telemetry->setGone(goneSet);
        m_telemetry->refreshNames();
        statusBar()->showMessage(tr("Names found: %1. Not on Steam any more: %2.").arg(named).arg(gone), 10000);
        return;
    }
    const quint32 id = appids.takeFirst();
    QNetworkRequest req(QUrl(QStringLiteral("https://store.steampowered.com/api/appdetails?appids=%1&filters=basic").arg(id)));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cairn/%1").arg(QStringLiteral(SLC_VERSION)));
    req.setTransferTimeout(20000);
    QNetworkReply *reply = m_net->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, id, appids, named, gone]() mutable {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || code != 200) {
            // Too many requests or no network: keep what we have, try the rest another time.
            statusBar()->showMessage(tr("Steam's store did not answer (%1); try again later.").arg(reply->errorString()), 10000);
            lookUpNames({}, named, gone);
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object().value(QString::number(id)).toObject();
        const QString name = o.value(QStringLiteral("success")).toBool()
            ? o.value(QStringLiteral("data")).toObject().value(QStringLiteral("name")).toString().trimmed()
            : QString();
        m_db.storeAppName(id, name);
        if (!name.isEmpty()) {
            m_result->appNames.insert(id, name);
            ++named;
        } else {
            ++gone;
        }
        QTimer::singleShot(appids.isEmpty() ? 0 : 400, this, [this, appids, named, gone] { lookUpNames(appids, named, gone); });
    });
}

void MainWindow::setSidePage(int page)
{
    if (m_sideNav->isHidden())
        page = 1;
    // The Play page is never cut at the right edge: the side panel is at least as wide as it needs
    // (its longest launch option switch, in the language in use), plus its scroll bar.
    m_detailBox->setMinimumWidth(qMax(320, m_play->minimumSizeHint().width()
                                              + style()->pixelMetric(QStyle::PM_ScrollBarExtent) + 4));
    m_sideStack->setCurrentIndex(page);
    if (QAbstractButton *b = m_sidePages->button(page))
        b->setChecked(true);
    // The page bar takes its colours from the theme, like Telemetry's.
    const QPalette p = palette();
    const QColor win = p.color(QPalette::Window), text = p.color(QPalette::WindowText), accent = p.color(QPalette::Highlight);
    auto mixed = [](const QColor &a, const QColor &b, double t) {
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t);
    };
    m_sideNav->setStyleSheet(QStringLiteral(
        "QWidget#sideNav QToolButton { border: none; border-bottom: 3px solid transparent; color: %1; padding: 9px 12px 7px 12px;"
        " font-weight: 600; background: transparent; }"
        "QWidget#sideNav QToolButton:hover { color: %2; }"
        "QWidget#sideNav QToolButton:checked { color: %2; border-bottom: 3px solid %3; }")
                                 .arg(mixed(win, text, 0.55).name(), text.name(), accent.name()));
}

// "Continue playing" chose a game: show it in the library, on the Play page.
void MainWindow::pickInLibrary(quint32 appid)
{
    if (!m_result)
        return;
    QSettings().setValue(QStringLiteral("side/page"), 0);
    // Twice at most: a search or the platform filter may hide the game; then they go.
    for (int attempt = 0; attempt < 2; ++attempt) {
        QAbstractItemModel *model = m_library->view()->model();
        for (int r = 0; r < model->rowCount(); ++r) {
            const QModelIndex i = model->index(r, 0);
            const int app = i.data(Role::App).toInt();
            if (app >= 0 && app < m_result->apps.size() && m_result->apps[app].appid == appid) {
                m_library->view()->setCurrentIndex(i);
                m_library->view()->scrollTo(i);
                return;
            }
        }
        m_search->clear();
        m_platformCombo->setCurrentIndex(0);
        applyFilter();
    }
}

// Moves a game, with what Steam's own move leaves behind, to another library.
void MainWindow::moveToLibrary(int app)
{
    if (!m_result || app < 0 || app >= m_result->apps.size())
        return;
    const AppEntry a = m_result->apps[app];
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Move %1").arg(a.name));
    auto *target = new QComboBox;
    for (int i = 0; i < m_result->libraries.size(); ++i) {
        const Library &l = m_result->libraries[i];
        if (!l.available || i == a.library)
            continue;
        const SpaceInfo sp = spaceFor(l.steamapps());
        target->addItem(sp.available >= 0 ? tr("%1  (%2 free)").arg(l.path, formatBytes(sp.available)) : l.path, i);
    }
    auto *info = new QLabel;
    info->setWordWrap(true);
    info->setTextFormat(Qt::RichText);
    info->setMinimumWidth(560);
    auto *steamNote = new QLabel;
    steamNote->setWordWrap(true);
    steamNote->setTextFormat(Qt::RichText);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Cancel);
    QPushButton *go = box->addButton(tr("Move"), QDialogButtonBox::AcceptRole);
    QPushButton *again = box->addButton(tr("Check again"), QDialogButtonBox::ActionRole);
    MovePlan plan;
    auto refresh = [&] {
        QString why;
        plan = planMove(*m_result, a, target->currentData().toInt(), &why);
        QStringList lines;
        if (plan.items.isEmpty()) {
            lines << QStringLiteral("<b>%1</b>").arg(tr("Cannot be moved: %1.").arg(why.toHtmlEscaped()));
        } else {
            lines << tr("From <code>%1</code> to <code>%2</code>:").arg(plan.fromLibrary.toHtmlEscaped(), plan.toLibrary.toHtmlEscaped());
            QStringList what;
            for (const MoveItem &m : plan.items) {
                const QString kind = m.kind == ItemKind::Install ? tr("game files")
                    : m.kind == ItemKind::Prefix ? tr("Proton prefix (saves, settings)")
                    : m.kind == ItemKind::ShaderCache ? tr("shader cache") : tr("workshop content");
                what << QStringLiteral("• %1%2").arg(kind, m.bytes >= 0 ? QStringLiteral(" — ") + formatBytes(m.bytes) : QString());
            }
            lines << what.join(QStringLiteral("<br>"));
            lines << (plan.sameFilesystem ? tr("Same filesystem: each folder is renamed, which takes a moment.")
                      : plan.bytes >= 0 ? tr("Another filesystem: %1 is copied, then the old copy is deleted. The game stays "
                                             "where it is until all of it is in place.").arg(formatBytes(plan.bytes))
                                        : tr("Another filesystem: everything is copied, then the old copy is deleted. The game "
                                             "stays where it is until all of it is in place."));
            lines << tr("Steam finds the game in its new library the next time it starts.");
        }
        info->setText(lines.join(QStringLiteral("<br><br>")));
        const bool steam = !steamPids().isEmpty();
        steamNote->setText(steam ? tr("<b>Steam is running.</b> Close it first (Steam → Exit): it keeps its own list of what "
                                      "is where, and would write it back.")
                                 : QString());
        steamNote->setVisible(steam);
        go->setEnabled(!plan.items.isEmpty() && !steam);
    };
    connect(target, &QComboBox::currentIndexChanged, &dlg, refresh);
    connect(again, &QPushButton::clicked, &dlg, refresh);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *form = new QFormLayout;
    form->addRow(tr("Move to:"), target);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(info);
    lay->addWidget(steamNote);
    lay->addWidget(box);
    refresh();
    if (target->count() == 0 || dlg.exec() != QDialog::Accepted || plan.items.isEmpty())
        return;
    // The last look, just before: nothing of the game may run, nor Steam.
    UseCheck use;
    for (const MoveItem &m : plan.items)
        use.users += (m.kind == ItemKind::Prefix ? checkPrefixUse(m.from) : checkPathUse(m.from)).users;
    if (use.inUse() || !steamPids().isEmpty()) {
        QMessageBox::warning(this, tr("Not moved"), use.inUse() ? tr("%1 is running. Close it first.").arg(a.name)
                                                                : tr("Steam has started in the meantime. Close it first."));
        return;
    }
    stopMeasuring();
    const MovePlan p = plan;
    const MoveResult r = runWithProgress<MoveResult>(this, tr("Moving %1…").arg(a.name),
                                                     [p](const std::atomic_bool *cancel, CopyProgress progress) {
                                                         return moveGame(p, cancel, progress);
                                                     });
    Operation op;
    op.action = QStringLiteral("move-game");
    op.appid = a.appid;
    op.app = a.name;
    op.source = p.fromLibrary;
    op.target = p.toLibrary;
    op.ok = r.ok;
    op.message = r.ok ? r.warning : r.error;
    op.bytes = p.bytes;
    m_db.add(op);
    if (!r.ok)
        QMessageBox::warning(this, tr("Not moved"), r.error + (r.warning.isEmpty() ? QString() : QStringLiteral("\n\n") + r.warning));
    else if (!r.warning.isEmpty())
        QMessageBox::information(this, tr("Moved"), r.warning);
    else
        statusBar()->showMessage(tr("%1 is now in %2.").arg(a.name, p.toLibrary), 10000);
    if (r.changed)
        rescan();
}

// A move that stopped half-way (the computer went off, a disk filled up): finish it.
void MainWindow::offerToFinishMoves()
{
    if (!m_result || m_movesOffered)
        return;
    const QStringList journals = interruptedMoves(*m_result);
    if (journals.isEmpty())
        return;
    m_movesOffered = true;
    if (QMessageBox::question(this, tr("Move not finished"),
                              tr("Moving a game to another library stopped half-way (%n move(s)). Finish now? Steam has to "
                                 "be closed.", nullptr, int(journals.size())))
        != QMessageBox::Yes)
        return;
    if (!steamPids().isEmpty()) {
        QMessageBox::information(this, tr("Move not finished"), tr("Close Steam first, then rescan."));
        m_movesOffered = false;
        return;
    }
    QStringList errors;
    bool changed = false;
    for (const QString &j : journals) {
        const MoveResult r = finishMove(j);
        changed = changed || r.changed;
        if (!r.ok)
            errors << r.error;
        else if (!r.warning.isEmpty())
            errors << r.warning;
    }
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Move not finished"), errors.join(QStringLiteral("\n\n")));
    else
        statusBar()->showMessage(tr("The interrupted move is finished."), 10000);
    if (changed || errors.isEmpty())
        rescan();
}
