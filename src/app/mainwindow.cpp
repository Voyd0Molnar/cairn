#include "mainwindow.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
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
    setWindowTitle(tr("Steam Library Cartographer"));
    setWindowIcon(QIcon::fromTheme(QStringLiteral("io.github.re_v0.SteamLibraryCartographer"),
                                   QIcon::fromTheme(QStringLiteral("folder-games"))));
    buildUi();

    m_totalsTimer = new QTimer(this);
    m_totalsTimer->setInterval(300);
    connect(m_totalsTimer, &QTimer::timeout, this, [this] { m_models.refreshTotals(); updateSummary(); });
    connect(&m_scanWatcher, &QFutureWatcher<ScanResult>::finished, this, &MainWindow::scanFinished);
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
    m_rescanAct = tb->addAction(QIcon::fromTheme(QStringLiteral("view-refresh")), tr("Rescan"), this, &MainWindow::rescan);
    m_rescanAct->setShortcut(QKeySequence::Refresh);
    m_stopAct = tb->addAction(QIcon::fromTheme(QStringLiteral("process-stop")), tr("Stop measuring"), this,
                              &MainWindow::stopMeasuring);
    m_stopAct->setEnabled(false);
    m_createPointAct = tb->addAction(QIcon::fromTheme(QStringLiteral("document-save-as")), tr("Create restore point…"),
                                     this, &MainWindow::createRestorePoint);
    m_createPointAct->setEnabled(false);
    m_createPointAct->setToolTip(tr("Save a copy of the selected game's Proton prefix"));
    tb->addSeparator();

    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Search name, AppID or path"));
    m_search->setClearButtonEnabled(true);
    m_search->setMaximumWidth(280);
    tb->addWidget(m_search);
    m_libraryCombo = new QComboBox;
    m_libraryCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_libraryCombo->setMaximumWidth(360);
    tb->addWidget(m_libraryCombo);
    m_fsCombo = new QComboBox;
    m_fsCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    tb->addWidget(m_fsCombo);
    m_modeCombo = new QComboBox;
    m_modeCombo->addItem(tr("Everything"), int(Filter::All));
    m_modeCombo->addItem(tr("Leftovers only"), int(Filter::Leftovers));
    m_modeCombo->addItem(tr("Installed"), int(Filter::Installed));
    m_modeCombo->addItem(tr("Not installed"), int(Filter::NotInstalled));
    tb->addWidget(m_modeCombo);
    m_toolsCheck = new QCheckBox(tr("Proton and runtimes"));
    m_toolsCheck->setChecked(true);
    tb->addWidget(m_toolsCheck);

    connect(m_search, &QLineEdit::textChanged, this, &MainWindow::applyFilter);
    connect(m_libraryCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_fsCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, &MainWindow::applyFilter);
    connect(m_toolsCheck, &QCheckBox::toggled, this, &MainWindow::applyFilter);

    m_treeFilter = new MapFilter(this);
    m_treeFilter->setSourceModel(m_models.tree());
    m_tree = new QTreeView;
    m_tree->setModel(m_treeFilter);
    m_tree->setSortingEnabled(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->sortByColumn(MapModels::TName, Qt::AscendingOrder);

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

    m_restore = new RestorePanel;
    connect(m_restore, &RestorePanel::prefixChanged, this, &MainWindow::rescan);

    m_tabs = new QTabWidget;
    m_tabs->addTab(m_tree, QIcon::fromTheme(QStringLiteral("folder-tree"), QIcon::fromTheme(QStringLiteral("view-list-tree"))), tr("Map"));
    m_tabs->addTab(m_table, QIcon::fromTheme(QStringLiteral("view-list-details")), tr("Table"));
    m_tabs->addTab(m_restore, QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore points"));
    m_tabs->addTab(m_problems, QIcon::fromTheme(QStringLiteral("dialog-warning")), tr("Problems"));
    m_tabs->addTab(m_restore->logWidget(), QIcon::fromTheme(QStringLiteral("view-history"), QIcon::fromTheme(QStringLiteral("document-open-recent"))), tr("Log"));

    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_tree), static_cast<QAbstractItemView *>(m_table)}) {
        v->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(v, &QWidget::customContextMenuRequested, this, [this, v](const QPoint &pos) { contextMenu(v, pos); });
    }

    m_details = new QTextBrowser;
    m_details->setOpenLinks(false);
    auto *openBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"));
    auto *copyBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy path"));
    connect(openBtn, &QPushButton::clicked, this, &MainWindow::openSelected);
    connect(copyBtn, &QPushButton::clicked, this, &MainWindow::copySelected);
    auto *btns = new QHBoxLayout;
    btns->addWidget(openBtn);
    btns->addWidget(copyBtn);
    btns->addStretch();
    auto *detailBox = new QWidget;
    auto *dl = new QVBoxLayout(detailBox);
    dl->setContentsMargins(0, 0, 0, 0);
    dl->addWidget(m_details);
    dl->addLayout(btns);

    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(m_tabs);
    split->addWidget(detailBox);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 1);
    setCentralWidget(split);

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
    m_progress = new QProgressBar;
    m_progress->setMaximumWidth(260);
    m_progress->setTextVisible(true);
    m_progress->hide();
    statusBar()->addWidget(m_summary, 1);
    statusBar()->addPermanentWidget(m_progress);
    resize(1280, 820);

    QSettings s;
    m_tree->header()->restoreState(s.value(QStringLiteral("window/tree")).toByteArray());
    m_table->horizontalHeader()->restoreState(s.value(QStringLiteral("window/table")).toByteArray());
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
    m_scanWatcher.setFuture(QtConcurrent::run([opt] { return scanSteam(opt); }));
}

