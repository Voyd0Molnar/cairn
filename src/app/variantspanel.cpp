// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "variantspanel.h"

#include "progress.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

using namespace slc;

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }
QString when(const QDateTime &d) { return d.isValid() ? QLocale().toString(d, QLocale::ShortFormat) : QString(); }

QString installPathOf(const AppEntry &a)
{
    for (const DataItem &d : a.items)
        if (d.kind == ItemKind::Install && d.leftover == Leftover::None)
            return d.path;
    return {};
}

} // namespace

QString VariantsPanel::helpText()
{
    return tr("A variant is a whole copy of the game's install folder, e.g. <i>Original</i> and "
              "<i>Modded</i>. The live one sits where Steam expects it; the others wait in "
              "<code>&lt;library&gt;/.cairn/variants</code>. Switching swaps two folders in one "
              "step, so Steam always sees a plain folder. On Btrfs, XFS and ZFS the copies share "
              "unchanged blocks. The Proton prefix is separate: use restore points for it.");
}

VariantsPanel::VariantsPanel(LocalDb *db, QWidget *parent) : QWidget(parent), m_db(db)
{
    m_game = new QComboBox;
    // A long game name must not widen the window.
    m_game->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_game->setMinimumContentsLength(18);
    m_game->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_game->setMaximumWidth(420);
    m_add = new QPushButton(QIcon::fromTheme(QStringLiteral("list-add")), tr("Name current files…"));
    m_switch = new QPushButton(QIcon::fromTheme(QStringLiteral("system-switch-user"), QIcon::fromTheme(QStringLiteral("go-jump"))), tr("Switch to…"));
    m_rename = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-rename")), tr("Rename…"));
    m_delete = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete…"));
    m_open = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"));
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Game:")));
    top->addWidget(m_game, 1);
    top->addStretch();
    top->addWidget(m_add);
    top->addWidget(m_switch);
    // What acts on the selected variant sits under the table, so the page stays narrow.
    auto *actions = new QHBoxLayout;
    actions->addWidget(m_rename);
    actions->addWidget(m_delete);
    actions->addWidget(m_open);
    actions->addStretch();

    m_info = new QLabel;
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_table = new QTableWidget(0, 7);
    m_table->setHorizontalHeaderLabels({tr("Variant"), tr("State"), tr("Created"), tr("Last live until"), tr("Steam build"),
                                        tr("Size"), tr("Notes")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);

    auto *lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(m_info);
    lay->addWidget(m_table, 1);
    lay->addLayout(actions);

    connect(m_game, &QComboBox::currentIndexChanged, this, &VariantsPanel::load);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &VariantsPanel::fill);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, &VariantsPanel::switchSelected);
    connect(m_add, &QPushButton::clicked, this, &VariantsPanel::startOrDuplicate);
    connect(m_switch, &QPushButton::clicked, this, &VariantsPanel::switchSelected);
    connect(m_rename, &QPushButton::clicked, this, &VariantsPanel::renameSelected);
    connect(m_delete, &QPushButton::clicked, this, &VariantsPanel::deleteSelected);
    connect(m_open, &QPushButton::clicked, this, [this] {
        const QString id = selectedId();
        const QString p = id == m_set.liveId ? m_set.installPath : m_set.dataDir(id);
        if (!id.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(p));
    });
}

void VariantsPanel::setScan(const ScanResult *r)
{
    m_r = r;
    const quint32 keep = m_game->currentData().toUInt();
    {
        const QSignalBlocker b(m_game);
        m_game->clear();
        if (r) {
            QList<const AppEntry *> games;
            for (const AppEntry &a : r->apps)
                if (a.status == AppStatus::Installed && a.kind == AppKind::Game && !installPathOf(a).isEmpty())
                    games << &a;
            std::sort(games.begin(), games.end(), [](const AppEntry *x, const AppEntry *y) {
                return x->name.compare(y->name, Qt::CaseInsensitive) < 0;
            });
            for (const AppEntry *a : games)
                m_game->addItem(a->name, a->appid);
        }
        m_game->setCurrentIndex(qMax(0, m_game->findData(keep)));
    }
    load();
}

