// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "restorepanel.h"

#include "progress.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent>

using namespace slc;

namespace {

QString esc(const QString &s) { return s.toHtmlEscaped(); }

QString when(const QDateTime &d) { return QLocale().toString(d, QLocale::ShortFormat); }

QString methodText(const QString &m)
{
    if (m == QLatin1String("reflink"))
        return QObject::tr("reflink (shares blocks)");
    if (m == QLatin1String("reflink+copy"))
        return QObject::tr("reflink + copy");
    return QObject::tr("full copy");
}

// Scrolling over it must not change how many restore points survive.
class CalmSpinBox : public QSpinBox {
protected:
    void wheelEvent(QWheelEvent *e) override
    {
        if (hasFocus())
            QSpinBox::wheelEvent(e);
        else
            e->ignore();
    }
};

} // namespace

QString RestorePanel::helpText()
{
    return tr("A restore point is a copy of one Proton prefix (compatdata/&lt;AppID&gt;), never the game "
              "files. Create one from the Map or Table: right-click a game or its prefix.");
}

RestorePanel::RestorePanel(LocalDb *db, QWidget *parent) : QWidget(parent), m_db(db)
{
    m_appFilter = new QComboBox;
    m_appFilter->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_restoreBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-revert")), tr("Restore…"));
    m_deleteBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), tr("Delete…"));
    m_openBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Open folder"));
    auto *top = new QHBoxLayout;
    top->addWidget(m_appFilter);
    top->addStretch();
    top->addWidget(m_restoreBtn);
    top->addWidget(m_deleteBtn);
    top->addWidget(m_openBtn);

    m_list = new QTableWidget(0, 9);
    m_list->setHorizontalHeaderLabels({tr("Game"), tr("AppID"), tr("Saved"), tr("Label"), tr("Kind"), tr("Method"),
                                       tr("Proton"), tr("Size"), tr("Stored in")});
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->verticalHeader()->hide();
    m_list->horizontalHeader()->setStretchLastSection(true);
    m_list->setWordWrap(false);

    // Every restore first saves the prefix it replaces. On ext4 each of those is a full copy,
    // so the number kept per game can be limited; points made by hand are never deleted.
    m_keepAuto = new CalmSpinBox;
    m_keepAuto->setFocusPolicy(Qt::StrongFocus); // not by wheel
    m_keepAuto->setRange(0, 50);
    m_keepAuto->setSpecialValueText(tr("all"));
    m_keepAuto->setValue(QSettings().value(QStringLiteral("restore/keepAuto"), 0).toInt());
    m_keepAuto->setToolTip(tr("After each restore, older automatic restore points of that game beyond this number "
                              "are deleted. Restore points you made yourself are kept."));
    connect(m_keepAuto, &QSpinBox::valueChanged, this,
            [](int v) { QSettings().setValue(QStringLiteral("restore/keepAuto"), v); });
    auto *keepLabel = new QLabel(tr("Automatic restore points kept per game:"));
    keepLabel->setBuddy(m_keepAuto);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(keepLabel);
    bottom->addWidget(m_keepAuto);
    bottom->addStretch();

    auto *lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(m_list);
    lay->addLayout(bottom);

    m_logTable = new QTableWidget(0, 7);
    m_logTable->setHorizontalHeaderLabels({tr("When"), tr("Action"), tr("Game"), tr("Result"), tr("Method"),
                                           tr("Size"), tr("Details")});
    m_logTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_logTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_logTable->verticalHeader()->hide();
    m_logTable->horizontalHeader()->setStretchLastSection(true);
    m_logTable->setWordWrap(false);

    connect(m_appFilter, &QComboBox::currentIndexChanged, this, &RestorePanel::fillList);
    connect(m_list, &QTableWidget::itemSelectionChanged, this, [this] {
        const bool has = selected() != nullptr;
        m_restoreBtn->setEnabled(has);
        m_deleteBtn->setEnabled(has);
        m_openBtn->setEnabled(has);
    });
    connect(m_list, &QTableWidget::cellDoubleClicked, this, &RestorePanel::restoreSelected);
    connect(m_restoreBtn, &QPushButton::clicked, this, &RestorePanel::restoreSelected);
    connect(m_deleteBtn, &QPushButton::clicked, this, &RestorePanel::deleteSelected);
    connect(m_openBtn, &QPushButton::clicked, this, &RestorePanel::openSelected);
    m_restoreBtn->setEnabled(false);
    m_deleteBtn->setEnabled(false);
    m_openBtn->setEnabled(false);
}

