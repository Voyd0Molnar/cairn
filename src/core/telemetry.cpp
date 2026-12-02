// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "telemetry.h"

#include "vdf.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace slc {

namespace {

constexpr quint64 kSteamId64Base = 76561197960265728ull;

QString norm(QString s)
{
    s = s.toLower();
    if (s.endsWith(QLatin1String(".exe")))
        s.chop(4);
    QString out;
    for (const QChar c : s)
        if (c.isLetterOrNumber())
            out += c;
    return out;
}

QList<QByteArray> splitCsv(const QByteArray &line)
{
    QList<QByteArray> f = line.trimmed().split(',');
    for (QByteArray &x : f)
        x = x.trimmed();
    return f;
}

double percentile(QList<double> v, double p)
{
    if (v.isEmpty())
        return -1;
    std::sort(v.begin(), v.end());
    const double idx = p * (v.size() - 1);
    const qsizetype lo = qsizetype(std::floor(idx)), hi = qsizetype(std::ceil(idx));
    return v[lo] + (v[hi] - v[lo]) * (idx - lo);
}

} // namespace

QList<Playtime> readPlaytime(const QList<SteamRoot> &roots)
{
    QList<Playtime> out;
    for (const SteamRoot &root : roots) {
        QHash<QString, QString> personas;
        const vdf::ParseResult lu = vdf::parseTextFile(root.path + QStringLiteral("/config/loginusers.vdf"));
        if (lu.root)
            if (const vdf::Node *users = lu.root->child(QStringLiteral("users")))
                for (const vdf::Node &u : users->children) {
                    const quint64 id64 = u.key.toULongLong();
                    if (id64 > kSteamId64Base)
                        personas.insert(QString::number(id64 - kSteamId64Base), u.str(QStringLiteral("PersonaName")));
                }
        const QDir ud(root.path + QStringLiteral("/userdata"));
        for (const QString &id : ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString file = ud.filePath(id + QStringLiteral("/config/localconfig.vdf"));
            if (!QFileInfo::exists(file))
                continue;
            const vdf::ParseResult pr = vdf::parseTextFile(file);
            const vdf::Node *apps = pr.root ? pr.root->at({QStringLiteral("UserLocalConfigStore"), QStringLiteral("Software"),
                                                           QStringLiteral("Valve"), QStringLiteral("Steam"),
                                                           QStringLiteral("apps")})
                                            : nullptr;
            if (!apps)
                continue;
            const QDateTime mtime = QFileInfo(file).lastModified();
            for (const vdf::Node &a : apps->children) {
                const vdf::Node *pt = a.child(QStringLiteral("Playtime"));
                const vdf::Node *lp = a.child(QStringLiteral("LastPlayed"));
                if (!pt && !lp)
                    continue;
                Playtime p;
                p.appid = a.key.toUInt();
                p.minutes = pt ? pt->value.toLongLong() : 0;
                p.minutesTwoWeeks = a.str(QStringLiteral("Playtime2wks")).toLongLong();
                const qint64 last = lp ? lp->value.toLongLong() : 0;
                if (last > 0)
                    p.lastPlayed = QDateTime::fromSecsSinceEpoch(last);
                p.user = {id, personas.value(id)};
                p.source = file;
                p.sourceTime = mtime;
                out.append(p);
            }
        }
    }
    return out;
}

QList<LogSource> mangoHudLogFolders(const QString &home, const QStringList &extra)
{
    QList<LogSource> out;
    auto add = [&out](QString folder, const QString &origin) {
        folder = QDir::cleanPath(folder);
        for (const LogSource &s : out)
            if (s.folder == folder)
                return;
        out.append({folder, origin, QFileInfo(folder).isDir()});
    };
    const QString cfgHome = home == QDir::homePath() ? qEnvironmentVariable("XDG_CONFIG_HOME", home + QStringLiteral("/.config"))
                                                      : home + QStringLiteral("/.config");
    const QDir cfg(cfgHome + QStringLiteral("/MangoHud"));
    QStringList confs = cfg.entryList({QStringLiteral("*.conf")}, QDir::Files);
    confs.removeAll(QStringLiteral("MangoHud.conf"));
    confs.prepend(QStringLiteral("MangoHud.conf"));
    for (const QString &c : confs) {
        QFile f(cfg.filePath(c));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        for (const QByteArray &raw : f.readAll().split('\n')) {
            const QByteArray line = raw.trimmed();
            if (line.startsWith('#') || !line.startsWith("output_folder"))
                continue;
            const qsizetype eq = line.indexOf('=');
            if (eq < 0)
                continue;
            QString folder = QString::fromUtf8(line.mid(eq + 1)).trimmed();
            if (folder.startsWith(QLatin1Char('~')))
                folder = home + folder.mid(1);
            add(folder, QCoreApplication::translate("slc", "output_folder in %1").arg(f.fileName()));
        }
    }
    for (const QString &e : extra)
        add(e, QCoreApplication::translate("slc", "added by you"));
    return out;
}

