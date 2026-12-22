// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "proton.h"

#include "appinfo.h"
#include "vdf.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace slc {

namespace {

constexpr quint32 kSteamPlayManifests = 891390;

QString vdfQuote(const QString &s)
{
    QString e = s;
    e.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    e.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + e + QLatin1Char('"');
}

// Tabs (or spaces) before the line that holds `pos`.
QByteArray indentAt(const QByteArray &t, qsizetype pos)
{
    qsizetype lineStart = t.lastIndexOf('\n', pos - 1) + 1;
    qsizetype i = lineStart;
    while (i < t.size() && (t[i] == '\t' || t[i] == ' '))
        ++i;
    return t.mid(lineStart, i - lineStart);
}

QByteArray block(quint32 appid, const QString &tool, const QByteArray &indent)
{
    const QByteArray in = indent + '\t';
    QByteArray b;
    b += '"' + QByteArray::number(appid) + "\"\n";
    b += indent + "{\n";
    b += in + "\"name\"\t\t" + vdfQuote(tool).toUtf8() + '\n';
    b += in + "\"config\"\t\t\"\"\n";
    b += in + "\"priority\"\t\t\"250\"\n";
    b += indent + '}';
    return b;
}

void readCustomTools(const QString &dir, QList<CompatTool> &out)
{
    const QDir d(dir);
    if (!d.exists())
        return;
    QStringList manifests;
    for (const QString &sub : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        manifests << d.filePath(sub + QStringLiteral("/compatibilitytool.vdf"));
    for (const QString &f : d.entryList({QStringLiteral("*.vdf")}, QDir::Files))
        manifests << d.filePath(f);
    for (const QString &m : manifests) {
        if (!QFileInfo::exists(m))
            continue;
        const vdf::ParseResult pr = vdf::parseTextFile(m);
        const vdf::Node *tools = pr.root ? pr.root->at({QStringLiteral("compatibilitytools"), QStringLiteral("compat_tools")})
                                         : nullptr;
        if (!tools)
            continue;
        for (const vdf::Node &t : tools->children) {
            CompatTool c;
            c.name = t.key;
            c.displayName = t.str(QStringLiteral("display_name"), t.key);
            QString install = t.str(QStringLiteral("install_path"), QStringLiteral("."));
            const QString base = QFileInfo(m).path();
            c.path = QDir::cleanPath(QDir::isAbsolutePath(install) ? install : base + QLatin1Char('/') + install);
            c.installed = QFileInfo(c.path).isDir();
            c.source = dir;
            bool dup = false;
            for (const CompatTool &o : out)
                dup = dup || o.name == c.name;
            if (!dup)
                out.append(c);
        }
    }
}

QString readSmall(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.read(64)).trimmed() : QString();
}

} // namespace

const CompatTool *ProtonInfo::tool(const QString &n) const
{
    for (const CompatTool &t : tools)
        if (t.name == n)
            return &t;
    for (const CompatTool &t : tools)
        if (t.aliases.contains(n))
            return &t;
    return nullptr;
}

bool ProtonInfo::isLinuxRuntime(const QString &name)
{
    return name.startsWith(QLatin1String("steamlinuxruntime"), Qt::CaseInsensitive)
        || name.compare(QLatin1String("legacysteamruntime"), Qt::CaseInsensitive) == 0;
}

bool ProtonInfo::missing(const QString &n) const
{
    if (n.isEmpty() || isLinuxRuntime(n))
        return false;
    if (const CompatTool *t = tool(n))
        return !t->installed;
    return std::any_of(tools.begin(), tools.end(), [](const CompatTool &t) { return t.source == QLatin1String("Steam"); });
}

ToolChoice ProtonInfo::choiceFor(quint32 appid, bool *isDefault) const
{
    if (isDefault)
        *isDefault = false;
    if (mapping.contains(appid) && !mapping.value(appid).name.isEmpty())
        return mapping.value(appid);
    if (isDefault)
        *isDefault = true;
    return mapping.value(0);
}

QString ProtonInfo::displayName(const QString &n) const
{
    if (n.isEmpty())
        return {};
    const CompatTool *t = tool(n);
    return t ? t->displayName : n;
}

