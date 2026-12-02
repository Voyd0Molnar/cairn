// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "saves.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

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
        QStringLiteral("comms"), QStringLiteral("virtualstore"), QStringLiteral("gameanalytics")};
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
            if (n == want || (want.size() >= 6 && (n.contains(want) || (want.contains(n) && n.size() >= 6))))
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
    addNativeGuesses(game, home, out);
    // The same folder can turn up twice (a guess that is also in the prefix).
    QList<SaveSource> unique;
    QSet<QString> seen;
    for (const SaveSource &s : out)
        if (!seen.contains(s.path)) {
            seen.insert(s.path);
            unique.append(s);
        }
    return unique;
}

QString defaultSaveStore()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/cairn/save-backups");
}

QString saveFingerprint(const QList<SaveSource> &sources)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    for (const SaveSource &s : sources) {
        if (!s.enabled)
            continue;
        h.addData(s.path.toUtf8());
        QStringList lines;
        QDirIterator it(s.path, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            lines << QStringLiteral("%1|%2|%3").arg(fi.filePath().mid(s.path.size()), QString::number(fi.size()),
                                                     QString::number(fi.lastModified().toMSecsSinceEpoch()));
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

SaveBackupResult backupSaves(const SaveGame &game, const QList<SaveSource> &sources, const QString &store,
                             const QString &kind, const QString &note, bool skipIfUnchanged,
                             const std::atomic_bool *cancel, const CopyProgress &progress)
{
    SaveBackupResult r;
    QList<SaveSource> todo;
    for (const SaveSource &s : sources)
        if (s.enabled && QFileInfo(s.path).isDir())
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
        const CopyResult c = copyTree(todo[i].path, partial + QStringLiteral("/data/") + QString::number(i), cancel,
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
        QString rmErr;
        removeTree(partial, keyDir, &rmErr);
        r.error = QCoreApplication::translate("slc", "cannot write backup.json: %1").arg(jf.errorString());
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
    // Save what is there now, so the restore can be undone.
    QList<SaveSource> current;
    for (const SaveBackup::Entry &e : backup.entries)
        if (QFileInfo(e.path).isDir())
            current.append({e.path, e.label, e.origin, true});
    if (!current.isEmpty()) {
        const SaveBackupResult safety = backupSaves(game, current, store, QStringLiteral("before-restore"),
                                                    QCoreApplication::translate("slc", "Before restoring %1").arg(backup.id), false, cancel, {});
        if (!safety.ok) {
            r.error = QCoreApplication::translate("slc", "could not back up the current saves first, nothing was changed: %1").arg(safety.error);
            return r;
        }
        r.safety = safety.backup;
    }
    QStringList warnings;
    for (const SaveBackup::Entry &e : backup.entries) {
        const QString target = QDir::cleanPath(e.path);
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
        if (QFileInfo(target).isDir()) {
            if (!exchangePaths(staging, target, &err)) {
                QString rmErr;
                removeTree(staging, parent, &rmErr);
                r.error = QCoreApplication::translate("slc", "swapping %1 failed: %2").arg(e.label, err);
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
