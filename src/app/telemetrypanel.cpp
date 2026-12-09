// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "telemetrypanel.h"

#include "charts.h"
#include "covers.h"
#include "performancepanel.h"
#include "sizes.h"
#include "sysmetrics.h"

#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QRadioButton>
#include <QSpinBox>
#include <QEvent>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QToolButton>
#include <QtConcurrent>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace slc;

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }
QString when(const QDateTime &d) { return d.isValid() ? QLocale().toString(d, QLocale::ShortFormat) : QString(); }

QColor mixColor(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

enum Sort { ByPlaytime, ByRecent, ByLastPlayed, ByFps = 4, ByRuns }; // 3 was by name: playtime in name order says nothing
enum Show { AllGames, Installed, LinuxNative, ThroughProton, Recorded, PlayedRecently };

} // namespace

TelemetryPanel::TelemetryPanel(QWidget *parent) : QWidget(parent)
{
    m_sourceLabel = new QLabel;
    m_sourceLabel->setWordWrap(true);
    m_sourceLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_tTotal = new StatTile(tr("Played in total"));
    m_tGames = new StatTile(tr("Games played"));
    m_tRecent = new StatTile(tr("Last two weeks"));
    m_tSessions = new StatTile(tr("Recorded sessions"));
    auto *tiles = new QHBoxLayout;
    for (StatTile *t : {m_tTotal, m_tGames, m_tRecent, m_tSessions})
        tiles->addWidget(t);

    auto heading = [](const QString &t) {
        auto *l = new QLabel(QStringLiteral("<b>%1</b>").arg(t));
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * 1.15);
        l->setFont(f);
        return l;
    };

    // Games: find, sort and narrow down, then pick one to see its runs.
    QSettings st;
    m_gamesTitle = heading(tr("Games"));
    m_search = new QLineEdit;
    m_search->setPlaceholderText(tr("Find a game"));
    m_search->setClearButtonEnabled(true);
    m_sort = new QComboBox;
    m_sort->addItem(tr("Most played"), ByPlaytime);
    m_sort->addItem(tr("Most played lately (2 weeks)"), ByRecent);
    m_sort->addItem(tr("Last played"), ByLastPlayed);
    m_sort->addItem(tr("Highest average FPS"), ByFps);
    m_sort->addItem(tr("Most recorded runs"), ByRuns);
    m_sort->setCurrentIndex(qMax(0, m_sort->findData(st.value(QStringLiteral("telemetry/sort"), ByPlaytime))));
    m_filter = new QComboBox;
    m_filter->addItem(tr("All games"), AllGames);
    m_filter->addItem(tr("Installed"), Installed);
    m_filter->addItem(tr("Linux native"), LinuxNative);
    m_filter->addItem(tr("Windows (Proton)"), ThroughProton);
    m_filter->addItem(tr("With recorded runs"), Recorded);
    m_filter->addItem(tr("Played in the last 2 weeks"), PlayedRecently);
    m_filter->setCurrentIndex(qMax(0, m_filter->findData(st.value(QStringLiteral("telemetry/show"), AllGames))));
    m_count = new QComboBox;
    for (int n : {12, 25, 50, 0})
        m_count->addItem(n ? tr("top %1").arg(n) : tr("all"), n);
    m_count->setCurrentIndex(qMax(0, m_count->findData(st.value(QStringLiteral("telemetry/count"), 12))));
    auto *gameBar = new QHBoxLayout;
    gameBar->addWidget(m_gamesTitle);
    gameBar->addSpacing(10);
    gameBar->addWidget(m_search, 1);
    gameBar->addWidget(m_sort);
    gameBar->addWidget(m_filter);
    gameBar->addWidget(m_count);
    // Games Steam's files no longer name: one click looks them up.
    m_namesBar = new QWidget;
    auto *nb = new QHBoxLayout(m_namesBar);
    nb->setContentsMargins(0, 0, 0, 0);
    m_namesText = new QLabel;
    m_namesButton = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-find")), tr("Look up their names on Steam"));
    m_namesButton->setToolTip(tr("Asks store.steampowered.com for the name of each; only the AppIDs are sent. The names "
                                 "are kept on this computer."));
    nb->addWidget(m_namesText, 1);
    nb->addWidget(m_namesButton);
    m_namesBar->hide();
    connect(m_namesButton, &QPushButton::clicked, this, [this] {
        QList<quint32> ids;
        for (const GameRow &r : std::as_const(m_rows))
            if (!r.named && !m_gone.contains(r.appid))
                ids << r.appid;
        m_namesButton->setEnabled(false);
        m_namesText->setText(tr("Looking up %n name(s)…", nullptr, int(ids.size())));
        emit lookUpNames(ids);
    });
    m_slowAll = new QLabel;
    m_slowAll->setWordWrap(true);
    m_slowAll->setTextFormat(Qt::RichText);
    m_slowAll->hide();
    connect(m_slowAll, &QLabel::linkActivated, this, [this](const QString &id) { focusGame(id.toUInt()); });
    m_slowOne = new QLabel;
    m_slowOne->setWordWrap(true);
    m_slowOne->setTextFormat(Qt::RichText);
    m_slowOne->hide();
    m_top = new BarChart;
    m_timelineTitle = heading(tr("When you last played"));
    m_timeline = new TimelineChart;

    m_focusTitle = heading(tr("Frame times"));
    m_sessionPick = new QComboBox;
    m_sessionPick->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_frametime = new LineChart;
    m_fpsHist = new Histogram;
    m_sessionStats = new QLabel;
    m_sessionStats->setWordWrap(true);
    auto *sessionRow = new QHBoxLayout;
    sessionRow->addWidget(m_focusTitle, 1);
    sessionRow->addWidget(m_sessionPick);
    m_detailsOn = st.value(QStringLiteral("telemetry/details"), false).toBool();
    m_details = new QToolButton;
    m_details->setText(tr("Details"));
    m_details->setCheckable(true);
    m_details->setChecked(m_detailsOn);
    m_details->setToolTip(tr("The spread of FPS, CPU and GPU over the run, and runs compared."));
    m_details->hide();
    connect(m_details, &QToolButton::toggled, this, [this](bool on) {
        m_detailsOn = on;
        QSettings().setValue(QStringLiteral("telemetry/details"), on);
        applyDetail();
    });
    sessionRow->addWidget(m_details);
    auto *copyLaunch = m_copyLaunch = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy launch option"));
    copyLaunch->setToolTip(tr("Copies %1. Paste it into the game's Launch Options in Steam (Properties → General); "
                              "the next time you play, CAIRN records every frame.").arg(frameLaunchOption()));
    connect(copyLaunch, &QPushButton::clicked, this, [] { QGuiApplication::clipboard()->setText(frameLaunchOption()); });
    sessionRow->addWidget(copyLaunch);
    m_deleteRun = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete this run"));
    m_deleteRun->setToolTip(tr("Deletes the recorded logs of the chosen run (its frame times and CPU/GPU) for good."));
    m_deleteRun->hide();
    connect(m_deleteRun, &QPushButton::clicked, this, &TelemetryPanel::deleteRun);
    sessionRow->addWidget(m_deleteRun);
    auto *charts = m_chartsGrid = new QGridLayout;
    charts->addWidget(m_frametime, 0, 0);
    charts->addWidget(m_fpsHist, 0, 1);
    charts->setColumnStretch(0, 3);
    charts->setColumnStretch(1, 1);

    m_sysBox = new QWidget;
    auto *sysLay = new QGridLayout(m_sysBox);
    sysLay->setContentsMargins(0, 6, 0, 0);
    m_sysTitle = heading(QString());
    sysLay->addWidget(m_sysTitle, 0, 0, 1, 3);
    for (int k = 0; k < 6; ++k) {
        auto *c = new LineChart;
        c->setMinimumHeight(150);
        c->setMaximumHeight(190);
        m_sysCharts << c;
        sysLay->addWidget(c, 1 + k / 3, k % 3);
    }
    m_sysBox->hide();

    auto *page = new QWidget;
    auto *pl = new QVBoxLayout(page);
    pl->setContentsMargins(16, 14, 16, 14);
    pl->setSpacing(10);
    pl->addLayout(tiles);
    pl->addLayout(gameBar);
    pl->addWidget(m_namesBar);
    pl->addWidget(m_slowAll);
    pl->addWidget(m_top);
    pl->addWidget(m_timelineTitle);
    pl->addWidget(m_timeline);
    pl->addLayout(sessionRow);
    pl->addWidget(m_slowOne);
    pl->addLayout(charts);
    pl->addWidget(m_sessionStats);
    m_sysSummary = new QLabel;
    m_sysSummary->setWordWrap(true);
    m_sysSummary->setTextFormat(Qt::RichText);
    m_sysSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_sysSummary->hide();
    pl->addWidget(m_sysSummary);
    pl->addWidget(m_sysBox);
    // Proton A/B.
    m_compareBox = new QWidget;
    auto *cl = new QVBoxLayout(m_compareBox);
    cl->setContentsMargins(0, 8, 0, 0);
    m_byToolTitle = heading(tr("Proton versions compared"));
    m_byTool = new BarChart;
    m_runA = new QComboBox;
    m_runB = new QComboBox;
    for (QComboBox *c : {m_runA, m_runB})
        c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_abBox = new QWidget;
    auto *abLay = new QVBoxLayout(m_abBox);
    abLay->setContentsMargins(0, 0, 0, 0);
    auto *abRow = new QHBoxLayout;
    abRow->addWidget(heading(tr("Compare two runs")));
    abRow->addSpacing(10);
    abRow->addWidget(new QLabel(QStringLiteral("A")));
    abRow->addWidget(m_runA);
    abRow->addSpacing(10);
    abRow->addWidget(new QLabel(QStringLiteral("B")));
    abRow->addWidget(m_runB);
    abRow->addStretch();
    m_ab = new QLabel;
    m_ab->setTextFormat(Qt::RichText);
    m_ab->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cl->addWidget(m_byToolTitle);
    cl->addWidget(m_byTool);
    abLay->addLayout(abRow);
    abLay->addWidget(m_ab);
    cl->addWidget(m_abBox);
    m_compareBox->hide();
    pl->addWidget(m_compareBox);
    connect(m_runA, &QComboBox::currentIndexChanged, this, &TelemetryPanel::showAB);
    connect(m_runB, &QComboBox::currentIndexChanged, this, &TelemetryPanel::showAB);
    // What the recorded runs take on disk, with a way to clean them up.
    m_storage = new QLabel;
    m_storage->setWordWrap(true);
    m_cleanUp = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-history")), tr("Clean up…"));
    m_cleanUp->setToolTip(tr("Deletes recorded runs: older ones, one game's, or all of them."));
    connect(m_cleanUp, &QPushButton::clicked, this, &TelemetryPanel::cleanUp);
    m_keep = new QComboBox;
    for (int d : {0, 7, 14, 30, 90, 365})
        m_keep->addItem(d == 0 ? tr("for good") : tr("for %n day(s)", nullptr, d), d);
    m_keep->setCurrentIndex(qMax(0, m_keep->findData(recordingKeepDays())));
    m_keep->setToolTip(tr("Older runs are deleted on their own: by the game monitor service (hourly) and when this page "
                          "opens. Recordings made with Record stay."));
    connect(m_keep, &QComboBox::activated, this, [this] {
        const int days = m_keep->currentData().toInt();
        if (days > 0) {
            const QDateTime cut = QDateTime::currentDateTime().addDays(-days);
            int n = 0;
            qint64 bytes = 0;
            for (const RecordingFile &f : recordingFiles(frameLogFolder(), metricsLogFolder()))
                if (!f.manual && f.modified < cut) {
                    ++n;
                    bytes += f.size;
                }
            if (n && QMessageBox::question(this, tr("Keep recorded runs"),
                                           tr("%n recorded log(s) are older than that (%1) and will be deleted for good now. "
                                              "Go ahead?", nullptr, n).arg(formatBytes(bytes)),
                                           QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                         != QMessageBox::Yes) {
                const QSignalBlocker b(m_keep);
                m_keep->setCurrentIndex(qMax(0, m_keep->findData(recordingKeepDays())));
                return;
            }
        }
        setRecordingKeepDays(days);
        QSettings().sync(); // the service reads the same file
        reloadSessions();   // prunes first
    });
    auto *storageRow = new QHBoxLayout;
    storageRow->setContentsMargins(0, 8, 0, 0);
    storageRow->addWidget(m_storage, 1);
    storageRow->addWidget(new QLabel(tr("Keep runs")));
    storageRow->addWidget(m_keep);
    storageRow->addWidget(m_cleanUp);
    pl->addLayout(storageRow);
    pl->addWidget(m_sourceLabel);
    pl->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    // Two pages under a flat top bar: live performance, and games over time.
    m_perf = new PerformancePanel;
    m_stack = new QStackedWidget;
    m_stack->addWidget(m_perf);
    m_stack->addWidget(scroll);
    m_nav = new QWidget;
    m_nav->setObjectName(QStringLiteral("perfNav"));
    auto *nl = new QHBoxLayout(m_nav);
    nl->setContentsMargins(8, 0, 8, 0);
    nl->setSpacing(0);
    m_pages = new QButtonGroup(this);
    int i = 0;
    for (const QString &name : {tr("Performance"), tr("Games")}) {
        auto *b = new QToolButton;
        b->setText(name.toUpper());
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        m_pages->addButton(b, i++);
        nl->addWidget(b);
    }
    nl->addStretch();
    const int startPage = st.value(QStringLiteral("perf/page"), 0).toInt() == 1 ? 1 : 0;
    m_pages->button(startPage)->setChecked(true);
    m_stack->setCurrentIndex(startPage);
    connect(m_pages, &QButtonGroup::idClicked, this, [this](int id) {
        m_stack->setCurrentIndex(id);
        QSettings().setValue(QStringLiteral("perf/page"), id);
    });
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_nav);
    lay->addWidget(m_stack, 1);
    restyle();
    m_reload = new QFutureWatcher<QList<Session>>(this);
    connect(m_reload, &QFutureWatcher<QList<Session>>::finished, this, [this] {
        if (m_scan)
            setData(m_scan, m_playtime, m_reload->result());
    });

    connect(m_top, &BarChart::barClicked, this, &TelemetryPanel::focusGame);
    connect(m_timeline, &TimelineChart::dotClicked, this, &TelemetryPanel::focusGame);
    connect(m_sessionPick, &QComboBox::currentIndexChanged, this, &TelemetryPanel::showSession);
    connect(m_search, &QLineEdit::textChanged, this, &TelemetryPanel::fillGameChart);
    auto remember = [this](QComboBox *c, const QString &key) {
        connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] {
            QSettings().setValue(key, c->currentData());
            fillGameChart();
        });
    };
    remember(m_sort, QStringLiteral("telemetry/sort"));
    remember(m_filter, QStringLiteral("telemetry/show"));
    remember(m_count, QStringLiteral("telemetry/count"));
}

