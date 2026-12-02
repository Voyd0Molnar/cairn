#pragma once

#include <QList>
#include <QString>

namespace slc {

struct SteamRoot {
    QString path;        // as found (may be a symlink)
    QString canonical;   // symlinks resolved; used to drop duplicates
    QString flavour;     // "native", "flatpak", "snap", "custom"
};

// Known Steam client locations under `home`, plus `extra` paths given by the
// user. Only directories that look like a Steam root (have steamapps/) are kept.
QList<SteamRoot> locateSteamRoots(const QString &home, const QStringList &extra = {});

} // namespace slc
