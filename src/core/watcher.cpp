// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "watcher.h"

#include "manifest.h"
#include "restore.h"
#include "variants.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <csignal>
#include <cerrno>
#include <QSysInfo>
#include <QStandardPaths>

namespace slc {

QList<WatchGame> saveGamesFrom(const ScanResult &scan, const LocalDb &db)
{
    QList<WatchGame> out;
    for (const AppEntry &a : scan.apps) {
        if ((a.kind != AppKind::Game && a.kind != AppKind::Shortcut) || a.status == AppStatus::Unmanaged)
            continue;
        WatchGame w;
        w.game.key = steamSaveKey(a.appid);
        w.game.name = a.name;
        w.game.appid = a.appid;
        w.game.installDir = a.installDir;
        w.game.hasLinuxBuild = a.oslist.contains(QLatin1String("linux"));
        for (const DataItem &d : a.items) {
            if (d.kind == ItemKind::Prefix && d.exists && (w.game.prefix.isEmpty() || d.leftover == Leftover::None))
                w.game.prefix = d.path;
            if (d.kind == ItemKind::Install && d.leftover == Leftover::None)
                w.installPath = d.path;
        }
        // Uninstalled games are listed only if something of theirs is left to save.
        if (a.status != AppStatus::Installed && w.game.prefix.isEmpty())
            continue;
        out.append(w);
    }
    for (const LocalDb::CustomGame &c : db.customGames()) {
        WatchGame w;
        w.game.key = c.key;
        w.game.name = c.name;
        w.game.custom = true;
        w.program = c.program;
        out.append(w);
    }
    std::sort(out.begin(), out.end(), [](const WatchGame &a, const WatchGame &b) {
        return a.game.name.compare(b.game.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

QList<SaveSource> mergeSaveSources(const QList<SaveSource> &found, const QList<LocalDb::SaveSourceSetting> &settings)
{
    QList<SaveSource> out = found;
    for (const LocalDb::SaveSourceSetting &s : settings) {
        bool known = false;
        for (SaveSource &f : out)
            if (f.path == s.path) {
                f.enabled = s.enabled;
                known = true;
            }
        if (!known && s.origin == QLatin1String("manual"))
            out.append({s.path, s.label.isEmpty() ? s.path : s.label, s.origin, s.enabled});
    }
    return out;
}

QList<SaveSource> saveSourcesFor(const WatchGame &g, const QList<SteamRoot> &roots,
                                 const QList<LocalDb::SaveSourceSetting> &settings, const SaveManifest *manifest)
{
    SaveContext ctx;
    ctx.roots = roots;
    ctx.home = QDir::homePath();
    ctx.xdgData = QString::fromLocal8Bit(qgetenv("XDG_DATA_HOME"));
    ctx.xdgConfig = QString::fromLocal8Bit(qgetenv("XDG_CONFIG_HOME"));
    ctx.installPath = g.installPath;
    if (g.game.custom && !g.program.isEmpty()) {
        const QFileInfo fi(g.program);
        ctx.installPath = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    }
    ctx.manifest = manifest;
    // Games added by hand only get what the manifest knows; the rest the user picks.
    if (g.game.custom && !manifest)
        return mergeSaveSources({}, settings);
    return mergeSaveSources(discoverSaveSources(g.game, ctx), settings);
}

bool sharedFolder(const QString &dir)
{
    const QString d = QDir::cleanPath(dir);
    if (d == QLatin1String("/") || d == QDir::cleanPath(QDir::homePath()))
        return true;
    static const QStringList system{QStringLiteral("/usr"), QStringLiteral("/bin"), QStringLiteral("/sbin"), QStringLiteral("/lib"),
                                    QStringLiteral("/lib64"), QStringLiteral("/opt"), QStringLiteral("/etc"), QStringLiteral("/tmp")};
    if (system.contains(d))
        return true;
    for (const QString &p : QString::fromLocal8Bit(qgetenv("PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts))
        if (QDir::cleanPath(p) == d)
            return true;
    return false;
}

bool gameRunning(const WatchGame &g)
{
    if (!g.game.prefix.isEmpty() && checkPrefixUse(g.game.prefix).inUse())
        return true;
    if (!g.installPath.isEmpty() && checkPathUse(g.installPath).inUse())
        return true;
    if (!g.program.isEmpty()) {
        // A folder: anything running from inside it. A program: also by its name,
        // because launchers (Lutris, Heroic, Wine) often start it by a Windows path.
        // A folder many programs share (a PATH folder, home) says nothing about the game.
        const QFileInfo fi(g.program);
        const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
        if (!sharedFolder(dir) && checkPathUse(dir).inUse())
            return true;
        if (!fi.isDir() && !processesNamed(fi.fileName()).isEmpty())
            return true;
    }
    return false;
}

SaveWatcher::SaveWatcher(LocalDb *db, const SaveManifest *manifest) : m_db(db), m_manifest(manifest) {}

void SaveWatcher::setGames(const QList<WatchGame> &games, const QList<SteamRoot> &roots)
{
    m_games = games;
    m_roots = roots;
}

SaveWatcher::Event SaveWatcher::backUp(const WatchGame &g, const QString &store, int keepLast)
{
    Event e;
    e.game = g.game.name;
    const QList<SaveSource> src = saveSourcesFor(g, m_roots, m_db->saveSourceSettings(g.game.key), m_manifest);
    const SaveBackupResult r = backupSaves(g.game, src, store, QStringLiteral("auto"), QString(), true);
    e.ok = r.ok;
    e.skipped = r.skipped;
    e.backup = r.backup;
    e.error = r.error;
    if (r.ok && !r.skipped) {
        Operation op;
        op.action = QStringLiteral("save-backup");
        op.appid = g.game.appid;
        op.app = g.game.name;
        op.target = r.backup.dir;
        op.ok = true;
        op.method = r.backup.method;
        op.bytes = r.backup.bytes;
        op.message = QCoreApplication::translate("slc", "automatic, after the game closed");
        m_db->add(op);
        QString err;
        for (const SaveBackup &gone : pruneSaveBackups(store, g.game.key, keepLast, &err)) {
            Operation p;
            p.action = QStringLiteral("save-prune");
            p.app = g.game.name;
            p.source = gone.dir;
            p.ok = true;
            p.bytes = gone.bytes;
            m_db->add(p);
        }
    } else if (!r.ok) {
        Operation op;
        op.action = QStringLiteral("save-backup");
        op.app = g.game.name;
        op.ok = false;
        op.message = r.error;
        m_db->add(op);
    }
    return e;
}

QList<SaveWatcher::Event> SaveWatcher::tick(const QString &store, int keepLast)
{
    QList<Event> out;
    const QStringList autoKeys = m_db->autoBackupKeys();
    for (const WatchGame &g : m_games) {
        if (!autoKeys.contains(g.game.key))
            continue;
        if (gameRunning(g))
            m_running.insert(g.game.key);
        else if (m_running.remove(g.game.key))
            out << backUp(g, store, keepLast); // it ran at the last look and does not now
    }
    return out;
}

QList<SaveWatcher::Event> SaveWatcher::backUpChanged(const QString &store, int keepLast, bool onlyAuto)
{
    QList<Event> out;
    const QStringList autoKeys = m_db->autoBackupKeys();
    for (const WatchGame &g : m_games) {
        if (onlyAuto && !autoKeys.contains(g.game.key))
            continue;
        if (gameRunning(g))
            continue; // saves may be half-written
        const Event e = backUp(g, store, keepLast);
        if (e.ok && !e.skipped)
            out << e;
    }
    return out;
}

QList<RunningGame> runningGames(const QList<WatchGame> &games, const MetricSample &s, bool everyGame,
                                const QList<RunningGame> *steamGames)
{
    QList<RunningGame> out;
    if (everyGame) {
        out = steamGames ? *steamGames : runningSteamGames();
        for (const WatchGame &g : games)
            if (g.game.custom && !g.program.isEmpty() && gameRunning(g)) {
                RunningGame r;
                r.key = g.game.key;
                r.name = g.game.name;
                r.program = QFileInfo(g.program).fileName();
                r.sure = true; // the user named the program
                out << r;
            }
    }
    const RunningGame f = gameOfFrameLog(s);
    if (!f.key.isEmpty()) {
        bool covered = false;
        for (const RunningGame &g : std::as_const(out))
            covered = covered || g.key == f.key;
        if (!covered)
            out << f;
    }
    return out;
}

bool monitorEveryGame() { return QSettings().value(QStringLiteral("monitor/everyGame"), true).toBool(); }

QString watcherLockPath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    return dir + QStringLiteral("/cairn-watch.lock");
}

namespace {

// Whether a live process holds the lock, without taking it: taking it, even for a moment,
// could make a service that starts just then think another one runs and quit.
bool lockHeld(const QString &path)
{
    QLockFile lock(path);
    qint64 pid = 0;
    QString host, app;
    if (!lock.getLockInfo(&pid, &host, &app) || pid <= 0)
        return false;
    if (!host.isEmpty() && host != QSysInfo::machineHostName())
        return false;
    return ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
}

} // namespace

QString monitorLockPath() { return QFileInfo(watcherLockPath()).path() + QStringLiteral("/cairn-monitor.lock"); }

bool monitorServiceRunning() { return lockHeld(monitorLockPath()); }

bool serviceRunning() { return lockHeld(watcherLockPath()); }

} // namespace slc