QWidget *RestorePanel::logWidget() const { return m_logTable; }

void RestorePanel::setScan(const ScanResult *r)
{
    m_r = r;
    refresh();
}

QStringList RestorePanel::stores() const
{
    QStringList s{defaultUserStore()};
    if (m_r)
        for (const Library &l : m_r->libraries)
            if (l.available)
                s << l.path + QStringLiteral("/.cairn/restore-points");
    return s;
}

QString RestorePanel::activePrefix(quint32 appid) const
{
    if (!m_r)
        return {};
    for (const AppEntry &a : m_r->apps) {
        if (a.appid != appid || a.status == AppStatus::Unmanaged)
            continue;
        for (const DataItem &d : a.items)
            if (d.kind == ItemKind::Prefix && d.leftover == Leftover::None)
                return d.path;
        // No prefix now: it goes back next to the game, where Steam will look.
        if (a.library >= 0)
            return m_r->libraries[a.library].steamapps() + QStringLiteral("/compatdata/") + QString::number(appid);
    }
    return {};
}

QString RestorePanel::libraryOf(const QString &path) const
{
    if (m_r)
        for (const Library &l : m_r->libraries)
            if (path.startsWith(l.path + QLatin1Char('/')))
                return l.path;
    // compatdata/<id> -> steamapps -> library
    return QFileInfo(QFileInfo(QFileInfo(path).path()).path()).path();
}

void RestorePanel::refresh()
{
    m_points = listRestorePoints(stores());
    const quint32 keep = m_appFilter->currentData().toUInt();
    {
        const QSignalBlocker b(m_appFilter);
        m_appFilter->clear();
        m_appFilter->addItem(tr("All games"), 0u);
        QList<QPair<QString, quint32>> apps;
        for (const RestorePoint &p : m_points) {
            const QPair<QString, quint32> e(p.appName.isEmpty() ? tr("AppID %1").arg(p.appid) : p.appName, p.appid);
            if (!apps.contains(e))
                apps << e;
        }
        std::sort(apps.begin(), apps.end());
        for (const auto &e : apps)
            m_appFilter->addItem(e.first, e.second);
        m_appFilter->setCurrentIndex(qMax(0, m_appFilter->findData(keep)));
    }
    fillList();
    fillLog();
}

void RestorePanel::showApp(quint32 appid)
{
    const int i = m_appFilter->findData(appid);
    m_appFilter->setCurrentIndex(i >= 0 ? i : 0);
}

QList<RestorePoint> RestorePanel::pointsFor(quint32 appid) const
{
    QList<RestorePoint> out;
    for (const RestorePoint &p : m_points)
        if (p.appid == appid)
            out << p;
    return out;
}

void RestorePanel::fillList()
{
    const quint32 only = m_appFilter->currentData().toUInt();
    m_list->setRowCount(0);
    for (int i = 0; i < m_points.size(); ++i) {
        const RestorePoint &p = m_points[i];
        if (only && p.appid != only)
            continue;
        const int row = m_list->rowCount();
        m_list->insertRow(row);
        const QStringList cells{p.appName, QString::number(p.appid), when(p.created), p.label,
                                p.kind == QLatin1String("before-restore") ? tr("automatic, before a restore") : tr("manual"),
                                methodText(p.method), p.protonVersion, formatBytes(p.bytes), p.store};
        for (int c = 0; c < cells.size(); ++c) {
            auto *it = new QTableWidgetItem(cells[c]);
            it->setData(Qt::UserRole, i);
            m_list->setItem(row, c, it);
        }
        m_list->item(row, 7)->setToolTip(p.method == QLatin1String("reflink")
                                             ? tr("Contents size. The copy shares blocks with the prefix, so it takes "
                                                  "little real space until the prefix changes.")
                                             : tr("Contents size; a full copy takes this much space."));
    }
    m_list->resizeColumnsToContents();
}

