// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "localdb.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>
#include <QVariant>

namespace slc {

LocalDb::LocalDb() : m_connection(QStringLiteral("localdb-") + QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

LocalDb::~LocalDb()
{
    {
        QSqlDatabase db = QSqlDatabase::database(m_connection, false);
        if (db.isOpen())
            db.close();
    }
    if (QSqlDatabase::contains(m_connection))
        QSqlDatabase::removeDatabase(m_connection);
}

QString LocalDb::defaultPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/cairn/cairn.sqlite");
}

bool LocalDb::open(const QString &path)
{
    m_path = path;
    QDir().mkpath(QFileInfo(path).path());
    QSqlDatabase db = QSqlDatabase::contains(m_connection) ? QSqlDatabase::database(m_connection, false)
                                                           : QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(path);
    // The GUI and the background service share this file.
    db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=5000"));
    if (!db.open()) {
        m_error = db.lastError().text();
        return false;
    }
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS operations ("
                               " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                               " at TEXT NOT NULL, action TEXT NOT NULL, appid INTEGER, app TEXT,"
                               " source TEXT, target TEXT, method TEXT, ok INTEGER NOT NULL,"
                               " message TEXT, bytes INTEGER)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS favourites ("
                                  " path TEXT PRIMARY KEY, appid INTEGER NOT NULL, added TEXT NOT NULL)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS protondb ("
                                  " appid INTEGER PRIMARY KEY, fetched TEXT NOT NULL, json BLOB NOT NULL)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS save_sources ("
                                  " key TEXT NOT NULL, path TEXT NOT NULL, label TEXT, origin TEXT,"
                                  " enabled INTEGER NOT NULL, PRIMARY KEY (key, path))"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS custom_games ("
                                  " key TEXT PRIMARY KEY, name TEXT NOT NULL, added TEXT NOT NULL)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS save_auto (key TEXT PRIMARY KEY)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS app_names ("
                                  " appid INTEGER PRIMARY KEY, name TEXT NOT NULL, fetched TEXT NOT NULL)"))
        || !q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS dismissed_problems ("
                                  " key TEXT PRIMARY KEY, dismissed TEXT NOT NULL)"))) {
        m_error = q.lastError().text();
        return false;
    }
    // 0.10: custom games remember their program. Fails harmlessly once the column is there.
    q.exec(QStringLiteral("ALTER TABLE custom_games ADD COLUMN program TEXT"));
    return true;
}

bool LocalDb::setFavourite(const QString &path, quint32 appid, bool on)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    if (on) {
        q.prepare(QStringLiteral("INSERT OR REPLACE INTO favourites (path, appid, added) VALUES (?, ?, ?)"));
        q.addBindValue(path);
        q.addBindValue(qint64(appid));
        q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    } else {
        q.prepare(QStringLiteral("DELETE FROM favourites WHERE path = ?"));
        q.addBindValue(path);
    }
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

QHash<QString, quint32> LocalDb::favourites() const
{
    QHash<QString, quint32> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT path, appid FROM favourites")))
        while (q.next())
            out.insert(q.value(0).toString(), quint32(q.value(1).toLongLong()));
    return out;
}

bool LocalDb::storeProtonDb(quint32 appid, const QByteArray &json, const QDateTime &fetched)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO protondb (appid, fetched, json) VALUES (?, ?, ?)"));
    q.addBindValue(qint64(appid));
    q.addBindValue(fetched.toString(Qt::ISODate));
    q.addBindValue(json);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

QPair<QByteArray, QDateTime> LocalDb::protonDb(quint32 appid) const
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return {};
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT json, fetched FROM protondb WHERE appid = ?"));
    q.addBindValue(qint64(appid));
    if (!q.exec() || !q.next())
        return {};
    return {q.value(0).toByteArray(), QDateTime::fromString(q.value(1).toString(), Qt::ISODate)};
}

bool LocalDb::isOpen() const
{
    return QSqlDatabase::database(m_connection, false).isOpen();
}

bool LocalDb::add(const Operation &op)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO operations (at, action, appid, app, source, target, method, ok, message, bytes)"
                             " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue((op.when.isValid() ? op.when : QDateTime::currentDateTime()).toString(Qt::ISODateWithMs));
    q.addBindValue(op.action);
    q.addBindValue(qint64(op.appid));
    q.addBindValue(op.app);
    q.addBindValue(op.source);
    q.addBindValue(op.target);
    q.addBindValue(op.method);
    q.addBindValue(op.ok ? 1 : 0);
    q.addBindValue(op.message);
    q.addBindValue(op.bytes);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

