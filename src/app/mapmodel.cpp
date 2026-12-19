// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "mapmodel.h"

#include "telemetry.h"
#include "theme.h"

#include <QApplication>
#include <QFont>
#include <QPalette>

namespace {

QString deviceKey(const Library &l)
{
    if (!l.available)
        return QStringLiteral("\x01unavailable");
    return l.mount.source + QLatin1Char('|') + l.mount.fsType;
}

QStandardItem *cell(const QString &text = {}, const QVariant &sort = {})
{
    auto *it = new QStandardItem(text);
    it->setEditable(false);
    it->setData(sort.isValid() ? sort : QVariant(text.toLower()), Role::Sort);
    return it;
}

void tag(const QList<QStandardItem *> &row, NodeType t, int app, int item, int lib)
{
    for (QStandardItem *c : row) {
        c->setData(int(t), Role::Node);
        c->setData(app, Role::App);
        c->setData(item, Role::Item);
        c->setData(lib, Role::Library);
    }
}

void mark(QStandardItem *c, Mark m) { c->setData(int(m), Role::Mark); }

} // namespace

MapModels::MapModels()
{
    m_tree.setHorizontalHeaderLabels({QObject::tr("Name"), QObject::tr("Size"), QObject::tr("Details"),
                                      QObject::tr("Path")});
    m_table.setHorizontalHeaderLabels({QObject::tr("Name"), QStringLiteral("★"), QObject::tr("AppID"), QObject::tr("Kind"),
                                       QObject::tr("Platform"), QObject::tr("Status"), QObject::tr("Library"), QObject::tr("Filesystem"),
                                       QObject::tr("Game files"), QObject::tr("Prefix"), QObject::tr("Shader cache"),
                                       QObject::tr("Workshop"), QObject::tr("Downloads"), QObject::tr("Leftovers"),
                                       QObject::tr("Total"), QObject::tr("Playtime"), QObject::tr("Runs with"),
                                       QObject::tr("Prefix made by")});
    m_table.horizontalHeaderItem(CFav)->setToolTip(QObject::tr("Favourite prefix"));
    m_table.horizontalHeaderItem(CTool)->setToolTip(QObject::tr("Compatibility tool set in Steam (config.vdf)"));
    m_table.horizontalHeaderItem(CProton)->setToolTip(QObject::tr("Proton version written in the prefix by its last run"));
}

void MapModels::setSize(QStandardItem *c, qint64 bytes, bool partial, bool pending)
{
    if (pending) {
        c->setText(QStringLiteral("…"));
        c->setData(qint64(-1), Role::Sort);
        return;
    }
    if (bytes < 0) {
        c->setText({});
        c->setData(qint64(-1), Role::Sort);
        return;
    }
    c->setText(slc::formatBytes(bytes) + (partial ? QStringLiteral(" +") : QString()));
    c->setData(bytes, Role::Sort);
    c->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    if (partial)
        c->setToolTip(QObject::tr("Some entries could not be read; the real size is larger."));
}

void MapModels::setItemSize(QStandardItem *c, const DataItem &d)
{
    setSize(c, d.bytes, d.sizePartial, d.exists && d.bytes < 0);
    if (d.files == 0) {
        c->setText(QObject::tr("empty"));
        c->setToolTip(QObject::tr("The folder exists but holds nothing."));
    }
}

