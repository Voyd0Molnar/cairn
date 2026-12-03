// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "launchopts.h"

#include "vdf.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>

namespace slc {

namespace {

constexpr quint64 kSteamId64Base = 76561197960265728ull;

const QStringList kLocalPath{QStringLiteral("UserLocalConfigStore"), QStringLiteral("Software"), QStringLiteral("Valve"),
                             QStringLiteral("Steam"), QStringLiteral("apps")};

const vdf::Node *walk(const vdf::Node &root, const QStringList &path)
{
    const vdf::Node *n = &root;
    for (const QString &k : path)
        if (!(n = n->child(k)))
            return nullptr;
    return n;
}

QString quoted(const QString &s)
{
    QString e = s;
    e.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    e.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + e + QLatin1Char('"');
}

QByteArray indentAt(const QByteArray &t, qsizetype pos)
{
    const qsizetype lineStart = t.lastIndexOf('\n', pos - 1) + 1;
    qsizetype i = lineStart;
    while (i < t.size() && (t[i] == '\t' || t[i] == ' '))
        ++i;
    return t.mid(lineStart, i - lineStart);
}

// Shell-like words, kept as written (quotes and all), so what is not ours stays exactly the same.
QStringList words(const QString &s)
{
    QStringList out;
    QString cur;
    QChar quote;
    bool in = false;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (!quote.isNull()) {
            cur += c;
            if (c == QLatin1Char('\\') && quote == QLatin1Char('"') && i + 1 < s.size())
                cur += s[++i];
            else if (c == quote)
                quote = QChar();
        } else if (c.isSpace()) {
            if (in)
                out << cur;
            cur.clear();
            in = false;
        } else {
            in = true;
            cur += c;
            if (c == QLatin1Char('"') || c == QLatin1Char('\''))
                quote = c;
        }
    }
    if (in)
        out << cur;
    return out;
}

const QString kCommand = QStringLiteral("%command%");

QString envKey(const QString &word)
{
    const int eq = word.indexOf(QLatin1Char('='));
    if (eq <= 0)
        return {};
    const QString k = word.left(eq);
    for (const QChar c : k)
        if (!(c.isLetterOrNumber() || c == QLatin1Char('_')))
            return {};
    return k;
}

} // namespace

QList<SteamAccount> steamAccounts(const QList<SteamRoot> &roots)
{
    QList<SteamAccount> out;
    for (const SteamRoot &root : roots) {
        QHash<QString, QPair<QString, bool>> users;
        const vdf::ParseResult lu = vdf::parseTextFile(root.path + QStringLiteral("/config/loginusers.vdf"));
        if (lu.root)
            if (const vdf::Node *list = lu.root->child(QStringLiteral("users")))
                for (const vdf::Node &u : list->children) {
                    const quint64 id64 = u.key.toULongLong();
                    if (id64 > kSteamId64Base)
                        users.insert(QString::number(id64 - kSteamId64Base),
                                     {u.str(QStringLiteral("PersonaName")), u.str(QStringLiteral("MostRecent")) == QLatin1String("1")});
                }
        const QDir ud(root.path + QStringLiteral("/userdata"));
        for (const QString &id : ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString file = ud.filePath(id + QStringLiteral("/config/localconfig.vdf"));
            bool numeric = false;
            if (id.toULongLong(&numeric) == 0 || !numeric || !QFileInfo::exists(file))
                continue; // 0 and other folders are not accounts

            SteamAccount a;
            a.root = root.path;
            a.id = id;
            a.persona = users.value(id).first;
            a.mostRecent = users.value(id).second;
            a.localConfig = file;
            out << a;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const SteamAccount &a, const SteamAccount &b) {
        if (a.mostRecent != b.mostRecent)
            return a.mostRecent;
        return QFileInfo(a.localConfig).lastModified() > QFileInfo(b.localConfig).lastModified();
    });
    return out;
}

