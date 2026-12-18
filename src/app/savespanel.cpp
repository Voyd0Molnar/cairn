// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "savespanel.h"
#include "theme.h"

#include "manifest.h"
#include "launchpanel.h"
#include "progress.h"
#include "service.h"
#include "restore.h"
#include "sizes.h"
#include "variants.h"

#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMenu>
#include <QStackedWidget>
#include <QToolButton>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProgressDialog>
#include <QSaveFile>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

using namespace slc;

namespace {

// "⋯": the less used actions of a row, so the row shows only what is used most.
QToolButton *moreButton(QMenu *menu)
{
    auto *b = new QToolButton;
    b->setText(QStringLiteral("⋯"));
    b->setIcon(QIcon::fromTheme(QStringLiteral("overflow-menu"), QIcon::fromTheme(QStringLiteral("application-menu"))));
    b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setAutoRaise(true);
    b->setMenu(menu);
    b->setToolTip(QCoreApplication::translate("SavesPanel", "More"));
    return b;
}

QString esc(const QString &s) { return s.toHtmlEscaped(); }
QString when(const QDateTime &d) { return d.isValid() ? QLocale().toString(d, QLocale::ShortFormat) : QString(); }

QTableWidget *makeTable(const QStringList &headers)
{
    auto *t = new QTableWidget(0, int(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setStretchLastSection(true);
    t->setWordWrap(false);
    t->setAlternatingRowColors(true);
    return t;
}

QString originText(const QString &o)
{
    if (o == QLatin1String("manifest"))
        return QCoreApplication::translate("SavesPanel", "known save location (Ludusavi)");
    if (o == QLatin1String("prefix"))
        return QCoreApplication::translate("SavesPanel", "in the Proton prefix");
    if (o == QLatin1String("steam-cloud"))
        return QCoreApplication::translate("SavesPanel", "Steam Cloud files on this computer");
    if (o == QLatin1String("suggested"))
        return QCoreApplication::translate("SavesPanel", "guessed from the name — check it");
    return QCoreApplication::translate("SavesPanel", "added by you");
}

QString kindText(const QString &k)
{
    if (k == QLatin1String("auto"))
        return QCoreApplication::translate("SavesPanel", "automatic");
    if (k == QLatin1String("before-restore"))
        return QCoreApplication::translate("SavesPanel", "before a restore");
    if (k == QLatin1String("before-cleanup"))
        return QCoreApplication::translate("SavesPanel", "before a cleanup");
    return QCoreApplication::translate("SavesPanel", "manual");
}

} // namespace

QString SavesPanel::helpText()
{
    return tr("Backups are copies CAIRN keeps itself, apart from Steam Cloud. Found folders are "
              "a starting point: tick what holds the saves, and add folders for games that keep "
              "them elsewhere.");
}

SavesPanel::SavesPanel(LocalDb *db, QWidget *parent) : QWidget(parent), m_db(db)
{
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText(tr("Filter games"));
    m_filter->setClearButtonEnabled(true);
    auto *addGameBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add")), tr("Add a game…"));
    addGameBtn->setToolTip(tr("A game outside Steam: give it a name and the folders its saves are in"));
    auto *allBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-all")), tr("Back up all changed"));
    auto *topMenu = new QMenu(this);
    auto *optBtn = topMenu->addAction(QIcon::fromTheme(QStringLiteral("configure")), tr("Backup options…"));
    m_removeGame = topMenu->addAction(QIcon::fromTheme(QStringLiteral("list-remove")), tr("Remove game"));
    auto *top = new QHBoxLayout;
    top->addWidget(m_filter, 1);
    top->addWidget(addGameBtn);
    top->addWidget(allBtn);
    top->addWidget(moreButton(topMenu));

    m_gameTable = makeTable({tr("Game"), tr("Auto"), tr("Backups"), tr("Last backup")});
    // The name takes what is left; the small columns stay readable.
    m_gameTable->horizontalHeader()->setStretchLastSection(false);
    m_gameTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < 4; ++c)
        m_gameTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);

