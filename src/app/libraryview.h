// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "covers.h"
#include "mapmodel.h"

#include <QHash>
#include <QImage>
#include <QSet>
#include <QStyledItemDelegate>
#include <QWidget>

class QComboBox;
class QLabel;
class QListView;
class QPushButton;
class QSlider;

// Cover art loaded off the GUI thread and kept scaled to the tile size.
class CoverCache : public QObject {
    Q_OBJECT
public:
    explicit CoverCache(QObject *parent = nullptr);
    void setRoots(const QList<slc::SteamRoot> &roots);
    void setTileWidth(int w);               // decodes at this width (times the screen scale)
    // The cover, or a null image while loading / when there is none.
    QImage cover(quint32 appid);
    bool missing(quint32 appid) const { return m_missing.contains(appid); }
    QSet<quint32> missingIds() const { return m_missing; }
    void reload(quint32 appid);
    void clear();

signals:
    void changed(quint32 appid);

private:
    QList<slc::SteamRoot> m_roots;
    QHash<quint32, QImage> m_images;
    QSet<quint32> m_loading;
    QSet<quint32> m_missing;
    int m_width = 160;
    int m_generation = 0;
};

class GameDelegate : public QStyledItemDelegate {
public:
    GameDelegate(CoverCache *covers, QObject *parent = nullptr);
    void setData(const slc::ScanResult *r, const AppExtras *x) { m_r = r; m_x = x; }
    void setTileWidth(int w) { m_w = w; }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &index) const override;

private:
    CoverCache *m_covers;
    const slc::ScanResult *m_r = nullptr;
    const AppExtras *m_x = nullptr;
    int m_w = 160;
};

// The "Library" tab: the games as a grid of covers, like Steam's own library.
class LibraryView : public QWidget {
    Q_OBJECT
public:
    LibraryView(QAbstractItemModel *model, QWidget *parent = nullptr);
    void setData(const slc::ScanResult *r, const AppExtras *x);
    QListView *view() const { return m_view; }
    CoverCache *covers() const { return m_covers; }
    void updateCount();

signals:
    void downloadCoversRequested();

private:
    void applyTileWidth(int w);

    QListView *m_view = nullptr;
    CoverCache *m_covers = nullptr;
    GameDelegate *m_delegate = nullptr;
    QComboBox *m_sort = nullptr;
    QSlider *m_zoom = nullptr;
    QLabel *m_count = nullptr;
    QPushButton *m_getCovers = nullptr;
    const slc::ScanResult *m_r = nullptr;
};
