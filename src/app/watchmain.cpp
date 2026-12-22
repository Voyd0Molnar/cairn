// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "watchmain.h"

#include "launchopts.h"
#include "localdb.h"
#include "manifest.h"
#include "scanner.h"
#include "sizes.h"
#include "sysmetrics.h"
#include "telemetry.h"
#include "watcher.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QLockFile>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>
#include <memory>

using namespace slc;

namespace {

void say(const QString &s)
{
    // The journal (or the OpenRC log) adds the time itself.
    std::printf("%s\n", qPrintable(s));
    std::fflush(stdout);
}

void notify(const QString &title, const QString &body, const QString &setting = QStringLiteral("saves/notify"))
{
    if (!QSettings().value(setting, true).toBool())
        return;
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (!tool.isEmpty())
        QProcess::startDetached(tool, {QStringLiteral("--app-name=CAIRN"), QStringLiteral("--icon=io.github.re_v0.Cairn"),
                                       QStringLiteral("--expire-time=6000"), title, body});
}

// A game just played clearly worse than its earlier runs: say so once per run.
void checkSlowdowns(const QHash<quint32, QString> &names)
{
    static QSet<QString> told;
    const QDateTime now = QDateTime::currentDateTime();
    for (const Slowdown &d : slowdowns(readGameSessions(frameLogFolder(), metricsLogFolder()))) {
        const QDateTime end = d.run.started.addSecs(qint64(d.run.seconds));
        if (end.secsTo(now) > 5 * 60 || told.contains(d.run.file))
            continue;
        told.insert(d.run.file);
        const QString name = names.value(d.appid, QStringLiteral("AppID %1").arg(d.appid));
        const QString text = slowdownText(d);
        say(QStringLiteral("%1 ran slower than before: %2").arg(name, text));
        notify(QCoreApplication::translate("Watch", "%1 ran slower than before").arg(name), text,
               QStringLiteral("telemetry/notifySlowdown"));
    }
}

struct Watch {
    QStringList extraRoots;
    LocalDb db;
    std::shared_ptr<SaveManifest> manifest;
    QDateTime manifestTime;
    std::unique_ptr<SaveWatcher> watcher;
    int games = 0;

    void loadManifest()
    {
        const QFileInfo fi(SaveManifest::defaultPath());
        if (!fi.exists() || fi.lastModified() == manifestTime)
            return;
        auto m = std::make_shared<SaveManifest>();
        QString err;
        if (m->load(fi.filePath(), &err)) {
            manifest = m;
            manifestTime = fi.lastModified();
            say(QStringLiteral("Save locations known for %1 games.").arg(m->size()));
        } else {
            say(QStringLiteral("Cannot read %1: %2").arg(fi.filePath(), err));
        }
    }

    void rescan()
    {
        loadManifest();
        ScanOptions opt;
        opt.extraRoots = extraRoots;
        const ScanResult r = scanSteam(opt);
        // A new watcher would forget which games were running: keep it, give it the new list.
        if (!watcher)
            watcher = std::make_unique<SaveWatcher>(&db, manifest.get());
        else if (watcher->manifest() != manifest.get())
            watcher->setManifest(manifest.get());
        const QList<WatchGame> list = saveGamesFrom(r, db);
        watcher->setGames(list, r.roots);
        games = int(list.size());
    }

    static QString store()
    {
        return QSettings().value(QStringLiteral("saves/store"), defaultSaveStore()).toString();
    }

    void report(const QList<SaveWatcher::Event> &events)
    {
        for (const SaveWatcher::Event &e : events) {
            if (!e.ok) {
                say(QStringLiteral("%1: backup failed: %2").arg(e.game, e.error));
                notify(QCoreApplication::translate("Watch", "Save backup failed"),
                       QStringLiteral("%1: %2").arg(e.game, e.error));
            } else if (e.skipped) {
                say(QStringLiteral("%1: closed, saves unchanged").arg(e.game));
            } else {
                say(QStringLiteral("%1: closed, saves backed up to %2 (%3 files, %4)")
                        .arg(e.game, e.backup.dir, QString::number(e.backup.files), formatBytes(e.backup.bytes)));
                notify(QCoreApplication::translate("Watch", "Saves backed up"),
                       QCoreApplication::translate("Watch", "%1: %2").arg(e.game, formatBytes(e.backup.bytes)));
            }
        }
    }

