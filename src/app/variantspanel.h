// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "localdb.h"
#include "scanner.h"
#include "variants.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

// The "Game variants" tab: named versions of one game's install folder and the
// switch between them. Every change asks first and goes to the log.
class VariantsPanel : public QWidget {
    Q_OBJECT
public:
    // What the page is for, shown behind the "?" in its header.
    static QString helpText();
    VariantsPanel(slc::LocalDb *db, QWidget *parent = nullptr);

    void setScan(const slc::ScanResult *r);
    void showApp(quint32 appid);
    // Short status for the details panel, empty if the game has no variants.
    QString summaryFor(quint32 appid) const;

signals:
    void gameFilesChanged();   // a switch put other files in place: sizes are stale

private:
    const slc::AppEntry *currentApp() const;
    void load();
    void fill();
    QString selectedId() const;
    bool readyToChange(const slc::AppEntry &a, const QString &what);
    void startOrDuplicate();
    void switchSelected();
    void renameSelected();
    void deleteSelected();
    void log(const QString &action, const QString &source, const QString &target, bool ok, const QString &message,
             qint64 bytes = -1, const QString &method = {});

    const slc::ScanResult *m_r = nullptr;
    slc::LocalDb *m_db = nullptr;
    slc::VariantSet m_set;
    QComboBox *m_game = nullptr;
    QLabel *m_info = nullptr;
    QTableWidget *m_table = nullptr;
    QPushButton *m_add = nullptr;
    QPushButton *m_switch = nullptr;
    QPushButton *m_rename = nullptr;
    QPushButton *m_delete = nullptr;
    QPushButton *m_open = nullptr;
};
