// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "saves.h"

#include "manifest.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <sys/stat.h>

namespace slc {

namespace {

// Folders Wine and Windows make for themselves, not for a game.
const QSet<QString> &notSaves()
{
    static const QSet<QString> s{
        QStringLiteral("downloads"), QStringLiteral("music"), QStringLiteral("pictures"), QStringLiteral("templates"),
        QStringLiteral("videos"), QStringLiteral("desktop"), QStringLiteral("my music"), QStringLiteral("my pictures"),
        QStringLiteral("my videos"), QStringLiteral("microsoft"), QStringLiteral("temp"), QStringLiteral("d3dscache"),
        QStringLiteral("nvidia"), QStringLiteral("nvidia corporation"), QStringLiteral("amd"), QStringLiteral("crashdumps"),
        QStringLiteral("cache"), QStringLiteral("packages"), QStringLiteral("connecteddevicesplatform"),
        QStringLiteral("comms"), QStringLiteral("virtualstore"), QStringLiteral("gameanalytics"),
        QStringLiteral("dxvk"), QStringLiteral("vkd3d-proton"), QStringLiteral("wine_gecko"), QStringLiteral("wine_mono"),
        QStringLiteral("unity"), QStringLiteral("unrealengine"), QStringLiteral("crashreportclient")};
    return s;
}

// Holders whose children are each a game's folder.
bool isHolder(const QString &name)
{
    const QString n = name.toLower();
    return n == QLatin1String("saved games") || n == QLatin1String("my games");
}

bool hasFiles(const QString &dir)
{
    const QFileInfo fi(dir);
    if (fi.isFile())
        return true;
    QDirIterator it(dir, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    return it.hasNext();
}

QString norm(QString s)
{
    s = s.toLower();
    QString out;
    for (const QChar c : s)
        if (c.isLetterOrNumber())
            out += c;
    return out;
}

void addPrefixSources(const QString &prefix, QList<SaveSource> &out)
{
    const QString user = prefix + QStringLiteral("/pfx/drive_c/users/steamuser");
    const QString win = QStringLiteral("C:\\users\\steamuser\\");
    std::function<void(const QString &, const QString &, int)> scan = [&](const QString &dir, const QString &label, int depth) {
        const QDir d(dir);
        for (const QFileInfo &fi : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
            if (fi.isSymLink() || notSaves().contains(fi.fileName().toLower()))
                continue;
            const QString childLabel = label + fi.fileName();
            if (isHolder(fi.fileName()) && depth < 2) {
                scan(fi.absoluteFilePath(), childLabel + QLatin1Char('\\'), depth + 1);
                continue;
            }
            if (hasFiles(fi.absoluteFilePath()))
                out.append({fi.absoluteFilePath(), childLabel, QStringLiteral("prefix"), true});
        }
    };
    for (const QString &root : {QStringLiteral("Documents"), QStringLiteral("Saved Games"), QStringLiteral("AppData/Roaming"),
                                QStringLiteral("AppData/Local"), QStringLiteral("AppData/LocalLow")}) {
        QString label = win + root + QLatin1Char('\\');
        label.replace(QLatin1Char('/'), QLatin1Char('\\'));
        if (isHolder(root))
            scan(user + QLatin1Char('/') + root, label, 1);
        else
            scan(user + QLatin1Char('/') + root, label, 0);
    }
}

void addNativeGuesses(const SaveGame &g, const QString &home, QList<SaveSource> &out)
{
    QSet<QString> names{norm(g.name)};
    if (!g.installDir.isEmpty())
        names.insert(norm(g.installDir));
    names.remove(QString());
    if (names.isEmpty())
        return;
    auto matches = [&names](const QString &folder) {
        const QString n = norm(folder);
        if (n.size() < 3)
            return false;
        for (const QString &want : names)
            // A part of the name counts only when it is a good part of it ("global" is not CS: Global Offensive).
            if (n == want || (want.size() >= 6 && (n.contains(want) || (want.contains(n) && n.size() >= qMax(6, int(want.size()) / 2)))))
                return true;
        return false;
    };
    // An exact name match for a game that ships for Linux is almost surely its saves.
    auto sure = [&names, &g](const QString &folder) { return g.hasLinuxBuild && names.contains(norm(folder)); };
    // Folders that belong to launchers and runtimes, never a game's saves.
    static const QSet<QString> skip{QStringLiteral("steam"), QStringLiteral("valve"), QStringLiteral("cairn"),
                                    QStringLiteral("lutris"), QStringLiteral("heroicgameslauncher"), QStringLiteral("bottles")};
    auto scan = [&](const QString &dir, int depth, const QString &origin) {
        QDirIterator it(dir, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (it.hasNext()) {
            const QString p = it.next();
            const QString n = it.fileName();
            if (skip.contains(norm(n)))
                continue;
            if (matches(n)) {
                if (hasFiles(p))
                    out.append({p, QString(p).replace(home, QStringLiteral("~")), origin, sure(n)});
            } else if (depth > 0) {
                // Developer/Game layouts: ~/.local/share/<Studio>/<Game>
                QDirIterator inner(p, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
                while (inner.hasNext()) {
                    const QString q = inner.next();
                    if (matches(inner.fileName()) && hasFiles(q))
                        out.append({q, QString(q).replace(home, QStringLiteral("~")), origin, sure(inner.fileName())});
                }
            }
        }
    };
    scan(home + QStringLiteral("/.local/share"), 1, QStringLiteral("suggested"));
    scan(home + QStringLiteral("/.config"), 1, QStringLiteral("suggested"));
    scan(home + QStringLiteral("/.config/unity3d"), 1, QStringLiteral("suggested"));
    scan(home + QStringLiteral("/.local/share/godot/app_userdata"), 0, QStringLiteral("suggested"));
    scan(home + QStringLiteral("/Documents/My Games"), 0, QStringLiteral("suggested"));
}

QJsonObject toJson(const SaveBackup &b)
{
    QJsonArray entries;
    for (const SaveBackup::Entry &e : b.entries)
        entries.append(QJsonObject{{QStringLiteral("index"), e.index},
                                   {QStringLiteral("path"), e.path},
                                   {QStringLiteral("label"), e.label},
                                   {QStringLiteral("origin"), e.origin},
                                   {QStringLiteral("files"), double(e.files)},
                                   {QStringLiteral("bytes"), double(e.bytes)}});
    return {{QStringLiteral("format"), 1},
            {QStringLiteral("key"), b.key},
            {QStringLiteral("name"), b.name},
            {QStringLiteral("kind"), b.kind},
            {QStringLiteral("note"), b.note},
            {QStringLiteral("created"), b.created.toString(Qt::ISODateWithMs)},
            {QStringLiteral("method"), b.method},
            {QStringLiteral("fingerprint"), b.fingerprint},
            {QStringLiteral("files"), double(b.files)},
            {QStringLiteral("bytes"), double(b.bytes)},
            {QStringLiteral("entries"), entries}};
}

bool fromJson(const QString &dir, SaveBackup &b)
{
    QFile f(dir + QStringLiteral("/backup.json"));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("format")).toInt() != 1)
        return false;
    b.key = o.value(QStringLiteral("key")).toString();
    b.name = o.value(QStringLiteral("name")).toString();
    b.kind = o.value(QStringLiteral("kind")).toString();
    b.note = o.value(QStringLiteral("note")).toString();
    b.created = QDateTime::fromString(o.value(QStringLiteral("created")).toString(), Qt::ISODateWithMs);
    b.method = o.value(QStringLiteral("method")).toString();
    b.fingerprint = o.value(QStringLiteral("fingerprint")).toString();
    b.files = qint64(o.value(QStringLiteral("files")).toDouble());
    b.bytes = qint64(o.value(QStringLiteral("bytes")).toDouble());
    for (const QJsonValue &v : o.value(QStringLiteral("entries")).toArray()) {
        const QJsonObject e = v.toObject();
        b.entries.append({e.value(QStringLiteral("index")).toInt(), e.value(QStringLiteral("path")).toString(),
                          e.value(QStringLiteral("label")).toString(), e.value(QStringLiteral("origin")).toString(),
                          qint64(e.value(QStringLiteral("files")).toDouble()), qint64(e.value(QStringLiteral("bytes")).toDouble())});
    }
    return true;
}

// The path itself, or where it leads if it is a symbolic link (which a copy never follows).
QString realPath(const QString &path)
{
    const QFileInfo fi(path);
    if (fi.isSymLink()) {
        const QString target = fi.canonicalFilePath();
        if (!target.isEmpty())
            return target;
    }
    return QDir::cleanPath(path);
}

QString safeKey(const QString &key)
{
    QString k;
    for (const QChar c : key)
        k += (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')) ? c : QLatin1Char('_');
    return k;
}

} // namespace

QString steamSaveKey(quint32 appid)
{
    return (appid >= 0x80000000u ? QStringLiteral("shortcut-") : QStringLiteral("steam-")) + QString::number(appid);
}

QList<SaveSource> discoverSaveSources(const SaveGame &game, const QList<SteamRoot> &roots, const QString &home)
{
    SaveContext ctx;
    ctx.roots = roots;
    ctx.home = home;
    return discoverSaveSources(game, ctx);
}

namespace {

bool isInside(const QString &child, const QString &parent)
{
    return child.startsWith(parent + QLatin1Char('/'));
}

bool hasWildcard(const QString &s)
{
    return s.contains(QLatin1Char('*')) || s.contains(QLatin1Char('?')) || s.contains(QLatin1Char('['));
}

// The manifest's paths for one game, resolved in one place: natively, or inside a prefix.
void addManifestSources(const SaveManifest::Game &mg, const SaveGame &game, const SaveContext &ctx,
                        bool inPrefix, QList<SaveSource> &out)
{
    const QString home = ctx.home;
    const QString user = game.prefix + QStringLiteral("/pfx/drive_c/users/steamuser");
    const QString driveC = game.prefix + QStringLiteral("/pfx/drive_c");
    const QString xdgData = ctx.xdgData.isEmpty() ? home + QStringLiteral("/.local/share") : ctx.xdgData;
    const QString xdgConfig = ctx.xdgConfig.isEmpty() ? home + QStringLiteral("/.config") : ctx.xdgConfig;
    const QString os = inPrefix ? QStringLiteral("windows") : QStringLiteral("linux");
    const QString gameDir = QFileInfo(ctx.installPath).fileName();

    QHash<QString, QString> vars;
    if (inPrefix) {
        vars.insert(QStringLiteral("home"), user);
        vars.insert(QStringLiteral("osUserName"), QStringLiteral("steamuser"));
        vars.insert(QStringLiteral("winAppData"), user + QStringLiteral("/AppData/Roaming"));
        vars.insert(QStringLiteral("winLocalAppData"), user + QStringLiteral("/AppData/Local"));
        vars.insert(QStringLiteral("winLocalAppDataLow"), user + QStringLiteral("/AppData/LocalLow"));
        vars.insert(QStringLiteral("winDocuments"), user + QStringLiteral("/Documents"));
        vars.insert(QStringLiteral("winPublic"), driveC + QStringLiteral("/users/Public"));
        vars.insert(QStringLiteral("winProgramData"), driveC + QStringLiteral("/ProgramData"));
        vars.insert(QStringLiteral("winDir"), driveC + QStringLiteral("/windows"));
    } else {
        vars.insert(QStringLiteral("home"), home);
        vars.insert(QStringLiteral("osUserName"), QFileInfo(home).fileName());
        vars.insert(QStringLiteral("xdgData"), xdgData);
        vars.insert(QStringLiteral("xdgConfig"), xdgConfig);
    }
    if (!ctx.installPath.isEmpty()) {
        vars.insert(QStringLiteral("base"), ctx.installPath);
        vars.insert(QStringLiteral("game"), gameDir);
    }
    vars.insert(QStringLiteral("storeUserId"), QStringLiteral("*"));
    vars.insert(QStringLiteral("storeGameId"), game.appid ? QString::number(game.appid) : QString());

    // A match this broad is a whole folder of other things, never just saves.
    QSet<QString> tooBroad{QDir::cleanPath(home), QDir::cleanPath(user), QDir::cleanPath(driveC), QDir::cleanPath(xdgData),
                           QDir::cleanPath(xdgConfig), QDir::cleanPath(ctx.installPath)};
    for (const QString &v : vars)
        tooBroad.insert(QDir::cleanPath(v));
    QStringList roots;
    for (const SteamRoot &r : ctx.roots)
        roots << r.path;

    static const QRegularExpression placeholder(QStringLiteral("<([A-Za-z]+)>"));
    for (const SaveManifest::File &f : mg.files) {
        if (!f.when.isEmpty()) {
            bool fits = false;
            for (const SaveManifest::When &w : f.when)
                if ((w.os.isEmpty() || w.os == os) && (w.store.isEmpty() || game.custom || w.store == QLatin1String("steam")))
                    fits = true;
            if (!fits)
                continue;
        }
        const bool isSave = f.tags.isEmpty() || f.tags.contains(QLatin1String("save"));
        // <root> stands for each Steam library root; everything else has one value.
        const QStringList rootValues = f.path.contains(QLatin1String("<root>")) ? roots : QStringList{QString()};
        for (const QString &root : rootValues) {
            QString path = f.path;
            path.replace(QLatin1String("<root>"), root);
            bool unknown = false;
            QString resolved;
            qsizetype last = 0;
            for (auto it = placeholder.globalMatch(path); it.hasNext();) {
                const QRegularExpressionMatch m = it.next();
                resolved += path.mid(last, m.capturedStart() - last);
                const QString v = vars.value(m.captured(1));
                if (v.isEmpty()) {
                    unknown = true; // e.g. a Windows-only folder when looking natively
                    break;
                }
                resolved += v;
                last = m.capturedEnd();
            }
            if (unknown)
                continue;
            resolved += path.mid(last);
            resolved.replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (!resolved.startsWith(QLatin1Char('/')))
                continue;
            QStringList hits = globPaths(QDir::cleanPath(resolved), inPrefix);
            // "<folder>/*.sav": the folder, not each file in it, unless that folder is the game's
            // own (or as broad): then the files one by one.
            const QString lastPart = resolved.section(QLatin1Char('/'), -1);
            if (hasWildcard(lastPart) && !lastPart.contains(QLatin1String("**")) && hits.size() > 1) {
                const QString parent = QFileInfo(hits.first()).path();
                bool sameParent = true;
                for (const QString &h : std::as_const(hits))
                    sameParent = sameParent && QFileInfo(h).path() == parent && QFileInfo(h).isFile();
                if (sameParent && !tooBroad.contains(parent) && !isInside(ctx.installPath, parent) && !isInside(home, parent)
                    && !hasWildcard(resolved.section(QLatin1Char('/'), 0, -2)))
                    hits = {parent};
            }
            for (const QString &hit : std::as_const(hits)) {
                if (tooBroad.contains(hit) || isInside(ctx.installPath, hit) || isInside(home, hit) || !hasFiles(hit))
                    continue;
                QString label = hit;
                if (inPrefix && hit.startsWith(driveC + QLatin1Char('/')))
                    label = QStringLiteral("C:\\") + hit.mid(driveC.size() + 1).replace(QLatin1Char('/'), QLatin1Char('\\'));
                else if (!ctx.installPath.isEmpty() && isInside(hit, ctx.installPath))
                    label = QStringLiteral("[") + gameDir + QStringLiteral("]/") + hit.mid(ctx.installPath.size() + 1);
                else if (isInside(hit, home))
                    label = QStringLiteral("~") + hit.mid(home.size());
                out.append({hit, label, QStringLiteral("manifest"), isSave});
            }
        }
    }
}

} // namespace

QStringList globPaths(const QString &pattern, bool caseless, int limit)
{
    const QStringList parts = pattern.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList current{QStringLiteral("")};
    const Qt::CaseSensitivity cs = caseless ? Qt::CaseInsensitive : Qt::CaseSensitive;
    const QDir::Filters all = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
    for (int i = 0; i < parts.size() && !current.isEmpty(); ++i) {
        const QString &part = parts[i];
        QStringList next;
        QSet<QString> seen;
        auto add = [&](const QString &p) {
            if (!seen.contains(p)) {
                seen.insert(p);
                next << p;
            }
        };
        for (const QString &c : std::as_const(current)) {
            const QString dir = c.isEmpty() ? QStringLiteral("/") : c;
            if (part == QLatin1String("**")) {
                add(c);
                QDirIterator it(dir, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
                for (int n = 0; it.hasNext() && n < 5000; ++n)
                    add(it.next());
            } else if (hasWildcard(part)) {
                // One name at a time, never a '/' in it: the path-aware conversion (Qt 6.4) matches it the same way.
                const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(part),
                                            caseless ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
                for (const QString &name : QDir(dir).entryList(all))
                    if (re.match(name).hasMatch())
                        add(c + QLatin1Char('/') + name);
            } else {
                const QString exact = c + QLatin1Char('/') + part;
                if (QFileInfo::exists(exact)) {
                    add(exact);
                } else if (caseless) {
                    for (const QString &name : QDir(dir).entryList(all))
                        if (name.compare(part, cs) == 0)
                            add(c + QLatin1Char('/') + name);
                }
            }
            if (next.size() > limit * 20)
                break;
        }
        current = next;
    }
    if (current.size() > limit)
        current = current.mid(0, limit);
    current.removeAll(QString());
    return current;
}

QList<SaveSource> discoverSaveSources(const SaveGame &game, const SaveContext &ctx)
{
    const QString home = ctx.home;
    const QList<SteamRoot> &roots = ctx.roots;
    // What the manifest knows, exact.
    QList<SaveSource> known;
    if (ctx.manifest) {
        if (const SaveManifest::Game *mg = ctx.manifest->find(game.custom ? 0 : game.appid,
                                                               game.installDir.isEmpty() ? QFileInfo(ctx.installPath).fileName() : game.installDir,
                                                               game.name)) {
            if (!game.prefix.isEmpty() && QFileInfo(game.prefix + QStringLiteral("/pfx")).isDir())
                addManifestSources(*mg, game, ctx, true, known);
            if (game.hasLinuxBuild || game.custom || game.prefix.isEmpty())
                addManifestSources(*mg, game, ctx, false, known);
        }
    }
    QList<SaveSource> out;
    if (!game.prefix.isEmpty() && QFileInfo(game.prefix + QStringLiteral("/pfx")).isDir())
        addPrefixSources(game.prefix, out);
    if (game.appid && !game.custom) {
        for (const SteamRoot &r : roots) {
            const QDir ud(r.path + QStringLiteral("/userdata"));
            for (const QString &user : ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const QString p = ud.filePath(user + QLatin1Char('/') + QString::number(game.appid));
                if (QFileInfo(p).isDir() && hasFiles(p))
                    out.append({p, QCoreApplication::translate("slc", "Steam Cloud files of account %1").arg(user), QStringLiteral("steam-cloud"), true});
            }
        }
    }
    if (!game.custom)
        addNativeGuesses(game, home, out);

    // Exact ones first; one inside another (or inside Steam's Cloud copy) is already in it.
    QList<SaveSource> unique;
    auto covered = [&unique](const QString &p) {
        for (const SaveSource &u : unique)
            if (u.path == p || isInside(p, u.path))
                return true;
        return false;
    };
    for (const SaveSource &s : out)
        if (s.origin == QLatin1String("steam-cloud") && !covered(s.path))
            unique.append(s);
    std::stable_sort(known.begin(), known.end(), [](const SaveSource &a, const SaveSource &b) { return a.path.size() < b.path.size(); });
    QList<SaveSource> exact;
    for (const SaveSource &s : std::as_const(known))
        if (!covered(s.path)) {
            // Inside another known folder: already in it, unless that one is only settings
            // (switched off) and this one holds saves (Skyrim: the folder is config, Saves/ in it is not).
            bool inExact = false;
            for (const SaveSource &e : exact)
                if (e.path == s.path || (isInside(s.path, e.path) && (e.enabled || !s.enabled)))
                    inExact = true;
            if (!inExact)
                exact.append(s);
        }
    unique = exact + unique;
    for (SaveSource s : std::as_const(out)) {
        if (s.origin == QLatin1String("steam-cloud") || covered(s.path))
            continue;
        if (!exact.isEmpty()) {
            // A guess around a known save folder holds more than saves: the exact one does.
            bool holdsKnown = false;
            for (const SaveSource &e : exact)
                if (isInside(e.path, s.path))
                    holdsKnown = true;
            if (holdsKnown)
                continue;
            s.enabled = false; // the manifest knows better; still offered
        }
        unique.append(s);
    }
    return unique;
}

QString defaultSaveStore()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/cairn/save-backups");
}

// What changes when a file's content changes: size and modification time, and also
// the inode change time and the inode. A program can set the modification time back
// (cp -p, touch -d, some games), but every write moves the change time, and nothing
// but the clock can set that. A new file under the old name has a new inode.
QString fileStamp(const QString &path)
{
    struct stat st {};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return QStringLiteral("?");
    return QStringLiteral("%1|%2.%3|%4.%5|%6")
        .arg(qint64(st.st_size))
        .arg(qint64(st.st_mtim.tv_sec)).arg(qint64(st.st_mtim.tv_nsec))
        .arg(qint64(st.st_ctim.tv_sec)).arg(qint64(st.st_ctim.tv_nsec))
        .arg(quint64(st.st_ino));
}

QString saveFingerprint(const QList<SaveSource> &sources)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    h.addData("2"); // the format: a fingerprint made before ctime and inode counted never matches
    for (const SaveSource &s : sources) {
        if (!s.enabled)
            continue;
        h.addData(s.path.toUtf8());
        if (QFileInfo(s.path).isFile()) {
            h.addData(QStringLiteral("|%1").arg(fileStamp(s.path)).toUtf8());
            continue;
        }
        QStringList lines;
        QDirIterator it(s.path, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            lines << f.mid(s.path.size()) + QLatin1Char('|') + fileStamp(f);
        }
        lines.sort();
        h.addData(lines.join(QLatin1Char('\n')).toUtf8());
    }
    return QString::fromLatin1(h.result().toHex());
}

QList<SaveBackup> listSaveBackups(const QString &store, const QString &key)
{
    QList<SaveBackup> out;
    const QDir sd(store);
    const QStringList keys = key.isEmpty() ? sd.entryList(QDir::Dirs | QDir::NoDotAndDotDot) : QStringList{safeKey(key)};
    for (const QString &k : keys) {
        const QDir kd(sd.filePath(k));
        for (const QString &id : kd.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (id.endsWith(QLatin1String(".partial")))
                continue;
            SaveBackup b;
            b.id = id;
            b.dir = kd.filePath(id);
            b.store = store;
            if (fromJson(b.dir, b))
                out.append(b);
        }
    }
    std::sort(out.begin(), out.end(), [](const SaveBackup &a, const SaveBackup &b) {
        return a.created != b.created ? a.created > b.created : a.id > b.id;
    });
    return out;
}

namespace {

int g_lockWait = 60 * 1000;

// One backup or restore of a game's saves at a time, across threads and processes (the
// window and the cairn-watch service): a backup taken while a restore swaps folders
// would hold half of each.
class SavesLock {
public:
    SavesLock(const QString &store, const QString &key)
        : m_path(store + QStringLiteral("/.locks/") + safeKeyName(key) + QStringLiteral(".lock")), m_lock(m_path)
    {
        QDir().mkpath(QFileInfo(m_path).path());
        m_lock.setStaleLockTime(0); // only a live holder counts
        m_ok = m_lock.tryLock(g_lockWait);
    }
    bool ok() const { return m_ok; }
    static QString busy()
    {
        return QCoreApplication::translate("slc", "another backup or restore of these saves is running; try again when it is done");
    }

private:
    static QString safeKeyName(const QString &key)
    {
        QString k;
        for (const QChar c : key)
            k += (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')) ? c : QLatin1Char('_');
        return k;
    }
    QString m_path;
    QLockFile m_lock;
    bool m_ok = false;
};

SaveBackupResult backupSavesLocked(const SaveGame &game, const QList<SaveSource> &sources, const QString &store,
                                   const QString &kind, const QString &note, bool skipIfUnchanged,
                                   const std::atomic_bool *cancel, const CopyProgress &progress);

} // namespace

void setSavesLockWait(int ms) { g_lockWait = ms; }

SaveBackupResult backupSaves(const SaveGame &game, const QList<SaveSource> &sources, const QString &store,
                             const QString &kind, const QString &note, bool skipIfUnchanged,
                             const std::atomic_bool *cancel, const CopyProgress &progress)
{
    QDir().mkpath(store);
    SavesLock lock(store, game.key);
    if (!lock.ok()) {
        SaveBackupResult r;
        r.error = SavesLock::busy();
        return r;
    }
    return backupSavesLocked(game, sources, store, kind, note, skipIfUnchanged, cancel, progress);
}

namespace {

SaveBackupResult backupSavesLocked(const SaveGame &game, const QList<SaveSource> &sources, const QString &store,
                                   const QString &kind, const QString &note, bool skipIfUnchanged,
                                   const std::atomic_bool *cancel, const CopyProgress &progress)
{
    SaveBackupResult r;
    QList<SaveSource> todo;
    for (const SaveSource &s : sources)
        if (s.enabled && (QFileInfo(s.path).isDir() || QFileInfo(s.path).isFile()))
            todo.append(s);
    if (todo.isEmpty()) {
        r.error = QCoreApplication::translate("slc", "no save folder is selected for this game");
        return r;
    }
    const QString fp = saveFingerprint(todo);
    if (skipIfUnchanged) {
        const QList<SaveBackup> existing = listSaveBackups(store, game.key);
        if (!existing.isEmpty() && existing.first().fingerprint == fp) {
            r.ok = true;
            r.skipped = true;
            r.backup = existing.first();
            return r;
        }
    }
    const QString keyDir = store + QLatin1Char('/') + safeKey(game.key);
    if (!QDir().mkpath(keyDir)) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(keyDir);
        return r;
    }
    const QDateTime now = QDateTime::currentDateTime();
    QString id = now.toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int n = 2; QFileInfo::exists(keyDir + QLatin1Char('/') + id) || QFileInfo::exists(keyDir + QLatin1Char('/') + id + QStringLiteral(".partial")); ++n)
        id = now.toString(QStringLiteral("yyyyMMdd-HHmmss")) + QLatin1Char('-') + QString::number(n);
    const QString partial = keyDir + QLatin1Char('/') + id + QStringLiteral(".partial");
    if (!QDir().mkpath(partial + QStringLiteral("/data"))) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(partial);
        return r;
    }
    SaveBackup b;
    b.id = id;
    b.store = store;
    b.key = game.key;
    b.name = game.name;
    b.kind = kind;
    b.note = note;
    b.created = now;
    b.fingerprint = fp;
    bool reflinked = false, copied = false;
    qint64 doneFiles = 0, doneBytes = 0;
    for (int i = 0; i < todo.size(); ++i) {
        // A save folder can be a link to another disk (common on a Steam Deck): copy what it points at.
        const CopyResult c = copyTree(realPath(todo[i].path), partial + QStringLiteral("/data/") + QString::number(i), cancel,
                                      [&](qint64 f, qint64 by) {
                                          if (progress)
                                              progress(doneFiles + f, doneBytes + by);
                                      });
        if (!c.ok) {
            QString rmErr;
            if (!removeTree(partial, keyDir, &rmErr))
                r.error = QCoreApplication::translate("slc", "%1; the unfinished copy is still at %2 (%3)").arg(c.error, partial, rmErr);
            else
                r.error = c.error;
            return r;
        }
        reflinked = reflinked || c.reflinked;
        copied = copied || c.copied;
        doneFiles += c.files;
        doneBytes += c.bytes;
        b.entries.append({i, todo[i].path, todo[i].label, todo[i].origin, c.files, c.bytes});
    }
    b.files = doneFiles;
    b.bytes = doneBytes;
    b.method = reflinked && copied ? QStringLiteral("reflink+copy") : reflinked ? QStringLiteral("reflink") : QStringLiteral("copy");
    QSaveFile jf(partial + QStringLiteral("/backup.json"));
    if (!jf.open(QIODevice::WriteOnly) || jf.write(QJsonDocument(toJson(b)).toJson()) < 0 || !jf.commit()) {
        const QString why = QCoreApplication::translate("slc", "cannot write backup.json: %1").arg(jf.errorString());
        QString rmErr;
        r.error = removeTree(partial, keyDir, &rmErr)
            ? why
            : QCoreApplication::translate("slc", "%1; the unfinished copy is still at %2 (%3)").arg(why, partial, rmErr);
        return r;
    }
    b.dir = keyDir + QLatin1Char('/') + id;
    QString err;
    if (!renamePath(partial, b.dir, &err)) {
        r.error = err;
        return r;
    }
    r.ok = true;
    r.backup = b;
    return r;
}

} // namespace

