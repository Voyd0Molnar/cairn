// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "telemetrypanel.h"

#include <QHeaderView>
#include <QLabel>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace slc;

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QString when(const QDateTime &d) { return d.isValid() ? QLocale().toString(d, QLocale::ShortFormat) : QString(); }

// Numbers that sort as numbers.
class NumItem : public QTableWidgetItem {
public:
    NumItem(const QString &text, double v) : QTableWidgetItem(text) { setData(Qt::UserRole, v); setTextAlignment(Qt::AlignRight | Qt::AlignVCenter); }
    bool operator<(const QTableWidgetItem &o) const override { return data(Qt::UserRole).toDouble() < o.data(Qt::UserRole).toDouble(); }
};

QTableWidgetItem *num(double v, const QString &text) { return new NumItem(v < 0 ? QString() : text, v); }

QString ms(double v) { return QString::number(v, 'f', 2) + QStringLiteral(" ms"); }
QString fps(double v) { return QString::number(v, 'f', 1); }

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

} // namespace

TelemetryPanel::TelemetryPanel(QWidget *parent) : QWidget(parent)
{
    m_sourceLabel = new QLabel;
    m_sourceLabel->setWordWrap(true);
    m_sourceLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_games = makeTable({tr("Game"), tr("AppID"), tr("Playtime"), tr("Last 2 weeks"), tr("Last played"), tr("Sessions"),
                         tr("Avg frametime"), tr("1% low FPS"), tr("Avg FPS"), tr("Last session")});
    m_sessionTitle = new QLabel;
    m_sessionTable = makeTable({tr("Started"), tr("Program"), tr("Length"), tr("Avg frametime"), tr("Median"),
                                tr("Avg FPS"), tr("1% low"), tr("0.1% low"), tr("Measured from"), tr("File")});
    auto *bottom = new QWidget;
    auto *bl = new QVBoxLayout(bottom);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->addWidget(m_sessionTitle);
    bl->addWidget(m_sessionTable);
    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(m_games);
    split->addWidget(bottom);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 1);
    auto *lay = new QVBoxLayout(this);
    lay->addWidget(m_sourceLabel);
    lay->addWidget(split);

    connect(m_games, &QTableWidget::itemSelectionChanged, this, [this] {
        const QList<QTableWidgetItem *> sel = m_games->selectedItems();
        if (sel.isEmpty())
            return;
        const QTableWidgetItem *first = m_games->item(sel.first()->row(), 0);
        const quint32 id = first->data(Qt::UserRole).toUInt();
        fillSessions(id, first->data(Qt::UserRole + 1).toBool());
    });
}

void TelemetryPanel::setData(const ScanResult *scan, const QList<Playtime> &playtime, const QList<LogSource> &sources,
                             const QList<Session> &sessions)
{
    m_scan = scan;
    m_playtime = playtime;
    m_sources = sources;
    m_sessions = sessions;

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
    if (m_sources.isEmpty()) {
        lines << tr("<b>Frametime:</b> no MangoHud log folder is set (output_folder in ~/.config/MangoHud/MangoHud.conf), "
                    "so there is nothing to measure from. Add a folder in Settings if your logs are elsewhere.");
    }
    for (const LogSource &s : m_sources) {
        int count = 0;
        for (const Session &x : m_sessions)
            count += x.file.startsWith(s.folder + QLatin1Char('/'));
        if (s.exists)
            lines << tr("<b>Frametime:</b> MangoHud logs in <code>%1</code> (%2): %n session(s).", nullptr, count)
                         .arg(esc(s.folder), esc(s.origin));
        else
            lines << tr("<b>Frametime:</b> MangoHud is set to log into <code>%1</code> (%2), but that folder does not "
                        "exist, so MangoHud cannot write logs there.")
                         .arg(esc(s.folder), esc(s.origin));
    }
    m_sourceLabel->setText(lines.join(QStringLiteral("<br>")));
    fillGames();
    fillSessions(0, false);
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
        if (s.appid == appid)
            out << s;
    return out;
}