// The page bar takes its colours from the theme: the accent marks the open page.
void TelemetryPanel::restyle()
{
    const QPalette p = palette();
    const QColor win = p.color(QPalette::Window), text = p.color(QPalette::WindowText), accent = p.color(QPalette::Highlight);
    m_nav->setStyleSheet(QStringLiteral(
        "QWidget#perfNav { background: %1; border-bottom: 1px solid %2; }"
        "QWidget#perfNav QToolButton { border: none; border-bottom: 3px solid transparent; color: %3;"
        " padding: 10px 18px 8px 18px; font-weight: 600; letter-spacing: 1px; background: transparent; }"
        "QWidget#perfNav QToolButton:hover { color: %4; }"
        "QWidget#perfNav QToolButton:checked { color: %4; border-bottom: 3px solid %5; }")
                             .arg(mixColor(win, text, 0.04).name(), mixColor(win, text, 0.12).name(),
                                  mixColor(win, text, 0.55).name(), text.name(), accent.name()));
}

void TelemetryPanel::changeEvent(QEvent *e)
{
    QWidget::changeEvent(e);
    if (e->type() == QEvent::PaletteChange && m_nav)
        restyle();
}

void TelemetryPanel::setSimple(bool simple)
{
    m_simple = simple;
    m_perf->setSimple(simple);
    m_timelineTitle->setVisible(!simple);
    m_timeline->setVisible(!simple && m_timeline->property("hasDots").toBool());
    m_sourceLabel->setVisible(!simple);
    m_details->setVisible(simple);
    applyDetail();
}

