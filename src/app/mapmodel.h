#pragma once

#include "scanner.h"

#include <QHash>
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
};
}

enum class NodeType { Device, Library, App, Item };

// Builds the Map tree (device -> library -> app -> data item) and the flat
// Table from a ScanResult, and refreshes size cells as measurements come in.
class MapModels {
public:
    MapModels();

    void build(const ScanResult *r);
    void itemMeasured(int app, int item);
    void refreshTotals();

    QStandardItemModel *tree() { return &m_tree; }
    QStandardItemModel *table() { return &m_table; }

    enum TreeCol { TName, TSize, TInfo, TPath, TreeColumns };
    enum TableCol { CName, CAppId, CKind, CStatus, CLibrary, CFs, CGame, CPrefix, CCache, CWorkshop,
                    CDownload, CLeftover, CTotal, CProton, TableColumns };

private:
    void setSize(QStandardItem *cell, qint64 bytes, bool partial = false, bool pending = false);
    void setItemSize(QStandardItem *cell, const DataItem &d);
    void fillAppRow(int app);

    const ScanResult *r = nullptr;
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
    enum Mode { All, Leftovers, Installed, NotInstalled } mode = All;
    bool showTools = true;
};

class MapFilter : public QSortFilterProxyModel {
public:
    explicit MapFilter(QObject *parent = nullptr);
    void setScan(const ScanResult *r) { m_r = r; }
    void setFilter(const Filter &f);
    bool active() const;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
    bool appMatches(int app, int item) const;

    const ScanResult *m_r = nullptr;
    Filter m_f;
};