    m_title = new QLabel;
    Theme::heading(m_title, 2);
    m_title->setWordWrap(true); // a long game name wraps, never widens the window
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_info = new QLabel;
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_sourceTable = makeTable({tr("Back up"), tr("Folder"), tr("Found"), tr("Size")});
    auto *addFolderBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("folder-new")), tr("Add folder…"));
    auto *srcMenu = new QMenu(this);
    auto *openFolderBtn = srcMenu->addAction(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"));
    m_removeFolder = srcMenu->addAction(QIcon::fromTheme(QStringLiteral("list-remove")), tr("Remove folder"));
    m_program = srcMenu->addAction(QIcon::fromTheme(QStringLiteral("application-x-executable")), tr("Game's program…"));
    m_program->setToolTip(tr("The program (or folder) of a game added by hand, so CAIRN can tell when it runs and "
                             "back its saves up when it closes"));
    auto *srcBar = new QHBoxLayout;
    srcBar->addWidget(new QLabel(tr("<b>Save folders</b>")));
    srcBar->addStretch();
    srcBar->addWidget(addFolderBtn);
    srcBar->addWidget(moreButton(srcMenu));

    m_backupTable = makeTable({tr("Made"), tr("Kind"), tr("Note"), tr("Files"), tr("Size"), tr("Method")});
    m_backup = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save")), tr("Back up now"));
    m_restoreLatest = new QPushButton(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore latest"));
    auto *bakMenu = new QMenu(this);
    m_restore = bakMenu->addAction(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore selected…"));
    auto *openBackupBtn = bakMenu->addAction(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open"));
    bakMenu->addSeparator();
    m_delete = bakMenu->addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete…"));
    auto *bakBar = new QHBoxLayout;
    bakBar->addWidget(new QLabel(tr("<b>Backups</b>")));
    bakBar->addStretch();
    bakBar->addWidget(m_backup);
    bakBar->addWidget(m_restoreLatest);
    bakBar->addWidget(moreButton(bakMenu));

    m_autoCheck = new QCheckBox(tr("Back up automatically when the game closes"));
    m_autoCheck->setToolTip(tr("CAIRN looks once a minute whether the game runs; when it stops, the saves are backed "
                               "up if they changed. Works while CAIRN is open, or always with the background "
                               "service on (Backup options)."));
    auto *right = new QWidget;
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    m_playCustom = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")), tr("Play"));
    m_playCustom->setToolTip(tr("Starts the game added by hand: natively, or a Windows program through umu-run or Wine"));
    auto *titleRow = new QHBoxLayout;
    titleRow->addWidget(m_title, 1);
    titleRow->addWidget(m_playCustom);
    rl->addLayout(titleRow);
    rl->addWidget(m_autoCheck);
    rl->addWidget(m_info);
    rl->addLayout(srcBar);
    rl->addWidget(m_sourceTable, 1);
    rl->addLayout(bakBar);
    rl->addWidget(m_backupTable, 1);

    auto *pickHint = new QLabel(tr("Pick a game on the left to see where its saves are and its backups."));
    pickHint->setAlignment(Qt::AlignCenter);
    pickHint->setWordWrap(true);
    m_rightStack = new QStackedWidget;
    m_rightStack->addWidget(pickHint);
    m_rightStack->addWidget(right);
    auto *split = new QSplitter;
    split->addWidget(m_gameTable);
    split->addWidget(m_rightStack);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    split->setSizes({560, 760});

    auto *lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(split, 1);

    connect(m_filter, &QLineEdit::textChanged, this, &SavesPanel::fillGames);
    connect(m_gameTable, &QTableWidget::itemSelectionChanged, this, [this] {
        const QList<QTableWidgetItem *> sel = m_gameTable->selectedItems();
        select(sel.isEmpty() ? -1 : m_gameTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt());
    });
    connect(m_sourceTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
        const SaveGame *g = current();
        if (!g || it->column() != 0)
            return;
        const int i = it->data(Qt::UserRole).toInt();
        if (i < 0 || i >= m_sources.size())
            return;
        SaveSource &s = m_sources[i];
        s.enabled = it->checkState() == Qt::Checked;
        m_db->setSaveSource(g->key, {s.path, s.label, s.origin, s.enabled});
    });
    connect(m_sourceTable, &QTableWidget::itemSelectionChanged, this, [this] {
        const QList<QTableWidgetItem *> sel = m_sourceTable->selectedItems();
        const int i = sel.isEmpty() ? -1 : m_sourceTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt();
        m_removeFolder->setEnabled(i >= 0 && m_sources[i].origin == QLatin1String("manual"));
    });
    connect(m_backupTable, &QTableWidget::itemSelectionChanged, this, [this] {
        const bool has = !m_backupTable->selectedItems().isEmpty();
        m_restore->setEnabled(has);
        m_delete->setEnabled(has);
    });
    connect(addGameBtn, &QPushButton::clicked, this, &SavesPanel::addGame);
    connect(m_removeGame, &QAction::triggered, this, &SavesPanel::removeGame);
    connect(m_program, &QAction::triggered, this, &SavesPanel::pickProgram);
    connect(m_playCustom, &QPushButton::clicked, this, [this] {
        const SaveGame *g = current();
        if (!g || !g->custom)
            return;
        for (const Row &r : std::as_const(m_games))
            if (r.game.key == g->key) {
                const QString line = startCustomGame(this, g->name, r.program, false);
                if (!line.isEmpty())
                    emit status(line);
            }
    });
    connect(allBtn, &QPushButton::clicked, this, [this] { backUpAll(false); });
    connect(optBtn, &QAction::triggered, this, &SavesPanel::options);
    connect(addFolderBtn, &QPushButton::clicked, this, &SavesPanel::addFolder);
    connect(m_removeFolder, &QAction::triggered, this, &SavesPanel::removeFolder);
    connect(openFolderBtn, &QAction::triggered, this, [this] {
        const QList<QTableWidgetItem *> sel = m_sourceTable->selectedItems();
        if (!sel.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_sources[m_sourceTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt()].path));
    });
    connect(m_backup, &QPushButton::clicked, this, &SavesPanel::backUpNow);
    connect(m_restoreLatest, &QPushButton::clicked, this, [this] {
        if (const SaveGame *g = current())
            for (const SaveBackup &b : m_backups)
                if (b.kind != QLatin1String("before-restore") && b.kind != QLatin1String("before-cleanup")) {
                    restoreBackup(*g, b);
                    return;
                }
    });
    connect(m_autoCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (const SaveGame *g = current()) {
            m_db->setAutoBackup(g->key, on);
            m_autoKeys = m_db->autoBackupKeys();
            fillGames();
        }
    });
    connect(m_restore, &QAction::triggered, this, &SavesPanel::restoreSelected);
    connect(m_delete, &QAction::triggered, this, &SavesPanel::deleteSelected);
    connect(openBackupBtn, &QAction::triggered, this, [this] {
        const QList<QTableWidgetItem *> sel = m_backupTable->selectedItems();
        if (!sel.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_backups[m_backupTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt()].dir));
    });

    m_autoKeys = m_db->autoBackupKeys();
    m_watch = new QTimer(this);
    m_watch->setInterval(60 * 1000);
    connect(m_watch, &QTimer::timeout, this, &SavesPanel::watchGames);
    m_watch->start();
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (!serviceRunning()) // the service keeps its own schedule
            backUpAll(true);
    });
    connect(&m_auto, &QFutureWatcher<QString>::finished, this, [this] {
        if (m_autoDone) {
            const auto done = std::move(m_autoDone);
            m_autoDone = {};
            done();
        }
        fillGames();
        fillBackups();
        if (!m_queued.isEmpty()) {
            const QStringList next = m_queued.contains(QStringLiteral("*")) ? QStringList() : m_queued;
            m_queued.clear();
            QTimer::singleShot(0, this, [this, next] { backUpGames(next, true, QStringLiteral("auto")); });
        }
    });
    scheduleAuto();
    select(-1);
}