void TelemetryPanel::applyDetail()
{
    m_copyLaunch->setVisible(detailed());
    m_chartsGrid->setColumnStretch(1, detailed() ? 1 : 0); // no histogram: the chart takes the row
    // The run on show again, with or without its details.
    showSession(m_sessionPick->currentIndex());
    fillCompare();
}

void TelemetryPanel::setWatchGames(const QList<WatchGame> &games) { m_perf->setGames(games); }

void TelemetryPanel::setNames(const QHash<quint32, QString> &names) { m_perf->setNames(names); }

void TelemetryPanel::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    // A game played since the scan: read the runs again (in the background, they are small files).
    if (!m_scan || m_reload->isRunning() || (m_sessionsRead.isValid() && m_sessionsRead.secsTo(QDateTime::currentDateTime()) < 20))
        return;
    reloadSessions();
}

void TelemetryPanel::reloadSessions()
{
    if (!m_scan)
        return;
    if (m_reload->isRunning()) {
        // One already reading may have listed the files before they went: read again after it (once).
        if (!m_reloadAgain) {
            m_reloadAgain = true;
            connect(m_reload, &QFutureWatcher<QList<Session>>::finished, this, [this] {
                m_reloadAgain = false;
                reloadSessions();
            }, Qt::SingleShotConnection);
        }
        return;
    }
    const ScanResult scan = *m_scan; // a copy: a rescan may replace the original meanwhile
    m_reload->setFuture(QtConcurrent::run([scan] {
        pruneRecordings(frameLogFolder(), metricsLogFolder(), recordingKeepDays());
        QList<Session> sessions = readGameSessions(frameLogFolder(), metricsLogFolder());
        matchSessions(sessions, scan); // logs without an AppID, by program name, as after a scan
        return sessions;
    }));
}

void TelemetryPanel::setData(const ScanResult *scan, const QList<Playtime> &playtime, const QList<Session> &sessions)
{
    m_sessionsRead = QDateTime::currentDateTime();
    m_scan = scan;
    m_playtime = playtime;
    m_sessions = sessions;
    m_covers.clear();
    updateStorage();
    fillSlowdowns();

    QStringList lines;
    QHash<QString, QDateTime> files;
    QHash<QString, QString> who;
    for (const Playtime &p : m_playtime) {
        files.insert(p.source, p.sourceTime);
        who.insert(p.source, p.user.persona.isEmpty() ? p.user.accountId : p.user.persona);
    }
    if (files.isEmpty())
        lines << tr("<b>Playtime:</b> no localconfig.vdf with playtime found.");
    for (auto it = files.constBegin(); it != files.constEnd(); ++it)
        lines << tr("<b>Playtime</b> of %1 from <code>%2</code>, written by Steam %3. Steam updates it while it runs; "
                    "minutes played offline or elsewhere may be missing.")
                     .arg(esc(who.value(it.key())), esc(it.key()), when(it.value()));
    int recorded = 0;
    for (const Session &x : m_sessions)
        recorded += x.error.isEmpty() && x.hasFrames;
    if (frameLayerManifest().isEmpty())
        lines << tr("<b>Frame times:</b> CAIRN's frame recorder (a Vulkan layer, libcairn_frames.so) is not installed. "
                    "It comes with the CAIRN package.");
    else
        lines << tr("<b>Frame times</b> are recorded by CAIRN itself for games whose Steam Launch Options hold "
                    "<code>%1</code> (Properties → General). Every frame is kept, so the lows are exact. Works for "
                    "Vulkan games and Proton games (DXVK, VKD3D-Proton); not for OpenGL ones. %n session(s) in "
                    "<code>%2</code>.", nullptr, recorded)
                     .arg(esc(frameLaunchOption()), esc(frameLogFolder()));
    m_sourceLabel->setText(QStringLiteral("<small>") + lines.join(QStringLiteral("<br>")) + QStringLiteral("</small>"));

    buildRows();
    fillTiles();
    fillGameChart();
    fillTimeline();
    // Open on the most played game that has recorded runs, else the most played one.
    const GameRow *most = nullptr, *mostRecorded = nullptr;
    for (const GameRow &r : std::as_const(m_rows)) {
        if (!most || r.minutes > most->minutes)
            most = &r;
        if (r.runs && (!mostRecorded || r.minutes > mostRecorded->minutes))
            mostRecorded = &r;
    }
    const quint32 focus = mostRecorded ? mostRecorded->appid : most ? most->appid : 0;
    focusGame(m_focus ? m_focus : focus);
}