void MainWindow::scanFinished()
{
    m_rescanAct->setEnabled(true);
    m_models.build(nullptr);
    m_restore->setScan(nullptr);
    m_curApp = m_curItem = -1;
    m_result = std::make_unique<ScanResult>(m_scanWatcher.result());
    m_treeFilter->setScan(m_result.get());
    m_tableFilter->setScan(m_result.get());
    m_models.build(m_result.get());
    m_restore->setScan(m_result.get());
    updateActions();
    fillFilterCombos();
    fillProblems();
    applyFilter();
    m_tree->expandToDepth(1);
    for (int c = 0; c < MapModels::TPath; ++c)
        m_tree->resizeColumnToContents(c);
    m_table->resizeColumnsToContents();
    fitSizeColumns();
    m_details->setHtml(tr("<p>Select a disk, library, game or folder to see where it lives.</p>"
                          "<p>Scanning only reads. Restore points are made and used only when you ask, "
                          "and every change is listed in the Log tab.</p>"));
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
    m_progress->setFormat(tr("Measuring %v / %m"));
    m_progress->show();
    m_stopAct->setEnabled(true);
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
                                   tr("Size is incomplete: %1.").arg(d.sizeNote), d.path, m_result->apps[app].appid});
        fillProblems();
    }
    m_models.itemMeasured(app, item);
    m_progress->setValue(++m_measureDone);
}

void MainWindow::measuringDone()
{
    m_totalsTimer->stop();
    m_stopAct->setEnabled(false);
    m_progress->hide();
    // Queued results may still be in flight; refresh once they have landed.
    QTimer::singleShot(0, this, [this] {
        m_models.refreshTotals();
        updateSummary();
        if (m_tableFilter)
            m_tableFilter->invalidate();
        fitSizeColumns();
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
    m_problems->setSortingEnabled(false);
    m_problems->setRowCount(int(m_result->problems.size()));
    for (int i = 0; i < m_result->problems.size(); ++i) {
        const Problem &p = m_result->problems[i];
        static const QHash<int, QString> icons{{Problem::Info, QStringLiteral("dialog-information")},
                                               {Problem::Warning, QStringLiteral("dialog-warning")},
                                               {Problem::Error, QStringLiteral("dialog-error")}};
        auto *sev = new QTableWidgetItem(QIcon::fromTheme(icons.value(p.severity)), severityText(p.severity));
        sev->setData(Qt::UserRole, int(p.severity));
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
    int warnings = 0;
    for (const Problem &p : m_result->problems)
        warnings += p.severity != Problem::Info;
    m_tabs->setTabText(m_tabs->indexOf(m_problems), warnings ? tr("Problems (%1 · %2 need attention)").arg(m_result->problems.size()).arg(warnings)
                                   : tr("Problems (%1)").arg(m_result->problems.size()));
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
    QString s = tr("%n library(ies)", nullptr, int(m_result->libraries.size()));
    if (unavailable)
        s += tr(" (%1 unavailable)").arg(unavailable);
    s += tr(" · %n installed game(s)", nullptr, installed);
    s += tr(" · %1 measured").arg(formatBytes(total));
    s += tr(" · leftovers %1").arg(formatBytes(leftovers));
    s += tr(" · scanned %1").arg(QLocale().toString(m_result->finished.time(), QLocale::ShortFormat));
    m_summary->setText(s);
}

void MainWindow::showDetails(const QModelIndex &proxyIndex)
{
    m_selectedPath.clear();
    m_curApp = proxyIndex.isValid() ? proxyIndex.data(Role::App).toInt() : -1;
    m_curItem = proxyIndex.isValid() ? proxyIndex.data(Role::Item).toInt() : -1;
    updateActions();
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
        html = QStringLiteral("<h3>%1</h3><table>").arg(esc(a.name));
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
        html += QStringLiteral("</table><table cellpadding='3' style='margin-top:8px'>"
                               "<tr><th align='left'>%1</th><th align='left'>%2</th><th align='right'>%3</th>"
                               "<th align='left'>%4</th></tr>")
                    .arg(tr("Data"), tr("Where"), tr("Size"), tr("Notes"));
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
            QString size = d.bytes >= 0 ? formatBytes(d.bytes) : (d.exists ? QStringLiteral("…") : QString());
            if (d.apparentBytes >= 0 && d.apparentBytes != d.bytes)
                size += QStringLiteral("<br><small>%1</small>").arg(tr("%1 apparent").arg(formatBytes(d.apparentBytes)));
            const bool sel = type == NodeType::Item && i == item;
            html += QStringLiteral("<tr%5><td>%1</td><td><code>%2</code></td><td align='right'>%3</td><td>%4</td></tr>")
                        .arg(esc(itemKindText(d.kind)), esc(d.path), size, notes.join(QStringLiteral(" · ")),
                             sel ? QStringLiteral(" style='background-color:palette(highlight)'") : QString());
        }
        html += QStringLiteral("</table>");
        for (const QString &n : a.notes)
            html += QStringLiteral("<p><i>%1</i></p>").arg(esc(n));
        if (a.status != AppStatus::Unmanaged) {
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
        QAction *create = menu.addAction(QIcon::fromTheme(QStringLiteral("document-save-as")), tr("Create restore point…"),
                                         this, [this, app, item] { m_restore->createFor(app, item); });
        create->setEnabled(hasPrefix(a, item));
        if (a.status != AppStatus::Unmanaged && !m_restore->pointsFor(a.appid).isEmpty()) {
            const quint32 id = a.appid;
            menu.addAction(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Show restore points"), this, [this, id] {
                m_restore->showApp(id);
                m_tabs->setCurrentWidget(m_restore);
            });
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