void VariantsPanel::showApp(quint32 appid)
{
    const int i = m_game->findData(appid);
    if (i >= 0)
        m_game->setCurrentIndex(i);
}

const AppEntry *VariantsPanel::currentApp() const
{
    if (!m_r)
        return nullptr;
    const quint32 id = m_game->currentData().toUInt();
    for (const AppEntry &a : m_r->apps)
        if (a.appid == id && a.status == AppStatus::Installed)
            return &a;
    return nullptr;
}

QString VariantsPanel::summaryFor(quint32 appid) const
{
    if (!m_r)
        return {};
    for (const AppEntry &a : m_r->apps) {
        if (a.appid != appid || a.status != AppStatus::Installed || a.library < 0)
            continue;
        const VariantSet s = loadVariants(variantStoreFor(m_r->libraries[a.library].path), a.appid, a.name, installPathOf(a));
        if (!s.started())
            return {};
        QString t = tr("<b>Game variants:</b> %n, live: %1.", nullptr, int(s.variants.size())).arg(esc(s.live() ? s.live()->name : QString()));
        if (s.live() && !s.live()->buildId.isEmpty() && s.live()->buildId != a.buildId)
            t += QLatin1Char(' ') + tr("Steam has updated the game since this variant went live.");
        return t;
    }
    return {};
}

void VariantsPanel::load()
{
    const AppEntry *a = currentApp();
    m_set = VariantSet();
    if (!a || a->library < 0) {
        fill();
        return;
    }
    QString err;
    m_set = loadVariants(variantStoreFor(m_r->libraries[a->library].path), a->appid, a->name, installPathOf(*a), &err);
    if (!m_set.note.isEmpty())
        log(QStringLiteral("variant-recover"), m_set.appDir(), m_set.installPath, !m_set.pending, m_set.note);
    if (!err.isEmpty())
        QMessageBox::warning(this, tr("Game variants"), err);
    fill();
}

QString VariantsPanel::selectedId() const
{
    const QList<QTableWidgetItem *> sel = m_table->selectedItems();
    return sel.isEmpty() ? QString() : m_table->item(sel.first()->row(), 0)->data(Qt::UserRole).toString();
}

void VariantsPanel::fill()
{
    const AppEntry *a = currentApp();
    const QString keep = selectedId();
    const QSignalBlocker b(m_table);
    m_table->setRowCount(0);
    if (!a) {
        m_info->setText(tr("No installed game selected."));
        for (QPushButton *p : {m_add, m_switch, m_rename, m_delete, m_open})
            p->setEnabled(false);
        return;
    }
    QString why;
    const bool swappable = canSwap(m_set, &why);
    QStringList info;
    info << tr("Game folder: <code>%1</code> · Steam build now: %2").arg(esc(m_set.installPath), esc(a->buildId));
    if (!m_set.note.isEmpty())
        info << QStringLiteral("<b>%1</b>").arg(esc(m_set.note));
    if (!m_set.started() && swappable)
        info << tr("No variants yet. Start by naming the files in the game folder now (for example <i>Original</i>); "
                   "then copy them as a second variant and switch to it before installing mods.");
    if (!swappable)
        info << tr("<b>Variants are not possible here:</b> %1.").arg(esc(why));
    if (const Variant *live = m_set.live())
        if (!live->buildId.isEmpty() && live->buildId != a->buildId)
            info << tr("<b>Steam has updated the game since \"%1\" went live</b> (build %2 → %3). Mods in it may need "
                       "updating too.").arg(esc(live->name), esc(live->buildId), esc(a->buildId));
    if ((a->stateFlags & ~4u) != 0)
        info << tr("<b>Steam is busy with this game</b> (%1). Switching waits until it is done.").arg(esc(stateFlagsText(a->stateFlags)));
    m_info->setText(info.join(QStringLiteral("<br>")));

    for (const Variant &v : m_set.variants) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto *name = new QTableWidgetItem(v.name);
        name->setData(Qt::UserRole, v.id);
        if (v.live) {
            QFont f = name->font();
            f.setBold(true);
            name->setFont(f);
        }
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, new QTableWidgetItem(v.live ? tr("live (in the game folder)") : tr("stored")));
        m_table->setItem(row, 2, new QTableWidgetItem(when(v.created)));
        m_table->setItem(row, 3, new QTableWidgetItem(v.live ? QString() : when(v.savedAt)));
        m_table->setItem(row, 4, new QTableWidgetItem(v.buildId));
        m_table->setItem(row, 5, new QTableWidgetItem(formatBytes(v.bytes)));
        QString note;
        if (!v.live && !v.buildId.isEmpty() && v.buildId != a->buildId)
            note = tr("older build than Steam's (%1)").arg(a->buildId);
        if (v.method == QLatin1String("reflink"))
            note += (note.isEmpty() ? QString() : QStringLiteral(" · ")) + tr("shares blocks");
        m_table->setItem(row, 6, new QTableWidgetItem(note));
        if (v.id == keep)
            m_table->selectRow(row);
    }
    m_table->resizeColumnsToContents();

    const QString sel = selectedId();
    m_add->setText(m_set.started() ? tr("Copy live files as new variant…") : tr("Name current files…"));
    m_add->setEnabled(m_set.started() ? swappable : QFileInfo(m_set.installPath).isDir());
    m_switch->setEnabled(swappable && !sel.isEmpty() && sel != m_set.liveId);
    m_rename->setEnabled(!sel.isEmpty());
    m_delete->setEnabled(!sel.isEmpty() && sel != m_set.liveId);
    m_open->setEnabled(!sel.isEmpty());
}

