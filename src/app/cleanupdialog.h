// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "cleanup.h"
#include "localdb.h"

#include <QDialog>

class QLabel;
class QPushButton;
class QRadioButton;
class QTableWidget;

// Leftovers to clear, with the safe ones ticked. Prefixes that may hold saves
// are backed up first; nothing outside Steam's own folders is touched.
class CleanupDialog : public QDialog {
    Q_OBJECT
public:
    CleanupDialog(const slc::ScanResult *scan, slc::LocalDb *db, const QString &saveStore, QWidget *parent = nullptr);

    // True when something was removed: the map needs a rescan.
    bool changedDisk() const { return m_changed; }
    // Selects the recommended items and runs straight to the final question.
    void runRecommended();

private:
    void fill();
    bool blocked(const slc::CleanupItem &c) const;   // needs Steam closed while it runs
    void checkSteam();
    void updateSummary();
    QList<slc::CleanupItem> ticked() const;
    void cleanUp();

    const slc::ScanResult *m_scan = nullptr;
    slc::LocalDb *m_db = nullptr;
    QString m_store;
    QList<slc::CleanupItem> m_items;
    QTableWidget *m_table = nullptr;
    QLabel *m_summary = nullptr;
    QRadioButton *m_trash = nullptr;
    QRadioButton *m_delete = nullptr;
    QPushButton *m_go = nullptr;
    QWidget *m_steamBar = nullptr;
    QLabel *m_steamText = nullptr;
    bool m_steamRunning = false;
    bool m_changed = false;
};