qint64 TelemetryPanel::minutesFor(quint32 appid) const
{
    qint64 m = -1;
    for (const Playtime &p : m_playtime)
        if (p.appid == appid)
            m = qMax<qint64>(0, m) + p.minutes;
    return m;
}

QList<Session> TelemetryPanel::sessionsFor(quint32 appid) const
{
    QList<Session> out;
    for (const Session &s : m_sessions)
        if (s.appid == appid && s.error.isEmpty())
            out << s;
    return out;
}

QString TelemetryPanel::nameOf(quint32 appid) const
{
    QString name = m_scan ? m_scan->appNames.value(appid) : QString();
    if (m_scan)
        for (const AppEntry &a : m_scan->apps)
            if (a.appid == appid && a.status != AppStatus::Unmanaged)
                name = a.name;
    if (!name.isEmpty())
        return name;
    return m_gone.contains(appid) ? tr("AppID %1 (no longer on Steam)").arg(appid) : tr("AppID %1").arg(appid);
}

void TelemetryPanel::refreshNames()
{
    m_namesButton->setEnabled(true);
    buildRows();
    fillTiles();
    fillGameChart();
    fillTimeline();
    focusGame(m_focus);
}

QImage TelemetryPanel::coverOf(quint32 appid)
{
    auto it = m_covers.find(appid);
    if (it != m_covers.end())
        return *it;
    QImage img;
    if (m_scan) {
        const QString cover = findGameArt(m_scan->roots, appid).capsule;
        if (!cover.isEmpty())
            img = QImage(cover).scaledToHeight(72, Qt::SmoothTransformation);
    }
    m_covers.insert(appid, img);
    return img;
}

void TelemetryPanel::buildRows()
{
    QHash<quint32, GameRow> rows;
    for (const Playtime &p : m_playtime) {
        if (p.minutes <= 0 && !p.lastPlayed.isValid())
            continue;
        GameRow &r = rows[p.appid];
        r.minutes += p.minutes;
        r.twoWeeks += p.minutesTwoWeeks;
        if (p.lastPlayed > r.last)
            r.last = p.lastPlayed;
    }
    QHash<quint32, QPair<double, double>> fps; // weighted sum, weight
    for (const Session &s : m_sessions) {
        if (!s.error.isEmpty() || !s.appid)
            continue;
        GameRow &r = rows[s.appid];
        ++r.runs;
        if (s.started > r.last)
            r.last = s.started;
        if (s.hasFrames && s.stats.avgFps > 0) {
            const double w = qMax(1.0, s.seconds);
            fps[s.appid].first += s.stats.avgFps * w;
            fps[s.appid].second += w;
        }
    }
    m_rows.clear();
    for (auto it = rows.begin(); it != rows.end(); ++it) {
        it->appid = it.key();
        it->name = nameOf(it.key());
        it->named = m_scan && (!m_scan->appNames.value(it.key()).isEmpty() || it->installed);
        if (fps.contains(it.key()))
            it->avgFps = fps[it.key()].first / fps[it.key()].second;
        if (m_scan)
            for (const AppEntry &a : m_scan->apps)
                if (a.appid == it.key() && a.status == AppStatus::Installed)
                    it->installed = true;
        it->named = it->named || it->installed;
        m_rows << *it;
    }
}

void TelemetryPanel::fillTiles()
{
    qint64 total = 0, recent = 0;
    int played = 0;
    const GameRow *most = nullptr;
    for (const GameRow &r : std::as_const(m_rows)) {
        total += r.minutes;
        recent += r.twoWeeks;
        if (r.minutes > 0) {
            ++played;
            if (!most || r.minutes > most->minutes)
                most = &r;
        }
    }
    int logged = 0;
    for (const Session &s : m_sessions)
        logged += s.error.isEmpty();
    m_tTotal->setValue(formatMinutes(total), total >= 60 * 24 ? tr("about %n day(s) of play", nullptr, int(total / 60 / 24)) : QString());
    m_tGames->setValue(QString::number(played), most ? tr("most: %1").arg(most->name) : QString());
    m_tRecent->setValue(recent > 0 ? formatMinutes(recent) : QStringLiteral("—"));
    m_tSessions->setValue(QString::number(logged), logged ? QString() : tr("none recorded yet"));
}

void TelemetryPanel::fillGameChart()
{
    const Sort sort = Sort(m_sort->currentData().toInt());
    const Show show = Show(m_filter->currentData().toInt());
    const int limit = m_count->currentData().toInt();
    const QString find = m_search->text().trimmed();
    QList<const GameRow *> list;
    for (const GameRow &r : std::as_const(m_rows)) {
        if (!find.isEmpty() && !r.name.contains(find, Qt::CaseInsensitive))
            continue;
        const Platform pf = m_platforms.value(r.appid, Platform::Unknown);
        switch (show) {
        case AllGames:
            break;
        case Installed:
            if (!r.installed)
                continue;
            break;
        case LinuxNative:
            if (pf != Platform::Linux)
                continue;
            break;
        case ThroughProton:
            if (pf != Platform::Windows && pf != Platform::WindowsByChoice)
                continue;
            break;
        case Recorded:
            if (!r.runs)
                continue;
            break;
        case PlayedRecently:
            if (r.twoWeeks <= 0)
                continue;
            break;
        }
        // A game without the number it is sorted by would only fill the bottom.
        if ((sort == ByRecent && r.twoWeeks <= 0) || (sort == ByFps && r.avgFps <= 0) || (sort == ByRuns && !r.runs)
            || (sort == ByLastPlayed && !r.last.isValid()) || (sort == ByPlaytime && r.minutes <= 0 && !r.runs))
            continue;
        list << &r;
    }
    std::sort(list.begin(), list.end(), [sort](const GameRow *a, const GameRow *b) {
        switch (sort) {
        case ByRecent:
            return a->twoWeeks > b->twoWeeks;
        case ByLastPlayed:
            return a->last > b->last;
        case ByFps:
            return a->avgFps > b->avgFps;
        case ByRuns:
            return a->runs > b->runs;
        case ByPlaytime:
            break;
        }
        return a->minutes > b->minutes;
    });
    const int found = int(list.size());
    if (limit > 0 && list.size() > limit)
        list = list.mid(0, limit);
    const QDateTime now = QDateTime::currentDateTime();
    QList<BarChart::Bar> bars;
    for (const GameRow *r : std::as_const(list)) {
        BarChart::Bar b;
        b.id = r->appid;
        b.label = r->name;
        b.picture = coverOf(r->appid);
        switch (sort) {
        case ByRecent:
            b.value = double(r->twoWeeks);
            b.valueText = formatMinutes(r->twoWeeks);
            break;
        case ByLastPlayed: // the more recent, the longer
            b.value = qMax(1.0, 730.0 - r->last.daysTo(now));
            b.valueText = when(r->last);
            break;
        case ByFps:
            b.value = r->avgFps;
            b.valueText = tr("%1 FPS").arg(QLocale().toString(r->avgFps, 'f', 0));
            break;
        case ByRuns:
            b.value = r->runs;
            b.valueText = tr("%n run(s)", nullptr, r->runs);
            break;
        case ByPlaytime:
            b.value = double(r->minutes);
            b.valueText = formatMinutes(r->minutes);
            break;
        }
        QStringList tip{r->name, tr("%1 played, last %2").arg(formatMinutes(r->minutes), when(r->last))};
        if (r->runs)
            tip << tr("%n recorded run(s)", nullptr, r->runs);
        if (r->avgFps > 0)
            tip << tr("average %1 FPS").arg(QLocale().toString(r->avgFps, 'f', 0));
        b.tooltip = tip.join(QLatin1Char('\n'));
        bars << b;
    }
    m_top->setBars(bars);
    int unnamed = 0;
    for (const GameRow &r : std::as_const(m_rows))
        unnamed += !r.named && !m_gone.contains(r.appid);
    m_namesBar->setVisible(unnamed > 0);
    if (unnamed && m_namesButton->isEnabled())
        m_namesText->setText(tr("%n game(s) you played are not named in Steam's files any more (shown by AppID).", nullptr, unnamed));
    m_gamesTitle->setText(QStringLiteral("<b>%1</b>").arg(found > list.size() ? tr("Games (%1 of %2)").arg(list.size()).arg(found)
                                                                              : tr("Games (%1)").arg(found)));
}