const QList<LaunchToggle> &launchToggles()
{
    static const QList<LaunchToggle> list{
        {QStringLiteral("frames"), QStringLiteral("CAIRN_FRAMES=1"), {}, false},
        {QStringLiteral("protonlog"), QStringLiteral("PROTON_LOG=1"), {}, true},
        {QStringLiteral("gamemode"), {}, QStringLiteral("gamemoderun"), false},
        {QStringLiteral("wayland"), QStringLiteral("PROTON_ENABLE_WAYLAND=1"), {}, true},
        // Proton and Proton-GE read the first, builds that dropped it (proton-cachyos) DXVK's own.
        {QStringLiteral("hdr"), QStringLiteral("PROTON_ENABLE_HDR=1 DXVK_HDR=1"), {}, true},
        {QStringLiteral("wined3d"), QStringLiteral("PROTON_USE_WINED3D=1"), {}, true},
    };
    return list;
}

bool toggleOn(const QString &options, const LaunchToggle &t)
{
    const QStringList w = words(options);
    const qsizetype cmd = w.indexOf(kCommand);
    if (cmd < 0)
        return false; // without %command% everything is the game's own arguments
    const QStringList before = w.mid(0, cmd);
    if (!t.wrapper.isEmpty())
        return before.contains(t.wrapper);
    for (const QString &kv : t.env.split(QLatin1Char(' '), Qt::SkipEmptyParts))
        if (!before.contains(kv))
            return false;
    return true;
}

QString setToggle(const QString &options, const LaunchToggle &t, bool on)
{
    if (toggleOn(options, t) == on)
        return options;
    QStringList w = words(options);
    qsizetype cmd = w.indexOf(kCommand);
    if (cmd < 0) {
        // Plain arguments: they go after the game.
        w.prepend(kCommand);
        cmd = 0;
    }
    QStringList before = w.mid(0, cmd);
    const QStringList after = w.mid(cmd + 1);
    if (on) {
        if (t.wrapper.isEmpty()) {
            // Drop another value of the same variable, then put ours with the other variables.
            for (const QString &kv : t.env.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                const QString key = envKey(kv);
                before.erase(std::remove_if(before.begin(), before.end(), [&](const QString &x) { return envKey(x) == key; }),
                             before.end());
                qsizetype at = 0;
                while (at < before.size() && !envKey(before[at]).isEmpty())
                    ++at;
                before.insert(at, kv);
            }
        } else {
            before << t.wrapper;
        }
    } else {
        if (t.wrapper.isEmpty())
            for (const QString &kv : t.env.split(QLatin1Char(' '), Qt::SkipEmptyParts))
                before.removeAll(kv);
        else
            before.removeAll(t.wrapper);
    }
    if (before.isEmpty())
        return after.join(QLatin1Char(' ')); // "%command% -x" means the same as "-x"
    return (before + QStringList{kCommand} + after).join(QLatin1Char(' '));
}

QString launchOptionsIn(const QByteArray &text, quint32 appid, QString *error)
{
    const vdf::ParseResult pr = vdf::parseText(text);
    if (!pr.root) {
        if (error)
            *error = QCoreApplication::translate("slc", "localconfig.vdf cannot be read: %1 (line %2)").arg(pr.error).arg(pr.line);
        return {};
    }
    const vdf::Node *apps = walk(*pr.root, kLocalPath);
    const vdf::Node *app = apps ? apps->child(QString::number(appid)) : nullptr;
    return app ? app->str(QStringLiteral("LaunchOptions")) : QString();
}

QString readLaunchOptions(const QString &localConfig, quint32 appid, QString *error)
{
    QFile f(localConfig);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QCoreApplication::translate("slc", "cannot read %1: %2").arg(localConfig, f.errorString());
        return {};
    }
    return launchOptionsIn(f.readAll(), appid, error);
}

