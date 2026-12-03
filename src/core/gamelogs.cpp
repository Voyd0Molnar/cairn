// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "gamelogs.h"

#include "telemetry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace slc {

namespace {

LogFile fileLog(LogFile::Kind kind, const QString &path, quint32 appid, const QString &title)
{
    const QFileInfo fi(path);
    LogFile l;
    l.kind = kind;
    l.path = path;
    l.appid = appid;
    l.title = title.isEmpty() ? fi.fileName() : title;
    l.modified = fi.lastModified();
    l.size = fi.size();
    return l;
}

void protonLogsIn(const QString &dir, QList<LogFile> &out)
{
    static const QRegularExpression name(QStringLiteral("^steam-(\\d+)\\.log$"));
    const QDir d(dir);
    for (const QString &f : d.entryList({QStringLiteral("steam-*.log")}, QDir::Files)) {
        const QRegularExpressionMatch m = name.match(f);
        if (m.hasMatch())
            out << fileLog(LogFile::Proton, d.filePath(f), m.captured(1).toUInt(), f);
    }
}

// DXVK writes <program>_d3d11.log (and _dxgi, _d3d9, …) next to the game's program;
// VKD3D-Proton writes to VKD3D_LOG_FILE, often named *vkd3d*.log.
void graphicsLogsIn(const QString &dir, quint32 appid, int depth, int &budget, QList<LogFile> &out)
{
    if (depth > 3 || budget <= 0)
        return;
    const QDir d(dir);
    static const QStringList patterns{QStringLiteral("*_d3d8.log"), QStringLiteral("*_d3d9.log"), QStringLiteral("*_d3d10core.log"),
                                      QStringLiteral("*_d3d11.log"), QStringLiteral("*_dxgi.log"), QStringLiteral("*_d3d12.log"),
                                      QStringLiteral("*vkd3d*.log")};
    for (const QString &f : d.entryList(patterns, QDir::Files))
        out << fileLog(LogFile::Graphics, d.filePath(f), appid, f);
    const QStringList subs = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    budget -= int(subs.size()) + 1;
    for (const QString &s : subs)
        graphicsLogsIn(d.filePath(s), appid, depth + 1, budget, out);
}

QString steamLogTitle(const QString &base)
{
    if (base == QLatin1String("compat_log"))
        return QCoreApplication::translate("slc", "Which Proton Steam picked (compat_log)");
    if (base == QLatin1String("content_log"))
        return QCoreApplication::translate("slc", "Downloads and updates (content_log)");
    if (base == QLatin1String("console-linux"))
        return QCoreApplication::translate("slc", "Steam's console (console-linux)");
    if (base == QLatin1String("gameprocess_log"))
        return QCoreApplication::translate("slc", "Games started and stopped (gameprocess_log)");
    if (base == QLatin1String("shader_log"))
        return QCoreApplication::translate("slc", "Shader pre-caching (shader_log)");
    if (base == QLatin1String("cloud_log"))
        return QCoreApplication::translate("slc", "Steam Cloud (cloud_log)");
    return base;
}

// The message of a Wine/DXVK line without its timestamp and thread prefix, so the same
// message from different threads counts once.
QByteArray message(const QByteArray &line)
{
    for (const char *tok : {"err:", "warn:", "fixme:"}) {
        const qsizetype i = line.indexOf(tok);
        if (i >= 0)
            return line.mid(i).trimmed();
    }
    return line.trimmed();
}

QString shortened(const QByteArray &m)
{
    QString s = QString::fromUtf8(m);
    static const QRegularExpression hex(QStringLiteral("0x[0-9a-fA-F]+"));
    s.replace(hex, QStringLiteral("0x…"));
    return s.left(200);
}

} // namespace

QString protonLogFolder() { return QFileInfo(frameLogFolder()).path() + QStringLiteral("/proton-logs"); }

