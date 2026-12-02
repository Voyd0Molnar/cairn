#include "mainwindow.h"
#include "report.h"

#include <QApplication>
#include <QCommandLineParser>

#include <cstdio>

#include <unistd.h>

int main(int argc, char *argv[])
{
    // Plain-text modes must not need a display.
    bool cli = false;
    for (int i = 1; i < argc; ++i) {
        const QByteArray a(argv[i]);
        if (a == "--report" || a == "--json" || a == "--help" || a == "-h" || a == "--version" || a == "-v")
            cli = true;
    }
    std::unique_ptr<QCoreApplication> app(cli ? new QCoreApplication(argc, argv) : new QApplication(argc, argv));
    QCoreApplication::setApplicationName(QStringLiteral("steam-cartographer"));
    QCoreApplication::setOrganizationName(QStringLiteral("steam-cartographer"));
    QCoreApplication::setApplicationVersion(QStringLiteral(SLC_VERSION));
    if (!cli)
        QGuiApplication::setDesktopFileName(QStringLiteral("io.github.re_v0.SteamLibraryCartographer"));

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
    p.addOptions({report, json, noSizes, root});
    p.process(*app);

    if (cli) {
        ScanOptions opt;
        opt.extraRoots = p.values(root);
        ScanResult r = scanSteam(opt);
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

    MainWindow w(p.values(root));
    w.show();
    return app->exec();
}