void RestorePanel::fillLog()
{
    const QList<Operation> ops = m_db->recent();
    m_logTable->setRowCount(int(ops.size()));
    static const QHash<QString, QString> names{
        {QStringLiteral("create-restore-point"), tr("Create restore point")},
        {QStringLiteral("restore"), tr("Restore prefix")},
        {QStringLiteral("set-proton"), tr("Change Proton version")},
        {QStringLiteral("prefix-file"), tr("File in prefix")},
        {QStringLiteral("variant-start"), tr("Name game files")},
        {QStringLiteral("variant-copy"), tr("New game variant")},
        {QStringLiteral("variant-switch"), tr("Switch game variant")},
        {QStringLiteral("variant-rename"), tr("Rename game variant")},
        {QStringLiteral("variant-delete"), tr("Delete game variant")},
        {QStringLiteral("variant-recover"), tr("Finish interrupted switch")},
        {QStringLiteral("save-backup"), tr("Back up saves")},
        {QStringLiteral("save-restore"), tr("Restore saves")},
        {QStringLiteral("save-delete"), tr("Delete save backup")},
        {QStringLiteral("save-prune"), tr("Remove old save backup")},
        {QStringLiteral("delete-restore-point"), tr("Delete restore point")}};
    for (int i = 0; i < ops.size(); ++i) {
        const Operation &o = ops[i];
        QString details = o.message;
        if (!o.source.isEmpty() || !o.target.isEmpty())
            details = QStringLiteral("%1 → %2%3").arg(o.source, o.target, details.isEmpty() ? QString() : QStringLiteral(" · ") + details);
        const QStringList cells{when(o.when), names.value(o.action, o.action), o.app,
                                o.ok ? tr("done") : tr("failed"), o.method, o.bytes >= 0 ? formatBytes(o.bytes) : QString(), details};
        for (int c = 0; c < cells.size(); ++c) {
            auto *it = new QTableWidgetItem(cells[c]);
            if (c == 6)
                it->setToolTip(details);
            m_logTable->setItem(i, c, it);
        }
        m_logTable->item(i, 3)->setIcon(QIcon::fromTheme(o.ok ? QStringLiteral("dialog-ok-apply") : QStringLiteral("dialog-error")));
    }
    m_logTable->resizeColumnsToContents();
}

void RestorePanel::log(const Operation &op)
{
    if (!m_db->add(op))
        qWarning("Cannot write the operation log: %s", qPrintable(m_db->error()));
}

const RestorePoint *RestorePanel::selected() const
{
    const QList<QTableWidgetItem *> sel = m_list->selectedItems();
    if (sel.isEmpty())
        return nullptr;
    const int i = sel.first()->data(Qt::UserRole).toInt();
    return i >= 0 && i < m_points.size() ? &m_points[i] : nullptr;
}