SavesPanel::~SavesPanel()
{
    // A background backup must not outlive the panel it reports to.
    if (m_autoCancel)
        m_autoCancel->store(true);
    m_auto.waitForFinished();
    m_autoDone = {};
}

QString SavesPanel::store() const
{
    return QSettings().value(QStringLiteral("saves/store"), defaultSaveStore()).toString();
}

void SavesPanel::setScan(const ScanResult *r, std::shared_ptr<const SaveManifest> manifest)
{
    m_r = r;
    m_manifest = std::move(manifest);
    rebuildGames();
}

void SavesPanel::rebuildGames()
{
    QString keep;
    if (const SaveGame *g = current())
        keep = g->key;
    m_games = saveGamesFrom(m_r ? *m_r : ScanResult(), *m_db);
    // Games that are gone (uninstalled, prefix cleaned up) but have backups: still restorable.
    QSet<QString> listed;
    for (const Row &r : std::as_const(m_games))
        listed.insert(r.game.key);
    for (const SaveBackup &b : listSaveBackups(store())) {
        if (listed.contains(b.key))
            continue;
        listed.insert(b.key);
        Row r;
        r.game.key = b.key;
        r.game.name = b.name;
        r.game.backupsOnly = true;
        if (b.key.startsWith(QLatin1String("steam-")) || b.key.startsWith(QLatin1String("shortcut-")))
            r.game.appid = b.key.section(QLatin1Char('-'), 1).toUInt();
        m_games.append(r);
    }
    std::sort(m_games.begin(), m_games.end(), [](const Row &a, const Row &b) {
        return a.game.name.compare(b.game.name, Qt::CaseInsensitive) < 0;
    });
    m_current = -1;
    for (int i = 0; i < m_games.size(); ++i)
        if (m_games[i].game.key == keep)
            m_current = i;
    fillGames();
}

void SavesPanel::fillGames()
{
    const QSignalBlocker b(m_gameTable);
    const QString f = m_filter->text().trimmed();
    QHash<QString, QPair<int, QDateTime>> stats;
    for (const SaveBackup &bk : listSaveBackups(store())) {
        auto &s = stats[bk.key];
        ++s.first;
        if (bk.created > s.second)
            s.second = bk.created;
    }
    m_gameTable->setSortingEnabled(false);
    m_gameTable->setRowCount(0);
    for (int i = 0; i < m_games.size(); ++i) {
        const SaveGame &g = m_games[i].game;
        if (!f.isEmpty() && !g.name.contains(f, Qt::CaseInsensitive))
            continue;
        const int row = m_gameTable->rowCount();
        m_gameTable->insertRow(row);
        auto *name = new QTableWidgetItem(g.custom ? g.name + tr("  (added by you)")
                                          : g.backupsOnly ? g.name + tr("  (only backups left)") : g.name);
        name->setData(Qt::UserRole, i);
        m_gameTable->setItem(row, 0, name);
        const auto s = stats.value(g.key);
        auto *autoItem = new QTableWidgetItem(m_autoKeys.contains(g.key) ? QStringLiteral("✓") : QString());
        autoItem->setTextAlignment(Qt::AlignCenter);
        m_gameTable->setItem(row, 1, autoItem);
        m_gameTable->setItem(row, 2, new QTableWidgetItem(s.first ? QString::number(s.first) : QString()));
        m_gameTable->setItem(row, 3, new QTableWidgetItem(when(s.second)));
        if (i == m_current)
            m_gameTable->selectRow(row);
    }

}

const SaveGame *SavesPanel::current() const
{
    return m_current >= 0 && m_current < m_games.size() ? &m_games[m_current].game : nullptr;
}

void SavesPanel::showApp(quint32 appid)
{
    m_filter->clear();
    for (int i = 0; i < m_games.size(); ++i)
        if (m_games[i].game.appid == appid && !m_games[i].game.custom) {
            m_current = i;
            fillGames();
            select(i);
            return;
        }
}

void SavesPanel::select(int i)
{
    m_current = i;
    const SaveGame *g = current();
    m_removeGame->setEnabled(g && g->custom);
    m_program->setEnabled(g && g->custom);
    bool hasProgram = false;
    if (g && g->custom)
        for (const Row &r : std::as_const(m_games))
            hasProgram = hasProgram || (r.game.key == g->key && !r.program.isEmpty());
    m_playCustom->setVisible(hasProgram);
    m_backup->setEnabled(g);
    m_rightStack->setCurrentIndex(g ? 1 : 0);
    if (!g) {
        m_title->setText(tr("Saves"));
        m_info->setText(tr("Select a game on the left."));
        m_autoCheck->setEnabled(false);
        m_sources.clear();
        fillSources();
        m_backups.clear();
        fillBackups();
        return;
    }
    m_title->setText(g->name);
    {
        const QSignalBlocker b(m_autoCheck);
        m_autoCheck->setChecked(m_autoKeys.contains(g->key));
    }
    m_autoCheck->setEnabled(!g->backupsOnly);
    m_backup->setEnabled(!g->backupsOnly);
    loadSources();
    fillBackups();
}

QList<SaveSource> SavesPanel::sourcesFor(const SaveGame &g) const
{
    Row row{g, {}, {}};
    for (const Row &r : m_games)
        if (r.game.key == g.key)
            row = r;
    return saveSourcesFor(row, m_r ? m_r->roots : QList<SteamRoot>(), m_db->saveSourceSettings(g.key), m_manifest.get());
}