    void tick()
    {
        QSettings s;
        s.sync(); // the window may have changed the options
        const int keep = s.value(QStringLiteral("saves/keep"), 0).toInt();
        report(watcher->tick(store(), keep));
        // Launch options chosen while Steam ran.
        for (const PendingResult &p : applyPendingOptions(pendingOptionsFile(), defaultConfigBackupDir())) {
            const QString game = p.entry.name.isEmpty() ? QStringLiteral("AppID %1").arg(p.entry.appid) : p.entry.name;
            say(p.ok ? QStringLiteral("%1: launch options saved: %2").arg(game, p.entry.options)
                     : QStringLiteral("%1: launch options not saved: %2").arg(game, p.error));
            notify(p.ok ? QCoreApplication::translate("Watch", "Launch options saved")
                        : QCoreApplication::translate("Watch", "Launch options not saved"),
                   p.ok ? game : QStringLiteral("%1: %2").arg(game, p.error));
        }
        const int hours = s.value(QStringLiteral("saves/everyHours"), 0).toInt();
        if (hours > 0) {
            const QDateTime last = s.value(QStringLiteral("saves/lastEvery")).toDateTime();
            if (!last.isValid() || last.secsTo(QDateTime::currentDateTime()) >= hours * 3600) {
                s.setValue(QStringLiteral("saves/lastEvery"), QDateTime::currentDateTime());
                const QList<SaveWatcher::Event> done = watcher->backUpChanged(store(), keep, false);
                say(QStringLiteral("Every %1 h: %2 game(s) had changed saves and were backed up.").arg(hours).arg(done.size()));
            }
        }
    }
};

} // namespace

int runWatch(const QStringList &extraRoots)
{
    QLockFile lock(watcherLockPath());
    lock.setStaleLockTime(0); // only a live process holds it
    if (!lock.tryLock(5000)) {
        say(QStringLiteral("Another CAIRN watcher is already running (%1).").arg(watcherLockPath()));
        return 0;
    }
    auto w = std::make_shared<Watch>();
    w->extraRoots = extraRoots;
    if (!w->db.open()) {
        say(QStringLiteral("Cannot open the database: %1").arg(w->db.error()));
        return 1;
    }
    w->rescan();
    say(QStringLiteral("Watching %1 games, %2 with automatic backups.").arg(w->games).arg(w->db.autoBackupKeys().size()));

    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, [w] { w->tick(); });
    // CAIRN_WATCH_SECONDS: a shorter look interval, for testing.
    const int every = qBound(1, qEnvironmentVariableIntValue("CAIRN_WATCH_SECONDS"), 3600);
    tick.start((qEnvironmentVariableIsSet("CAIRN_WATCH_SECONDS") ? every : 60) * 1000);
    QTimer rescan; // games get installed and removed; custom games get added in the window
    QObject::connect(&rescan, &QTimer::timeout, [w] { w->rescan(); });
    rescan.start(10 * 60 * 1000);
    w->tick();
    return QCoreApplication::exec();
}

