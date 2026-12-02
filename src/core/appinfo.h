#pragma once

#include <QHash>
#include <QSet>
#include <QString>

namespace slc {

struct AppInfo {
    QString name;
    QString type;        // "game", "tool", "config", "application", ... (lower case)
    QString installDir;  // folder name under steamapps/common
};

// Reads names and types from Steam's cache (appcache/appinfo.vdf, formats v27-v29)
// for the AppIDs in `wanted` (all apps when `wanted` is empty). Best effort: an unknown format gives an empty result
// and a message in `error`.
QHash<quint32, AppInfo> readAppInfo(const QString &path, const QSet<quint32> &wanted, QString *error = nullptr);
QHash<quint32, AppInfo> readAppInfo(const QByteArray &data, const QSet<quint32> &wanted, QString *error = nullptr);

} // namespace slc