void MapModels::build(const ScanResult *res, const AppExtras *extras)
{
    r = res;
    m_x = extras;
    m_tree.removeRows(0, m_tree.rowCount());
    m_table.removeRows(0, m_table.rowCount());
    m_itemCells.clear();
    m_appLibCells.clear();
    m_libCells.clear();
    m_deviceCells.clear();
    m_tableRows.clear();
    if (!r)
        return;

    // Devices and libraries.
    QHash<QString, QStandardItem *> deviceRows;
    QHash<int, QStandardItem *> libRows;
    for (int li = 0; li < r->libraries.size(); ++li) {
        const Library &l = r->libraries[li];
        const QString key = deviceKey(l);
        QStandardItem *dev = deviceRows.value(key);
        if (!dev) {
            QString name, info;
            if (!l.available) {
                name = QObject::tr("Unavailable libraries");
                info = QObject::tr("listed by Steam, not reachable now");
            } else {
                name = l.mount.source;
                info = l.mount.fsType;
                if (l.space.total >= 0)
                    info += QObject::tr(" · %1 free of %2")
                                .arg(slc::formatBytes(l.space.available), slc::formatBytes(l.space.total));
            }
            // Unavailable libraries sort below the real disks.
            QList<QStandardItem *> row{cell(name, l.available ? key : QStringLiteral("\uffff")), cell(), cell(info),
                                       cell(l.available ? l.mount.mountPoint : QString())};
            row[0]->setData(true, Role::Bold); // the font itself comes from the app font at paint time
            row[0]->setIcon(QIcon::fromTheme(l.available ? QStringLiteral("drive-harddisk") : QStringLiteral("drive-removable-media")));
            tag(row, NodeType::Device, -1, -1, -1);
            m_tree.appendRow(row);
            dev = row[0];
            deviceRows.insert(key, dev);
            m_deviceCells.insert(key, row[TSize]);
        }
        QString info;
        if (!l.available) {
            info = l.unavailableReason;
            if (!l.listedApps.isEmpty())
                info += QObject::tr(" · Steam lists %n app(s) here", nullptr, int(l.listedApps.size()));
        } else {
            const QString sv = l.mount.subvolume();
            info = sv.isEmpty() || sv == QLatin1String("/") ? l.mount.fsType
                                                             : QObject::tr("%1, subvolume %2").arg(l.mount.fsType, sv);
        }
        QList<QStandardItem *> row{cell(l.path), cell(), cell(info), cell(l.resolved != l.path ? l.resolved : QString())};
        row[0]->setIcon(QIcon::fromTheme(QStringLiteral("folder")));
        if (!l.available)
            for (QStandardItem *c : row)
                mark(c, Mark::Dimmed);
        tag(row, NodeType::Library, -1, -1, li);
        dev->appendRow(row);
        libRows.insert(li, row[0]);
        m_libCells.insert(li, row[TSize]);
    }

    // Apps: one tree row per (app, library it has data in).
    for (int ai = 0; ai < r->apps.size(); ++ai) {
        const AppEntry &a = r->apps[ai];
        QHash<int, QStandardItem *> appRowInLib;
        for (int ii = 0; ii < a.items.size(); ++ii) {
            const DataItem &d = a.items[ii];
            QStandardItem *lib = libRows.value(d.library);
            if (!lib)
                continue;
            QStandardItem *appRow = appRowInLib.value(d.library);
            if (!appRow) {
                const bool home = a.library == d.library;
                QString info = slc::appKindText(a.kind) + QStringLiteral(" · ") + slc::appStatusText(a.status);
                if (m_x && m_x->platform.value(a.appid, Platform::Unknown) != Platform::Unknown)
                    info += QStringLiteral(" · ") + platformText(m_x->platform.value(a.appid));
                if (!home && a.library >= 0)
                    info += QObject::tr(" · installed in %1").arg(r->libraries[a.library].path);
                const QString id = a.status == AppStatus::Unmanaged ? QString() : QString::number(a.appid);
                QList<QStandardItem *> row{cell(a.name), cell(), cell(info), cell(id, qint64(a.appid))};
                row[0]->setIcon(QIcon::fromTheme(a.kind == AppKind::Tool ? QStringLiteral("applications-utilities")
                                                                          : QStringLiteral("applications-games")));
                tag(row, NodeType::App, ai, -1, d.library);
                lib->appendRow(row);
                appRow = row[0];
                appRowInLib.insert(d.library, appRow);
                m_appLibCells.insert({ai, d.library}, row[TSize]);
            }
            QString info;
            if (d.kind == ItemKind::Prefix && !d.protonVersion.isEmpty())
                info = QObject::tr("Proton %1").arg(d.protonVersion);
            if (!d.exists)
                info = QObject::tr("missing");
            if (d.leftover != Leftover::None)
                info = (info.isEmpty() ? QString() : info + QStringLiteral(" · ")) + QObject::tr("leftover: ")
                    + slc::leftoverText(d.leftover);
            QList<QStandardItem *> row{cell(slc::itemKindText(d.kind)), cell(), cell(info), cell(d.path)};
            static const QHash<ItemKind, QString> icons{
                {ItemKind::Install, QStringLiteral("folder-games")},
                {ItemKind::Prefix, QStringLiteral("wine")},
                {ItemKind::ShaderCache, QStringLiteral("folder-temp")},
                {ItemKind::Workshop, QStringLiteral("folder-download")},
                {ItemKind::Download, QStringLiteral("folder-download")}};
            row[0]->setIcon(QIcon::fromTheme(icons.value(d.kind), QIcon::fromTheme(QStringLiteral("folder"))));
            if (d.leftover != Leftover::None) {
                for (QStandardItem *c : row)
                    mark(c, Mark::Leftover);
            }
            tag(row, NodeType::Item, ai, ii, d.library);
            appRow->appendRow(row);
            m_itemCells.insert({ai, ii}, row[TSize]);
            setItemSize(row[TSize], d);
        }
        if (a.hasLeftovers())
            for (QStandardItem *ar : std::as_const(appRowInLib))
                mark(ar, Mark::Leftover);

        // Table row.
        int lib = a.library;
        if (lib < 0 && !a.items.isEmpty())
            lib = a.items.first().library;
        const Library *L = lib >= 0 ? &r->libraries[lib] : nullptr;
        QString proton;
        for (const DataItem &d : a.items)
            if (d.kind == ItemKind::Prefix && d.leftover == Leftover::None && !d.protonVersion.isEmpty())
                proton = d.protonVersion;
        QList<QStandardItem *> row;
        for (int c = 0; c < TableColumns; ++c)
            row.append(cell());
        row[CName]->setText(a.name);
        row[CName]->setData(a.name.toLower(), Role::Sort);
        if (a.status != AppStatus::Unmanaged) {
            row[CAppId]->setText(QString::number(a.appid));
            row[CAppId]->setData(qint64(a.appid), Role::Sort);
        }
        row[CKind]->setText(slc::appKindText(a.kind));
        row[CKind]->setData(row[CKind]->text(), Role::Sort);
        row[CStatus]->setText(slc::appStatusText(a.status));
        row[CStatus]->setData(row[CStatus]->text(), Role::Sort);
        if (L) {
            row[CLibrary]->setText(L->path);
            row[CLibrary]->setData(L->path, Role::Sort);
            row[CFs]->setText(L->mount.fsType);
            row[CFs]->setData(L->mount.fsType, Role::Sort);
        }
        row[CProton]->setText(proton);
        row[CProton]->setData(proton, Role::Sort);
        if (m_x && a.status != AppStatus::Unmanaged) {
            const Platform pf = m_x->platform.value(a.appid, Platform::Unknown);
            row[CPlatform]->setText(platformText(pf));
            row[CPlatform]->setData(int(pf), Role::Sort);
            if (pf == Platform::WindowsByChoice)
                row[CPlatform]->setToolTip(QObject::tr("A Linux version exists, but this game is set to run with Proton."));
            const QString tool = m_x->tool.value(a.appid);
            row[CTool]->setText(tool);
            row[CTool]->setData(tool.toLower(), Role::Sort);
            if (m_x->toolMissing.contains(a.appid)) {
                mark(row[CTool], Mark::Leftover);
                row[CTool]->setToolTip(QObject::tr("This tool is set for the game but is not installed."));
            }
            const qint64 min = m_x->minutes.value(a.appid, -1);
            if (min > 0) {
                row[CPlaytime]->setText(formatMinutes(min));
                row[CPlaytime]->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            row[CPlaytime]->setData(min, Role::Sort);
        }
        if (a.hasLeftovers())
            mark(row[CName], Mark::Leftover);
        tag(row, NodeType::App, ai, -1, lib);
        m_table.appendRow(row);
        m_tableRows.insert(ai, row);
        fillAppRow(ai);
    }
    refreshTotals();
    favouritesChanged();
}

void MapModels::fillAppRow(int ai)
{
    const AppEntry &a = r->apps[ai];
    const QList<QStandardItem *> &row = m_tableRows[ai];
    struct Sum {
        qint64 bytes = -1;
        bool partial = false, pending = false;
        void add(const DataItem &d)
        {
            if (!d.exists)
                return;
            if (d.bytes < 0) {
                pending = true;
                return;
            }
            bytes = (bytes < 0 ? 0 : bytes) + d.bytes;
            partial = partial || d.sizePartial;
        }
    };
    Sum perKind[5], leftover, total;
    for (const DataItem &d : a.items) {
        perKind[int(d.kind)].add(d);
        total.add(d);
        if (d.leftover != Leftover::None)
            leftover.add(d);
    }
    const int cols[5] = {CGame, CPrefix, CCache, CWorkshop, CDownload};
    for (int k = 0; k < 5; ++k)
        setSize(row[cols[k]], perKind[k].bytes, perKind[k].partial, perKind[k].pending && perKind[k].bytes < 0);
    setSize(row[CLeftover], leftover.bytes, leftover.partial, leftover.pending && leftover.bytes < 0);
    setSize(row[CTotal], total.bytes, total.partial, total.pending && total.bytes < 0);
}

void MapModels::favouritesChanged()
{
    if (!r)
        return;
    for (auto it = m_itemCells.constBegin(); it != m_itemCells.constEnd(); ++it) {
        const DataItem &d = r->apps[it.key().first].items[it.key().second];
        if (d.kind != ItemKind::Prefix)
            continue;
        QStandardItem *sizeCell = it.value();
        QStandardItem *nameCell = sizeCell->parent() ? sizeCell->parent()->child(sizeCell->row(), TName) : nullptr;
        if (nameCell)
            nameCell->setText((m_x && m_x->favPaths.contains(d.path) ? QStringLiteral("★ ") : QString()) + itemKindText(d.kind));
    }
    for (auto it = m_tableRows.constBegin(); it != m_tableRows.constEnd(); ++it) {
        bool fav = false;
        for (const DataItem &d : r->apps[it.key()].items)
            fav = fav || (m_x && d.kind == ItemKind::Prefix && m_x->favPaths.contains(d.path));
        it.value()[CFav]->setText(fav ? QStringLiteral("★") : QString());
        it.value()[CFav]->setData(fav ? 1 : 0, Role::Sort);
        it.value()[CFav]->setTextAlignment(Qt::AlignCenter);
    }
}

void MapModels::itemMeasured(int app, int item)
{
    if (!r)
        return;
    const DataItem &d = r->apps[app].items[item];
    if (QStandardItem *c = m_itemCells.value({app, item}))
        setItemSize(c, d);
    fillAppRow(app);
}

void MapModels::refreshTotals()
{
    if (!r)
        return;
    QHash<QPair<int, int>, qint64> appLib;
    QHash<int, qint64> lib;
    QHash<QString, qint64> dev;
    for (int ai = 0; ai < r->apps.size(); ++ai) {
        for (const DataItem &d : r->apps[ai].items) {
            if (d.bytes < 0 || d.library < 0)
                continue;
            appLib[{ai, d.library}] += d.bytes;
            lib[d.library] += d.bytes;
            dev[deviceKey(r->libraries[d.library])] += d.bytes;
        }
    }
    for (auto it = m_appLibCells.constBegin(); it != m_appLibCells.constEnd(); ++it)
        setSize(it.value(), appLib.value(it.key(), -1));
    for (auto it = m_libCells.constBegin(); it != m_libCells.constEnd(); ++it)
        setSize(it.value(), lib.value(it.key(), -1));
    for (auto it = m_deviceCells.constBegin(); it != m_deviceCells.constEnd(); ++it)
        setSize(it.value(), dev.value(it.key(), -1));
}

MapFilter::MapFilter(QObject *parent) : QSortFilterProxyModel(parent)
{
    setRecursiveFilteringEnabled(true);
    setSortRole(Role::Sort);
    setSortCaseSensitivity(Qt::CaseInsensitive);
}

void MapFilter::setFilter(const Filter &f)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    m_f = f;
    endFilterChange();
#else // Qt 6.4–6.9 (Ubuntu 24.04, Debian 13)
    m_f = f;
    invalidateFilter();
#endif
}