int runMonitor()
{
    QLockFile lock(monitorLockPath());
    lock.setStaleLockTime(0); // only a live process holds it
    if (!lock.tryLock(5000)) {
        say(QStringLiteral("Another CAIRN game monitor is already running (%1).").arg(monitorLockPath()));
        return 0;
    }
    LocalDb db;
    if (!db.open()) {
        say(QStringLiteral("Cannot open the database: %1").arg(db.error()));
        return 1;
    }
    // Games added by hand, with their programs; they change rarely, so a look a minute is plenty.
    auto custom = std::make_shared<QList<WatchGame>>();
    auto loadCustom = [&db, custom] {
        custom->clear();
        for (const LocalDb::CustomGame &c : db.customGames()) {
            WatchGame w;
            w.game.key = c.key;
            w.game.name = c.name;
            w.game.custom = true;
            w.program = c.program;
            *custom << w;
        }
    };
    loadCustom();
    // Names for the journal and the logs: Steam's own, refreshed now and then (games get installed).
    auto names = std::make_shared<QHash<quint32, QString>>();
    auto loadNames = [names] {
        const ScanResult r = scanSteam(ScanOptions{});
        names->clear();
        for (auto it = r.appNames.constBegin(); it != r.appNames.constEnd(); ++it)
            names->insert(it.key(), it.value());
        for (const AppEntry &a : r.apps)
            if (!a.name.isEmpty())
                names->insert(a.appid, a.name);
    };
    loadNames();
    say(QStringLiteral("Monitoring games: every game you start%1 gets a metrics log in %2.")
            .arg(monitorEveryGame() ? QString() : QStringLiteral(" with recorded frame times"), metricsLogFolder()));

    // Every game that runs gets a metrics log (CPU, GPU, and FPS when its frames are recorded).
    auto sampler = std::make_shared<SystemSampler>(frameLogFolder());
    auto monitor = std::make_shared<GameMonitor>();
    auto steam = std::make_shared<QList<RunningGame>>();
    auto ticks = std::make_shared<int>(0);
    QTimer metrics, look, reload;
    QObject::connect(&metrics, &QTimer::timeout, [custom, sampler, monitor, steam, ticks, names, &metrics] {
        const bool every = monitorEveryGame();
        if (every && ++*ticks % 5 == 0) // /proc is looked through every 5 s; samples every second
            *steam = runningSteamGames();
        const MetricSample s = sampler->sample();
        QList<RunningGame> running = runningGames(*custom, s, every, steam.get());
        for (RunningGame &g : running)
            if (g.name.isEmpty() && g.appid)
                g.name = names->value(g.appid);
        const QStringList before = monitor->recordingNames();
        monitor->feed(s, running);
        const QStringList after = monitor->recordingNames();
        for (const QString &n : after)
            if (!before.contains(n))
                say(QStringLiteral("%1 started; recording its metrics.").arg(n));
        bool ended = false;
        for (const QString &n : before)
            if (!after.contains(n)) {
                say(QStringLiteral("%1 ended; its metrics log is closed.").arg(n));
                ended = true;
            }
        if (ended) // the frame layer writes its last lines when the game exits: look a little later
            QTimer::singleShot(10 * 1000, [names] { checkSlowdowns(*names); });
        if (running.isEmpty())
            metrics.stop();
    });
    QObject::connect(&look, &QTimer::timeout, [custom, sampler, steam, ticks, &metrics] {
        if (metrics.isActive())
            return;
        QSettings().sync(); // the window may have changed the options
        const bool every = monitorEveryGame();
        *steam = every ? runningSteamGames() : QList<RunningGame>();
        bool customRuns = false;
        if (every)
            for (const WatchGame &g : std::as_const(*custom))
                customRuns = customRuns || (!g.program.isEmpty() && gameRunning(g));
        if (!steam->isEmpty() || customRuns || !sampler->liveFrameLog().isEmpty()) {
            *ticks = 0;
            metrics.start(1000);
        }
    });
    look.start(5000);
    auto minutes = std::make_shared<int>(0);
    QObject::connect(&reload, &QTimer::timeout, [loadCustom, loadNames, minutes] {
        loadCustom();
        if (++*minutes % 10 == 0)
            loadNames();
    });
    reload.start(60 * 1000);

    // Old runs go after the days the user chose to keep them (Telemetry → Games); looked at hourly.
    auto prune = [&metrics] {
        if (metrics.isActive())
            return; // not while a game is being recorded
        QSettings().sync();
        qint64 freed = 0;
        if (const int n = pruneRecordings(frameLogFolder(), metricsLogFolder(), recordingKeepDays(), QDateTime::currentDateTime(), &freed))
            say(QStringLiteral("Deleted %1 recorded log(s) older than %2 days (%3).")
                    .arg(n).arg(recordingKeepDays()).arg(formatBytes(freed)));
    };
    prune();
    QTimer hourly;
    QObject::connect(&hourly, &QTimer::timeout, prune);
    hourly.start(60 * 60 * 1000);
    return QCoreApplication::exec();
}

int listSaves(const QStringList &extraRoots, const QString &manifestPath)
{
    LocalDb db;
    if (!db.open()) {
        std::fprintf(stderr, "Cannot open the database: %s\n", qPrintable(db.error()));
        return 1;
    }
    std::shared_ptr<SaveManifest> manifest;
    const QString mp = manifestPath.isEmpty() ? SaveManifest::defaultPath() : manifestPath;
    if (QFileInfo::exists(mp)) {
        manifest = std::make_shared<SaveManifest>();
        QString err;
        if (!manifest->load(mp, &err)) {
            std::fprintf(stderr, "Cannot read %s: %s\n", qPrintable(mp), qPrintable(err));
            manifest.reset();
        }
    }
    ScanOptions opt;
    opt.extraRoots = extraRoots;
    const ScanResult r = scanSteam(opt);
    const QStringList autoKeys = db.autoBackupKeys();
    int with = 0, exact = 0;
    const QList<WatchGame> games = saveGamesFrom(r, db);
    for (const WatchGame &g : games) {
        const QList<SaveSource> src = saveSourcesFor(g, r.roots, db.saveSourceSettings(g.game.key), manifest.get());
        bool any = false, known = false;
        for (const SaveSource &s : src) {
            any = any || s.enabled;
            known = known || s.origin == QLatin1String("manifest");
        }
        with += any;
        exact += known;
        std::printf("%s%s  [%s]\n", qPrintable(g.game.name), autoKeys.contains(g.game.key) ? "  (auto)" : "",
                    qPrintable(g.game.key));
        for (const SaveSource &s : src)
            std::printf("    %s %-11s %s\n", s.enabled ? "[x]" : "[ ]", qPrintable(s.origin), qPrintable(s.label));
    }
    std::printf("\n%d games, %d with save folders switched on, %d known to the manifest%s.\n", int(games.size()), with,
                exact, manifest ? "" : " (not downloaded)");
    return 0;
}