ProtonInfo readProtonInfo(const ScanResult &scan, const SteamRoot &root)
{
    ProtonInfo p;
    p.steamRoot = root.path;
    p.configFile = root.path + QStringLiteral("/config/config.vdf");

    QHash<quint32, const AppEntry *> installed;
    for (const AppEntry &a : scan.apps)
        if (a.status == AppStatus::Installed && a.library >= 0)
            installed.insert(a.appid, &a);

    for (const QString &file : appInfoFiles(root.path)) {
        QFile ai(file);
        if (!ai.open(QIODevice::ReadOnly))
            continue;
        forEachAppInfo(ai.readAll(), {kSteamPlayManifests}, [&](quint32, const vdf::Node &n) {
            const vdf::Node *tools = n.at({QStringLiteral("appinfo"), QStringLiteral("extended"), QStringLiteral("compat_tools")});
            if (!tools)
                return;
            for (const vdf::Node &t : tools->children) {
                CompatTool c;
                c.name = t.key;
                c.displayName = t.str(QStringLiteral("display_name"), t.key);
                c.appid = t.str(QStringLiteral("appid")).toUInt();
                c.aliases = t.str(QStringLiteral("aliases")).split(QLatin1Char(','), Qt::SkipEmptyParts);
                c.legacy = t.str(QStringLiteral("legacy")) == QLatin1String("1");
                c.source = QStringLiteral("Steam");
                if (const AppEntry *a = installed.value(c.appid)) {
                    c.installed = true;
                    for (const DataItem &d : a->items)
                        if (d.kind == ItemKind::Install && d.leftover == Leftover::None)
                            c.path = d.path;
                }
                p.tools.append(c);
            }
        });
    }
    readCustomTools(root.path + QStringLiteral("/compatibilitytools.d"), p.tools);
    for (const QString &sys : {QStringLiteral("/usr/share/steam/compatibilitytools.d"),
                               QStringLiteral("/usr/local/share/steam/compatibilitytools.d")})
        readCustomTools(sys, p.tools);
    // Custom tools report their version in a "version" file; show it when the name does not.
    for (CompatTool &t : p.tools)
        if (t.appid == 0 && t.installed) {
            const QString v = readSmall(t.path + QStringLiteral("/version")).section(QLatin1Char(' '), -1);
            if (!v.isEmpty() && !t.displayName.contains(v))
                t.displayName += QCoreApplication::translate("slc", " (%1)").arg(v);
        }

    const vdf::ParseResult pr = vdf::parseTextFile(p.configFile);
    if (!pr.root) {
        p.error = pr.error;
        return p;
    }
    const vdf::Node *map = pr.root->at({QStringLiteral("InstallConfigStore"), QStringLiteral("Software"),
                                        QStringLiteral("Valve"), QStringLiteral("Steam"),
                                        QStringLiteral("CompatToolMapping")});
    if (map)
        for (const vdf::Node &m : map->children) {
            ToolChoice c;
            c.appid = m.key.toUInt();
            c.name = m.str(QStringLiteral("name"));
            c.config = m.str(QStringLiteral("config"));
            c.priority = m.str(QStringLiteral("priority"));
            p.mapping.insert(c.appid, c);
        }
    return p;
}

QList<int> steamPids(const QString &procRoot)
{
    QList<int> out;
    const QDir proc(procRoot);
    for (const QString &pid : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const int n = pid.toInt(&ok);
        if (ok && readSmall(proc.filePath(pid + QStringLiteral("/comm"))) == QLatin1String("steam"))
            out << n;
    }
    return out;
}