QList<LogFile> findGameLogs(const ScanResult &scan, const QString &home)
{
    QList<LogFile> out;
    protonLogsIn(home, out);
    protonLogsIn(protonLogFolder(), out);
    for (const AppEntry &a : scan.apps) {
        if (a.status != AppStatus::Installed || a.kind != AppKind::Game)
            continue;
        for (const DataItem &d : a.items)
            if (d.kind == ItemKind::Install && d.leftover == Leftover::None && d.exists) {
                int budget = 4000; // folders looked at per game: deep asset trees are not where logs are
                graphicsLogsIn(d.path, a.appid, 0, budget, out);
            }
    }
    for (const SteamRoot &r : scan.roots) {
        const QDir logs(r.path + QStringLiteral("/logs"));
        for (const char *base : {"compat_log", "gameprocess_log", "content_log", "console-linux", "shader_log", "cloud_log"}) {
            const QString f = logs.filePath(QLatin1String(base) + QStringLiteral(".txt"));
            if (QFileInfo::exists(f))
                out << fileLog(LogFile::Steam, f, 0, steamLogTitle(QLatin1String(base)));
        }
    }
    const bool systemd = QFileInfo(QStringLiteral("/run/systemd/system")).isDir()
        && !QStandardPaths::findExecutable(QStringLiteral("journalctl")).isEmpty();
    for (const char *unit : {"cairn-watch", "cairn-monitor"}) {
        if (systemd) {
            LogFile l;
            l.kind = LogFile::Service;
            l.path = QStringLiteral("journal:") + QLatin1String(unit);
            l.title = QLatin1String(unit);
            out << l;
        } else {
            QString state = QString::fromLocal8Bit(qgetenv("XDG_STATE_HOME"));
            if (!state.startsWith(QLatin1Char('/')))
                state = home + QStringLiteral("/.local/state");
            const QString f = state + QLatin1Char('/') + QLatin1String(unit) + QStringLiteral(".log");
            if (QFileInfo::exists(f))
                out << fileLog(LogFile::Service, f, 0, QLatin1String(unit));
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const LogFile &a, const LogFile &b) {
        return a.kind != b.kind ? a.kind < b.kind : a.modified > b.modified;
    });
    return out;
}

LineLevel lineLevel(const QByteArray &line)
{
    if (line.contains(":err:") || line.startsWith("err:") || line.contains("Unhandled exception") || line.contains("Unhandled page fault"))
        return LineLevel::Error;
    if (line.contains(":warn:") || line.startsWith("warn:"))
        return LineLevel::Warning;
    if (line.contains(":fixme:") || line.startsWith("fixme:"))
        return LineLevel::Fixme;
    // Steam's own logs have no levels; their failures say so.
    const QByteArray low = line.toLower();
    if (low.contains("error") || low.contains("failed") || low.contains("failure"))
        return LineLevel::Warning;
    return LineLevel::Plain;
}