bool MapFilter::active() const
{
    return !m_f.text.isEmpty() || m_f.library >= 0 || !m_f.fsType.isEmpty() || m_f.mode != Filter::All
        || !m_f.showTools || m_f.platform != Filter::AnyPlatform;
}

bool MapFilter::appMatches(int ai, int ii) const
{
    const AppEntry &a = m_r->apps[ai];
    if (!m_f.showTools && (a.kind == AppKind::Tool || a.kind == AppKind::SteamInternal))
        return false;
    switch (m_f.mode) {
    case Filter::All:
        break;
    case Filter::Leftovers:
        if (ii >= 0 ? a.items[ii].leftover == Leftover::None : !a.hasLeftovers())
            return false;
        break;
    case Filter::Installed:
        if (a.status != AppStatus::Installed)
            return false;
        break;
    case Filter::NotInstalled:
        if (a.status == AppStatus::Installed)
            return false;
        break;
    case Filter::Favourites: {
        bool fav = false;
        for (int i = 0; i < a.items.size(); ++i)
            if ((ii < 0 || i == ii) && a.items[i].kind == ItemKind::Prefix && m_x && m_x->favPaths.contains(a.items[i].path))
                fav = true;
        if (!fav)
            return false;
        break;
    }
    }
    if (m_f.platform != Filter::AnyPlatform) {
        const Platform pf = m_x ? m_x->platform.value(a.appid, Platform::Unknown) : Platform::Unknown;
        if (m_f.platform == Filter::LinuxOnly ? pf != Platform::Linux
                                              : (pf != Platform::Windows && pf != Platform::WindowsByChoice))
            return false;
    }
    if (m_f.library >= 0 || !m_f.fsType.isEmpty()) {
        bool any = false;
        for (int i = 0; i < a.items.size(); ++i) {
            if (ii >= 0 && i != ii)
                continue;
            const int lib = a.items[i].library;
            if (lib < 0)
                continue;
            if (m_f.library >= 0 && lib != m_f.library)
                continue;
            if (!m_f.fsType.isEmpty() && m_r->libraries[lib].mount.fsType != m_f.fsType)
                continue;
            any = true;
        }
        if (!any)
            return false;
    }
    if (!m_f.text.isEmpty()) {
        bool hit = a.name.contains(m_f.text, Qt::CaseInsensitive) || QString::number(a.appid) == m_f.text;
        for (const DataItem &d : a.items)
            hit = hit || d.path.contains(m_f.text, Qt::CaseInsensitive);
        if (!hit)
            return false;
    }
    return true;
}