void SavesPanel::loadSources()
{
    const SaveGame *g = current();
    m_sources = g ? sourcesFor(*g) : QList<SaveSource>();
    fillSources();
}

void SavesPanel::fillSources()
{
    const QSignalBlocker b(m_sourceTable);
    m_sourceTable->setRowCount(0);
    for (int i = 0; i < m_sources.size(); ++i) {
        const SaveSource &s = m_sources[i];
        const int row = m_sourceTable->rowCount();
        m_sourceTable->insertRow(row);
        auto *check = new QTableWidgetItem;
        check->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        check->setCheckState(s.enabled ? Qt::Checked : Qt::Unchecked);
        check->setData(Qt::UserRole, i);
        m_sourceTable->setItem(row, 0, check);
        auto *label = new QTableWidgetItem(s.label);
        label->setToolTip(s.path);
        m_sourceTable->setItem(row, 1, label);
        m_sourceTable->setItem(row, 2, new QTableWidgetItem(originText(s.origin)));
        const QFileInfo fi(s.path);
        if (fi.isFile()) {
            m_sourceTable->setItem(row, 3, new QTableWidgetItem(formatBytes(fi.size())));
        } else {
            const DirSize ds = measureDirectory(s.path);
            m_sourceTable->setItem(row, 3, new QTableWidgetItem(ds.exists ? formatBytes(ds.apparent) : tr("missing")));
        }
    }
    m_sourceTable->resizeColumnsToContents();
    m_removeFolder->setEnabled(false);

    const SaveGame *g = current();
    if (!g)
        return;
    QStringList info;
    if (g->backupsOnly)
        info << tr("This game is no longer on this computer; its backups below can still be restored to where the "
                   "saves were.");
    else if (m_sources.isEmpty())
        info << (g->custom ? tr("Add the folders where this game keeps its saves.")
                           : tr("No save folders found. If the game keeps saves elsewhere (often a native Linux game "
                                "or one that saves next to its files), add the folder."));
    if (!g->prefix.isEmpty())
        info << tr("Proton prefix: <code>%1</code>").arg(esc(g->prefix));
    if (g->custom) {
        QString program;
        for (const Row &r : m_games)
            if (r.game.key == g->key)
                program = r.program;
        info << (program.isEmpty() ? tr("Pick the game's program so automatic backups know when it closes.")
                                   : tr("Running is told by <code>%1</code>.").arg(esc(program)));
    }
    if (!m_manifest && !g->custom)
        info << tr("Exact save locations for over 20 000 games can be downloaded in Backup options.");
    info << tr("Backups go to <code>%1</code>.").arg(esc(store()));
    m_info->setText(info.join(QStringLiteral("<br>")));
}

void SavesPanel::fillBackups()
{
    const SaveGame *g = current();
    m_backups = g ? listSaveBackups(store(), g->key) : QList<SaveBackup>();
    m_backupTable->setRowCount(0);
    for (int i = 0; i < m_backups.size(); ++i) {
        const SaveBackup &b = m_backups[i];
        m_backupTable->insertRow(i);
        auto *made = new QTableWidgetItem(when(b.created));
        made->setData(Qt::UserRole, i);
        m_backupTable->setItem(i, 0, made);
        m_backupTable->setItem(i, 1, new QTableWidgetItem(kindText(b.kind)));
        m_backupTable->setItem(i, 2, new QTableWidgetItem(b.note));
        m_backupTable->setItem(i, 3, new QTableWidgetItem(QString::number(b.files)));
        m_backupTable->setItem(i, 4, new QTableWidgetItem(formatBytes(b.bytes)));
        m_backupTable->setItem(i, 5, new QTableWidgetItem(b.method));
        QStringList where;
        for (const SaveBackup::Entry &e : b.entries)
            where << e.label;
        made->setToolTip(where.join(QLatin1Char('\n')));
    }
    m_backupTable->resizeColumnsToContents();
    m_restore->setEnabled(false);
    m_delete->setEnabled(false);
    bool any = false;
    for (const SaveBackup &b : m_backups)
        any = any || (b.kind != QLatin1String("before-restore") && b.kind != QLatin1String("before-cleanup"));
    m_restoreLatest->setEnabled(any);
}

void SavesPanel::log(const QString &action, const SaveGame &g, const QString &source, const QString &target, bool ok,
                     const QString &message, qint64 bytes, const QString &method)
{
    Operation op;
    op.action = action;
    op.appid = g.appid;
    op.app = g.name;
    op.source = source;
    op.target = target;
    op.ok = ok;
    op.message = message;
    op.bytes = bytes;
    op.method = method;
    m_db->add(op);
}

void SavesPanel::prune(const SaveGame &g)
{
    const int keep = QSettings().value(QStringLiteral("saves/keep"), 0).toInt();
    QString err;
    for (const SaveBackup &b : pruneSaveBackups(store(), g.key, keep, &err))
        log(QStringLiteral("save-prune"), g, b.dir, QString(), true, tr("kept the newest %1").arg(keep), b.bytes);
}

