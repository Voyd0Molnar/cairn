// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "localdb.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QMap>

class QFileSystemModel;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTreeView;

// A window onto one Proton prefix that speaks Windows paths: drives from
// pfx/dosdevices, C:\users\steamuser\... in the address bar, quick links to the
// folders where games keep saves and settings. Changes are allowed only inside
// the prefix, deleting goes to the trash, and every change is logged.
class PrefixBrowser : public QDialog {
    Q_OBJECT
public:
    PrefixBrowser(const QString &prefixPath, quint32 appid, const QString &appName, slc::LocalDb *db,
                  QWidget *parent = nullptr);

    // "C:\users\steamuser" <-> /…/pfx/drive_c/users/steamuser
    QString toWindows(const QString &linuxPath) const;
    QString toLinux(const QString &windowsPath) const;

private:
    void readDrives();
    void go(const QString &linuxPath, bool remember = true);
    void goBack();
    void goUp();
    void addressEntered();
    void activated(const QModelIndex &index);
    void search();
    void searchDone();
    bool insidePrefix(const QString &path) const;
    QString currentPath() const { return m_current; }
    QStringList selectedPaths() const;
    void newFolder();
    void renameSelected();
    void trashSelected();
    void copyInto();
    void contextMenu(const QPoint &pos);
    void log(const QString &what, const QString &source, const QString &target, bool ok, const QString &message);
    void updateState();

    QString m_prefix;      // compatdata/<appid>
    QString m_pfx;         // .../pfx, resolved
    quint32 m_appid = 0;
    QString m_appName;
    slc::LocalDb *m_db = nullptr;
    QMap<QChar, QString> m_drives;   // 'C' -> resolved Linux folder
    QString m_current;
    QStringList m_history;

    QFileSystemModel *m_model = nullptr;
    QListWidget *m_places = nullptr;
    QTreeView *m_view = nullptr;
    QLineEdit *m_address = nullptr;
    QLineEdit *m_searchBox = nullptr;
    QListWidget *m_results = nullptr;
    QLabel *m_state = nullptr;
    QPushButton *m_back = nullptr;
    QPushButton *m_newFolder = nullptr;
    QPushButton *m_copyIn = nullptr;
    QFutureWatcher<QStringList> m_searchWatcher;
    std::shared_ptr<std::atomic_bool> m_searchCancel;
};