bool VariantsPanel::readyToChange(const AppEntry &a, const QString &what)
{
    if ((a.stateFlags & ~4u) != 0) {
        QMessageBox::warning(this, what, tr("Steam is busy with %1 (%2). Wait until it is done, then rescan.")
                                             .arg(a.name, stateFlagsText(a.stateFlags)));
        return false;
    }
    while (true) {
        const UseCheck u = checkPathUse(m_set.installPath);
        if (!u.inUse())
            return true;
        QStringList who;
        for (const ProcessUse &p : u.users)
            who << QStringLiteral("%1 (PID %2): %3").arg(p.name, QString::number(p.pid), p.reason);
        QMessageBox mb(QMessageBox::Warning, what, tr("%1 is running. Close the game, then check again.").arg(a.name),
                       QMessageBox::Cancel, this);
        mb.setDetailedText(who.join(QLatin1Char('\n')));
        QPushButton *again = mb.addButton(tr("Check again"), QMessageBox::AcceptRole);
        mb.exec();
        if (mb.clickedButton() != again)
            return false;
    }
}

void VariantsPanel::startOrDuplicate()
{
    const AppEntry *a = currentApp();
    if (!a)
        return;
    if (!m_set.started()) {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Name current files"),
                                                   tr("The files in the game folder now become the first variant. "
                                                      "Nothing is copied.\n\nName:"),
                                                   QLineEdit::Normal, tr("Original"), &ok).trimmed();
        if (!ok || name.isEmpty())
            return;
        QString err;
        const bool done = startVariants(m_set, name, a->buildId, &err);
        log(QStringLiteral("variant-start"), m_set.installPath, m_set.appDir(), done, done ? name : err);
        if (!done)
            QMessageBox::warning(this, tr("Game variants"), err);
        fill();
        return;
    }

    const MountTable mounts = MountTable::fromSystem();
    const Mount m = mounts.find(m_set.installPath);
    const SpaceInfo space = spaceFor(m_set.installPath);
    const qint64 size = m_set.live() ? m_set.live()->bytes : -1;
    QString how = m.supportsReflink()
        ? tr("The copy is a reflink on %1: quick, and it takes little extra space until files change.").arg(m.fsType)
        : tr("%1 cannot share blocks, so this is a full copy of about %2 (free: %3).")
              .arg(m.fsType, formatBytes(size), formatBytes(space.available));
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New variant"),
                                               tr("Copy the live files (\"%1\") as a new variant. %2\n\nName:")
                                                   .arg(m_set.live() ? m_set.live()->name : QString(), how),
                                               QLineEdit::Normal, tr("Modded"), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    if (!readyToChange(*a, tr("New variant")))
        return;
    const QString build = a->buildId;
    VariantSet *set = &m_set;
    const VariantCopyResult r = runWithProgress<VariantCopyResult>(
        this, tr("Copying %1…").arg(a->name),
        [set, name, build](const std::atomic_bool *cancel, CopyProgress progress) {
            return duplicateLive(*set, name, build, cancel, progress);
        });
    log(QStringLiteral("variant-copy"), m_set.installPath, r.ok ? m_set.dataDir(r.variant.id) : m_set.appDir(), r.ok,
        r.ok ? name : r.error, r.ok ? r.variant.bytes : -1, r.variant.method);
    if (!r.ok)
        QMessageBox::warning(this, tr("New variant"), tr("No variant was made; the game folder is unchanged.\n\n%1").arg(r.error));
    fill();
}