void SavesPanel::backUpNow()
{
    const SaveGame *cg = current();
    if (!cg)
        return;
    const SaveGame g = *cg;
    bool ok = false;
    const QString note = QInputDialog::getText(this, tr("Back up saves"), tr("Note (optional):"), QLineEdit::Normal,
                                               QString(), &ok).trimmed();
    if (!ok)
        return;
    const QList<SaveSource> sources = m_sources;
    const QString st = store();
    SaveBackupResult r = runWithProgress<SaveBackupResult>(
        this, tr("Backing up the saves of %1…").arg(g.name), [=](const std::atomic_bool *cancel, CopyProgress progress) {
            return backupSaves(g, sources, st, QStringLiteral("manual"), note, true, cancel, progress);
        });
    if (r.ok && r.skipped) {
        if (QMessageBox::question(this, tr("No changes"),
                                  tr("The saves have not changed since the backup of %1. Make another one anyway?")
                                      .arg(when(r.backup.created)))
            != QMessageBox::Yes)
            return;
        r = runWithProgress<SaveBackupResult>(
            this, tr("Backing up the saves of %1…").arg(g.name), [=](const std::atomic_bool *cancel, CopyProgress progress) {
                return backupSaves(g, sources, st, QStringLiteral("manual"), note, false, cancel, progress);
            });
    }
    log(QStringLiteral("save-backup"), g, QString(), r.ok ? r.backup.dir : st, r.ok, r.ok ? note : r.error,
        r.ok ? r.backup.bytes : -1, r.backup.method);
    if (!r.ok) {
        QMessageBox::warning(this, tr("Backup failed"), r.error);
        return;
    }
    prune(g);
    fillGames();
    fillBackups();
    emit status(tr("Saves of %1 backed up: %n file(s), %2.", nullptr, int(r.backup.files)).arg(g.name, formatBytes(r.backup.bytes)));
}

void SavesPanel::restoreSelected()
{
    const SaveGame *cg = current();
    const QList<QTableWidgetItem *> sel = m_backupTable->selectedItems();
    if (!cg || sel.isEmpty())
        return;
    restoreBackup(*cg, m_backups[m_backupTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt()]);
}

void SavesPanel::restoreBackup(const SaveGame &g, const SaveBackup &b)
{

    // Never under a running game.
    while (true) {
        UseCheck use;
        for (const SaveBackup::Entry &e : b.entries)
            use.users += checkPathUse(e.path).users;
        if (!g.prefix.isEmpty())
            use.users += checkPrefixUse(g.prefix).users;
        // A native game runs from its install folder, not from its saves or a prefix.
        for (const Row &r : std::as_const(m_games))
            if (r.game.key == g.key) {
                if (!r.installPath.isEmpty())
                    use.users += checkPathUse(r.installPath).users;
                if (use.users.isEmpty() && gameRunning(r))
                    use.users << ProcessUse{0, QFileInfo(r.program).fileName(), tr("runs the game's program")};
            }
        if (!use.inUse())
            break;
        QStringList who;
        for (const ProcessUse &p : use.users)
            who << QStringLiteral("%1 (PID %2): %3").arg(p.name, QString::number(p.pid), p.reason);
        QMessageBox mb(QMessageBox::Warning, tr("Game running"), tr("%1 is running. Close it, then check again.").arg(g.name),
                       QMessageBox::Cancel, this);
        mb.setDetailedText(who.join(QLatin1Char('\n')));
        QPushButton *again = mb.addButton(tr("Check again"), QMessageBox::AcceptRole);
        mb.exec();
        if (mb.clickedButton() != again)
            return;
    }
    QString text = tr("<p>Put the saves of <b>%1</b> back as they were on %2?</p>").arg(esc(g.name), when(b.created));
    text += QStringLiteral("<ul>");
    for (const SaveBackup::Entry &e : b.entries)
        text += QStringLiteral("<li>%1</li>").arg(esc(e.label));
    text += QStringLiteral("</ul><p>") + tr("What is in these folders now is backed up first, so this can be undone.")
        + QStringLiteral("</p>");
    if (!g.custom)
        text += QStringLiteral("<p><small>")
            + tr("If the game uses Steam Cloud, Steam may offer its cloud copy at the next start; pick the files on "
                 "this computer to keep the restored saves.")
            + QStringLiteral("</small></p>");
    QMessageBox mb(QMessageBox::Question, tr("Restore saves"), text, QMessageBox::Cancel, this);
    QPushButton *go = mb.addButton(tr("Restore"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != go)
        return;

    const QString st = store();
    const SaveRestoreResult r = runWithProgress<SaveRestoreResult>(
        this, tr("Restoring the saves of %1…").arg(g.name), [=](const std::atomic_bool *cancel, CopyProgress progress) {
            return restoreSaves(b, g, st, cancel, progress);
        });
    log(QStringLiteral("save-restore"), g, b.dir, r.restored.join(QStringLiteral(", ")), r.ok,
        r.ok ? r.warning : r.error + (r.warning.isEmpty() ? QString() : QStringLiteral("; ") + r.warning), b.bytes);
    fillGames();
    fillBackups();
    loadSources();
    if (!r.ok) {
        QMessageBox::warning(this, tr("Restore failed"),
                             tr("%1\n\nFolders already put back: %2. The state before is in the backup marked "
                                "\"before a restore\".")
                                 .arg(r.error, r.restored.isEmpty() ? tr("none") : r.restored.join(QStringLiteral(", "))));
        return;
    }
    QMessageBox::information(this, tr("Saves restored"),
                             tr("The saves of %1 are back to %2.").arg(g.name, when(b.created))
                                 + (r.warning.isEmpty() ? QString() : QStringLiteral("\n\n") + r.warning));
}

void SavesPanel::deleteSelected()
{
    const SaveGame *cg = current();
    const QList<QTableWidgetItem *> sel = m_backupTable->selectedItems();
    if (!cg || sel.isEmpty())
        return;
    const SaveBackup b = m_backups[m_backupTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt()];
    QMessageBox mb(QMessageBox::Warning, tr("Delete backup"),
                   tr("<p>Delete the backup of <b>%1</b> from %2 (%3)?</p><p>This cannot be undone. The saves "
                      "themselves are not touched.</p>").arg(esc(cg->name), when(b.created), formatBytes(b.bytes)),
                   QMessageBox::Cancel, this);
    QPushButton *del = mb.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != del)
        return;
    QString err;
    const bool ok = deleteSaveBackup(b, &err);
    log(QStringLiteral("save-delete"), *cg, b.dir, QString(), ok, err, b.bytes);
    if (!ok)
        QMessageBox::warning(this, tr("Not deleted"), err);
    fillGames();
    fillBackups();
}