void TelemetryPanel::fillTimeline()
{
    QList<TimelineChart::Dot> dots;
    for (const GameRow &r : std::as_const(m_rows)) {
        if (!r.last.isValid() || r.minutes <= 0)
            continue;
        dots << TimelineChart::Dot{r.last, double(r.minutes),
                                   tr("%1\n%2 played, last %3").arg(r.name, formatMinutes(r.minutes), when(r.last)), r.appid};
    }
    m_timeline->setDots(dots);
    m_timeline->setProperty("hasDots", !dots.isEmpty());
    m_timeline->setVisible(!m_simple && !dots.isEmpty());
}

void TelemetryPanel::showApp(quint32 appid)
{
    m_pages->button(1)->click();
    focusGame(appid);
}

void TelemetryPanel::focusGame(quint32 appid)
{
    m_focus = appid;
    m_focusSessions.clear();
    for (const Session &s : m_sessions)
        if (s.appid == appid && appid && s.error.isEmpty())
            m_focusSessions << s;
    m_focusTitle->setText(QStringLiteral("<b>%1</b>").arg(appid ? esc(nameOf(appid)) : tr("Frame times")));
    {
        const QSignalBlocker b(m_sessionPick);
        m_sessionPick->clear();
        for (const Session &s : m_focusSessions)
            m_sessionPick->addItem(s.hasFrames ? tr("%1 · %2").arg(when(s.started), formatMinutes(qint64(s.seconds / 60)))
                                               : tr("%1 · %2 · no frame times").arg(when(s.started), formatMinutes(qint64(s.seconds / 60))));
        m_sessionPick->setVisible(!m_focusSessions.isEmpty());
        m_deleteRun->setVisible(!m_focusSessions.isEmpty());
    }
    m_frametime->setEmptyText(appid ? tr("No runs of %1 recorded yet. With the background service on, every game you start is "
                                         "recorded; frame times need %2 in its Steam Launch Options, or the setting for every "
                                         "game in Settings.").arg(nameOf(appid), frameLaunchOption())
                                    : tr("Pick a game above."));
    showSession(m_focusSessions.isEmpty() ? -1 : 0);
    fillCompare();
    const auto slow = slowdownOf(m_sessions, appid);
    m_slowOne->setText(slow ? QStringLiteral("⚠ <b>%1</b> %2")
                                  .arg(tr("The run of %1 was slower than the ones before:").arg(esc(when(slow->run.started))),
                                       esc(slowdownText(*slow)))
                            : QString());
    m_slowOne->setVisible(bool(slow));
}

