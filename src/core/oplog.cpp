#include "oplog.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>

namespace slc {

OpLog::OpLog() : m_connection(QStringLiteral("oplog-") + QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

OpLog::~OpLog()
{
    {
        QSqlDatabase db = QSqlDatabase::database(m_connection, false);
        if (db.isOpen())
            db.close();
    }
    if (QSqlDatabase::contains(m_connection))
        QSqlDatabase::removeDatabase(m_connection);
}

QString OpLog::defaultPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/steam-cartographer/operations.sqlite");
}

bool OpLog::open(const QString &path)
{
    m_path = path;
    QDir().mkpath(QFileInfo(path).path());
    QSqlDatabase db = QSqlDatabase::contains(m_connection) ? QSqlDatabase::database(m_connection, false)
                                                           : QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(path);
    if (!db.open()) {
        m_error = db.lastError().text();
        return false;
    }
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS operations ("
                               " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                               " at TEXT NOT NULL, action TEXT NOT NULL, appid INTEGER, app TEXT,"
                               " source TEXT, target TEXT, method TEXT, ok INTEGER NOT NULL,"
                               " message TEXT, bytes INTEGER)"))) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

bool OpLog::isOpen() const
{
    return QSqlDatabase::database(m_connection, false).isOpen();
}

bool OpLog::add(const Operation &op)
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

QList<Operation> OpLog::recent(int limit) const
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
