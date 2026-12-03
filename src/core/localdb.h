// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QPair>
#include <QList>
#include <QString>

namespace slc {

struct Operation {
    qint64 id = 0;
    QDateTime when;
    QString action;      // "create-restore-point", "restore", "delete-restore-point"
    quint32 appid = 0;
    QString app;
    QString source;
    QString target;
    QString method;
    bool ok = false;
    QString message;
    qint64 bytes = -1;
};

// CAIRN's own small SQLite file: the log of every operation that wrote
// to disk, favourite prefixes, and cached ProtonDB summaries.
class LocalDb {
public:
    LocalDb();
    ~LocalDb();
    LocalDb(const LocalDb &) = delete;
    LocalDb &operator=(const LocalDb &) = delete;

    bool open(const QString &path = defaultPath());
    bool isOpen() const;
    QString error() const { return m_error; }
    QString path() const { return m_path; }

    bool add(const Operation &op);
    QList<Operation> recent(int limit = 500) const;

    // Favourite prefixes, by path (an app may have more than one prefix).
    bool setFavourite(const QString &prefixPath, quint32 appid, bool on);
    QHash<QString, quint32> favourites() const;

    // Save backups: per game, folders the user added and on/off choices for found ones.
    struct SaveSourceSetting {
        QString path;
        QString label;
        QString origin;     // "manual" for added folders, otherwise what discovery called it
        bool enabled = true;
    };
    QList<SaveSourceSetting> saveSourceSettings(const QString &key) const;
    bool setSaveSource(const QString &key, const SaveSourceSetting &s);
    bool removeSaveSource(const QString &key, const QString &path);

    // Games whose saves are backed up by themselves when the game closes.
    QStringList autoBackupKeys() const;
    bool setAutoBackup(const QString &key, bool on);

    // Games added by hand (not in Steam at all).
    struct CustomGame {
        QString key;
        QString name;
        QString program;   // its program or folder, to tell when it runs; may be empty
    };
    QList<CustomGame> customGames() const;
    QString addCustomGame(const QString &name, const QString &program = {});   // returns its key
    bool setCustomGameProgram(const QString &key, const QString &program);
    bool removeCustomGame(const QString &key);

    // Names of apps Steam's own files no longer name, looked up on Steam's store when asked.
    // An empty name: the store does not know the app either (removed from Steam).
    QHash<quint32, QString> appNames() const;
    bool storeAppName(quint32 appid, const QString &name);

    // Problems the user dismissed from the Problems list, by problemKey().
    QSet<QString> dismissedProblems() const;
    bool dismissProblems(const QStringList &keys);
    bool clearDismissedProblems();

    bool storeProtonDb(quint32 appid, const QByteArray &json, const QDateTime &fetched);
    // Raw JSON and fetch time; empty json if never fetched.
    QPair<QByteArray, QDateTime> protonDb(quint32 appid) const;

    static QString defaultPath();

private:
    QString m_connection;
    QString m_path;
    QString m_error;
};

} // namespace slc