void TelemetryPanel::showSession(int i)
{
    if (i < 0 || i >= m_focusSessions.size()) {
        m_frametime->setSeries({}, QStringLiteral("ms"));
        m_fpsHist->setValues({}, 0, QString());
        m_fpsHist->hide();
        m_sessionStats->clear();
        m_sysBox->hide();
        m_sysSummary->hide();
        return;
    }
    const Session &s = m_focusSessions[i];
    if (s.hasFrames) {
        if (detailed()) {
            const QVector<QPointF> pts = readFrametimes(s.file);
            // The game paused for seconds (alt-tab, loading) must not flatten the frames that matter.
            m_frametime->setSeries(pts, QStringLiteral("ms"), readableCeiling(pts));
            QList<QPair<double, QString>> refs{{s.stats.avgFrametimeMs, tr("average %1 ms").arg(QString::number(s.stats.avgFrametimeMs, 'f', 1))}};
            if (s.stats.low1Fps > 0)
                refs << qMakePair(1000.0 / s.stats.low1Fps, tr("1% low %1 FPS").arg(QString::number(s.stats.low1Fps, 'f', 0)));
            m_frametime->setReferences(refs);
        } else {
            // The basic view: FPS over the run, one calm line.
            m_frametime->setSeries(readFpsOverTime(s.file), QStringLiteral("FPS"));
            m_frametime->setReferences({{s.stats.avgFps, tr("average %1 FPS").arg(QString::number(s.stats.avgFps, 'f', 0))}});
        }
        QVector<double> fps;
        for (const QPointF &p : readFrametimes(s.file, 1 << 30)) // every frame, not the chart's slowest-per-stretch
            fps << 1000.0 / p.y();
        m_fpsHist->setValues(fps, 24, QStringLiteral("FPS"));
        m_fpsHist->setVisible(detailed());
        if (detailed())
            m_sessionStats->setText(tr("Average %1 FPS · 1% low %2 · 0.1% low %3 · %4")
                                        .arg(QString::number(s.stats.avgFps, 'f', 1), QString::number(s.stats.low1Fps, 'f', 1),
                                             QString::number(s.stats.low01Fps, 'f', 1), tr("%n frame(s)", nullptr, s.samples)));
        else
            m_sessionStats->setText(tr("<b>%1 FPS</b> on average · 1% low %2 · played %3")
                                        .arg(QString::number(s.stats.avgFps, 'f', 0), QString::number(s.stats.low1Fps, 'f', 0),
                                             formatMinutes(qint64(s.seconds / 60))));
    } else {
        m_frametime->setSeries({}, QStringLiteral("ms"));
        m_frametime->setEmptyText(tr("The frame times of this run were not recorded: CAIRN saw the game run and recorded the "
                                     "CPU and GPU below. For frame times, put %1 in its Steam Launch Options, or switch them on "
                                     "for every game in Settings.").arg(frameLaunchOption()));
        m_fpsHist->hide();
        m_sessionStats->setText(tr("Ran %1, from %2.").arg(formatMinutes(qint64(s.seconds / 60)), when(s.started)));
    }

    // CPU and GPU during the run.
    const MetricsLog log = s.metricsFile.isEmpty() ? MetricsLog{} : readMetricsLog(s.metricsFile);
    if (s.metricsFile.isEmpty() || !log.error.isEmpty() || log.t.size() < 2) {
        m_sysBox->hide();
        m_sysSummary->hide();
        return;
    }
    int gpu = 0; // the card the game ran on: the busiest one
    double best = -1;
    for (int g = 0; g < log.gpuNames.size(); ++g) {
        const QVector<QPointF> u = log.series(QStringLiteral("gpu%1_util").arg(g));
        double sum = 0;
        for (const QPointF &p : u)
            sum += p.y();
        if (!u.isEmpty() && sum / u.size() > best) {
            best = sum / u.size();
            gpu = g;
        }
    }
    struct Item {
        QString column, caption, unit;
        double scale;
    };
    const QString g = QStringLiteral("gpu%1_").arg(gpu);
    const QList<Item> items{{g + QStringLiteral("util"), tr("GPU utilization"), QStringLiteral("%"), 1},
                            {g + QStringLiteral("temp"), tr("GPU temperature"), QStringLiteral("°C"), 1},
                            {g + QStringLiteral("mhz"), tr("GPU clock"), QStringLiteral("MHz"), 1},
                            {QStringLiteral("cpu_util"), tr("CPU utilization"), QStringLiteral("%"), 1},
                            {QStringLiteral("cpu_temp"), tr("CPU temperature"), QStringLiteral("°C"), 1},
                            {g + QStringLiteral("vram_mib"), tr("VRAM"), QStringLiteral("GiB"), 1.0 / 1024.0}};
    QStringList averages;
    for (int k = 0; k < items.size(); ++k) {
        QVector<QPointF> pts = log.series(items[k].column);
        double sum = 0;
        for (QPointF &p : pts) {
            p.setY(p.y() * items[k].scale);
            sum += p.y();
        }
        if (!pts.isEmpty() && items[k].unit != QLatin1String("MHz"))
            averages << QStringLiteral("%1 <b>%2 %3</b>").arg(items[k].caption.toHtmlEscaped(),
                                                              QLocale().toString(sum / pts.size(), 'f', items[k].scale < 1 ? 1 : 0),
                                                              items[k].unit);
        LineChart *c = m_sysCharts[k];
        c->setEmptyText(tr("%1: not recorded").arg(items[k].caption));
        c->setSeries(thinned(pts), items[k].unit);
        c->setReferences(pts.isEmpty() ? QList<QPair<double, QString>>()
                                       : QList<QPair<double, QString>>{{sum / pts.size(), tr("%1 · average %2 %3")
                                                                            .arg(items[k].caption,
                                                                                 QLocale().toString(sum / pts.size(), 'f', items[k].scale < 1 ? 2 : 0),
                                                                                 items[k].unit)}});
    }
    m_sysTitle->setText(QStringLiteral("<b>%1</b>").arg(tr("System during this session · %1").arg(log.gpuNames.value(gpu).toHtmlEscaped())));
    m_sysBox->setVisible(detailed());
    // The basic view: the averages in one line, the charts behind "Details".
    m_sysSummary->setText(tr("On average while it ran:") + QLatin1Char(' ') + averages.join(QStringLiteral(" · ")));
    m_sysSummary->setVisible(!detailed() && !averages.isEmpty());
}

namespace {

QString toolLabel(const QString &tool)
{
    return tool.isEmpty() ? QCoreApplication::translate("TelemetryPanel", "Proton not recorded") : tool;
}

// The average of a metrics log column over the run; NaN when it was not recorded.
double averageOf(const MetricsLog &log, const QString &column)
{
    const QVector<QPointF> pts = log.series(column);
    if (pts.isEmpty())
        return kNoValue;
    double sum = 0;
    for (const QPointF &p : pts)
        sum += p.y();
    return sum / pts.size();
}

// The busiest GPU of a run: the one the game ran on.
int busiestGpu(const MetricsLog &log)
{
    int best = 0;
    double most = -1;
    for (int g = 0; g < log.gpuNames.size(); ++g) {
        const double a = averageOf(log, QStringLiteral("gpu%1_util").arg(g));
        if (has(a) && a > most) {
            most = a;
            best = g;
        }
    }
    return best;
}

} // namespace

void TelemetryPanel::fillCompare()
{
    m_frameRuns.clear();
    for (const Session &s : std::as_const(m_focusSessions))
        if (s.hasFrames && s.stats.avgFps > 0)
            m_frameRuns << s;
    QSet<QString> toolsUsed;
    for (const Session &s : std::as_const(m_frameRuns))
        toolsUsed.insert(s.tool);
    // The basic view compares only when there is something to compare: two Proton versions.
    const bool show = m_frameRuns.size() >= 2 && (detailed() || toolsUsed.size() > 1);
    m_compareBox->setVisible(show);
    m_abBox->setVisible(detailed());
    if (!show)
        return;
    // By tool: FPS weighted by how long each run was, the 1% low the same way.
    struct Agg {
        double fps = 0, low = 0, weight = 0, seconds = 0;
        int runs = 0;
    };
    QHash<QString, Agg> byTool;
    for (const Session &s : std::as_const(m_frameRuns)) {
        Agg &a = byTool[s.tool];
        const double w = qMax(1.0, s.seconds);
        a.fps += s.stats.avgFps * w;
        a.low += qMax(0.0, s.stats.low1Fps) * w;
        a.weight += w;
        a.seconds += s.seconds;
        ++a.runs;
    }
    QList<BarChart::Bar> bars;
    for (auto it = byTool.constBegin(); it != byTool.constEnd(); ++it) {
        BarChart::Bar b;
        b.label = toolLabel(it.key());
        b.value = it->fps / it->weight;
        b.valueText = tr("%1 FPS · 1% low %2 · %n run(s)", nullptr, it->runs)
                          .arg(QLocale().toString(it->fps / it->weight, 'f', 0), QLocale().toString(it->low / it->weight, 'f', 0));
        b.tooltip = tr("%1: %2 played over %n recorded run(s)", nullptr, it->runs).arg(b.label, formatMinutes(qint64(it->seconds / 60)));
        bars << b;
    }
    std::sort(bars.begin(), bars.end(), [](const BarChart::Bar &a, const BarChart::Bar &b) { return a.value > b.value; });
    m_byTool->setBars(bars);
    m_byToolTitle->setText(QStringLiteral("<b>%1</b>").arg(byTool.size() > 1 ? tr("Proton versions compared")
                                                                             : tr("All runs on %1").arg(toolLabel(byTool.constBegin().key()).toHtmlEscaped())));
    // A vs B: by default the newest run, against the newest run on another tool (or the one before).
    const QSignalBlocker ba(m_runA), bb(m_runB);
    m_runA->clear();
    m_runB->clear();
    for (const Session &s : std::as_const(m_frameRuns)) {
        const QString label = tr("%1 · %2 · %3").arg(when(s.started), toolLabel(s.tool), formatMinutes(qint64(s.seconds / 60)));
        m_runA->addItem(label);
        m_runB->addItem(label);
    }
    int a = 1;
    for (int i = 1; i < m_frameRuns.size(); ++i)
        if (m_frameRuns[i].tool != m_frameRuns[0].tool) {
            a = i;
            break;
        }
    m_runA->setCurrentIndex(a);
    m_runB->setCurrentIndex(0);
    showAB();
}

