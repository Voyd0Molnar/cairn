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

QString frameLogFolder()
{
    QString state = QString::fromLocal8Bit(qgetenv("XDG_STATE_HOME"));
    if (!state.startsWith(QLatin1Char('/')))
        state = QDir::homePath() + QStringLiteral("/.local/state");
    return state + QStringLiteral("/cairn/frames");
}

QString frameLaunchOption() { return QStringLiteral("CAIRN_FRAMES=1 %command%"); }

QString frameLayerManifest()
{
    QStringList dirs{QStringLiteral("/usr/share/vulkan/implicit_layer.d"), QStringLiteral("/usr/local/share/vulkan/implicit_layer.d"),
                     QStringLiteral("/etc/vulkan/implicit_layer.d")};
    QString data = QString::fromLocal8Bit(qgetenv("XDG_DATA_HOME"));
    if (!data.startsWith(QLatin1Char('/')))
        data = QDir::homePath() + QStringLiteral("/.local/share");
    dirs.prepend(data + QStringLiteral("/vulkan/implicit_layer.d"));
    for (const QString &d : std::as_const(dirs))
        if (QFileInfo::exists(d + QStringLiteral("/cairn_frames.json")))
            return d + QStringLiteral("/cairn_frames.json");
    return {};
}

namespace {

// Reads a CAIRN frame log: "# key=value" lines, a "frame_ms" header, one frame time per line.
bool readFrameLog(const QString &csvPath, Session &s, QList<double> &frames)
{
    s.file = csvPath;
    QFile f(csvPath);
    if (!f.open(QIODevice::ReadOnly)) {
        s.error = f.errorString();
        return false;
    }
    bool header = true, ours = false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (header) {
            if (line.startsWith("# cairn-frames")) {
                ours = true;
            } else if (line.startsWith("# ")) {
                const qsizetype eq = line.indexOf('=');
                const QByteArray k = line.mid(2, eq - 2), v = line.mid(eq + 1);
                if (k == "appid")
                    s.appid = v.toUInt();
                else if (k == "program")
                    s.program = QString::fromUtf8(v);
                else if (k == "tool")
                    s.tool = QString::fromUtf8(v);
                else if (k == "started")
                    s.started = QDateTime::fromString(QString::fromLatin1(v), Qt::ISODate);
            } else if (line == "frame_ms") {
                header = false;
            }
            continue;
        }
        bool ok = false;
        const double ms = line.toDouble(&ok);
        if (ok && ms > 0)
            frames << ms;
    }
    if (!ours || header) {
        s.error = QCoreApplication::translate("slc", "not a CAIRN frame log");
        return false;
    }
    if (!s.started.isValid())
        s.started = QFileInfo(csvPath).lastModified();
    return true;
}

} // namespace

Session parseFrameLog(const QString &csvPath)
{
    Session s;
    QList<double> frames;
    if (!readFrameLog(csvPath, s, frames))
        return s;
    s.samples = int(frames.size());
    if (frames.isEmpty()) {
        s.error = QCoreApplication::translate("slc", "the log has no frames");
        return s;
    }
    double sum = 0;
    for (double x : std::as_const(frames))
        sum += x;
    s.seconds = sum / 1000.0;
    s.stats.avgFrametimeMs = sum / frames.size();
    s.stats.avgFps = 1000.0 / s.stats.avgFrametimeMs;
    // Every frame is in the log, so the lows are exact: the average FPS of the slowest 1% / 0.1%.
    std::sort(frames.begin(), frames.end(), std::greater<double>());
    s.stats.medianFrametimeMs = frames[frames.size() / 2];
    auto lowFps = [&frames](double share) {
        const qsizetype n = qMax<qsizetype>(1, qsizetype(frames.size() * share));
        double t = 0;
        for (qsizetype i = 0; i < n; ++i)
            t += frames[i];
        return 1000.0 / (t / n);
    };
    s.stats.low1Fps = lowFps(0.01);
    s.stats.low01Fps = lowFps(0.001);
    return s;
}

QVector<QPointF> readFpsOverTime(const QString &csvPath, int maxPoints)
{
    QVector<QPointF> out;
    Session s;
    QList<double> frames;
    if (!readFrameLog(csvPath, s, frames) || frames.isEmpty())
        return out;
    double total = 0;
    for (double f : std::as_const(frames))
        total += f;
    // Stretches of equal time, a second at the least; frames count for the stretch they began in.
    const double width = qMax(1000.0, total / qMax(1, maxPoints));
    double t = 0, start = 0, time = 0;
    int count = 0;
    auto flush = [&] {
        if (count)
            out << QPointF(start / 1000.0, count * 1000.0 / time);
    };
    for (double f : std::as_const(frames)) {
        if (t - start >= width) {
            flush();
            start = t;
            time = 0;
            count = 0;
        }
        time += f;
        t += f;
        ++count;
    }
    flush();
    return out;
}

QVector<QPointF> readFrametimes(const QString &csvPath, int maxPoints)
{
    QVector<QPointF> out;
    Session s;
    QList<double> frames;
    if (!readFrameLog(csvPath, s, frames) || frames.isEmpty())
        return out;
    // A long session has hundreds of thousands of frames: one point per bucket, the slowest
    // frame in it, so stutters still show.
    const qsizetype per = qMax<qsizetype>(1, (frames.size() + maxPoints - 1) / qMax(1, maxPoints));
    double t = 0;
    for (qsizetype i = 0; i < frames.size(); i += per) {
        double worst = 0, start = t;
        for (qsizetype j = i; j < qMin(frames.size(), i + per); ++j) {
            worst = qMax(worst, frames[j]);
            t += frames[j] / 1000.0;
        }
        out << QPointF(start, worst);
    }
    return out;
}

QList<Session> readFrameLogs(const QString &folder, double minSeconds)
{
    QList<Session> out;
    QDirIterator it(folder, {QStringLiteral("*.csv")}, QDir::Files);
    while (it.hasNext()) {
        Session s = parseFrameLog(it.next());
        // Launchers and splash screens that showed a few frames are not sessions.
        if (s.error.isEmpty() && s.seconds < minSeconds)
            continue;
        out.append(s);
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
        if (s.appid) // Steam told the game its AppID, and the layer wrote it down
            continue;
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
