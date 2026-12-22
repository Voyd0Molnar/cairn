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
#include <QDirIterator>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>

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

// One option of gamescope, in its short and long form.
struct GsOption {
    const char *shortName; // "" if none
    const char *longName;
};
constexpr GsOption kOutW{"-W", "--output-width"}, kOutH{"-H", "--output-height"}, kGameW{"-w", "--nested-width"},
    kGameH{"-h", "--nested-height"}, kRefresh{"-r", "--nested-refresh"}, kFilter{"-F", "--filter"},
    kGrab{"", "--force-grab-cursor"}, kVrr{"", "--adaptive-sync"}, kHdr{"", "--hdr-enabled"},
    kDevice{"", "--prefer-vk-device"};

// Whether the word after `word` is its value ("-W 2560"), not the next option or the game.
bool gsTakesNext(const QString &word)
{
    static const QStringList withValue{
        QStringLiteral("-W"), QStringLiteral("-H"), QStringLiteral("-w"), QStringLiteral("-h"), QStringLiteral("-r"),
        QStringLiteral("-m"), QStringLiteral("-S"), QStringLiteral("-F"), QStringLiteral("-s"), QStringLiteral("-R"),
        QStringLiteral("-T"), QStringLiteral("-C"), QStringLiteral("-o"), QStringLiteral("-O"),
        QStringLiteral("--output-width"), QStringLiteral("--output-height"), QStringLiteral("--nested-width"),
        QStringLiteral("--nested-height"), QStringLiteral("--nested-refresh"), QStringLiteral("--max-scale"),
        QStringLiteral("--scaler"), QStringLiteral("--filter"), QStringLiteral("--sharpness"), QStringLiteral("--fsr-sharpness"),
        QStringLiteral("--mouse-sensitivity"), QStringLiteral("--backend"), QStringLiteral("--cursor"), QStringLiteral("--ready-fd"),
        QStringLiteral("--stats-path"), QStringLiteral("--hide-cursor-delay"), QStringLiteral("--xwayland-count"),
        QStringLiteral("--prefer-vk-device"), QStringLiteral("--force-orientation"), QStringLiteral("--cursor-scale-height"),
        QStringLiteral("--virtual-connector-strategy"), QStringLiteral("--sdr-gamut-wideness"),
        QStringLiteral("--hdr-sdr-content-nits"), QStringLiteral("--hdr-itm-sdr-nits"), QStringLiteral("--hdr-itm-target-nits"),
        QStringLiteral("--framerate-limit"), QStringLiteral("--nested-unfocused-refresh"), QStringLiteral("--display-index"),
        QStringLiteral("--prefer-output"), QStringLiteral("--default-touch-mode"), QStringLiteral("--generate-drm-mode"),
        QStringLiteral("--reshade-effect"), QStringLiteral("--reshade-technique-idx"), QStringLiteral("--mura-map")};
    return withValue.contains(word);
}

// Where gamescope stands among the words before %command%.
struct GsPlace {
    qsizetype at = -1;    // the word "gamescope"; -1: none
    qsizetype args = 0;   // its options: [at + 1, args)
    qsizetype rest = 0;   // what it runs, after the "--" if there is one
};

GsPlace findGamescope(const QStringList &before)
{
    GsPlace p;
    for (qsizetype i = 0; i < before.size() && p.at < 0; ++i)
        if (before[i] == QLatin1String("gamescope") || before[i].endsWith(QLatin1String("/gamescope")))
            p.at = i;
    if (p.at < 0)
        return p;
    qsizetype i = p.at + 1;
    while (i < before.size() && before[i].startsWith(QLatin1Char('-')) && before[i] != QLatin1String("--"))
        i += gsTakesNext(before[i]) ? 2 : 1;
    p.args = p.rest = qMin(i, before.size());
    if (p.rest < before.size() && before[p.rest] == QLatin1String("--"))
        ++p.rest;
    return p;
}