Session parseMangoHudLog(const QString &csvPath)
{
    Session s;
    s.file = csvPath;
    const QString base = QFileInfo(csvPath).completeBaseName();
    static const QRegularExpression re(QStringLiteral("^(.*)_(\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2})$"));
    const QRegularExpressionMatch m = re.match(base);
    if (m.hasMatch()) {
        s.program = m.captured(1);
        s.started = QDateTime::fromString(m.captured(2), QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
    } else {
        s.program = base;
        s.started = QFileInfo(csvPath).birthTime().isValid() ? QFileInfo(csvPath).birthTime() : QFileInfo(csvPath).lastModified();
    }

    QFile f(csvPath);
    if (!f.open(QIODevice::ReadOnly)) {
        s.error = f.errorString();
        return s;
    }
    int ftCol = -1, fpsCol = -1, elCol = -1;
    bool inFrames = false;
    QList<double> frametimes, fps, elapsed;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (!inFrames) {
            if (line.startsWith("fps,") || line.contains(",frametime,") || line.startsWith("frametime,")) {
                const QList<QByteArray> h = splitCsv(line);
                ftCol = int(h.indexOf("frametime"));
                fpsCol = int(h.indexOf("fps"));
                elCol = int(h.indexOf("elapsed"));
                inFrames = ftCol >= 0;
            }
            continue;
        }
        const QList<QByteArray> v = splitCsv(line);
        if (v.size() <= ftCol)
            continue;
        bool ok = false;
        const double ft = v[ftCol].toDouble(&ok);
        if (!ok || ft <= 0)
            continue;
        frametimes << ft;
        if (fpsCol >= 0 && fpsCol < v.size())
            fps << v[fpsCol].toDouble();
        if (elCol >= 0 && elCol < v.size())
            elapsed << v[elCol].toDouble();
    }
    if (!inFrames) {
        s.error = QCoreApplication::translate("slc", "no frame metrics in this file");
        return s;
    }
    s.samples = int(frametimes.size());
    if (s.samples == 0) {
        s.error = QCoreApplication::translate("slc", "the log has no samples");
        return s;
    }
    double sum = 0;
    for (double x : frametimes)
        sum += x;
    s.stats.avgFrametimeMs = sum / frametimes.size();
    s.stats.medianFrametimeMs = percentile(frametimes, 0.5);
    s.stats.avgFps = 1000.0 / s.stats.avgFrametimeMs;
    // 1% low: the average FPS of the slowest 1% of samples.
    QList<double> sorted = frametimes;
    std::sort(sorted.begin(), sorted.end(), std::greater<double>());
    auto lowFps = [&sorted](double share) {
        const qsizetype n = qMax<qsizetype>(1, qsizetype(sorted.size() * share));
        double t = 0;
        for (qsizetype i = 0; i < n; ++i)
            t += sorted[i];
        return 1000.0 / (t / n);
    };
    s.stats.low1Fps = lowFps(0.01);
    s.stats.low01Fps = lowFps(0.001);
    // MangoHud writes "elapsed" in nanoseconds since the log started.
    if (elapsed.size() >= 2) {
        s.seconds = (elapsed.last() - elapsed.first()) / 1e9;
        s.sampleIntervalMs = int(std::lround(s.seconds * 1000.0 / (elapsed.size() - 1)));
        if (s.seconds <= 0 || s.seconds > 7 * 24 * 3600) { // not nanoseconds after all
            s.seconds = 0;
            s.sampleIntervalMs = 0;
        }
    }
    if (s.seconds <= 0)
        s.seconds = sum / 1000.0;

    // MangoHud's own summary is computed from every frame, not from samples.
    const QString summary = QFileInfo(csvPath).path() + QLatin1Char('/') + base + QStringLiteral("_summary.csv");
    QFile sf(summary);
    if (sf.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> h = splitCsv(sf.readLine());
        const QList<QByteArray> v = splitCsv(sf.readLine());
        auto val = [&](const char *name) {
            const qsizetype i = h.indexOf(QByteArray(name));
            bool ok = false;
            const double d = i >= 0 && i < v.size() ? v[i].toDouble(&ok) : -1;
            return ok ? d : -1.0;
        };
        const double avgFt = val("Average Frame Time");
        const double avgFps = val("Average FPS");
        const double low1 = val("1% Min FPS");
        const double low01 = val("0.1% Min FPS");
        if (avgFps > 0 || avgFt > 0) {
            s.summaryFile = summary;
            s.fromSummary = true;
            if (avgFt > 0)
                s.stats.avgFrametimeMs = avgFt;
            if (avgFps > 0)
                s.stats.avgFps = avgFps;
            if (low1 > 0)
                s.stats.low1Fps = low1;
            if (low01 > 0)
                s.stats.low01Fps = low01;
        }
    }
    return s;
}