void SavesPanel::addFolder()
{
    const SaveGame *g = current();
    if (!g)
        return;
    QString start = QDir::homePath();
    if (!g->prefix.isEmpty())
        start = g->prefix + QStringLiteral("/pfx/drive_c/users/steamuser");
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Folder with the saves of %1").arg(g->name), start);
    if (dir.isEmpty())
        return;
    QString label = dir;
    label.replace(QDir::homePath(), QStringLiteral("~"));
    m_db->setSaveSource(g->key, {dir, label, QStringLiteral("manual"), true});
    loadSources();
}

void SavesPanel::removeFolder()
{
    const SaveGame *g = current();
    const QList<QTableWidgetItem *> sel = m_sourceTable->selectedItems();
    if (!g || sel.isEmpty())
        return;
    const SaveSource s = m_sources[m_sourceTable->item(sel.first()->row(), 0)->data(Qt::UserRole).toInt()];
    if (s.origin != QLatin1String("manual"))
        return;
    m_db->removeSaveSource(g->key, s.path); // only the entry in the list; the folder stays
    loadSources();
}

void SavesPanel::addGame()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Add a game"),
                                               tr("A game outside Steam (GOG, itch.io, Heroic, Lutris, emulators…).\n\nName:"),
                                               QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    const QString key = m_db->addCustomGame(name);
    if (key.isEmpty()) {
        QMessageBox::warning(this, tr("Add a game"), m_db->error());
        return;
    }
    rebuildGames();
    for (int i = 0; i < m_games.size(); ++i)
        if (m_games[i].game.key == key) {
            m_current = i;
            fillGames();
            select(i);
        }
    if (m_manifest && !m_sources.isEmpty())
        return; // the manifest knew it
    addFolder();
}

void SavesPanel::pickProgram()
{
    const SaveGame *g = current();
    if (!g || !g->custom)
        return;
    const QString key = g->key;
    const QString file = QFileDialog::getOpenFileName(this, tr("The program of %1").arg(g->name), QDir::homePath(),
                                                      tr("Programs (*.exe *.sh *.x86_64 *.AppImage *);;All files (*)"));
    if (file.isEmpty())
        return;
    m_db->setCustomGameProgram(key, file);
    rebuildGames();
    for (int i = 0; i < m_games.size(); ++i)
        if (m_games[i].game.key == key)
            select(i);
}

void SavesPanel::removeGame()
{
    const SaveGame *g = current();
    if (!g || !g->custom)
        return;
    if (QMessageBox::question(this, tr("Remove game"),
                              tr("Remove %1 from this list? Its backups stay in %2 and its save folders are not "
                                 "touched.").arg(g->name, store()))
        != QMessageBox::Yes)
        return;
    m_db->removeCustomGame(g->key);
    rebuildGames();
    select(-1);
}

void SavesPanel::options()
{
    QSettings s;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Backup options"));
    auto *dest = new QLineEdit(store());
    auto *browse = new QPushButton(tr("Choose…"));
    auto *destRow = new QHBoxLayout;
    destRow->addWidget(dest, 1);
    destRow->addWidget(browse);
    connect(browse, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, tr("Where backups go"), dest->text());
        if (!d.isEmpty())
            dest->setText(d);
    });
    auto *keep = new QSpinBox;
    keep->setRange(0, 999);
    keep->setSpecialValueText(tr("all"));
    keep->setValue(s.value(QStringLiteral("saves/keep"), 0).toInt());
    auto *onStart = new QCheckBox(tr("Back up changed saves when CAIRN starts"));
    onStart->setChecked(s.value(QStringLiteral("saves/onStart"), false).toBool());
    auto *every = new QSpinBox;
    every->setRange(0, 48);
    every->setSuffix(tr(" h"));
    every->setSpecialValueText(tr("never"));
    every->setValue(s.value(QStringLiteral("saves/everyHours"), 0).toInt());
    auto *svc = new ServiceSettings;
    connect(svc, &ServiceSettings::changed, this, &SavesPanel::status);
    auto *dbStatus = new QLabel(manifestStatus());
    dbStatus->setWordWrap(true);
    dbStatus->setTextFormat(Qt::RichText);
    dbStatus->setOpenExternalLinks(true);
    auto *dbGet = new QPushButton(QIcon::fromTheme(QStringLiteral("download")),
                                  m_manifest ? tr("Update the list") : tr("Download the list (17 MB)"));
    connect(dbGet, &QPushButton::clicked, &dlg, [this, &dlg, dbStatus, dbGet] {
        if (downloadManifest(&dlg)) {
            dbStatus->setText(manifestStatus());
            dbGet->setText(tr("Update the list"));
        }
    });
    auto *note = new QLabel(tr("A folder on another disk keeps saves safe if this one fails. On the same Btrfs, XFS "
                               "or ZFS disk backups are reflinks and take little space. Backups made before a "
                               "restore are never removed automatically."));
    note->setWordWrap(true);
    auto *form = new QFormLayout;
    form->addRow(tr("Backups go to:"), destRow);
    form->addRow(tr("Keep per game:"), keep);
    form->addRow(onStart);
    form->addRow(tr("Also every:"), every);
    form->addRow(note);
    form->addRow(new QLabel(tr("<b>Background service</b>")));
    form->addRow(svc);
    form->addRow(new QLabel(tr("<b>Where games keep their saves</b>")));
    form->addRow(dbStatus);
    form->addRow(dbGet);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.setMinimumWidth(560);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString d = QDir::cleanPath(dest->text().trimmed());
    s.setValue(QStringLiteral("saves/store"), d.isEmpty() || d == defaultSaveStore() ? QVariant() : QVariant(d));
    if (d.isEmpty() || d == defaultSaveStore())
        s.remove(QStringLiteral("saves/store"));
    s.setValue(QStringLiteral("saves/keep"), keep->value());
    s.setValue(QStringLiteral("saves/onStart"), onStart->isChecked());
    s.setValue(QStringLiteral("saves/everyHours"), every->value());
    s.sync(); // the service reads the same file
    svc->apply(this, [this](const QString &m) { emit status(m); });
    scheduleAuto();
    fillGames();
    if (current())
        select(m_current);
}

