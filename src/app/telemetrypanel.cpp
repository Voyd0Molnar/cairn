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
#include "sysmetrics.h"

#include <QButtonGroup>
#include <QClipboard>
#include <QComboBox>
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
#include <QVBoxLayout>

#include <algorithm>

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
    auto *copyLaunch = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-copy")), tr("Copy launch option"));
    copyLaunch->setToolTip(tr("Copies %1. Paste it into the game's Launch Options in Steam (Properties → General); "
                              "the next time you play, CAIRN records every frame.").arg(frameLaunchOption()));
    connect(copyLaunch, &QPushButton::clicked, this, [] { QGuiApplication::clipboard()->setText(frameLaunchOption()); });
    sessionRow->addWidget(copyLaunch);
    auto *charts = new QGridLayout;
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
    pl->addWidget(m_top);
    pl->addWidget(m_timelineTitle);
    pl->addWidget(m_timeline);
    pl->addLayout(sessionRow);
    pl->addLayout(charts);
    pl->addWidget(m_sessionStats);
    pl->addWidget(m_sysBox);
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
}

void TelemetryPanel::setWatchGames(const QList<WatchGame> &games) { m_perf->setGames(games); }

void TelemetryPanel::setData(const ScanResult *scan, const QList<Playtime> &playtime, const QList<Session> &sessions)
{
    m_scan = scan;
    m_playtime = playtime;
    m_sessions = sessions;
    m_covers.clear();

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
    }
    m_frametime->setEmptyText(appid ? tr("No runs of %1 recorded yet. With the background service on, every game you start is "
                                         "recorded; frame times need %2 in its Steam Launch Options, or the setting for every "
                                         "game in Settings.").arg(nameOf(appid), frameLaunchOption())
                                    : tr("Pick a game above."));
    showSession(m_focusSessions.isEmpty() ? -1 : 0);
}

void TelemetryPanel::showSession(int i)
{
    if (i < 0 || i >= m_focusSessions.size()) {
        m_frametime->setSeries({}, QStringLiteral("ms"));
        m_fpsHist->setValues({}, 0, QString());
        m_fpsHist->hide();
        m_sessionStats->clear();
        m_sysBox->hide();
        return;
    }
    const Session &s = m_focusSessions[i];
    if (s.hasFrames) {
        const QVector<QPointF> pts = readFrametimes(s.file);
        m_frametime->setSeries(pts, QStringLiteral("ms"));
        QList<QPair<double, QString>> refs{{s.stats.avgFrametimeMs, tr("average %1 ms").arg(QString::number(s.stats.avgFrametimeMs, 'f', 1))}};
        if (s.stats.low1Fps > 0)
            refs << qMakePair(1000.0 / s.stats.low1Fps, tr("1% low %1 FPS").arg(QString::number(s.stats.low1Fps, 'f', 0)));
        m_frametime->setReferences(refs);
        QVector<double> fps;
        for (const QPointF &p : readFrametimes(s.file, 1 << 30)) // every frame, not the chart's slowest-per-stretch
            fps << 1000.0 / p.y();
        m_fpsHist->setValues(fps, 24, QStringLiteral("FPS"));
        m_fpsHist->show();
        m_sessionStats->setText(tr("Average %1 FPS · 1% low %2 · 0.1% low %3 · %4")
                                    .arg(QString::number(s.stats.avgFps, 'f', 1), QString::number(s.stats.low1Fps, 'f', 1),
                                         QString::number(s.stats.low01Fps, 'f', 1), tr("%n frame(s)", nullptr, s.samples)));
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
    for (int k = 0; k < items.size(); ++k) {
        QVector<QPointF> pts = log.series(items[k].column);
        double sum = 0;
        for (QPointF &p : pts) {
            p.setY(p.y() * items[k].scale);
            sum += p.y();
        }
        LineChart *c = m_sysCharts[k];
        c->setEmptyText(tr("%1: not recorded").arg(items[k].caption));
        c->setSeries(pts, items[k].unit);
        c->setReferences(pts.isEmpty() ? QList<QPair<double, QString>>()
                                       : QList<QPair<double, QString>>{{sum / pts.size(), tr("%1 · average %2 %3")
                                                                            .arg(items[k].caption,
                                                                                 QLocale().toString(sum / pts.size(), 'f', items[k].scale < 1 ? 2 : 0),
                                                                                 items[k].unit)}});
    }
    m_sysTitle->setText(QStringLiteral("<b>%1</b>").arg(tr("System during this session · %1").arg(log.gpuNames.value(gpu).toHtmlEscaped())));
    m_sysBox->show();
}
