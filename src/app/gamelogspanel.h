// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "gamelogs.h"

#include <QFutureWatcher>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class SwitchButton;

// The "Game logs" tab: Proton's, DXVK's and VKD3D's logs, Steam's own and CAIRN's
// services', with the errors coloured and, for Proton, the likely problems first.
class GameLogsPanel : public QWidget {
    Q_OBJECT
public:
    // What the page is for, shown behind the "?" in its header.
    static QString helpText();
    explicit GameLogsPanel(QWidget *parent = nullptr);
    void setScan(const slc::ScanResult *scan, const QList<slc::LogFile> &logs);
    // Shows the logs of one game only (0: all of them).
    void showApp(quint32 appid);

signals:
    void status(const QString &message);

private:
    void fillList();
    void open(int index);
    void showText();
    void reload();
    QString gameName(quint32 appid) const;

    const slc::ScanResult *m_scan = nullptr;
    QList<slc::LogFile> m_logs;
    quint32 m_only = 0;
    int m_current = -1;
    QByteArray m_text;
    bool m_cut = false;
    QFutureWatcher<QList<slc::LogFile>> m_finder;

    QLabel *m_onlyLabel = nullptr;
    QPushButton *m_showAll = nullptr;
    SwitchButton *m_everyGame = nullptr;
    QLabel *m_sessionNote = nullptr;
    void updateSessionNote();
    QTreeWidget *m_list = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_summary = nullptr;
    QLineEdit *m_search = nullptr;
    QComboBox *m_level = nullptr;
    QPushButton *m_whole = nullptr;
    QPushButton *m_folder = nullptr;
    QPushButton *m_trash = nullptr;
    QPlainTextEdit *m_view = nullptr;
};
