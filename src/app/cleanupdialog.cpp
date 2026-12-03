// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "cleanupdialog.h"

#include "progress.h"
#include "proton.h"
#include "restore.h"
#include "saves.h"
#include "variants.h"

#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace slc;

CleanupDialog::CleanupDialog(const ScanResult *scan, LocalDb *db, const QString &saveStore, QWidget *parent)
    : QDialog(parent), m_scan(scan), m_db(db), m_store(saveStore)
{
    setWindowTitle(tr("Clean up leftovers"));
    m_items = scan ? cleanupSuggestions(*scan) : QList<CleanupItem>();

    auto *intro = new QLabel(tr("Things Steam left behind: data of games that are gone or moved, caches and unfinished "
                                "downloads. The safe ones are ticked. Prefixes that may hold saves are not ticked; if "
                                "you tick one, its saves are backed up before it goes."));
    intro->setWordWrap(true);
    m_table = new QTableWidget(0, 4);
    m_table->setHorizontalHeaderLabels({tr("What"), tr("Size"), tr("Why it can go"), tr("Where")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setWordWrap(false);
    m_table->setAlternatingRowColors(true);

    auto *all = new QPushButton(tr("Tick the safe ones"));
    auto *none = new QPushButton(tr("Untick all"));
    m_summary = new QLabel;
    auto *ticks = new QHBoxLayout;
    ticks->addWidget(all);
    ticks->addWidget(none);
    ticks->addStretch();
    ticks->addWidget(m_summary);

    m_trash = new QRadioButton(tr("Move to the trash (can be undone; space is freed when the trash is emptied)"));
    m_delete = new QRadioButton(tr("Delete for good (frees the space now; cannot be undone)"));
    m_trash->setChecked(true);

    m_go = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-clear-all"), QIcon::fromTheme(QStringLiteral("edit-delete"))), tr("Clean up"));
    auto *cancel = new QPushButton(tr("Close"));
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(m_go);

    // Second copies of games go together with their old manifest, which Steam would
    // write back if it is running; they wait until Steam is closed.
    m_steamBar = new QFrame;
    m_steamBar->setObjectName(QStringLiteral("steambar"));
    m_steamBar->setStyleSheet(QStringLiteral("QFrame#steambar { background: palette(alternate-base); border-radius: 6px; }"));
    m_steamText = new QLabel;
    m_steamText->setWordWrap(true);
    auto *recheck = new QPushButton(tr("Check again"));
    auto *sb = new QHBoxLayout(m_steamBar);
    sb->addWidget(m_steamText, 1);
    sb->addWidget(recheck);
    connect(recheck, &QPushButton::clicked, this, &CleanupDialog::checkSteam);

    auto *lay = new QVBoxLayout(this);
    lay->addWidget(intro);
    lay->addWidget(m_steamBar);
    lay->addWidget(m_table, 1);
    lay->addLayout(ticks);
    lay->addWidget(m_trash);
    lay->addWidget(m_delete);
    lay->addLayout(buttons);
    resize(1000, 600);

    connect(all, &QPushButton::clicked, this, [this] {
        for (int r = 0; r < m_table->rowCount(); ++r)
            m_table->item(r, 0)->setCheckState(m_items[r].recommended && !blocked(m_items[r]) ? Qt::Checked : Qt::Unchecked);
    });
    connect(none, &QPushButton::clicked, this, [this] {
        for (int r = 0; r < m_table->rowCount(); ++r)
            m_table->item(r, 0)->setCheckState(Qt::Unchecked);
    });
    connect(m_table, &QTableWidget::itemChanged, this, &CleanupDialog::updateSummary);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_go, &QPushButton::clicked, this, &CleanupDialog::cleanUp);
    m_steamRunning = !steamPids().isEmpty();
    fill();
}

bool CleanupDialog::blocked(const CleanupItem &c) const { return m_steamRunning && !c.manifest.isEmpty(); }

void CleanupDialog::checkSteam()
{
    m_steamRunning = !steamPids().isEmpty();
    fill();
}

void CleanupDialog::fill()
{
    const QSignalBlocker b(m_table);
    m_table->setRowCount(int(m_items.size()));
    for (int r = 0; r < m_items.size(); ++r) {
        const CleanupItem &c = m_items[r];
        auto *what = new QTableWidgetItem(QStringLiteral("%1 — %2").arg(c.appName, itemKindText(c.kind)));
        const bool wait = blocked(c);
        what->setFlags(wait ? Qt::ItemIsSelectable : Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        what->setCheckState(c.recommended && !wait ? Qt::Checked : Qt::Unchecked);
        if (c.mayHoldSaves)
            what->setIcon(QIcon::fromTheme(QStringLiteral("document-save")));
        m_table->setItem(r, 0, what);
        auto *size = new QTableWidgetItem(c.bytes < 0 ? QStringLiteral("…") : c.files == 0 ? tr("empty") : formatBytes(c.bytes));
        size->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(r, 1, size);
        auto *why = new QTableWidgetItem(wait ? tr("Close Steam first. ") + c.reason : c.reason);
        why->setToolTip(c.reason);
        m_table->setItem(r, 2, why);
        auto *where = new QTableWidgetItem(c.path);
        where->setToolTip(c.path);
        m_table->setItem(r, 3, where);
    }
    m_table->resizeColumnsToContents();
    m_table->setColumnWidth(2, qMin(m_table->columnWidth(2), 420));
    int waiting = 0;
    qint64 waitingBytes = 0;
    for (const CleanupItem &c : m_items)
        if (blocked(c)) {
            ++waiting;
            waitingBytes += qMax<qint64>(0, c.bytes);
        }
    m_steamBar->setVisible(waiting > 0);
    m_steamText->setText(tr("<b>Steam is running.</b> %n second copy(ies) of games (%1) go together with their old "
                            "manifest, which Steam would write back. Close Steam (Steam → Exit), then check again.",
                            nullptr, waiting).arg(formatBytes(waitingBytes)));
    updateSummary();
}

QList<CleanupItem> CleanupDialog::ticked() const
{
    QList<CleanupItem> out;
    for (int r = 0; r < m_table->rowCount() && r < m_items.size(); ++r)
        if (m_table->item(r, 0)->checkState() == Qt::Checked)
            out << m_items[r];
    return out;
}

void CleanupDialog::updateSummary()
{
    qint64 total = 0, all = 0;
    const QList<CleanupItem> t = ticked();
    for (const CleanupItem &c : t)
        total += qMax<qint64>(0, c.bytes);
    for (const CleanupItem &c : m_items)
        all += qMax<qint64>(0, c.bytes);
    m_summary->setText(tr("Ticked: %n item(s), %1 of %2", nullptr, int(t.size())).arg(formatBytes(total), formatBytes(all)));
    m_go->setEnabled(!t.isEmpty());
    m_go->setText(t.isEmpty() ? tr("Clean up") : tr("Clean up %1").arg(formatBytes(total)));
}

void CleanupDialog::runRecommended()
{
    for (int r = 0; r < m_table->rowCount(); ++r)
        m_table->item(r, 0)->setCheckState(m_items[r].recommended && !blocked(m_items[r]) ? Qt::Checked : Qt::Unchecked);
    show();
    if (!ticked().isEmpty())
        cleanUp();
}

void CleanupDialog::cleanUp()
{
    const QList<CleanupItem> items = ticked();
    if (items.isEmpty())
        return;
    const bool toTrash = m_trash->isChecked();
    qint64 total = 0;
    int withSaves = 0, manifests = 0;
    for (const CleanupItem &c : items) {
        total += qMax<qint64>(0, c.bytes);
        withSaves += c.mayHoldSaves;
        manifests += !c.manifest.isEmpty();
    }
    QString text = toTrash ? tr("<p>Move %n item(s) (%1) to the trash?</p>", nullptr, int(items.size())).arg(formatBytes(total))
                           : tr("<p><b>Delete %n item(s) (%1) for good?</b> This cannot be undone.</p>", nullptr, int(items.size()))
                                 .arg(formatBytes(total));
    if (withSaves)
        text += tr("<p>%n prefix(es) may hold saves; whatever saves are found in them are backed up first.</p>", nullptr, withSaves);
    if (manifests && !steamPids().isEmpty())
        text += tr("<p>Steam has started in the meantime: second copies of games are skipped until it is closed again.</p>");
    QMessageBox mb(toTrash ? QMessageBox::Question : QMessageBox::Warning, tr("Clean up"), text, QMessageBox::Cancel, this);
    QPushButton *go = mb.addButton(toTrash ? tr("Move to trash") : tr("Delete"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != go)
        return;

    struct Done {
        CleanupItem item;
        bool ok = false;
        QString message;
        QString savesBackup;
    };
    const QString store = m_store;
    const QList<SteamRoot> roots = m_scan ? m_scan->roots : QList<SteamRoot>();
    const QList<Done> results = runWithProgress<QList<Done>>(
        this, tr("Cleaning up…"), [items, toTrash, store, roots](const std::atomic_bool *cancel, CopyProgress progress) {
            QList<Done> out;
            const bool steamRunning = !steamPids().isEmpty();
            qint64 n = 0;
            for (const CleanupItem &c : items) {
                if (cancel && cancel->load())
                    break;
                if (progress)
                    progress(++n, 0);
                Done d;
                d.item = c;
                if (!c.manifest.isEmpty() && steamRunning) {
                    d.message = QCoreApplication::translate("CleanupDialog", "skipped: Steam is running");
                    out << d;
                    continue;
                }
                const UseCheck use = c.kind == ItemKind::Prefix ? checkPrefixUse(c.path) : checkPathUse(c.path);
                if (use.inUse()) {
                    d.message = QCoreApplication::translate("CleanupDialog", "skipped: in use by %1").arg(use.users.first().name);
                    out << d;
                    continue;
                }
                if (c.mayHoldSaves) {
                    SaveGame g;
                    g.key = steamSaveKey(c.appid);
                    g.name = c.appName;
                    g.appid = c.appid;
                    g.prefix = c.path;
                    QList<SaveSource> src;
                    for (const SaveSource &s : discoverSaveSources(g, {}, QDir::homePath()))
                        if (s.origin == QLatin1String("prefix"))
                            src << s;
                    if (!src.isEmpty()) {
                        const SaveBackupResult b = backupSaves(g, src, store, QStringLiteral("before-cleanup"),
                                                               QCoreApplication::translate("CleanupDialog", "before cleaning up %1").arg(c.path),
                                                               true, cancel, {});
                        if (!b.ok) {
                            d.message = QCoreApplication::translate("CleanupDialog", "kept: its saves could not be backed up (%1)").arg(b.error);
                            out << d;
                            continue;
                        }
                        d.savesBackup = b.backup.dir;
                    }
                }
                const CleanupResult r = removeLeftover(c, toTrash);
                d.ok = r.ok;
                d.message = r.ok ? r.trashedTo : r.error;
                out << d;
            }
            return out;
        });

    int ok = 0;
    qint64 freed = 0;
    QStringList problems;
    for (const Done &d : results) {
        Operation op;
        op.action = QStringLiteral("cleanup");
        op.appid = d.item.appid;
        op.app = d.item.appName;
        op.source = d.item.path;
        op.target = toTrash ? QStringLiteral("trash") : QString();
        op.method = toTrash ? QStringLiteral("trash") : QStringLiteral("delete");
        op.ok = d.ok;
        op.message = d.savesBackup.isEmpty() ? d.message : tr("saves backed up to %1").arg(d.savesBackup);
        op.bytes = d.item.bytes;
        m_db->add(op);
        if (d.ok) {
            ++ok;
            freed += qMax<qint64>(0, d.item.bytes);
            m_changed = true;
        } else {
            problems << QStringLiteral("%1 — %2: %3").arg(d.item.appName, itemKindText(d.item.kind), d.message);
        }
    }
    QMessageBox done(problems.isEmpty() ? QMessageBox::Information : QMessageBox::Warning, tr("Clean up"),
                     (toTrash ? tr("Moved %n item(s) to the trash (%1).", nullptr, ok)
                              : tr("Deleted %n item(s) (%1).", nullptr, ok)).arg(formatBytes(freed))
                         + (problems.isEmpty() ? QString() : QLatin1Char('\n') + tr("%n item(s) were left as they are.", nullptr, int(problems.size()))),
                     QMessageBox::Ok, this);
    if (!problems.isEmpty())
        done.setDetailedText(problems.join(QLatin1Char('\n')));
    done.exec();
    if (m_changed)
        accept();
}