// Takes every occurrence of an option out of `args`; its last value (or "1" for a plain
// switch) comes back, null if it was not there.
QString gsTake(QStringList &args, const GsOption &o)
{
    const QString s = QString::fromLatin1(o.shortName), l = QString::fromLatin1(o.longName);
    QString value;
    for (qsizetype i = 0; i < args.size();) {
        const QString w = args[i];
        const bool next = gsTakesNext(w) && i + 1 < args.size();
        if ((!s.isEmpty() && w == s) || w == l) {
            value = next ? args[i + 1] : QStringLiteral("1");
            args.remove(i, next ? 2 : 1);
        } else if (w.startsWith(l + QLatin1Char('='))) {
            value = w.mid(l.size() + 1);
            args.removeAt(i);
        } else if (!s.isEmpty() && w.size() > 2 && w.startsWith(s)) { // -W2560
            value = w.mid(2);
            args.removeAt(i);
        } else {
            i += next ? 2 : 1; // never look inside another option's value
        }
    }
    return value;
}

Gamescope gsRead(QStringList &args)
{
    Gamescope g;
    g.on = true;
    g.width = gsTake(args, kOutW).toInt();
    g.height = gsTake(args, kOutH).toInt();
    g.gameWidth = gsTake(args, kGameW).toInt();
    g.gameHeight = gsTake(args, kGameH).toInt();
    g.refresh = gsTake(args, kRefresh).toInt();
    g.filter = gsTake(args, kFilter);
    g.grabCursor = !gsTake(args, kGrab).isNull();
    g.vrr = !gsTake(args, kVrr).isNull();
    g.hdr = !gsTake(args, kHdr).isNull();
    g.device = gsTake(args, kDevice);
    return g;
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
        {QStringLiteral("dlss"), QStringLiteral("PROTON_DLSS_UPGRADE=1"), {}, true, false, true},
        {QStringLiteral("fsr4"), QStringLiteral("PROTON_FSR4_UPGRADE=1"), {}, true, false, true},
        {QStringLiteral("xess"), QStringLiteral("PROTON_XESS_UPGRADE=1"), {}, true, false, true},
        {QStringLiteral("optiscaler"), QStringLiteral("PROTON_USE_OPTISCALER=1"), {}, true, false, true},
        {QStringLiteral("upscalehud"), QStringLiteral("PROTON_DLSS_INDICATOR=1 PROTON_FSR4_INDICATOR=1"), {}, true, false, true},
        {QStringLiteral("systemlibs"), {}, QStringLiteral("cairn-system-libs"), false, true},
        {QStringLiteral("systemsdl"), QStringLiteral("SDL_DYNAMIC_API=") + (systemSdl().isEmpty() ? QStringLiteral("/usr/lib/libSDL2-2.0.so.0") : systemSdl()),
         {}, false, true},
        // SDL tries them in turn; SDL 3 still reads this older name.
        {QStringLiteral("sdlwayland"), QStringLiteral("SDL_VIDEODRIVER=wayland,x11"), {}, false, true},
        // Mesa reads the first, NVIDIA's driver the second.
        {QStringLiteral("glthread"), QStringLiteral("mesa_glthread=true __GL_THREADED_OPTIMIZATIONS=1"), {}, false, true},
        {QStringLiteral("decimal"), QStringLiteral("LC_NUMERIC=C"), {}, false, true},
    };
    return list;
}

SteamHome steamHomeOf(const QString &localConfig)
{
    if (localConfig.contains(QLatin1String("/com.valvesoftware.Steam/")))
        return SteamHome::Flatpak;
    return localConfig.contains(QLatin1String("/snap/steam/")) ? SteamHome::Snap : SteamHome::System;
}

