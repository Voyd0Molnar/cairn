// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "localdb.h"
#include "restore.h"
#include "scanner.h"

#include <QWidget>

class QComboBox;
class QPushButton;
class QTableWidget;

// The "Restore points" tab, the "Log" tab, and the dialogs that create,
// restore and delete restore points. Every write asks first and is logged.
class RestorePanel : public QWidget {
    Q_OBJECT
public:
    // What the page is for, shown behind the "?" in its header.
    static QString helpText();
    explicit RestorePanel(slc::LocalDb *db, QWidget *parent = nullptr);

    void setScan(const slc::ScanResult *r);
    void refresh();
    QWidget *logWidget() const;

    // Offers to save the prefix at r->apps[app].items[item].
    void createFor(int app, int item);
    void showApp(quint32 appid);
    QList<slc::RestorePoint> pointsFor(quint32 appid) const;

signals:
    void prefixChanged();   // a restore rewrote a prefix: the map is stale

private:
    QStringList stores() const;
    QString activePrefix(quint32 appid) const;
    QString libraryOf(const QString &path) const;
    const slc::RestorePoint *selected() const;
    void fillList();
    void fillLog();
    void restoreSelected();
    void deleteSelected();
    void openSelected();
    void log(const slc::Operation &op);

    const slc::ScanResult *m_r = nullptr;
    slc::LocalDb *m_db = nullptr;
    QList<slc::RestorePoint> m_points;
    QComboBox *m_appFilter = nullptr;
    QTableWidget *m_list = nullptr;
    QTableWidget *m_logTable = nullptr;
    QPushButton *m_restoreBtn = nullptr;
    QPushButton *m_deleteBtn = nullptr;
    QPushButton *m_openBtn = nullptr;
    class QSpinBox *m_keepAuto = nullptr;
};