void TelemetryPanel::fillGames()
{
    struct Row {
        qint64 minutes = -1, twoWeeks = 0;
        QDateTime last;
        QList<const Session *> sessions;
    };
    QHash<quint32, Row> rows;
    for (const Playtime &p : m_playtime) {
        if (p.minutes <= 0 && !p.lastPlayed.isValid())
            continue;
        Row &r = rows[p.appid];
        r.minutes = qMax<qint64>(0, r.minutes) + p.minutes;
        r.twoWeeks += p.minutesTwoWeeks;
        if (p.lastPlayed > r.last)
            r.last = p.lastPlayed;
    }
    int unassigned = 0;
    for (const Session &s : m_sessions) {
        if (!s.error.isEmpty())
            continue;
        if (s.appid)
            rows[s.appid].sessions << &s;
        else
            ++unassigned;
    }

    m_games->setSortingEnabled(false);
    m_games->setRowCount(0);
    for (auto it = rows.constBegin(); it != rows.constEnd(); ++it) {
        const quint32 id = it.key();
        const Row &r = it.value();
        QString name = m_scan ? m_scan->appNames.value(id) : QString();
        if (m_scan)
            for (const AppEntry &a : m_scan->apps)
                if (a.appid == id && a.status != AppStatus::Unmanaged)
                    name = a.name;
        if (name.isEmpty())
            name = tr("AppID %1").arg(id);
        const int row = m_games->rowCount();
        m_games->insertRow(row);
        auto *n = new QTableWidgetItem(name);
        n->setData(Qt::UserRole, id);
        m_games->setItem(row, 0, n);
        m_games->setItem(row, 1, num(id, QString::number(id)));
        m_games->setItem(row, 2, num(r.minutes, formatMinutes(r.minutes)));
        m_games->setItem(row, 3, num(r.twoWeeks > 0 ? r.twoWeeks : -1, formatMinutes(r.twoWeeks)));
        m_games->setItem(row, 4, num(r.last.isValid() ? double(r.last.toSecsSinceEpoch()) : -1, when(r.last)));
        m_games->setItem(row, 5, num(r.sessions.isEmpty() ? -1 : r.sessions.size(), QString::number(r.sessions.size())));
        if (!r.sessions.isEmpty()) {
            // Session averages weighted by length.
            double t = 0, ft = 0, f = 0, low = 1e9;
            for (const Session *s : r.sessions) {
                const double w = qMax(1.0, s->seconds);
                t += w;
                ft += s->stats.avgFrametimeMs * w;
                f += s->stats.avgFps * w;
                if (s->stats.low1Fps > 0)
                    low = qMin(low, s->stats.low1Fps);
            }
            m_games->setItem(row, 6, num(ft / t, ms(ft / t)));
            m_games->setItem(row, 7, num(low < 1e9 ? low : -1, fps(low)));
            m_games->setItem(row, 8, num(f / t, fps(f / t)));
            m_games->setItem(row, 9, num(double(r.sessions.first()->started.toSecsSinceEpoch()), when(r.sessions.first()->started)));
            m_games->item(row, 7)->setToolTip(tr("Lowest 1% low of all sessions"));
        }
    }
    if (unassigned) {
        const int row = m_games->rowCount();
        m_games->insertRow(row);
        auto *n = new QTableWidgetItem(tr("Logs not tied to a game (%1)").arg(unassigned));
        n->setData(Qt::UserRole, 0u);
        n->setData(Qt::UserRole + 1, true);
        n->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        m_games->setItem(row, 0, n);
    }
    m_games->setSortingEnabled(true);
    m_games->sortByColumn(2, Qt::DescendingOrder);
    m_games->resizeColumnsToContents();
}

void TelemetryPanel::fillSessions(quint32 appid, bool unassigned)
{
    m_sessionTable->setSortingEnabled(false);
    m_sessionTable->setRowCount(0);
    if (!appid && !unassigned) {
        m_sessionTitle->setText(tr("Select a game to see its MangoHud sessions."));
        return;
    }
    QString name;
    if (const QList<QTableWidgetItem *> sel = m_games->selectedItems(); !sel.isEmpty())
        name = m_games->item(sel.first()->row(), 0)->text();
    int shown = 0;
    for (const Session &s : m_sessions) {
        if (unassigned ? s.appid != 0 : s.appid != appid)
            continue;
        const int row = m_sessionTable->rowCount();
        m_sessionTable->insertRow(row);
        m_sessionTable->setItem(row, 0, num(double(s.started.toSecsSinceEpoch()), when(s.started)));
        m_sessionTable->setItem(row, 1, new QTableWidgetItem(s.program));
        if (!s.error.isEmpty()) {
            m_sessionTable->setItem(row, 8, new QTableWidgetItem(tr("unreadable: %1").arg(s.error)));
        } else {
            m_sessionTable->setItem(row, 2, num(s.seconds, formatMinutes(qint64(s.seconds / 60)) + (s.seconds < 60 ? QStringLiteral(" (%1 s)").arg(qint64(s.seconds)) : QString())));
            m_sessionTable->setItem(row, 3, num(s.stats.avgFrametimeMs, ms(s.stats.avgFrametimeMs)));
            m_sessionTable->setItem(row, 4, num(s.stats.medianFrametimeMs, ms(s.stats.medianFrametimeMs)));
            m_sessionTable->setItem(row, 5, num(s.stats.avgFps, fps(s.stats.avgFps)));
            m_sessionTable->setItem(row, 6, num(s.stats.low1Fps, fps(s.stats.low1Fps)));
            m_sessionTable->setItem(row, 7, num(s.stats.low01Fps, fps(s.stats.low01Fps)));
            m_sessionTable->setItem(row, 8, new QTableWidgetItem(
                s.fromSummary ? tr("MangoHud summary (every frame)")
                              : tr("%n sample(s), every %1 ms — lows are approximate", nullptr, s.samples).arg(s.sampleIntervalMs)));
        }
        m_sessionTable->setItem(row, 9, new QTableWidgetItem(s.file));
        ++shown;
    }
    m_sessionTitle->setText(unassigned ? tr("MangoHud logs whose program name matches no installed game:")
                                       : shown ? tr("MangoHud sessions of %1:").arg(name)
                                               : tr("%1 has no MangoHud sessions. Frametime appears only for sessions "
                                                    "logged by MangoHud.").arg(name));
    m_sessionTable->setSortingEnabled(true);
    m_sessionTable->sortByColumn(0, Qt::DescendingOrder);
    m_sessionTable->resizeColumnsToContents();
}

void TelemetryPanel::showApp(quint32 appid)
{
    for (int r = 0; r < m_games->rowCount(); ++r)
        if (m_games->item(r, 0)->data(Qt::UserRole).toUInt() == appid && !m_games->item(r, 0)->data(Qt::UserRole + 1).toBool()) {
            m_games->selectRow(r);
            m_games->scrollToItem(m_games->item(r, 0));
            return;
        }
}
