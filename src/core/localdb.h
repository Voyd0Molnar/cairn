#pragma once

#include <QDateTime>
#include <QHash>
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

// Cartographer's own small SQLite file: the log of every operation that wrote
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