ProtonSummary summarizeProtonLog(const QByteArray &text)
{
    ProtonSummary s;
    static const QRegularExpression dll(QStringLiteral("import_dll (?:Library|Loading library) (\\S+)[^\\n]*not found"),
                                        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression gfx(QStringLiteral("vulkan|dxvk|vkd3d|VK_ERROR|d3d1[12]|dxgi"), QRegularExpression::CaseInsensitiveOption);
    QHash<QString, int> otherCount;
    QStringList otherOrder;
    auto addOnce = [](QStringList &l, const QString &v, int max) {
        if (!l.contains(v) && l.size() < max)
            l << v;
    };
    for (const QByteArray &line : text.split('\n')) {
        if (line.startsWith("Proton: ")) {
            s.proton = QString::fromUtf8(line.mid(8).trimmed().split(' ').last());
            continue;
        }
        if (line.startsWith("SteamGameId: ")) {
            s.appid = line.mid(13).trimmed().toUInt();
            continue;
        }
        const LineLevel lv = lineLevel(line);
        if (lv == LineLevel::Fixme) {
            ++s.fixmes;
            continue;
        }
        if (lv == LineLevel::Warning) {
            ++s.warnings;
            continue;
        }
        if (lv != LineLevel::Error)
            continue;
        ++s.errors;
        const QString str = QString::fromUtf8(line);
        const QRegularExpressionMatch m = dll.match(str);
        if (m.hasMatch()) {
            addOnce(s.missingDlls, m.captured(1).toLower(), 20);
            continue;
        }
        const QString msg = shortened(message(line));
        if (line.contains("Unhandled") || line.contains(":seh:") || line.contains("err:seh"))
            addOnce(s.crashes, msg, 10);
        else if (gfx.match(str).hasMatch())
            addOnce(s.graphics, msg, 10);
        else {
            if (!otherCount.contains(msg))
                otherOrder << msg;
            ++otherCount[msg];
        }
    }
    std::stable_sort(otherOrder.begin(), otherOrder.end(),
                     [&otherCount](const QString &a, const QString &b) { return otherCount[a] > otherCount[b]; });
    for (const QString &m : otherOrder.mid(0, 8))
        s.other << (otherCount[m] > 1 ? QStringLiteral("%1  ×%2").arg(m).arg(otherCount[m]) : m);
    return s;
}

QByteArray readLogTail(const LogFile &log, qint64 maxBytes, bool *cut)
{
    if (cut)
        *cut = false;
    if (log.path.startsWith(QLatin1String("journal:"))) {
        QProcess p;
        p.start(QStringLiteral("journalctl"), {QStringLiteral("--user"), QStringLiteral("-u"), log.path.mid(8), QStringLiteral("-n"),
                                                QStringLiteral("3000"), QStringLiteral("--no-pager"), QStringLiteral("-o"),
                                                QStringLiteral("short-iso")});
        if (!p.waitForFinished(10000)) {
            p.kill();
            return {};
        }
        return p.readAllStandardOutput();
    }
    QFile f(log.path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    if (f.size() > maxBytes) {
        f.seek(f.size() - maxBytes);
        QByteArray data = f.readAll();
        const qsizetype nl = data.indexOf('\n');
        if (cut)
            *cut = true;
        return nl >= 0 ? data.mid(nl + 1) : data;
    }
    return f.readAll();
}

QUrl steamRunUrl(quint32 appid)
{
    const quint64 id = appid >= 0x80000000u ? (quint64(appid) << 32) | 0x02000000u : quint64(appid);
    return QUrl(QStringLiteral("steam://rungameid/%1").arg(id));
}

LaunchPlan planCustomLaunch(const QString &program, bool recordFrames)
{
    LaunchPlan p;
    const QFileInfo fi(program);
    if (!fi.isFile())
        return p;
    p.workingDir = fi.absolutePath();
    if (recordFrames)
        p.env << QStringLiteral("CAIRN_FRAMES=1");
    const QString suffix = fi.suffix().toLower();
    if (suffix == QLatin1String("exe") || suffix == QLatin1String("msi") || suffix == QLatin1String("bat")) {
        const QString umu = QStandardPaths::findExecutable(QStringLiteral("umu-run"));
        const QString wine = QStandardPaths::findExecutable(QStringLiteral("wine"));
        if (!umu.isEmpty()) {
            p.program = umu;
            p.how = QStringLiteral("umu-run");
        } else if (!wine.isEmpty()) {
            p.program = wine;
            p.how = QStringLiteral("wine");
        } else {
            return p;
        }
        p.args << fi.absoluteFilePath();
        return p;
    }
    if (suffix == QLatin1String("sh") && !fi.isExecutable()) {
        p.program = QStringLiteral("/bin/sh");
        p.args << fi.absoluteFilePath();
        p.how = QStringLiteral("native");
        return p;
    }
    if (fi.isExecutable()) {
        p.program = fi.absoluteFilePath();
        p.how = QStringLiteral("native");
    }
    return p;
}

} // namespace slc