void TelemetryPanel::showAB()
{
    const int ia = m_runA->currentIndex(), ib = m_runB->currentIndex();
    if (ia < 0 || ib < 0 || ia >= m_frameRuns.size() || ib >= m_frameRuns.size()) {
        m_ab->clear();
        return;
    }
    const Session &A = m_frameRuns[ia], &B = m_frameRuns[ib];
    const MetricsLog la = A.metricsFile.isEmpty() ? MetricsLog{} : readMetricsLog(A.metricsFile);
    const MetricsLog lb = B.metricsFile.isEmpty() ? MetricsLog{} : readMetricsLog(B.metricsFile);
    const QString better = QStringLiteral("#2e9e4f"), worse = QStringLiteral("#d04545");
    // `higherIsBetter`: 1 FPS, -1 frame time and temperature, 0 neither (load).
    auto row = [&](const QString &what, double a, double b, int decimals, const QString &unit, int higherIsBetter) {
        auto fmt = [&](double v) { return has(v) && v >= 0 ? QLocale().toString(v, 'f', decimals) + unit : QStringLiteral("—"); };
        QString delta;
        if (has(a) && has(b) && a > 0 && b >= 0) {
            const double pct = (b - a) / a * 100.0;
            QString color;
            if (higherIsBetter != 0 && std::abs(pct) >= 1.0)
                color = (pct > 0) == (higherIsBetter > 0) ? better : worse;
            const QString text = QStringLiteral("%1%2 %").arg(pct > 0 ? QStringLiteral("+") : QString(), QLocale().toString(pct, 'f', 1));
            delta = color.isEmpty() ? text : QStringLiteral("<span style='color:%1'><b>%2</b></span>").arg(color, text);
        }
        return QStringLiteral("<tr><td style='padding-right:18px'>%1</td><td align='right' style='padding-right:18px'>%2</td>"
                              "<td align='right' style='padding-right:18px'>%3</td><td align='right'>%4</td></tr>")
            .arg(what.toHtmlEscaped(), fmt(a), fmt(b), delta);
    };
    QString html = QStringLiteral("<table cellspacing='0' cellpadding='3'><tr><th></th><th align='right'>A</th><th align='right'>B</th>"
                                  "<th align='right'>%1</th></tr>").arg(tr("B vs A"));
    html += QStringLiteral("<tr><td>%1</td><td align='right' style='padding-right:18px'>%2</td><td align='right' style='padding-right:18px'>%3</td><td></td></tr>")
                .arg(tr("Proton"), toolLabel(A.tool).toHtmlEscaped(), toolLabel(B.tool).toHtmlEscaped());
    html += row(tr("Length"), A.seconds / 60.0, B.seconds / 60.0, 0, tr(" min"), 0);
    html += row(tr("Average FPS"), A.stats.avgFps, B.stats.avgFps, 1, QString(), 1);
    html += row(tr("1% low"), A.stats.low1Fps, B.stats.low1Fps, 1, QString(), 1);
    html += row(tr("0.1% low"), A.stats.low01Fps, B.stats.low01Fps, 1, QString(), 1);
    html += row(tr("Median frame time"), A.stats.medianFrametimeMs, B.stats.medianFrametimeMs, 2, tr(" ms"), -1);
    if (la.error.isEmpty() && lb.error.isEmpty() && !la.t.isEmpty() && !lb.t.isEmpty()) {
        const QString ga = QStringLiteral("gpu%1_").arg(busiestGpu(la)), gb = QStringLiteral("gpu%1_").arg(busiestGpu(lb));
        html += row(tr("GPU utilization"), averageOf(la, ga + QStringLiteral("util")), averageOf(lb, gb + QStringLiteral("util")), 0, QStringLiteral(" %"), 0);
        html += row(tr("GPU temperature"), averageOf(la, ga + QStringLiteral("temp")), averageOf(lb, gb + QStringLiteral("temp")), 0, QStringLiteral(" °C"), -1);
        html += row(tr("GPU power"), averageOf(la, ga + QStringLiteral("power_w")), averageOf(lb, gb + QStringLiteral("power_w")), 1, QStringLiteral(" W"), -1);
        html += row(tr("CPU utilization"), averageOf(la, QStringLiteral("cpu_util")), averageOf(lb, QStringLiteral("cpu_util")), 0, QStringLiteral(" %"), 0);
    }
    html += QStringLiteral("</table>");
    if (ia == ib)
        html += QStringLiteral("<p>%1</p>").arg(tr("A and B are the same run."));
    else if (A.tool == B.tool && !A.tool.isEmpty())
        html += QStringLiteral("<p><small>%1</small></p>").arg(tr("Both runs used the same Proton; differences come from the "
                                                                  "scene, settings or updates."));
    m_ab->setText(html);
}

namespace {

struct Pile {
    QStringList paths;
    qint64 bytes = 0;
    void add(const RecordingFile &f)
    {
        paths << f.path;
        bytes += f.size;
    }
    QString text() const
    {
        return paths.isEmpty() ? TelemetryPanel::tr("nothing")
                               : TelemetryPanel::tr("%1 in %n file(s)", nullptr, int(paths.size())).arg(formatBytes(bytes));
    }
};

} // namespace

void TelemetryPanel::updateStorage()
{
    const QList<RecordingFile> files = recordingFiles(frameLogFolder(), metricsLogFolder());
    qint64 bytes = 0;
    for (const RecordingFile &f : files)
        bytes += f.size;
    m_storage->setText(files.isEmpty() ? tr("No recorded runs are kept on disk.")
                                       : tr("Recorded runs take <b>%1</b> on disk (%n file(s)).", nullptr, int(files.size()))
                                             .arg(formatBytes(bytes)));
    m_cleanUp->setEnabled(!files.isEmpty());
    // What a clean-up just did stays in view for a while (the runs are read again meanwhile).
    if (m_cleanedAt.isValid() && m_cleanedAt.secsTo(QDateTime::currentDateTime()) < 60)
        m_storage->setText(m_storage->text() + QStringLiteral(" · ") + m_cleaned);
}