ConfigEdit editCompatMapping(const QByteArray &text, quint32 appid, const QString &toolName)
{
    ConfigEdit e;
    const vdf::ParseResult pr = vdf::parseText(text);
    if (!pr.root) {
        e.error = QCoreApplication::translate("slc", "config.vdf cannot be read: %1 (line %2)").arg(pr.error, QString::number(pr.line));
        return e;
    }
    const vdf::Node *steam = pr.root->at({QStringLiteral("InstallConfigStore"), QStringLiteral("Software"),
                                          QStringLiteral("Valve"), QStringLiteral("Steam")});
    if (!steam || steam->end < 0) {
        e.error = QCoreApplication::translate("slc", "config.vdf has no InstallConfigStore/Software/Valve/Steam block");
        return e;
    }
    const vdf::Node *map = steam->child(QStringLiteral("CompatToolMapping"));
    const vdf::Node *entry = map ? map->child(QString::number(appid)) : nullptr;
    e.before = entry ? entry->str(QStringLiteral("name")) : QString();
    e.after = toolName;

    QByteArray t = text;
    if (toolName.isEmpty()) {
        if (!entry) {
            e.ok = true;
            e.newText = t;
            return e;
        }
        // Remove the whole lines the entry spans.
        const qsizetype from = t.lastIndexOf('\n', entry->begin - 1) + 1;
        qsizetype to = t.indexOf('\n', entry->end);
        to = to < 0 ? t.size() : to + 1;
        t.remove(from, to - from);
    } else if (entry) {
        // Change only "name"; keep whatever "config" and "priority" Steam wrote.
        const vdf::Node *name = entry->child(QStringLiteral("name"));
        if (name && !name->isObject && name->begin >= 0)
            t.replace(name->begin, name->end - name->begin, "\"name\"\t\t" + vdfQuote(toolName).toUtf8());
        else
            t.replace(entry->begin, entry->end - entry->begin, block(appid, toolName, indentAt(t, entry->begin)));
    } else {
        // Insert before the closing brace of CompatToolMapping (or create it in Steam).
        const vdf::Node *parent = map ? map : steam;
        const qsizetype close = parent->end - 1; // the '}'
        const QByteArray closeIndent = indentAt(t, close);
        const QByteArray in = closeIndent + '\t';
        QByteArray add;
        if (map) {
            add = in + block(appid, toolName, in) + '\n';
        } else {
            add = in + "\"CompatToolMapping\"\n" + in + "{\n" + in + '\t' + block(appid, toolName, in + '\t') + '\n' + in + "}\n";
        }
        const qsizetype lineStart = t.lastIndexOf('\n', close - 1) + 1;
        t.insert(lineStart, add);
    }

    // Check the result before anyone writes it.
    const vdf::ParseResult check = vdf::parseText(t);
    const vdf::Node *m2 = check.root ? check.root->at({QStringLiteral("InstallConfigStore"), QStringLiteral("Software"),
                                                       QStringLiteral("Valve"), QStringLiteral("Steam"),
                                                       QStringLiteral("CompatToolMapping")})
                                     : nullptr;
    const vdf::Node *e2 = m2 ? m2->child(QString::number(appid)) : nullptr;
    const QString got = e2 ? e2->str(QStringLiteral("name")) : QString();
    if (!check.root || got != toolName) {
        e.error = QCoreApplication::translate("slc", "the edited config.vdf did not check out; nothing was written");
        return e;
    }
    e.ok = true;
    e.newText = t;
    return e;
}

QString defaultConfigBackupDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/cairn/config-backups");
}

ApplyResult applyCompatMapping(const QString &configFile, quint32 appid, const QString &toolName,
                               const QString &backupDir, const QString &procRoot)
{
    ApplyResult r;
    if (!steamPids(procRoot).isEmpty()) {
        r.error = QStringLiteral("Steam is running. Close Steam first: it rewrites config.vdf when it exits "
                                 "and would undo the change.");
        return r;
    }
    QFile in(configFile);
    if (!in.open(QIODevice::ReadOnly)) {
        r.error = QCoreApplication::translate("slc", "cannot read %1: %2").arg(configFile, in.errorString());
        return r;
    }
    const QByteArray text = in.readAll();
    in.close();
    const ConfigEdit e = editCompatMapping(text, appid, toolName);
    if (!e.ok) {
        r.error = e.error;
        return r;
    }
    if (e.newText == text) {
        r.ok = true;
        return r;
    }
    if (!QDir().mkpath(backupDir)) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(backupDir);
        return r;
    }
    r.backup = backupDir + QStringLiteral("/config.vdf.") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    QFile bak(r.backup);
    if (!bak.open(QIODevice::WriteOnly | QIODevice::NewOnly) || bak.write(text) != text.size() || !bak.flush()) {
        r.error = QCoreApplication::translate("slc", "cannot save a backup of config.vdf to %1; nothing was written").arg(r.backup);
        r.backup.clear();
        return r;
    }
    bak.close();
    QSaveFile out(configFile);
    if (!out.open(QIODevice::WriteOnly)) {
        r.error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(configFile, out.errorString());
        return r;
    }
    out.write(e.newText);
    if (!out.commit()) {
        r.error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(configFile, out.errorString());
        return r;
    }
    r.ok = true;
    return r;
}

} // namespace slc