bool deleteSaveBackup(const SaveBackup &b, QString *error)
{
    if (!QFileInfo::exists(b.dir + QStringLiteral("/backup.json"))) {
        if (error)
            *error = QCoreApplication::translate("slc", "%1 does not look like a save backup").arg(b.dir);
        return false;
    }
    if (!removeTree(b.dir, b.store, error))
        return false;
    QDir().rmdir(QFileInfo(b.dir).path());
    return true;
}

QList<SaveBackup> pruneSaveBackups(const QString &store, const QString &key, int keepLast, QString *error)
{
    QList<SaveBackup> gone;
    if (keepLast <= 0)
        return gone;
    int kept = 0;
    for (const SaveBackup &b : listSaveBackups(store, key)) { // newest first
        if (b.kind == QLatin1String("before-restore") || b.kind == QLatin1String("before-cleanup"))
            continue;
        if (++kept <= keepLast)
            continue;
        if (deleteSaveBackup(b, error))
            gone.append(b);
    }
    return gone;
}

SaveRestoreResult restoreSaves(const SaveBackup &backup, const SaveGame &game, const QString &store,
                               const std::atomic_bool *cancel, const CopyProgress &progress)
{
    SaveRestoreResult r;
    QDir().mkpath(store);
    SavesLock lock(store, game.key);
    if (!lock.ok()) {
        r.error = SavesLock::busy();
        return r;
    }
    // Save what is there now, so the restore can be undone.
    QList<SaveSource> current;
    for (const SaveBackup::Entry &e : backup.entries)
        if (QFileInfo(e.path).isDir() || QFileInfo(e.path).isFile())
            current.append({e.path, e.label, e.origin, true});
    if (!current.isEmpty()) {
        const SaveBackupResult safety = backupSavesLocked(game, current, store, QStringLiteral("before-restore"),
                                                    QCoreApplication::translate("slc", "Before restoring %1").arg(backup.id), false, cancel, {});
        if (!safety.ok) {
            r.error = QCoreApplication::translate("slc", "could not back up the current saves first, nothing was changed: %1").arg(safety.error);
            return r;
        }
        r.safety = safety.backup;
    }
    QStringList warnings;
    for (const SaveBackup::Entry &e : backup.entries) {
        // Put the saves back where the link points, and keep the link.
        const QString target = realPath(e.path);
        const QString parent = QFileInfo(target).path();
        const QString staging = target + QStringLiteral(".cairn-restoring");
        if (QFileInfo::exists(staging)) {
            r.error = QCoreApplication::translate("slc", "%1 already exists, probably from an interrupted restore. Look inside and remove it by hand.").arg(staging);
            break;
        }
        if (!QDir().mkpath(parent)) {
            r.error = QCoreApplication::translate("slc", "cannot create %1").arg(parent);
            break;
        }
        const CopyResult c = copyTree(backup.dataDir(e.index), staging, cancel, progress);
        if (!c.ok) {
            QString rmErr;
            if (QFileInfo::exists(staging) && !removeTree(staging, parent, &rmErr))
                warnings << QCoreApplication::translate("slc", "the unfinished copy is still at %1 (%2)").arg(staging, rmErr);
            r.error = QCoreApplication::translate("slc", "copying %1 back failed: %2").arg(e.label, c.error);
            break;
        }
        QString err;
        if (QFileInfo::exists(target)) {
            if (!exchangePaths(staging, target, &err)) {
                QString rmErr;
                r.error = QCoreApplication::translate("slc", "swapping %1 failed: %2").arg(e.label, err);
                // Left behind, it would block every later restore of this folder: say where it is.
                if (!removeTree(staging, parent, &rmErr))
                    r.error += QStringLiteral("; ") + QCoreApplication::translate("slc", "the unfinished copy is still at %1 (%2)").arg(staging, rmErr);
                break;
            }
            if (!removeTree(staging, parent, &err))
                warnings << QCoreApplication::translate("slc", "the replaced folder is still at %1 (%2)").arg(staging, err);
        } else if (!renamePath(staging, target, &err)) {
            r.error = QCoreApplication::translate("slc", "moving %1 into place failed: %2").arg(e.label, err);
            break;
        }
        r.restored << target;
    }
    r.warning = warnings.join(QStringLiteral("; "));
    r.ok = r.error.isEmpty();
    return r;
}

} // namespace slc
