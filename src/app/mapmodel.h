// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "scanner.h"

#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>

using namespace slc;

namespace Role {
enum {
    Sort = Qt::UserRole + 1,
    App,        // index into ScanResult::apps, -1 for structure rows
    Item,       // index into AppEntry::items, -1 for app rows
    Library,    // index into ScanResult::libraries, -1 if none
    Node,       // NodeType
    Mark,       // Mark: how the row is coloured; the colour itself comes from the current theme
    Bold,       // drawn in bold of whatever the app font is
};
}

enum class NodeType { Device, Library, App, Item };

enum class Mark { None, Leftover, Dimmed };

// What kind of build a game has and what Steam runs.
enum class Platform {
    Unknown,          // Steam's app cache says nothing
    Linux,            // native Linux build, run natively
    Windows,          // Windows only: runs through Proton
    WindowsByChoice,  // a Linux build exists, but a Proton version is set for it
};

QString platformText(Platform p);

// Facts from outside the scan shown next to it: Proton setting, playtime, favourites.
struct AppExtras {
    QHash<quint32, QString> tool;        // what Steam runs the game with, as text
    QSet<quint32> toolMissing;           // the configured tool is not installed
    QHash<quint32, qint64> minutes;      // playtime
    QSet<QString> favPaths;              // favourite prefixes
    QHash<quint32, Platform> platform;
};

// Builds the Map tree (device -> library -> app -> data item) and the flat
// Table from a ScanResult, and refreshes size cells as measurements come in.
class MapModels {
public:
    MapModels();

    void build(const ScanResult *r, const AppExtras *extras = nullptr);
    void itemMeasured(int app, int item);
    void favouritesChanged();
    void refreshTotals();

    QStandardItemModel *tree() { return &m_tree; }
    QStandardItemModel *table() { return &m_table; }

    enum TreeCol { TName, TSize, TInfo, TPath, TreeColumns };
    enum TableCol { CName, CFav, CAppId, CKind, CPlatform, CStatus, CLibrary, CFs, CGame, CPrefix, CCache, CWorkshop,
                    CDownload, CLeftover, CTotal, CPlaytime, CTool, CProton, TableColumns };

private:
    void setSize(QStandardItem *cell, qint64 bytes, bool partial = false, bool pending = false);
    void setItemSize(QStandardItem *cell, const DataItem &d);
    void fillAppRow(int app);

    const ScanResult *r = nullptr;
    const AppExtras *m_x = nullptr;
    QStandardItemModel m_tree;
    QStandardItemModel m_table;
    // Size cells to refresh: (app, item) -> tree cell; app -> tree app cells (one per library);
    QHash<QPair<int, int>, QStandardItem *> m_itemCells;
    QHash<QPair<int, int>, QStandardItem *> m_appLibCells;  // (app, library) -> size cell
    QHash<int, QStandardItem *> m_libCells;                  // library -> size cell
    QHash<QString, QStandardItem *> m_deviceCells;           // device key -> size cell
    QHash<int, QList<QStandardItem *>> m_tableRows;           // app -> row
};

struct Filter {
    QString text;
    int library = -1;            // -1 = all
    QString fsType;              // empty = all
    enum Mode { All, Leftovers, Installed, NotInstalled, Favourites } mode = All;
    bool showTools = true;
    enum PlatformFilter { AnyPlatform, LinuxOnly, WindowsOnly } platform = AnyPlatform;
};

class MapFilter : public QSortFilterProxyModel {
public:
    explicit MapFilter(QObject *parent = nullptr);
    void setScan(const ScanResult *r, const AppExtras *x = nullptr)
    {
        m_r = r;
        m_x = x;
    }
    void setFilter(const Filter &f);
    // Only games (and non-Steam shortcuts); installed ones unless the filter asks for others.
    void setGamesOnly(bool on) { m_gamesOnly = on; }
    bool active() const;

    QVariant data(const QModelIndex &index, int role) const override;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
    bool appMatches(int app, int item) const;

    const ScanResult *m_r = nullptr;
    const AppExtras *m_x = nullptr;
    Filter m_f;
    bool m_gamesOnly = false;
};