void RestorePanel::createFor(int app, int item)
{
    if (!m_r || app < 0 || app >= m_r->apps.size())
        return;
    const AppEntry &a = m_r->apps[app];
    const DataItem *prefix = nullptr;
    if (item >= 0 && item < a.items.size() && a.items[item].kind == ItemKind::Prefix)
        prefix = &a.items[item];
    for (int i = 0; !prefix && i < a.items.size(); ++i)
        if (a.items[i].kind == ItemKind::Prefix && a.items[i].leftover == Leftover::None)
            prefix = &a.items[i];
    if (!prefix) {
        QMessageBox::information(this, tr("No prefix"),
                                 tr("%1 has no Proton prefix to save. Steam creates one the first time the game runs "
                                    "with Proton.").arg(a.name));
        return;
    }
    const QString path = prefix->path;
    const MountTable mounts = MountTable::fromSystem();
    const StoreChoice where = storeFor(path, libraryOf(path), mounts);
    const SpaceInfo space = spaceFor(QFileInfo(where.store).exists() ? where.store : libraryOf(path));
    const UseCheck use = checkPrefixUse(path);

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Create restore point"));
    auto *form = new QFormLayout;
    auto *label = new QLineEdit;
    label->setPlaceholderText(tr("e.g. before installing mods"));
    form->addRow(tr("Game:"), new QLabel(QStringLiteral("<b>%1</b> (%2)").arg(esc(a.name), QString::number(a.appid))));
    form->addRow(tr("Prefix:"), new QLabel(esc(path)));
    if (!prefix->protonVersion.isEmpty())
        form->addRow(tr("Proton:"), new QLabel(esc(prefix->protonVersion)));
    if (prefix->bytes >= 0)
        form->addRow(tr("Size:"), new QLabel(formatBytes(prefix->bytes)));
    auto *storeLabel = new QLabel(tr("%1<br><small>%2</small>").arg(esc(where.store), esc(where.reason)));
    storeLabel->setWordWrap(true);
    form->addRow(tr("Saved to:"), storeLabel);
    QString how = where.reflinkLikely
        ? tr("Reflink copy: quick, and it shares blocks with the prefix, so it needs little extra space at first.")
        : tr("Full copy: this filesystem cannot share blocks, so the copy needs as much space as the prefix.");
    if (space.available >= 0)
        how += QStringLiteral("<br>") + tr("Free there: %1.").arg(formatBytes(space.available));
    auto *howLabel = new QLabel(how);
    howLabel->setWordWrap(true);
    form->addRow(tr("Method:"), howLabel);
    if (prefix->leftover != Leftover::None) {
        auto *w = new QLabel(tr("<b>Note:</b> this is a leftover copy, not the prefix Steam uses now."));
        w->setWordWrap(true);
        form->addRow(QString(), w);
    }
    if (use.inUse()) {
        QStringList who;
        for (const ProcessUse &p : use.users)
            who << QStringLiteral("%1 (%2)").arg(p.name, QString::number(p.pid));
        auto *w = new QLabel(tr("<b>The game is running</b> (%1). Files may change while they are copied; "
                                "closing the game first gives a clean copy.").arg(esc(who.join(QStringLiteral(", ")))));
        w->setWordWrap(true);
        form->addRow(QString(), w);
    }
    form->addRow(tr("Label:"), label);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Cancel);
    box->addButton(tr("Create"), QDialogButtonBox::AcceptRole);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);
    dlg.setMinimumWidth(560);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString name = a.name;
    const quint32 appid = a.appid;
    const QString text = label->text().trimmed();
    const QString store = where.store;
    const CreateResult res = runWithProgress<CreateResult>(
        this, tr("Saving the prefix of %1…").arg(name), [=](const std::atomic_bool *cancel, CopyProgress progress) {
            return createRestorePoint(path, appid, name, text, QStringLiteral("manual"), store, cancel, progress);
        });

    Operation op;
    op.action = QStringLiteral("create-restore-point");
    op.appid = appid;
    op.app = name;
    op.source = path;
    op.target = res.ok ? res.point.dir : store;
    op.method = res.point.method;
    op.ok = res.ok;
    op.message = res.ok ? text : res.error;
    op.bytes = res.ok ? res.point.bytes : -1;
    log(op);
    refresh();
    if (!res.ok) {
        QMessageBox::warning(this, tr("Restore point not created"), tr("Nothing was changed in the prefix.\n\n%1").arg(res.error));
        return;
    }
    showApp(appid);
    QString msg = tr("Saved %n file(s) (%1) with %2.", nullptr, int(res.point.files))
                      .arg(formatBytes(res.point.bytes), methodText(res.point.method));
    if (res.point.skipped)
        msg += QStringLiteral("\n") + tr("%n special file(s) (sockets, pipes) were skipped.", nullptr, int(res.point.skipped));
    QMessageBox::information(this, tr("Restore point created"), msg);
}