bool MapFilter::filterAcceptsRow(int row, const QModelIndex &parent) const
{
    if (m_gamesOnly && m_r) {
        const int ai = sourceModel()->index(row, 0, parent).data(Role::App).toInt();
        if (ai < 0 || ai >= m_r->apps.size())
            return false;
        const AppEntry &a = m_r->apps[ai];
        if (a.kind != AppKind::Game && a.kind != AppKind::Shortcut)
            return false;
        const bool wantsOthers = m_f.mode == Filter::Leftovers || m_f.mode == Filter::NotInstalled;
        if (a.status != AppStatus::Installed && !wantsOthers)
            return false;
    }
    if (!m_r || !active())
        return true;
    const QModelIndex idx = sourceModel()->index(row, 0, parent);
    const auto type = NodeType(idx.data(Role::Node).toInt());
    if (type == NodeType::Device || type == NodeType::Library) {
        // Shown when a child matches (recursive filtering); a library filter also
        // keeps an empty library visible so its row and space stay readable.
        return type == NodeType::Library && m_f.library >= 0 && idx.data(Role::Library).toInt() == m_f.library
            && m_f.mode == Filter::All && m_f.text.isEmpty() && m_f.showTools && m_f.platform == Filter::AnyPlatform;
    }
    const int app = idx.data(Role::App).toInt();
    if (app < 0 || app >= m_r->apps.size())
        return false;
    const int item = type == NodeType::Item ? idx.data(Role::Item).toInt() : -1;
    if (type == NodeType::App && idx.model()->hasChildren(idx))
        return false; // decided by its item rows (recursive filtering)
    return appMatches(app, item);
}

QVariant MapFilter::data(const QModelIndex &index, int role) const
{
    if (role == Qt::FontRole && QSortFilterProxyModel::data(index, Role::Bold).toBool()) {
        QFont f = QApplication::font();
        f.setBold(true);
        return f;
    }
    if (role == Qt::ForegroundRole) {
        // Asked at paint time, so a theme change recolours the views at once.
        switch (Mark(QSortFilterProxyModel::data(index, Role::Mark).toInt())) {
        case Mark::Leftover:
            return Theme::leftover();
        case Mark::Dimmed:
            return Theme::dimmed();
        case Mark::None:
            break;
        }
    }
    return QSortFilterProxyModel::data(index, role);
}

QString platformText(Platform p)
{
    switch (p) {
    case Platform::Linux: return QObject::tr("Linux native");
    case Platform::Windows: return QObject::tr("Windows (Proton)");
    case Platform::WindowsByChoice: return QObject::tr("Windows (Proton, Linux build exists)");
    case Platform::Unknown: break;
    }
    return {};
}
