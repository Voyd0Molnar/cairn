// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "overviewpanel.h"
#include "theme.h"

#include "service.h"

#include "cleanup.h"
#include "proton.h"
#include "saves.h"

#include <QDesktopServices>
#include <QEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QUrl>
#include <QVBoxLayout>

using namespace slc;

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QLabel *text(const QString &html)
{
    auto *l = new QLabel(html);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    return l;
}

QString big(const QString &s)
{
    return QStringLiteral("<span style='font-size:x-large; font-weight:600'>%1</span>").arg(s);
}

} // namespace

OverviewPanel::OverviewPanel(QWidget *parent) : QWidget(parent)
{
    m_headline = new QLabel;
    m_headline->setWordWrap(true);

    auto *inner = new QWidget;
    m_grid = new QGridLayout(inner);
    m_grid->setSpacing(14);
    m_grid->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea;
    scroll->setWidget(inner);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(14, 12, 14, 8);
    lay->addWidget(m_headline);
    lay->addSpacing(6);
    lay->addWidget(scroll, 1);
}

QWidget *OverviewPanel::card(const QString &title, const QString &icon, QWidget *body)
{
    auto *frame = new QFrame;
    frame->setObjectName(QStringLiteral("card"));
    // Cards follow the theme: the alternate base colour, rounded.
    // Some themes give alternate-base the window's own colour: then a slightly lighter (or darker) shade.
    const QColor win = palette().color(QPalette::Window);
    QColor bg = palette().color(QPalette::AlternateBase);
    if (qAbs(bg.lightness() - win.lightness()) < 6)
        bg = win.lightness() < 128 ? win.lighter(118) : win.darker(106);
    frame->setStyleSheet(QStringLiteral("QFrame#card { background: %1; border-radius: 10px; }").arg(bg.name()));
    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    // Some icon themes hand back a picture far larger than asked: the label is held at 22 px.
    const QIcon qi = QIcon::fromTheme(icon);
    if (!qi.isNull()) {
        auto *ic = new QLabel;
        ic->setFixedSize(22, 22);
        ic->setScaledContents(true);
        ic->setPixmap(qi.pixmap(QSize(22, 22), devicePixelRatioF()));
        head->addWidget(ic);
    }
    auto *t = new QLabel(title);
    Theme::heading(t, 2);
    t->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    head->addWidget(t, 1);
    auto *v = new QVBoxLayout(frame);
    v->setContentsMargins(14, 12, 14, 12);
    v->addLayout(head);
    v->addWidget(body);
    v->addStretch();
    return frame;
}

void OverviewPanel::setData(const Data &d)
{
    m_d = d;
    rebuild();
}