void TelemetryPanel::cleanUp()
{
    const QList<RecordingFile> files = recordingFiles(frameLogFolder(), metricsLogFolder());
    // A log written in the last two minutes belongs to a game running now: the bulk choices leave it.
    const QDateTime busy = QDateTime::currentDateTime().addSecs(-120);
    auto pick = [&](const std::function<bool(const RecordingFile &)> &want) {
        Pile p;
        for (const RecordingFile &f : files)
            if (f.modified < busy && want(f))
                p.add(f);
        return p;
    };

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Clean up recorded runs"));
    auto *lay = new QVBoxLayout(&dlg);
    auto *intro = new QLabel(tr("Frame times and CPU/GPU logs of past runs. Deleted for good, not moved to the trash; "
                                "Steam's playtime stays."));
    intro->setWordWrap(true);
    lay->addWidget(intro);
    auto *older = new QRadioButton;
    auto *days = new QSpinBox;
    days->setRange(1, 3650);
    days->setValue(QSettings().value(QStringLiteral("telemetry/cleanDays"), 30).toInt());
    days->setSuffix(tr(" days"));
    auto *olderSize = new QLabel;
    auto *olderRow = new QHBoxLayout;
    olderRow->addWidget(older);
    olderRow->addWidget(days);
    olderRow->addWidget(olderSize);
    olderRow->addStretch();
    lay->addLayout(olderRow);
    auto *game = new QRadioButton;
    game->setVisible(m_focus != 0);
    lay->addWidget(game);
    auto *all = new QRadioButton;
    lay->addWidget(all);
    older->setChecked(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    QPushButton *go = buttons->addButton(tr("Delete"), QDialogButtonBox::DestructiveRole);
    go->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
    connect(go, &QPushButton::clicked, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);

    const quint32 focus = m_focus;
    // Logs without an AppID in their name that were matched to the game by its program.
    QSet<QString> focusFiles;
    for (const Session &x : std::as_const(m_sessions))
        if (focus && x.appid == focus)
            for (const QString &f : {x.file, x.metricsFile})
                if (!f.isEmpty())
                    focusFiles.insert(QFileInfo(f).absoluteFilePath());
    Pile chosen;
    auto refresh = [&] {
        const QDateTime cut = QDateTime::currentDateTime().addDays(-days->value());
        const Pile o = pick([&](const RecordingFile &f) { return f.modified < cut; });
        const Pile g = pick([&](const RecordingFile &f) { return focus && (f.appid == focus || focusFiles.contains(f.path)); });
        const Pile a = pick([](const RecordingFile &) { return true; });
        older->setText(tr("Runs older than"));
        olderSize->setText(QStringLiteral("(%1)").arg(o.text()));
        game->setText(tr("Every run of %1 (%2)").arg(focus ? nameOf(focus) : QString(), g.text()));
        all->setText(tr("Everything, recordings made with Record too (%1)").arg(a.text()));
        chosen = older->isChecked() ? o : game->isChecked() ? g : a;
        go->setEnabled(!chosen.paths.isEmpty());
    };
    connect(days, &QSpinBox::valueChanged, &dlg, refresh);
    for (QRadioButton *r : {older, game, all})
        connect(r, &QRadioButton::toggled, &dlg, refresh);
    refresh();
    if (dlg.exec() != QDialog::Accepted || chosen.paths.isEmpty())
        return;
    QSettings().setValue(QStringLiteral("telemetry/cleanDays"), days->value());

    qint64 freed = 0;
    QStringList failed;
    const int gone = deleteRecordings(chosen.paths, frameLogFolder(), metricsLogFolder(), &freed, &failed);
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Clean up recorded runs"),
                             tr("%n file(s) could not be deleted:", nullptr, int(failed.size())) + QStringLiteral("\n")
                                 + failed.mid(0, 10).join(QLatin1Char('\n')));
    m_cleaned = tr("Deleted %n file(s), %1 freed.", nullptr, gone).arg(formatBytes(freed));
    m_cleanedAt = QDateTime::currentDateTime();
    updateStorage();
    reloadSessions();
}

void TelemetryPanel::deleteRun()
{
    const int i = m_sessionPick->currentIndex();
    if (i < 0 || i >= m_focusSessions.size())
        return;
    const Session s = m_focusSessions[i];
    QStringList paths;
    if (!s.file.isEmpty())
        paths << s.file;
    // One metrics log can cover two frame logs (a launcher and the game both drawing): it goes
    // only with the last run that uses it.
    bool shared = false;
    for (const Session &o : std::as_const(m_sessions))
        shared = shared || (o.metricsFile == s.metricsFile && (o.file != s.file || o.started != s.started));
    if (!s.metricsFile.isEmpty() && !shared)
        paths << s.metricsFile;
    qint64 bytes = 0;
    for (const QString &p : std::as_const(paths))
        bytes += QFileInfo(p).size();
    if (QMessageBox::question(this, tr("Delete this run"),
                              tr("Delete the run of %1 from %2 (%3)? Its logs are deleted for good.")
                                  .arg(nameOf(s.appid), when(s.started), formatBytes(bytes)),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    QStringList failed;
    deleteRecordings(paths, frameLogFolder(), metricsLogFolder(), nullptr, &failed);
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("Delete this run"),
                             tr("%n file(s) could not be deleted:", nullptr, int(failed.size())) + QStringLiteral("\n")
                                 + failed.join(QLatin1Char('\n')));
    // Gone from the page at once; the rest follows when the logs are read again.
    for (int k = int(m_sessions.size()) - 1; k >= 0; --k)
        if (m_sessions[k].file == s.file && m_sessions[k].metricsFile == s.metricsFile && m_sessions[k].started == s.started)
            m_sessions.removeAt(k);
    focusGame(m_focus);
    if (failed.isEmpty()) {
        m_cleaned = tr("Run deleted, %1 freed.").arg(formatBytes(bytes));
        m_cleanedAt = QDateTime::currentDateTime();
    }
    updateStorage();
    reloadSessions();
}

void TelemetryPanel::fillSlowdowns()
{
    QStringList links;
    const QDateTime recent = QDateTime::currentDateTime().addDays(-14);
    for (const Slowdown &d : slowdowns(m_sessions))
        if (d.run.started >= recent) // older news is in the game's own view
            links << QStringLiteral("<a href=\"%1\">%2</a>").arg(d.appid).arg(esc(nameOf(d.appid)));
    m_slowAll->setText(links.isEmpty() ? QString()
                                       : QStringLiteral("⚠ %1 %2").arg(tr("Ran slower than before last time:"), links.join(QStringLiteral(", "))));
    m_slowAll->setVisible(!links.isEmpty());
}

