#pragma once

#include <QDateTime>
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

// Every operation that writes to disk, kept in a small SQLite file so the user
// can see later what was done, when, and whether it worked.
class OpLog {
public:
    OpLog();
    ~OpLog();
    OpLog(const OpLog &) = delete;
    OpLog &operator=(const OpLog &) = delete;

    bool open(const QString &path = defaultPath());
    bool isOpen() const;
    QString error() const { return m_error; }
    QString path() const { return m_path; }

    bool add(const Operation &op);
    QList<Operation> recent(int limit = 500) const;

    static QString defaultPath();

private:
    QString m_connection;
    QString m_path;
    QString m_error;
};

} // namespace slc