QVector<QPointF> readFrametimes(const QString &csvPath)
{
    QVector<QPointF> out;
    QFile f(csvPath);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    int ftCol = -1, elCol = -1;
    bool inFrames = false;
    double t = 0, firstEl = -1;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (!inFrames) {
            if (line.startsWith("fps,") || line.contains(",frametime,") || line.startsWith("frametime,")) {
                const QList<QByteArray> h = splitCsv(line);
                ftCol = int(h.indexOf("frametime"));
                elCol = int(h.indexOf("elapsed"));
                inFrames = ftCol >= 0;
            }
            continue;
        }
        const QList<QByteArray> v = splitCsv(line);
        if (v.size() <= ftCol)
            continue;
        bool ok = false;
        const double ft = v[ftCol].toDouble(&ok);
        if (!ok || ft <= 0)
            continue;
        if (elCol >= 0 && elCol < v.size()) {
            const double el = v[elCol].toDouble();
            if (firstEl < 0)
                firstEl = el;
            t = (el - firstEl) / 1e9;
        } else {
            t += ft / 1000.0;
        }
        out << QPointF(t, ft);
    }
    return out;
}

QList<Session> readMangoHudLogs(const QList<LogSource> &folders)
{
    QList<Session> out;
    for (const LogSource &src : folders) {
        if (!src.exists)
            continue;
        QDirIterator it(src.folder, {QStringLiteral("*.csv")}, QDir::Files);
        while (it.hasNext()) {
            const QString f = it.next();
            if (f.endsWith(QLatin1String("_summary.csv")))
                continue;
            out.append(parseMangoHudLog(f));
        }
    }
    std::sort(out.begin(), out.end(), [](const Session &a, const Session &b) { return a.started > b.started; });
    return out;
}

void matchSessions(QList<Session> &sessions, const ScanResult &scan)
{
    if (sessions.isEmpty())
        return;
    QHash<QString, quint32> byName;
    for (const AppEntry &a : scan.apps) {
        if (a.status != AppStatus::Installed || a.kind != AppKind::Game)
            continue;
        byName.insert(norm(a.name), a.appid);
        byName.insert(norm(a.installDir), a.appid);
    }
    QSet<QString> unmatched;
    for (Session &s : sessions) {
        s.appid = byName.value(norm(s.program));
        if (!s.appid)
            unmatched.insert(norm(s.program));
    }
    if (unmatched.isEmpty())
        return;
    // Look for the program among each game's executables (a few levels deep).
    QHash<QString, quint32> byExe;
    for (const AppEntry &a : scan.apps) {
        if (a.status != AppStatus::Installed || a.kind != AppKind::Game)
            continue;
        for (const DataItem &d : a.items) {
            if (d.kind != ItemKind::Install || d.leftover != Leftover::None || !d.exists)
                continue;
            const int baseDepth = int(d.path.count(QLatin1Char('/')));
            QDirIterator it(d.path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                if (f.count(QLatin1Char('/')) - baseDepth > 4)
                    continue;
                const QString n = norm(it.fileName());
                if (unmatched.contains(n) && (it.fileName().endsWith(QLatin1String(".exe"), Qt::CaseInsensitive)
                                              || QFileInfo(f).isExecutable()))
                    byExe.insert(n, a.appid);
            }
        }
    }
    for (Session &s : sessions)
        if (!s.appid)
            s.appid = byExe.value(norm(s.program));
}

QString formatMinutes(qint64 minutes)
{
    if (minutes < 60)
        return QCoreApplication::translate("slc", "%1 min").arg(minutes);
    return QCoreApplication::translate("slc", "%1 h").arg(QString::number(minutes / 60.0, 'f', minutes < 600 ? 1 : 0));
}

} // namespace slc