void SavesPanel::scheduleAuto()
{
    const int hours = QSettings().value(QStringLiteral("saves/everyHours"), 0).toInt();
    if (hours > 0)
        m_timer->start(hours * 3600 * 1000);
    else
        m_timer->stop();
}

void SavesPanel::backUpAll(bool quiet)
{
    backUpGames({}, quiet, quiet ? QStringLiteral("auto") : QStringLiteral("manual"));
}

void SavesPanel::backUpGames(const QStringList &keys, bool quiet, const QString &kind)
{
    if (!m_r)
        return;
    if (m_auto.isRunning()) {
        // A game closed while another backup runs: do it right after, do not drop it.
        if (quiet && kind == QLatin1String("auto")) {
            for (const QString &k : keys.isEmpty() ? QStringList{QStringLiteral("*")} : keys) {
                if (!m_queued.contains(k))
                    m_queued << k;
            }
        } else if (!quiet) {
            QMessageBox::information(this, tr("Back up all"), tr("A backup is running in the background; try again in a moment."));
        }
        return;
    }
    // Settings come from the database here, on the GUI thread; the work runs in the background.
    struct Job {
        Row row;
        QList<LocalDb::SaveSourceSetting> settings;
    };
    QList<Job> jobs;
    for (const Row &r : m_games)
        if (keys.isEmpty() || keys.contains(r.game.key))
            jobs.append({r, m_db->saveSourceSettings(r.game.key)});
    const std::shared_ptr<const SaveManifest> manifest = m_manifest;
    const QList<SteamRoot> roots = m_r->roots;
    const QString st = store();

    struct Outcome {
        QList<SaveBackup> made;
        int unchanged = 0;
        int nothing = 0;
        QStringList errors;
    };
    auto work = [jobs, roots, st, kind, manifest](const std::atomic_bool *cancel, CopyProgress progress) {
        Outcome o;
        for (const Job &j : jobs) {
            if (cancel && cancel->load())
                break;
            const SaveGame &game = j.row.game;
            const QList<SaveSource> src = saveSourcesFor(j.row, roots, j.settings, manifest.get());
            bool any = false;
            for (const SaveSource &s : src)
                any = any || (s.enabled && QFileInfo::exists(s.path));
            if (!any) {
                ++o.nothing;
                continue;
            }
            const SaveBackupResult r = backupSaves(game, src, st, kind, QString(), true, cancel, progress);
            if (!r.ok)
                o.errors << QStringLiteral("%1: %2").arg(game.name, r.error);
            else if (r.skipped)
                ++o.unchanged;
            else
                o.made << r.backup;
        }
        return o;
    };
    auto finish = [this, quiet](const Outcome &o) {
        for (const SaveBackup &b : o.made) {
            SaveGame g;
            g.key = b.key;
            g.name = b.name;
            log(QStringLiteral("save-backup"), g, QString(), b.dir, true, QString(), b.bytes, b.method);
            prune(g);
        }
        for (const QString &e : o.errors)
            log(QStringLiteral("save-backup"), SaveGame{}, QString(), QString(), false, e);
        const QString summary = tr("Saves: %1 backed up, %2 unchanged, %3 with no save folders").arg(
                                    QString::number(o.made.size()), QString::number(o.unchanged), QString::number(o.nothing))
            + (o.errors.isEmpty() ? QString() : tr(", %1 failed").arg(o.errors.size()));
        if (!quiet) {
            QMessageBox mb(o.errors.isEmpty() ? QMessageBox::Information : QMessageBox::Warning, tr("Back up all"),
                           summary + QLatin1Char('.'), QMessageBox::Ok, this);
            if (!o.errors.isEmpty())
                mb.setDetailedText(o.errors.join(QLatin1Char('\n')));
            mb.exec();
        }
        return summary;
    };
    if (quiet) {
        // In the background, without a dialog. The worker only copies; logging and the
        // status line happen here on the GUI thread once it has finished.
        auto outcome = std::make_shared<Outcome>();
        m_autoCancel = std::make_shared<std::atomic_bool>(false);
        auto cancel = m_autoCancel;
        m_autoDone = [this, outcome, finish] { emit status(finish(*outcome)); };
        m_auto.setFuture(QtConcurrent::run([work, outcome, cancel] {
            *outcome = work(cancel.get(), {});
            return QString();
        }));
        return;
    }
    const Outcome o = runWithProgress<Outcome>(this, tr("Backing up saves…"), work);
    emit status(finish(o));
    fillGames();
    fillBackups();
}

const SavesPanel::Row *SavesPanel::rowFor(quint32 appid) const
{
    const QString key = steamSaveKey(appid);
    for (const Row &r : m_games)
        if (r.game.key == key)
            return &r;
    return nullptr;
}

bool SavesPanel::isAuto(quint32 appid) const { return m_autoKeys.contains(steamSaveKey(appid)); }

void SavesPanel::setAuto(quint32 appid, bool on)
{
    m_db->setAutoBackup(steamSaveKey(appid), on);
    m_autoKeys = m_db->autoBackupKeys();
    fillGames();
    if (const SaveGame *g = current()) {
        const QSignalBlocker b(m_autoCheck);
        m_autoCheck->setChecked(m_autoKeys.contains(g->key));
    }
    emit status(on ? tr("Saves will be backed up when the game closes.") : tr("Automatic save backups are off for this game."));
}