void RestorePanel::restoreSelected()
{
    const RestorePoint *sel = selected();
    if (!sel)
        return;
    const RestorePoint p = *sel;
    QString target = activePrefix(p.appid);
    if (target.isEmpty())
        target = p.sourcePath;

    // Never while the game is running.
    while (true) {
        const UseCheck use = checkPrefixUse(target);
        if (!use.inUse())
            break;
        QStringList who;
        for (const ProcessUse &u : use.users)
            who << QStringLiteral("%1 (PID %2): %3").arg(u.name, QString::number(u.pid), u.reason);
        QMessageBox mb(QMessageBox::Warning, tr("Prefix in use"),
                       tr("These programs use the prefix of %1. Close the game, then check again.").arg(p.appName),
                       QMessageBox::Cancel, this);
        mb.setDetailedText(who.join(QLatin1Char('\n')));
        QPushButton *again = mb.addButton(tr("Check again"), QMessageBox::AcceptRole);
        mb.exec();
        if (mb.clickedButton() != again)
            return;
    }
    const UseCheck use = checkPrefixUse(target);
    const bool exists = QFileInfo(target).isDir();
    const QString currentVersion = exists ? readPrefixVersion(target) : QString();
    const StoreChoice safety = storeFor(target, libraryOf(target), MountTable::fromSystem());

    QString text = tr("<p>Put back the prefix of <b>%1</b> as it was on %2%3?</p>")
                       .arg(esc(p.appName), when(p.created), p.label.isEmpty() ? QString() : QStringLiteral(" (") + esc(p.label) + QLatin1Char(')'));
    text += QStringLiteral("<p>") + tr("Prefix: %1").arg(esc(target)) + QStringLiteral("</p><ol>");
    if (exists)
        text += QStringLiteral("<li>") + tr("The current prefix is saved first as an automatic restore point.") + QStringLiteral("</li>");
    text += QStringLiteral("<li>") + tr("The saved copy is prepared next to it.") + QStringLiteral("</li>");
    text += QStringLiteral("<li>") + (exists ? tr("The two are swapped in one step, and the replaced folder is deleted "
                                                  "(its contents stay in the automatic restore point).")
                                             : tr("The copy is moved into place; there is no prefix there now."))
        + QStringLiteral("</li>");
    const int going = int(restorePointsToPrune(stores(), p.appid, m_keepAuto->value(), {p.dir}, exists ? 1 : 0).size());
    if (going)
        text += QStringLiteral("<li>") + tr("%n older automatic restore point(s) of this game will be deleted (the limit is %1).", nullptr, going)
                                             .arg(m_keepAuto->value()) + QStringLiteral("</li>");
    text += QStringLiteral("</ol>");
    if (!p.protonVersion.isEmpty() && !currentVersion.isEmpty() && p.protonVersion != currentVersion)
        text += QStringLiteral("<p>") + tr("<b>Proton versions differ:</b> the restore point was made with %1, the prefix "
                                           "now says %2. Proton upgrades an older prefix when the game starts; a prefix "
                                           "from a newer Proton may not start on an older one.")
                                            .arg(esc(p.protonVersion), esc(currentVersion))
            + QStringLiteral("</p>");
    if (!use.steamPids.isEmpty())
        text += QStringLiteral("<p>") + tr("Steam is running. That is fine as long as the game is closed.") + QStringLiteral("</p>");
    if (target != p.sourcePath)
        text += QStringLiteral("<p><small>") + tr("The point was saved from %1.").arg(esc(p.sourcePath)) + QStringLiteral("</small></p>");

    QMessageBox confirm(QMessageBox::Question, tr("Restore prefix"), text, QMessageBox::Cancel, this);
    QPushButton *go = confirm.addButton(tr("Restore"), QMessageBox::DestructiveRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != go)
        return;
    if (checkPrefixUse(target).inUse()) { // the game may have started meanwhile
        QMessageBox::warning(this, tr("Prefix in use"), tr("The game started in the meantime. Nothing was changed."));
        return;
    }

    const QString safetyStore = safety.store;
    const RestoreResult res = runWithProgress<RestoreResult>(
        this, tr("Restoring the prefix of %1…").arg(p.appName), [=](const std::atomic_bool *cancel, CopyProgress progress) {
            return restorePoint(p, target, p.appName, safetyStore, cancel, progress);
        });

    if (!res.safetyPoint.id.isEmpty()) {
        Operation s;
        s.action = QStringLiteral("create-restore-point");
        s.appid = p.appid;
        s.app = p.appName;
        s.source = target;
        s.target = res.safetyPoint.dir;
        s.method = res.safetyPoint.method;
        s.ok = true;
        s.message = res.safetyPoint.label;
        s.bytes = res.safetyPoint.bytes;
        log(s);
    }
    Operation op;
    op.action = QStringLiteral("restore");
    op.appid = p.appid;
    op.app = p.appName;
    op.source = p.dir;
    op.target = target;
    op.method = p.method;
    op.ok = res.ok;
    op.message = res.ok ? res.warning : res.error + (res.warning.isEmpty() ? QString() : QStringLiteral("; ") + res.warning);
    op.bytes = p.bytes;
    log(op);
    PruneResult pruned;
    if (res.ok) {
        pruned = pruneRestorePoints(stores(), p.appid, m_keepAuto->value(), {p.dir, res.safetyPoint.dir});
        for (const RestorePoint &gone : std::as_const(pruned.deleted)) {
            Operation d;
            d.action = QStringLiteral("delete-restore-point");
            d.appid = gone.appid;
            d.app = gone.appName;
            d.source = gone.dir;
            d.ok = true;
            d.message = tr("older than the %n kept automatic restore point(s)", nullptr, m_keepAuto->value());
            d.bytes = gone.bytes;
            log(d);
        }
    }
    refresh();
    if (res.prefixChanged)
        emit prefixChanged();

    if (!res.ok) {
        QMessageBox::warning(this, tr("Restore failed"), res.error + (res.warning.isEmpty() ? QString() : QStringLiteral("\n\n") + res.warning));
        return;
    }
    QString done = tr("The prefix of %1 is back to %2.").arg(p.appName, when(p.created));
    if (!res.safetyPoint.id.isEmpty())
        done += QStringLiteral("\n") + tr("The previous state is kept as an automatic restore point.");
    if (!pruned.deleted.isEmpty())
        done += QStringLiteral("\n") + tr("%n older automatic restore point(s) deleted.", nullptr, int(pruned.deleted.size()));
    if (!res.warning.isEmpty())
        done += QStringLiteral("\n\n") + res.warning;
    if (!pruned.errors.isEmpty())
        done += QStringLiteral("\n\n") + tr("Could not delete:") + QStringLiteral("\n") + pruned.errors.join(QLatin1Char('\n'));
    QMessageBox::information(this, tr("Prefix restored"), done);
}