QList<Operation> LocalDb::recent(int limit) const
{
    QList<Operation> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT id, at, action, appid, app, source, target, method, ok, message, bytes"
                             " FROM operations ORDER BY id DESC LIMIT ?"));
    q.addBindValue(limit);
    if (!q.exec())
        return out;
    while (q.next()) {
        Operation o;
        o.id = q.value(0).toLongLong();
        o.when = QDateTime::fromString(q.value(1).toString(), Qt::ISODateWithMs);
        o.action = q.value(2).toString();
        o.appid = quint32(q.value(3).toLongLong());
        o.app = q.value(4).toString();
        o.source = q.value(5).toString();
        o.target = q.value(6).toString();
        o.method = q.value(7).toString();
        o.ok = q.value(8).toInt() != 0;
        o.message = q.value(9).toString();
        o.bytes = q.value(10).isNull() ? -1 : q.value(10).toLongLong();
        out.append(o);
    }
    return out;
}

} // namespace slc

namespace slc {

QList<LocalDb::SaveSourceSetting> LocalDb::saveSourceSettings(const QString &key) const
{
    QList<SaveSourceSetting> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT path, label, origin, enabled FROM save_sources WHERE key = ? ORDER BY path"));
    q.addBindValue(key);
    if (q.exec())
        while (q.next())
            out.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toInt() != 0});
    return out;
}

bool LocalDb::setSaveSource(const QString &key, const SaveSourceSetting &s)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO save_sources (key, path, label, origin, enabled) VALUES (?, ?, ?, ?, ?)"));
    q.addBindValue(key);
    q.addBindValue(s.path);
    q.addBindValue(s.label);
    q.addBindValue(s.origin);
    q.addBindValue(s.enabled ? 1 : 0);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

bool LocalDb::removeSaveSource(const QString &key, const QString &path)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM save_sources WHERE key = ? AND path = ?"));
    q.addBindValue(key);
    q.addBindValue(path);
    return q.exec();
}

QStringList LocalDb::autoBackupKeys() const
{
    QStringList out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT key FROM save_auto")))
        while (q.next())
            out << q.value(0).toString();
    return out;
}

bool LocalDb::setAutoBackup(const QString &key, bool on)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(on ? QStringLiteral("INSERT OR REPLACE INTO save_auto (key) VALUES (?)")
                 : QStringLiteral("DELETE FROM save_auto WHERE key = ?"));
    q.addBindValue(key);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

QList<LocalDb::CustomGame> LocalDb::customGames() const
{
    QList<CustomGame> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT key, name, program FROM custom_games ORDER BY name")))
        while (q.next())
            out.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toString()});
    return out;
}

QString LocalDb::addCustomGame(const QString &name, const QString &program)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return {};
    const QString key = QStringLiteral("custom-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO custom_games (key, name, added, program) VALUES (?, ?, ?, ?)"));
    q.addBindValue(key);
    q.addBindValue(name);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    q.addBindValue(program);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return {};
    }
    return key;
}

bool LocalDb::setCustomGameProgram(const QString &key, const QString &program)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE custom_games SET program = ? WHERE key = ?"));
    q.addBindValue(program);
    q.addBindValue(key);
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

bool LocalDb::removeCustomGame(const QString &key)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM custom_games WHERE key = ?"));
    q.addBindValue(key);
    if (!q.exec())
        return false;
    q.prepare(QStringLiteral("DELETE FROM save_sources WHERE key = ?"));
    q.addBindValue(key);
    return q.exec();
}

QHash<quint32, QString> LocalDb::appNames() const
{
    QHash<quint32, QString> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT appid, name FROM app_names")))
        while (q.next())
            out.insert(q.value(0).toUInt(), q.value(1).toString());
    return out;
}

QSet<QString> LocalDb::dismissedProblems() const
{
    QSet<QString> out;
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return out;
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT key FROM dismissed_problems")))
        while (q.next())
            out.insert(q.value(0).toString());
    return out;
}

bool LocalDb::dismissProblems(const QStringList &keys)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    db.transaction();
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO dismissed_problems (key, dismissed) VALUES (?, ?)"));
    const QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    for (const QString &k : keys) {
        q.addBindValue(k);
        q.addBindValue(now);
        if (!q.exec()) {
            m_error = q.lastError().text();
            db.rollback();
            return false;
        }
    }
    return db.commit();
}

bool LocalDb::clearDismissedProblems()
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("DELETE FROM dismissed_problems"))) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

bool LocalDb::storeAppName(quint32 appid, const QString &name)
{
    QSqlDatabase db = QSqlDatabase::database(m_connection, false);
    if (!db.isOpen())
        return false;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO app_names (appid, name, fetched) VALUES (?, ?, ?)"));
    q.addBindValue(qint64(appid));
    q.addBindValue(name);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!q.exec()) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

} // namespace slc