void OverviewPanel::rebuild()
{
    while (QLayoutItem *it = m_grid->takeAt(0)) {
        // Later, not now: the button that asked for this rebuild may still be inside its clicked().
        if (QWidget *w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }
    const ScanResult *s = m_d.scan;
    if (!s) {
        m_headline->setText(tr("Reading Steam's files…"));
        return;
    }
    QList<QWidget *> cards;

    // --- leftovers ----------------------------------------------------------------------
    {
        const QList<CleanupItem> items = cleanupSuggestions(*s);
        const bool steamRunning = !steamPids().isEmpty();
        qint64 all = 0, safe = 0, later = 0;
        int safeCount = 0;
        bool pending = false;
        for (const CleanupItem &c : items) {
            pending = pending || c.bytes < 0;
            all += qMax<qint64>(0, c.bytes);
            if (!c.recommended)
                continue;
            if (steamRunning && !c.manifest.isEmpty()) {
                later += qMax<qint64>(0, c.bytes); // second copies wait until Steam is closed
                continue;
            }
            safe += qMax<qint64>(0, c.bytes);
            ++safeCount;
        }
        auto *w = new QWidget;
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        if (items.isEmpty()) {
            v->addWidget(text(tr("Nothing left behind. Every prefix, cache and download folder belongs to a game that is here.")));
        } else {
            v->addWidget(text(big(pending && all == 0 ? tr("Measuring…") : formatBytes(all)) + QStringLiteral("<br>")
                              + tr("left behind in %n place(s): data of games that are gone or moved, caches, "
                                   "unfinished downloads.", nullptr, int(items.size()))
                              + (pending ? QStringLiteral(" <i>%1</i>").arg(tr("Still measuring…")) : QString())));
            v->addWidget(text(tr("%1 of it (%n item(s)) is safe to remove right away. Prefixes that may hold saves are "
                                 "left for you to decide.", nullptr, safeCount).arg(pending && safe == 0 ? QStringLiteral("…") : formatBytes(safe))
                              + (later > 0 ? QStringLiteral(" ") + tr("Another %1 (second copies of games) can go once Steam is closed.").arg(formatBytes(later))
                                           : QString())));
            auto *row = new QHBoxLayout;
            auto *quick = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-all")),
                                          tr("Clean up the safe ones (%1)").arg(pending && safe == 0 ? QStringLiteral("…") : formatBytes(safe)));
            quick->setEnabled(safeCount > 0);
            auto *review = new QPushButton(tr("Review all…"));
            row->addWidget(quick);
            row->addWidget(review);
            row->addStretch();
            v->addLayout(row);
            connect(quick, &QPushButton::clicked, this, &OverviewPanel::cleanUpSafe);
            connect(review, &QPushButton::clicked, this, &OverviewPanel::cleanUpReview);
        }
        cards << card(tr("Leftovers"), QStringLiteral("edit-clear-all"), w);
    }

    // --- saves --------------------------------------------------------------------------
    {
        const QList<SaveBackup> backups = listSaveBackups(m_d.saveStore);
        QSet<QString> backedUp;
        QDateTime newest;
        int safety = 0;
        for (const SaveBackup &b : backups) {
            // Copies made by a cleanup or before a restore are a safety net, not a backup the user made.
            if (b.kind == QLatin1String("before-cleanup") || b.kind == QLatin1String("before-restore")) {
                ++safety;
                continue;
            }
            backedUp.insert(b.key);
            if (b.created > newest)
                newest = b.created;
        }
        int never = 0;
        for (const QString &k : m_d.gamesWithSaves)
            never += !backedUp.contains(k);
        auto *w = new QWidget;
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        QString body = big(QString::number(m_d.gamesWithSaves.size())) + QStringLiteral("<br>")
            + tr("games with saves found on this computer.");
        if (never)
            body += QStringLiteral(" <b>%1</b>").arg(tr("%n of them have never been backed up.", nullptr, never));
        if (newest.isValid())
            body += QStringLiteral("<br>") + tr("Newest backup: %1.").arg(QLocale().toString(newest, QLocale::ShortFormat));
        if (safety)
            body += QStringLiteral("<br>") + tr("Plus %n safety copy(ies) made before a cleanup or a restore.", nullptr, safety);
        v->addWidget(text(body));
        auto *row = new QHBoxLayout;
        auto *all = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save-all")), tr("Back up all changed"));
        auto *open = new QPushButton(tr("Saves…"));
        row->addWidget(all);
        row->addWidget(open);
        row->addStretch();
        v->addLayout(row);
        connect(all, &QPushButton::clicked, this, &OverviewPanel::backUpAllSaves);
        connect(open, &QPushButton::clicked, this, &OverviewPanel::openSaves);
        cards << card(tr("Saves"), QStringLiteral("document-save"), w);
    }

    // --- proton -------------------------------------------------------------------------
    {
        QList<QPair<int, QString>> broken;
        for (const Problem &p : s->problems) {
            if (!p.appid || (p.code != QLatin1String("proton-missing") && p.code != QLatin1String("wrong-tool")))
                continue;
            for (int i = 0; i < s->apps.size(); ++i)
                if (s->apps[i].appid == p.appid && s->apps[i].status == AppStatus::Installed)
                    broken.append({i, p.message});
        }
        auto *w = new QWidget;
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        if (broken.isEmpty()) {
            v->addWidget(text(tr("Every game points at a compatibility tool that is installed.")));
        } else {
            v->addWidget(text(tr("%n game(s) will not start as set up:", nullptr, int(broken.size()))));
            for (const auto &b : broken.mid(0, 6)) {
                auto *row = new QHBoxLayout;
                auto *l = text(esc(s->apps[b.first].name));
                l->setToolTip(b.second);
                auto *fix = new QPushButton(tr("Change Proton…"));
                const int app = b.first;
                connect(fix, &QPushButton::clicked, this, [this, app] { emit changeProton(app); });
                row->addWidget(l, 1);
                row->addWidget(fix);
                v->addLayout(row);
            }
        }
        cards << card(tr("Proton"), QStringLiteral("wine"), w);
    }

    // --- disks --------------------------------------------------------------------------
    {
        auto *w = new QWidget;
        auto *v = new QVBoxLayout(w);
        v->setContentsMargins(0, 0, 0, 0);
        int unavailable = 0;
        QSet<QString> seen;
        for (const Library &l : s->libraries) {
            if (!l.available) {
                ++unavailable;
                continue;
            }
            if (l.space.total <= 0 || seen.contains(l.mount.source))
                continue;
            seen.insert(l.mount.source);
            auto *bar = new QProgressBar;
            bar->setRange(0, 1000);
            bar->setValue(int(1000 - 1000.0 * l.space.available / l.space.total));
            // A slim bar, the numbers beside the name: text over a bar is hard to read.
            bar->setTextVisible(false);
            bar->setMaximumHeight(8);
            auto *row = new QHBoxLayout;
            row->addWidget(text(QStringLiteral("%1 <small>(%2)</small>").arg(esc(l.mount.mountPoint), esc(l.mount.fsType))), 1);
            auto *nums = new QLabel(QStringLiteral("<small>%1</small>").arg(tr("%1 free of %2").arg(formatBytes(l.space.available),
                                                                                                   formatBytes(l.space.total))));
            nums->setWordWrap(false);
            row->addWidget(nums);
            v->addLayout(row);
            v->addWidget(bar);
        }
        if (unavailable) {
            v->addWidget(text(QStringLiteral("<small>") + tr("Steam also lists %n library folder(s) that cannot be "
                                                              "reached. If those disks are gone for good, remove them in "
                                                              "Steam → Settings → Storage.", nullptr, unavailable)
                              + QStringLiteral("</small>")));
            auto *show = new QPushButton(tr("Show on the map"));
            auto *row = new QHBoxLayout;
            row->addWidget(show);
            row->addStretch();
            v->addLayout(row);
            connect(show, &QPushButton::clicked, this, &OverviewPanel::showLibraryMap);
        }
        cards << card(tr("Disks"), QStringLiteral("drive-harddisk"), w);
    }

    // --- background services: each its own card, on and off in one click -------------------
    for (service::Unit u : {service::Unit::Saves, service::Unit::Games}) {
        auto *row = new ServiceRow(u, false);
        connect(row, &ServiceRow::changed, this, &OverviewPanel::status);
        cards << card(u == service::Unit::Saves ? tr("Save backups") : tr("Game monitor"),
                      u == service::Unit::Saves ? QStringLiteral("document-save") : QStringLiteral("utilities-system-monitor"), row);
    }

    for (int i = 0; i < cards.size(); ++i)
        m_grid->addWidget(cards[i], i / 2, i % 2);
    if (!m_d.allTools) {
        auto *more = new QPushButton(tr("Show all tools (map, table, restore points, variants, telemetry, log)"));
        more->setFlat(true);
        connect(more, &QPushButton::clicked, this, &OverviewPanel::showAllTools);
        m_grid->addWidget(more, int(cards.size() + 1) / 2, 0, 1, 2, Qt::AlignLeft);
    }
    m_grid->setRowStretch(int(cards.size() + 1) / 2 + 1, 1);

    int installed = 0;
    for (const AppEntry &a : s->apps)
        installed += a.status == AppStatus::Installed && a.kind == AppKind::Game;
    int libs = 0;
    for (const Library &l : s->libraries)
        libs += l.available;
    m_headline->setText(tr("%n game(s)", nullptr, installed) + QStringLiteral(" · ") + tr("%n library(ies)", nullptr, libs)
                        + (m_d.measuring ? QStringLiteral(" <i>%1</i>").arg(tr("Measuring sizes…")) : QString()));
}

void OverviewPanel::changeEvent(QEvent *e)
{
    QWidget::changeEvent(e);
    // The cards take their shade from the palette when they are made.
    if (e->type() == QEvent::PaletteChange && m_d.scan)
        rebuild();
}
