// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "mainwindow.h"
#include "theme.h"
#include "report.h"
#include "restore.h"
#include "localdb.h"
#include "service.h"
#include "watchmain.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

#include <cstdio>

#include <unistd.h>

int main(int argc, char *argv[])
{
    // Plain-text modes must not need a display.
    bool cli = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray a(argv[i]);
        if (a == "--report" || a == "--json" || a == "--help" || a == "-h" || a == "--version" || a == "-v"
            || a == "--list-restore-points" || a.startsWith("--create-restore-point") || a == "--watch" || a == "--monitor"
            || a == "--list-saves")
            cli = true;
    }
    std::unique_ptr<QCoreApplication> app(cli ? new QCoreApplication(argc, argv) : new QApplication(argc, argv));
    QCoreApplication::setApplicationName(QStringLiteral("cairn"));
    QCoreApplication::setOrganizationName(QStringLiteral("cairn"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SLC_VERSION));
    if (!cli)
        QGuiApplication::setDesktopFileName(QStringLiteral("io.github.re_v0.Cairn"));

    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("Maps Steam libraries, game files, Proton prefixes and shader "
                                               "caches across disks. Reads only; changes nothing."));
    p.addHelpOption();
    p.addVersionOption();
    const QCommandLineOption report(QStringLiteral("report"), QStringLiteral("Print a text report and exit."));
    const QCommandLineOption json(QStringLiteral("json"), QStringLiteral("Print a JSON report and exit."));
    const QCommandLineOption noSizes(QStringLiteral("no-sizes"),
                                     QStringLiteral("With --report/--json: skip measuring folder sizes."));
    const QCommandLineOption root(QStringLiteral("steam-root"),
                                  QStringLiteral("Also scan this Steam installation (repeatable)."),
                                  QStringLiteral("path"));
    const QCommandLineOption listPoints(QStringLiteral("list-restore-points"),
                                        QStringLiteral("List saved prefix restore points and exit."));
    const QCommandLineOption createPoint(QStringLiteral("create-restore-point"),
                                         QStringLiteral("Save the Proton prefix of this AppID and exit."),
                                         QStringLiteral("appid"));
    const QCommandLineOption label(QStringLiteral("label"), QStringLiteral("Label for --create-restore-point."),
                                   QStringLiteral("text"));
    const QCommandLineOption watch(QStringLiteral("watch"),
                                   QStringLiteral("Run without a window: back up saves of games with automatic backups "
                                                  "when they close. For the cairn-watch user service."));
    const QCommandLineOption monitorOpt(QStringLiteral("monitor"),
                                        QStringLiteral("Run without a window: record every game run (time, CPU, GPU, FPS) "
                                                       "for Telemetry. For the cairn-monitor user service."));
    const QCommandLineOption listSavesOpt(QStringLiteral("list-saves"),
                                          QStringLiteral("List games and the save folders CAIRN would back up, and exit."));
    const QCommandLineOption manifestOpt(QStringLiteral("save-manifest"),
                                         QStringLiteral("With --list-saves: use this Ludusavi manifest file."),
                                         QStringLiteral("file"));
    p.addOptions({report, json, noSizes, root, listPoints, createPoint, label, watch, monitorOpt, listSavesOpt, manifestOpt});
    p.process(*app);

    // Language: the saved choice, or the desktop's. English, and any language CAIRN has no
    // file for, gets the English file: it holds only the plural forms ("1 game", "2 games").
    {
        const QString lang = QSettings().value(QStringLiteral("ui/language")).toString();
        const QLocale locale = lang.isEmpty() ? QLocale::system() : QLocale(lang);
        auto *own = new QTranslator(app.get());
        if (own->load(locale, QStringLiteral("cairn"), QStringLiteral("_"), QStringLiteral(":/i18n"))
            || own->load(QStringLiteral(":/i18n/cairn_en")))
            QCoreApplication::installTranslator(own);
        auto *qt = new QTranslator(app.get()); // Qt's own dialogs: OK, Cancel, file pickers
        if (qt->load(locale, QStringLiteral("qtbase"), QStringLiteral("_"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
            QCoreApplication::installTranslator(qt);
    }
    // Before 0.17.3 "frame times of every game" was a session variable (environment.d),
    // which only some desktop sessions pass on; the frame layer reads a file now.
    service::migrateFramesSetting();
    if (p.isSet(watch))
        return runWatch(p.values(root));
    if (p.isSet(monitorOpt))
        return runMonitor();
    if (p.isSet(listSavesOpt))
        return listSaves(p.values(root), p.value(manifestOpt));

    if (cli) {
        ScanOptions opt;
        opt.extraRoots = p.values(root);
        ScanResult r = scanSteam(opt);
        QStringList stores{defaultUserStore()};
        for (const Library &l : r.libraries)
            if (l.available)
                stores << l.path + QStringLiteral("/.cairn/restore-points");

        if (p.isSet(listPoints)) {
            for (const RestorePoint &pt : listRestorePoints(stores))
                std::printf("%s  %-30s %10u  %-14s %-12s %10s  %s%s\n",
                            qPrintable(pt.created.toString(QStringLiteral("yyyy-MM-dd HH:mm"))),
                            qPrintable(pt.appName.left(30)), pt.appid, qPrintable(pt.kind), qPrintable(pt.method),
                            qPrintable(formatBytes(pt.bytes)), qPrintable(pt.dir),
                            pt.label.isEmpty() ? "" : qPrintable(QStringLiteral("  [") + pt.label + QLatin1Char(']')));
            return 0;
        }
        if (p.isSet(createPoint)) {
            bool ok = false;
            const quint32 appid = p.value(createPoint).toUInt(&ok);
            const AppEntry *app = nullptr;
            const DataItem *prefix = nullptr;
            for (const AppEntry &a : r.apps)
                if (ok && a.appid == appid && a.status != AppStatus::Unmanaged)
                    for (const DataItem &d : a.items)
                        if (d.kind == ItemKind::Prefix && (!prefix || d.leftover == Leftover::None)) {
                            app = &a;
                            prefix = &d;
                        }
            if (!prefix) {
                std::fprintf(stderr, "No Proton prefix found for AppID %s.\n", qPrintable(p.value(createPoint)));
                return 1;
            }
            const MountTable mounts = MountTable::fromSystem();
            const StoreChoice where = storeFor(prefix->path, r.libraries[prefix->library].path, mounts);
            const CreateResult cr = createRestorePoint(prefix->path, appid, app->name, p.value(label),
                                                       QStringLiteral("manual"), where.store);
            LocalDb log;
            if (log.open()) {
                Operation op;
                op.action = QStringLiteral("create-restore-point");
                op.appid = appid;
                op.app = app->name;
                op.source = prefix->path;
                op.target = cr.ok ? cr.point.dir : where.store;
                op.method = cr.point.method;
                op.ok = cr.ok;
                op.message = cr.ok ? p.value(label) : cr.error;
                op.bytes = cr.ok ? cr.point.bytes : -1;
                log.add(op);
            }
            if (!cr.ok) {
                std::fprintf(stderr, "Failed: %s\n", qPrintable(cr.error));
                return 1;
            }
            std::printf("Saved %s (%lld files, %s, %s)\n", qPrintable(cr.point.dir), qint64(cr.point.files),
                        qPrintable(formatBytes(cr.point.bytes)), qPrintable(cr.point.method));
            return 0;
        }
        const bool tty = isatty(STDERR_FILENO);
        if (!p.isSet(noSizes))
            measureSizes(r, nullptr, [tty](int done, int total, const QString &) {
                if (!tty)
                    return;
                if (done < total)
                    std::fprintf(stderr, "\rMeasuring %d/%d", done + 1, total);
                else
                    std::fprintf(stderr, "\r%*s\r", 24, "");
            });
        const QByteArray out = p.isSet(json) ? jsonReport(r) : textReport(r).toUtf8();
        std::fwrite(out.constData(), 1, size_t(out.size()), stdout);
        return 0;
    }

    Theme::init();
    MainWindow w(p.values(root));
    w.show();
    return app->exec();
}