bool steamFinds(const QString &program, const QString &localConfig, const QStringList &flatpakDirs, const QString &snapDir)
{
    const auto isProgram = [](const QString &path) { return QFileInfo(path).isExecutable() && !QFileInfo(path).isDir(); };
    switch (steamHomeOf(localConfig)) {
    case SteamHome::System:
        return !QStandardPaths::findExecutable(program).isEmpty();
    case SteamHome::Snap:
        for (const char *dir : {"/usr/bin/", "/usr/games/", "/bin/"})
            if (isProgram(snapDir + QString::fromLatin1(dir) + program))
                return true;
        return false;
    case SteamHome::Flatpak:
        break;
    }
    QStringList dirs = flatpakDirs;
    if (dirs.isEmpty())
        dirs = {QStringLiteral("/var/lib/flatpak"),
                QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/flatpak")};
    for (const QString &dir : std::as_const(dirs)) {
        if (isProgram(dir + QStringLiteral("/app/com.valvesoftware.Steam/current/active/files/bin/") + program))
            return true;
        // runtime/<name>/x86_64/<branch>/active/files/bin
        const QDir runtimes(dir + QStringLiteral("/runtime"));
        for (const QString &r : runtimes.entryList({QStringLiteral("org.freedesktop.Platform"),
                                                    QStringLiteral("org.freedesktop.Platform.VulkanLayer.*"),
                                                    QStringLiteral("com.valvesoftware.Steam.Utility.*")},
                                                   QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QDir branches(runtimes.filePath(r + QStringLiteral("/x86_64")));
            for (const QString &b : branches.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                if (isProgram(branches.filePath(b + QStringLiteral("/active/files/bin/") + program)))
                    return true;
        }
    }
    return false;
}

QStringList missingLibraries(const QString &gameDir)
{
    // The programs lie at the top or one folder down (bin, linux64, ...).
    QStringList programs, shipped;
    QDirIterator it(gameDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    const qsizetype base = QDir::cleanPath(gameDir).size() + 1;
    while (it.hasNext()) {
        it.next();
        const QString name = it.fileName();
        if (name.contains(QLatin1String(".so"))) {
            shipped << name;
            continue;
        }
        if (programs.size() >= 6 || !it.fileInfo().isExecutable() || QDir::cleanPath(it.filePath()).mid(base).count(QLatin1Char('/')) > 1)
            continue;
        QFile f(it.filePath());
        if (f.open(QIODevice::ReadOnly) && f.read(4) == "\x7f" "ELF")
            programs << it.filePath();
    }
    QStringList missing;
    for (const QString &program : std::as_const(programs)) {
        QProcess p;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("LD_LIBRARY_PATH"));
        env.remove(QStringLiteral("LD_PRELOAD"));
        env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
        p.setProcessEnvironment(env);
        p.start(QStringLiteral("ldd"), {program});
        if (!p.waitForFinished(3000)) {
            p.kill();
            p.waitForFinished(500);
            continue;
        }
        for (const QByteArray &line : p.readAllStandardOutput().split('\n'))
            if (line.contains("=> not found")) {
                const QString lib = QString::fromLocal8Bit(line.left(line.indexOf("=>")).trimmed());
                // Beside the game: its start script or itself finds it there.
                if (!missing.contains(lib) && !shipped.contains(lib))
                    missing << lib;
            }
    }
    return missing;
}

QString systemSdl()
{
    static const QString found = [] {
        for (const char *dir : {"/usr/lib/x86_64-linux-gnu", "/usr/lib64", "/usr/lib"}) {
            const QString f = QString::fromLatin1(dir) + QStringLiteral("/libSDL2-2.0.so.0");
            if (QFileInfo::exists(f))
                return f;
        }
        return QString();
    }();
    return found;
}

bool protonReads(const QString &protonDir, const QString &env)
{
    QFile f(protonDir + QStringLiteral("/proton"));
    if (protonDir.isEmpty() || !f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray script = f.readAll();
    for (const QString &kv : env.split(QLatin1Char(' '), Qt::SkipEmptyParts))
        if (!script.contains('"' + envKey(kv).toLatin1() + '"'))
            return false;
    return true;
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

Gamescope gamescopeIn(const QString &options)
{
    const QStringList w = words(options);
    const qsizetype cmd = w.indexOf(kCommand);
    if (cmd < 0)
        return {};
    const QStringList before = w.mid(0, cmd);
    const GsPlace p = findGamescope(before);
    if (p.at < 0)
        return {};
    QStringList args = before.mid(p.at + 1, p.args - p.at - 1);
    return gsRead(args);
}

QString setGamescope(const QString &options, const Gamescope &g)
{
    QStringList w = words(options);
    qsizetype cmd = w.indexOf(kCommand);
    if (cmd < 0) {
        if (!g.on)
            return options;
        w.prepend(kCommand);
        cmd = 0;
    }
    QStringList before = w.mid(0, cmd);
    const QStringList after = w.mid(cmd + 1);
    const GsPlace p = findGamescope(before);
    if (p.at < 0 && !g.on)
        return options;
    QString program = QStringLiteral("gamescope");
    QStringList other{QStringLiteral("-f")};
    qsizetype at = 0;
    if (p.at >= 0) {
        program = before[p.at];
        other = before.mid(p.at + 1, p.args - p.at - 1);
        gsRead(other); // leaves what the struct does not know
        before.remove(p.at, p.rest - p.at);
        at = p.at;
    } else {
        while (at < before.size() && !envKey(before[at]).isEmpty())
            ++at;
    }
    if (g.on) {
        QStringList ours{program};
        const auto number = [&ours](const GsOption &o, int v) {
            if (v > 0)
                ours << QString::fromLatin1(o.shortName) << QString::number(v);
        };
        number(kOutW, g.width);
        number(kOutH, g.height);
        number(kGameW, g.gameWidth);
        number(kGameH, g.gameHeight);
        if (!g.filter.isEmpty())
            ours << QString::fromLatin1(kFilter.shortName) << g.filter;
        number(kRefresh, g.refresh);
        if (g.grabCursor)
            ours << QString::fromLatin1(kGrab.longName);
        if (g.vrr)
            ours << QString::fromLatin1(kVrr.longName);
        if (g.hdr)
            ours << QString::fromLatin1(kHdr.longName);
        if (!g.device.isEmpty())
            ours << QString::fromLatin1(kDevice.longName) << g.device;
        ours << other << QStringLiteral("--");
        before = before.mid(0, at) + ours + before.mid(at);
    }
    if (before.isEmpty())
        return after.join(QLatin1Char(' '));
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
    const QString base = backupDir + QStringLiteral("/localconfig-%1.vdf.").arg(account)
        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    r.backup = base;
    for (int n = 2; QFileInfo::exists(r.backup); ++n) // several games within one millisecond
        r.backup = base + QLatin1Char('-') + QString::number(n);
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

namespace {

bool writePending(const QString &file, const QList<PendingOptions> &list, QString *error)
{
    if (list.isEmpty())
        return !QFileInfo::exists(file) || QFile::remove(file);
    QJsonArray a;
    for (const PendingOptions &p : list)
        a << QJsonObject{{QStringLiteral("localConfig"), p.localConfig}, {QStringLiteral("appid"), double(p.appid)},
                         {QStringLiteral("name"), p.name}, {QStringLiteral("before"), p.before}, {QStringLiteral("options"), p.options}};
    QSaveFile f(file);
    if (f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(a).toJson()) > 0 && f.commit())
        return true;
    if (error)
        *error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(file, f.errorString());
    return false;
}

// The window and cairn-watch share the list.
struct PendingLock {
    QLockFile lock;
    bool held;
    explicit PendingLock(const QString &file) : lock(file + QStringLiteral(".lock"))
    {
        QDir().mkpath(QFileInfo(file).path());
        held = lock.tryLock(3000);
    }
};

} // namespace

QString pendingOptionsFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/cairn/launch-options-waiting.json");
}

QList<PendingOptions> readPendingOptions(const QString &file)
{
    QList<PendingOptions> out;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    for (const QJsonValue v : QJsonDocument::fromJson(f.readAll()).array()) {
        const QJsonObject o = v.toObject();
        PendingOptions p;
        p.localConfig = o.value(QStringLiteral("localConfig")).toString();
        p.appid = quint32(o.value(QStringLiteral("appid")).toDouble());
        p.name = o.value(QStringLiteral("name")).toString();
        p.before = o.value(QStringLiteral("before")).toString();
        p.options = o.value(QStringLiteral("options")).toString();
        if (!p.localConfig.isEmpty() && p.appid)
            out << p;
    }
    return out;
}

bool dropPendingOptions(const QString &file, const QString &localConfig, quint32 appid)
{
    if (!QFileInfo::exists(file))
        return true;
    const PendingLock l(file);
    if (!l.held)
        return false;
    QList<PendingOptions> list = readPendingOptions(file);
    const auto gone = std::remove_if(list.begin(), list.end(), [&](const PendingOptions &p) { return p.appid == appid && p.localConfig == localConfig; });
    if (gone == list.end())
        return true;
    list.erase(gone, list.end());
    return writePending(file, list, nullptr);
}

bool queueOptions(const QString &file, const PendingOptions &p, QString *error)
{
    const PendingLock l(file);
    if (!l.held) {
        if (error)
            *error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(file, QStringLiteral("locked"));
        return false;
    }
    QList<PendingOptions> list = readPendingOptions(file);
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const PendingOptions &x) { return x.appid == p.appid && x.localConfig == p.localConfig; }),
               list.end());
    if (p.options.trimmed() != p.before.trimmed())
        list << p;
    return writePending(file, list, error);
}

QList<PendingResult> applyPendingOptions(const QString &file, const QString &backupDir, const QString &procRoot, int settleSeconds)
{
    QList<PendingResult> done;
    if (!QFileInfo::exists(file) || !steamPids(procRoot).isEmpty())
        return done;
    const PendingLock l(file);
    if (!l.held)
        return done;
    QHash<QString, bool> settled; // looked at before our own first write to it
    QList<PendingOptions> stay;
    for (const PendingOptions &p : readPendingOptions(file)) {
        if (!settled.contains(p.localConfig)) {
            const QDateTime last = QFileInfo(p.localConfig).lastModified();
            const qint64 age = last.isValid() ? last.msecsTo(QDateTime::currentDateTime()) : -1;
            // A time in the future (a clock set back) must not hold it up for ever.
            settled.insert(p.localConfig, !last.isValid() || age < 0 || age >= settleSeconds * 1000);
        }
        if (!settled.value(p.localConfig)) {
            stay << p;
            continue;
        }
        PendingResult r;
        r.entry = p;
        const QString now = readLaunchOptions(p.localConfig, p.appid, &r.error);
        if (r.error.isEmpty()) {
            if (now.trimmed() == p.options.trimmed()) {
                r.ok = true;
            } else if (now.trimmed() != p.before.trimmed()) {
                r.error = QCoreApplication::translate("slc", "they were changed in Steam in the meantime and are left as they are: %1")
                              .arg(now.isEmpty() ? QStringLiteral("-") : now);
            } else {
                const ApplyResult a = applyLaunchOptions(p.localConfig, p.appid, p.options, backupDir, procRoot);
                if (!a.ok && !steamPids(procRoot).isEmpty()) {
                    stay << p; // Steam came back
                    continue;
                }
                r.ok = a.ok;
                r.error = a.error;
                r.backup = a.backup;
            }
        }
        done << r;
    }
    if (!done.isEmpty())
        writePending(file, stay, nullptr);
    return done;
}

} // namespace slc