void RestorePanel::deleteSelected()
{
    const RestorePoint *sel = selected();
    if (!sel)
        return;
    const RestorePoint p = *sel;
    QMessageBox mb(QMessageBox::Warning, tr("Delete restore point"),
                   tr("<p>Delete the restore point of <b>%1</b> from %2%3?</p><p>%4</p><p>This cannot be undone. "
                      "The prefix itself is not touched.</p>")
                       .arg(esc(p.appName), when(p.created),
                            p.label.isEmpty() ? QString() : QStringLiteral(" (") + esc(p.label) + QLatin1Char(')'), esc(p.dir)),
                   QMessageBox::Cancel, this);
    QPushButton *del = mb.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    mb.setDefaultButton(QMessageBox::Cancel);
    mb.exec();
    if (mb.clickedButton() != del)
        return;
    QString err;
    const bool ok = deleteRestorePoint(p, &err);
    Operation op;
    op.action = QStringLiteral("delete-restore-point");
    op.appid = p.appid;
    op.app = p.appName;
    op.source = p.dir;
    op.ok = ok;
    op.message = ok ? p.label : err;
    op.bytes = p.bytes;
    log(op);
    refresh();
    if (!ok)
        QMessageBox::warning(this, tr("Not deleted"), err);
}

void RestorePanel::openSelected()
{
    if (const RestorePoint *p = selected())
        QDesktopServices::openUrl(QUrl::fromLocalFile(p->dataDir()));
}