bool SavesPanel::hasBackups(quint32 appid) const
{
    for (const SaveBackup &b : listSaveBackups(store(), steamSaveKey(appid)))
        if (b.kind != QLatin1String("before-restore") && b.kind != QLatin1String("before-cleanup"))
            return true;
    return false;
}

void SavesPanel::quickBackup(quint32 appid)
{
    const Row *r = rowFor(appid);
    if (!r)
        return;
    const SaveGame g = r->game;
    const QList<SaveSource> sources = sourcesFor(g);
    bool any = false;
    for (const SaveSource &s : sources)
        any = any || s.enabled;
    if (!any) {
        QMessageBox::information(this, tr("Back up saves"),
                                 tr("No save folders are known for %1 yet. Open the Saves tab to add one.").arg(g.name));
        return;
    }
    const QString st = store();
    const SaveBackupResult res = runWithProgress<SaveBackupResult>(
        this, tr("Backing up the saves of %1…").arg(g.name), [=](const std::atomic_bool *cancel, CopyProgress progress) {
            return backupSaves(g, sources, st, QStringLiteral("manual"), QString(), true, cancel, progress);
        });
    if (!res.ok) {
        log(QStringLiteral("save-backup"), g, QString(), st, false, res.error);
        QMessageBox::warning(this, tr("Backup failed"), res.error);
        return;
    }
    if (res.skipped) {
        emit status(tr("Saves of %1 have not changed since %2; nothing to do.")
                        .arg(g.name, QLocale().toString(res.backup.created, QLocale::ShortFormat)));
        return;
    }
    log(QStringLiteral("save-backup"), g, QString(), res.backup.dir, true, QString(), res.backup.bytes, res.backup.method);
    prune(g);
    fillGames();
    fillBackups();
    emit status(tr("Saves of %1 backed up: %n file(s), %2.", nullptr, int(res.backup.files)).arg(g.name, formatBytes(res.backup.bytes)));
}

void SavesPanel::restoreLatest(quint32 appid)
{
    const Row *r = rowFor(appid);
    if (!r)
        return;
    for (const SaveBackup &b : listSaveBackups(store(), r->game.key))
        if (b.kind != QLatin1String("before-restore") && b.kind != QLatin1String("before-cleanup")) {
            restoreBackup(r->game, b);
            return;
        }
    QMessageBox::information(this, tr("Restore saves"), tr("%1 has no save backups yet.").arg(r->game.name));
}

void SavesPanel::watchGames()
{
    if (m_autoKeys.isEmpty())
        return;
    // The background service does this when it runs; two watchers would back up twice.
    if (serviceRunning()) {
        m_running.clear();
        return;
    }
    QStringList closed;
    for (const Row &r : m_games) {
        if (!m_autoKeys.contains(r.game.key))
            continue;
        if (gameRunning(r))
            m_running.insert(r.game.key);
        else if (m_running.remove(r.game.key))
            closed << r.game.key; // was running at the last look, is not now
    }
    if (!closed.isEmpty())
        backUpGames(closed, true, QStringLiteral("auto"));
}

QString SavesPanel::manifestStatus() const
{
    const QString credit = tr("The list comes from the <a href=\"https://github.com/mtkennerly/ludusavi-manifest\">Ludusavi "
                              "manifest</a>, built from PCGamingWiki. It is downloaded only when you ask, from GitHub.");
    const QFileInfo fi(SaveManifest::defaultPath());
    if (m_manifest)
        return tr("Exact save locations are known for %1 games (list from %2).")
                   .arg(QLocale().toString(m_manifest->size()), QLocale().toString(fi.lastModified(), QLocale::ShortFormat))
            + QStringLiteral(" ") + credit;
    return tr("Without the list, save folders are guessed from the prefix and the game's name.") + QStringLiteral(" ") + credit;
}

bool SavesPanel::downloadManifest(QWidget *parent)
{
    QNetworkAccessManager net;
    QNetworkRequest req(SaveManifest::downloadUrl());
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("cairn/%1").arg(QStringLiteral(SLC_VERSION)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60 * 1000);
    QProgressDialog pd(tr("Downloading save locations…"), tr("Cancel"), 0, 0, parent);
    pd.setWindowModality(Qt::WindowModal);
    pd.setMinimumDuration(0);
    QNetworkReply *reply = net.get(req);
    connect(reply, &QNetworkReply::downloadProgress, &pd, [&pd](qint64 got, qint64 total) {
        pd.setMaximum(total > 0 ? int(total / 1024) : 0);
        pd.setValue(int(got / 1024));
    });
    connect(&pd, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    pd.reset();
    const QByteArray data = reply->readAll();
    const bool failed = reply->error() != QNetworkReply::NoError;
    const QString netError = reply->errorString();
    reply->deleteLater();
    if (failed) {
        if (!pd.wasCanceled())
            QMessageBox::warning(parent, tr("Download failed"), netError);
        return false;
    }
    auto m = std::make_shared<SaveManifest>();
    QString err;
    if (!m->parse(data, &err)) {
        QMessageBox::warning(parent, tr("Download failed"), tr("The list could not be read: %1").arg(err));
        return false;
    }
    const QString path = SaveManifest::defaultPath();
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        QMessageBox::warning(parent, tr("Download failed"), tr("Cannot write %1: %2").arg(path, f.errorString()));
        return false;
    }
    m_manifest = m;
    emit manifestChanged(m_manifest);
    rebuildGames();
    if (current())
        select(m_current);
    emit status(tr("Save locations for %1 games downloaded.").arg(QLocale().toString(m->size())));
    return true;
}