void VariantsPanel::switchSelected()
{
    const AppEntry *a = currentApp();
    const QString id = selectedId();
    const Variant *target = m_set.find(id);
    if (!a || !target || id == m_set.liveId)
        return;
    const Variant *live = m_set.live();
    QString text = tr("<p>Put <b>%1</b> in the game folder of %2 and store <b>%3</b>?</p>")
                       .arg(esc(target->name), esc(a->name), esc(live ? live->name : QString()));
    text += tr("<p>Two folders swap places in one step; nothing is copied or deleted.</p>");
    if (!target->buildId.isEmpty() && target->buildId != a->buildId)
        text += tr("<p><b>Older files:</b> \"%1\" was last live at Steam build %2, Steam now records %3. Steam will not "
                   "notice until it verifies or updates the game, and an update would then replace these files.</p>")
                    .arg(esc(target->name), esc(target->buildId), esc(a->buildId));
    QMessageBox mb(QMessageBox::Question, tr("Switch variant"), text, QMessageBox::Cancel, this);
    QPushButton *go = mb.addButton(tr("Switch"), QMessageBox::AcceptRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != go || !readyToChange(*a, tr("Switch variant")))
        return;
    const QString fromName = live ? live->name : QString();
    const QString toName = target->name;
    const SwitchResult r = switchVariant(m_set, id, a->buildId);
    log(QStringLiteral("variant-switch"), fromName, toName, r.ok, r.error);
    fill();
    if (r.changed)
        emit gameFilesChanged();
    if (!r.ok)
        QMessageBox::warning(this, tr("Switch variant"), r.error);
}

void VariantsPanel::renameSelected()
{
    const QString id = selectedId();
    const Variant *v = m_set.find(id);
    if (!v)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename variant"), tr("Name:"), QLineEdit::Normal, v->name, &ok).trimmed();
    if (!ok || name.isEmpty() || name == v->name)
        return;
    const QString old = v->name;
    QString err;
    const bool done = renameVariant(m_set, id, name, &err);
    log(QStringLiteral("variant-rename"), old, name, done, err);
    if (!done)
        QMessageBox::warning(this, tr("Rename variant"), err);
    fill();
}

void VariantsPanel::deleteSelected()
{
    const QString id = selectedId();
    const Variant *v = m_set.find(id);
    if (!v || id == m_set.liveId)
        return;
    QMessageBox mb(QMessageBox::Warning, tr("Delete variant"),
                   tr("<p>Delete the stored variant <b>%1</b> (%2)?</p><p><code>%3</code></p><p>This cannot be undone. "
                      "The game folder is not touched.</p>")
                       .arg(esc(v->name), formatBytes(v->bytes), esc(m_set.dataDir(id))),
                   QMessageBox::Cancel, this);
    QPushButton *del = mb.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != del)
        return;
    const QString name = v->name;
    const qint64 bytes = v->bytes;
    QString err;
    const bool done = deleteVariant(m_set, id, &err);
    log(QStringLiteral("variant-delete"), m_set.dataDir(id), QString(), done, done ? name : err, bytes);
    if (!done)
        QMessageBox::warning(this, tr("Delete variant"), err);
    fill();
}

void VariantsPanel::log(const QString &action, const QString &source, const QString &target, bool ok,
                        const QString &message, qint64 bytes, const QString &method)
{
    Operation op;
    op.action = action;
    op.appid = m_set.appid;
    op.app = m_set.appName;
    op.source = source;
    op.target = target;
    op.ok = ok;
    op.message = message;
    op.bytes = bytes;
    op.method = method;
    if (m_db)
        m_db->add(op);
}