ConfigEdit editLaunchOptions(const QByteArray &text, quint32 appid, const QString &options)
{
    ConfigEdit e;
    const vdf::ParseResult pr = vdf::parseText(text);
    if (!pr.root) {
        e.error = QCoreApplication::translate("slc", "localconfig.vdf cannot be read: %1 (line %2)").arg(pr.error).arg(pr.line);
        return e;
    }
    const vdf::Node *apps = walk(*pr.root, kLocalPath);
    if (!apps || !apps->isObject || apps->end < 0) {
        e.error = QCoreApplication::translate("slc", "localconfig.vdf has no UserLocalConfigStore/Software/Valve/Steam/apps block");
        return e;
    }
    const vdf::Node *app = apps->child(QString::number(appid));
    const vdf::Node *opt = app ? app->child(QStringLiteral("LaunchOptions")) : nullptr;
    e.before = opt ? opt->value : QString();
    e.after = options;
    QByteArray t = text;
    const QByteArray line = "\"LaunchOptions\"\t\t" + quoted(options).toUtf8();
    if (options.isEmpty()) {
        if (opt) {
            const qsizetype from = t.lastIndexOf('\n', opt->begin - 1) + 1;
            qsizetype to = t.indexOf('\n', opt->end);
            to = to < 0 ? t.size() : to + 1;
            t.remove(from, to - from);
        }
    } else if (opt && !opt->isObject && opt->begin >= 0) {
        t.replace(opt->begin, opt->end - opt->begin, line);
    } else if (app && app->isObject && app->end > 0) {
        const qsizetype close = app->end - 1; // its '}'
        const QByteArray in = indentAt(t, close) + '\t';
        t.insert(t.lastIndexOf('\n', close - 1) + 1, in + line + '\n');
    } else if (!app) {
        const qsizetype close = apps->end - 1;
        const QByteArray in = indentAt(t, close) + '\t';
        const QByteArray add = in + '"' + QByteArray::number(appid) + "\"\n" + in + "{\n" + in + '\t' + line + '\n' + in + "}\n";
        t.insert(t.lastIndexOf('\n', close - 1) + 1, add);
    } else {
        e.error = QCoreApplication::translate("slc", "the game's entry in localconfig.vdf is not a block");
        return e;
    }
    QString err;
    const vdf::ParseResult check = vdf::parseText(t);
    if (!check.root || launchOptionsIn(t, appid, &err) != options || !err.isEmpty()) {
        e.error = QCoreApplication::translate("slc", "the edited localconfig.vdf did not check out; nothing was written");
        return e;
    }
    e.ok = true;
    e.newText = t;
    return e;
}

ApplyResult applyLaunchOptions(const QString &localConfig, quint32 appid, const QString &options, const QString &backupDir,
                               const QString &procRoot)
{
    ApplyResult r;
    if (!steamPids(procRoot).isEmpty()) {
        r.error = QCoreApplication::translate("slc", "Steam is running. Close Steam first: it rewrites localconfig.vdf when it "
                                                     "exits and would undo the change.");
        return r;
    }
    QFile in(localConfig);
    if (!in.open(QIODevice::ReadOnly)) {
        r.error = QCoreApplication::translate("slc", "cannot read %1: %2").arg(localConfig, in.errorString());
        return r;
    }
    const QByteArray text = in.readAll();
    in.close();
    const ConfigEdit e = editLaunchOptions(text, appid, options);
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
    const QString account = QFileInfo(QFileInfo(localConfig).absolutePath()).dir().dirName();
    r.backup = backupDir + QStringLiteral("/localconfig-%1.vdf.").arg(account)
        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    QFile bak(r.backup);
    if (!bak.open(QIODevice::WriteOnly | QIODevice::NewOnly) || bak.write(text) != text.size() || !bak.flush()) {
        r.error = QCoreApplication::translate("slc", "cannot save a backup of localconfig.vdf to %1; nothing was written").arg(r.backup);
        r.backup.clear();
        return r;
    }
    bak.close();
    QSaveFile out(localConfig);
    if (!out.open(QIODevice::WriteOnly)) {
        r.error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(localConfig, out.errorString());
        return r;
    }
    out.write(e.newText);
    if (!out.commit()) {
        r.error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(localConfig, out.errorString());
        return r;
    }
    r.ok = true;
    return r;
}

} // namespace slc
