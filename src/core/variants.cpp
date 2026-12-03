// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "variants.h"

#include "sizes.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <sys/stat.h>

namespace slc {

namespace {

struct Ids {
    quint64 dev = 0, ino = 0;
    bool ok = false;
};

Ids ids(const QString &path)
{
    struct stat st {};
    if (lstat(QFile::encodeName(path).constData(), &st) != 0)
        return {};
    return {quint64(st.st_dev), quint64(st.st_ino), true};
}

QString indexPath(const VariantSet &s) { return s.appDir() + QStringLiteral("/variants.json"); }

QJsonObject toJson(const Variant &v)
{
    return {{QStringLiteral("id"), v.id},
            {QStringLiteral("name"), v.name},
            {QStringLiteral("created"), v.created.toString(Qt::ISODate)},
            {QStringLiteral("savedAt"), v.savedAt.toString(Qt::ISODate)},
            {QStringLiteral("buildId"), v.buildId},
            {QStringLiteral("files"), double(v.files)},
            {QStringLiteral("bytes"), double(v.bytes)},
            {QStringLiteral("method"), v.method}};
}

Variant fromJson(const QJsonObject &o)
{
    Variant v;
    v.id = o.value(QStringLiteral("id")).toString();
    v.name = o.value(QStringLiteral("name")).toString();
    v.created = QDateTime::fromString(o.value(QStringLiteral("created")).toString(), Qt::ISODate);
    v.savedAt = QDateTime::fromString(o.value(QStringLiteral("savedAt")).toString(), Qt::ISODate);
    v.buildId = o.value(QStringLiteral("buildId")).toString();
    v.files = qint64(o.value(QStringLiteral("files")).toDouble());
    v.bytes = qint64(o.value(QStringLiteral("bytes")).toDouble());
    v.method = o.value(QStringLiteral("method")).toString();
    return v;
}

// `pending` records a switch in progress so an interruption can be finished later.
bool save(const VariantSet &s, QString *error, const QJsonObject &pending = {})
{
    if (!QDir().mkpath(s.appDir())) {
        if (error)
            *error = QCoreApplication::translate("slc", "cannot create %1").arg(s.appDir());
        return false;
    }
    QJsonArray list;
    for (const Variant &v : s.variants)
        list.append(toJson(v));
    QJsonObject o{{QStringLiteral("format"), 1},
                  {QStringLiteral("appid"), double(s.appid)},
                  {QStringLiteral("appName"), s.appName},
                  {QStringLiteral("installPath"), s.installPath},
                  {QStringLiteral("live"), s.liveId},
                  {QStringLiteral("variants"), list}};
    if (!pending.isEmpty())
        o.insert(QStringLiteral("switching"), pending);
    QSaveFile f(indexPath(s));
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    f.write(QJsonDocument(o).toJson());
    if (!f.commit()) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return true;
}

QString newId(const VariantSet &s)
{
    const QString base = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString id = base;
    for (int n = 2; s.find(id) || QFileInfo::exists(s.dataDir(id)); ++n)
        id = base + QLatin1Char('-') + QString::number(n);
    return id;
}

void markLive(VariantSet &s)
{
    for (Variant &v : s.variants)
        v.live = v.id == s.liveId;
}

Variant *findMut(VariantSet &s, const QString &id)
{
    for (Variant &v : s.variants)
        if (v.id == id)
            return &v;
    return nullptr;
}

} // namespace

const Variant *VariantSet::find(const QString &id) const
{
    for (const Variant &v : variants)
        if (v.id == id)
            return &v;
    return nullptr;
}

QString variantStoreFor(const QString &libraryPath)
{
    return QDir::cleanPath(libraryPath) + QStringLiteral("/.cairn/variants");
}

VariantSet loadVariants(const QString &store, quint32 appid, const QString &appName, const QString &installPath,
                        QString *error)
{
    VariantSet s;
    s.store = store;
    s.appid = appid;
    s.appName = appName;
    s.installPath = QDir::cleanPath(installPath);
    QFile f(indexPath(s));
    if (!f.open(QIODevice::ReadOnly))
        return s; // no variants yet
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("format")).toInt() != 1) {
        if (error)
            *error = QCoreApplication::translate("slc", "%1 is not a variants file this version understands").arg(f.fileName());
        return s;
    }
    s.liveId = o.value(QStringLiteral("live")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("variants")).toArray())
        s.variants.append(fromJson(v.toObject()));

    // Finish a switch that stopped half-way: the inode of the formerly live folder
    // tells which renames already happened.
    const QJsonObject sw = o.value(QStringLiteral("switching")).toObject();
    if (!sw.isEmpty()) {
        const QString from = sw.value(QStringLiteral("from")).toString();
        const QString to = sw.value(QStringLiteral("to")).toString();
        const quint64 liveIno = quint64(sw.value(QStringLiteral("liveIno")).toDouble());
        const QString build = sw.value(QStringLiteral("buildId")).toString();
        const Ids atTo = ids(s.dataDir(to));
        const Ids atFrom = ids(s.dataDir(from));
        bool exchanged = false;
        if (atTo.ok && atTo.ino == liveIno) {
            // The swap happened; the formerly live files still wait under the new variant's name.
            QString err;
            if (!renamePath(s.dataDir(to), s.dataDir(from), &err)) {
                // Half done and still stuck: say so, keep the journal (no save), and change nothing else.
                s.liveId = to;
                s.pending = true;
                s.note = QCoreApplication::translate("slc", "A switch to \"%1\" stopped half-way and could not be finished: %2. "
                                                            "The game folder already holds \"%1\". Nothing else can be changed "
                                                            "until it is finished; it is tried again each time.")
                             .arg(s.find(to) ? s.find(to)->name : to, err);
                if (error)
                    *error = QCoreApplication::translate("slc", "could not finish an interrupted switch: %1").arg(err);
                markLive(s);
                return s;
            }
            exchanged = true;
        } else if (atFrom.ok && atFrom.ino == liveIno) {
            exchanged = true;
        }
        if (exchanged) {
            s.liveId = to;
            if (Variant *v = findMut(s, from)) {
                v->savedAt = QDateTime::currentDateTime();
                v->buildId = build;
            }
            s.note = QCoreApplication::translate("slc", "A switch to \"%1\" was interrupted and has been completed.")
                         .arg(s.find(to) ? s.find(to)->name : to);
        } else {
            s.note = QCoreApplication::translate("slc", "A switch was interrupted before it changed anything; nothing was changed.");
        }
        // Only now may the journal go. If writing fails it stays, and the next load does this again.
        QString err;
        if (!save(s, &err)) {
            s.pending = true;
            if (error)
                *error = QCoreApplication::translate("slc", "could not record the finished switch: %1").arg(err);
        }
    }
    markLive(s);
    return s;
}

bool canSwap(const VariantSet &s, QString *why)
{
    const Ids game = ids(s.installPath);
    if (!game.ok) {
        if (why)
            *why = QCoreApplication::translate("slc", "the game folder %1 does not exist").arg(s.installPath);
        return false;
    }
    // The store's parent (the library) decides where new data folders land.
    QString probe = s.appDir();
    while (!QFileInfo::exists(probe))
        probe = QFileInfo(probe).path();
    const Ids store = ids(probe);
    if (!store.ok || store.dev != game.dev) {
        if (why)
            *why = QStringLiteral("%1 and the game folder are on different filesystems or Btrfs subvolumes, so "
                                  "they cannot be swapped with a rename")
                       .arg(probe);
        return false;
    }
    return true;
}

bool startVariants(VariantSet &s, const QString &name, const QString &buildId, QString *error)
{
    if (s.pending) {
        if (error)
            *error = QCoreApplication::translate("slc", "an interrupted switch has to be finished first");
        return false;
    }
    if (s.started()) {
        if (error)
            *error = QCoreApplication::translate("slc", "variants are already set up for this game");
        return false;
    }
    if (!QFileInfo(s.installPath).isDir()) {
        if (error)
            *error = QCoreApplication::translate("slc", "the game folder %1 does not exist").arg(s.installPath);
        return false;
    }
    Variant v;
    v.id = newId(s);
    v.name = name;
    v.created = v.savedAt = QDateTime::currentDateTime();
    v.buildId = buildId;
    v.method = QStringLiteral("live");
    const DirSize ds = measureDirectory(s.installPath);
    v.files = ds.files;
    v.bytes = ds.apparent;
    s.variants.append(v);
    s.liveId = v.id;
    markLive(s);
    return save(s, error);
}

VariantCopyResult duplicateLive(VariantSet &s, const QString &name, const QString &buildId,
                                const std::atomic_bool *cancel, const CopyProgress &progress)
{
    VariantCopyResult r;
    if (s.pending) {
        r.error = QCoreApplication::translate("slc", "an interrupted switch has to be finished first");
        return r;
    }
    if (!s.started()) {
        r.error = QCoreApplication::translate("slc", "name the current files first");
        return r;
    }
    if (!QDir().mkpath(s.appDir())) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(s.appDir());
        return r;
    }
    QString why;
    if (!canSwap(s, &why)) {
        r.error = why;
        return r;
    }
    Variant v;
    v.id = newId(s);
    v.name = name;
    v.created = v.savedAt = QDateTime::currentDateTime();
    v.buildId = buildId;
    const QString partial = s.dataDir(v.id) + QStringLiteral(".partial");
    const CopyResult c = copyTree(s.installPath, partial, cancel, progress);
    if (!c.ok) {
        QString rmErr;
        if (QFileInfo::exists(partial) && !removeTree(partial, s.appDir(), &rmErr))
            r.error = QCoreApplication::translate("slc", "%1; the unfinished copy is still at %2 (%3)").arg(c.error, partial, rmErr);
        else
            r.error = c.error;
        return r;
    }
    QString err;
    if (!renamePath(partial, s.dataDir(v.id), &err)) {
        r.error = err;
        return r;
    }
    v.files = c.files;
    v.bytes = c.bytes;
    v.method = c.method();
    s.variants.append(v);
    markLive(s);
    if (!save(s, &r.error))
        return r;
    r.ok = true;
    r.variant = v;
    return r;
}

SwitchResult switchVariant(VariantSet &s, const QString &id, const QString &buildId)
{
    SwitchResult r;
    if (s.pending) {
        r.error = QCoreApplication::translate("slc", "an interrupted switch has to be finished first");
        return r;
    }
    if (!s.find(id)) {
        r.error = QCoreApplication::translate("slc", "no such variant");
        return r;
    }
    if (id == s.liveId) {
        r.ok = true;
        return r;
    }
    const QString from = s.liveId;
    const QString target = s.dataDir(id);
    if (!QFileInfo(target).isDir()) {
        r.error = QCoreApplication::translate("slc", "the stored files of this variant are missing: %1").arg(target);
        return r;
    }
    if (QFileInfo::exists(s.dataDir(from))) {
        r.error = QCoreApplication::translate("slc", "%1 already exists; look inside before switching").arg(s.dataDir(from));
        return r;
    }
    QString why;
    if (!canSwap(s, &why)) {
        r.error = why;
        return r;
    }
    const Ids live = ids(s.installPath);
    const QJsonObject pending{{QStringLiteral("from"), from},
                              {QStringLiteral("to"), id},
                              {QStringLiteral("liveIno"), double(live.ino)},
                              {QStringLiteral("buildId"), buildId}};
    if (!save(s, &r.error, pending))
        return r;
    QString err;
    if (!exchangePaths(s.installPath, target, &err)) {
        save(s, nullptr);
        r.error = QCoreApplication::translate("slc", "swapping folders failed, nothing was changed: %1").arg(err);
        return r;
    }
    r.changed = true;
    // `target` now holds the files that were live; give them their own name.
    if (!renamePath(target, s.dataDir(from), &err)) {
        r.error = QStringLiteral("the switch is half done (%1). It will be finished the next time the variants "
                                 "of this game are opened.").arg(err);
        return r;
    }
    if (Variant *v = findMut(s, from)) {
        v->savedAt = QDateTime::currentDateTime();
        v->buildId = buildId;
    }
    s.liveId = id;
    markLive(s);
    if (!save(s, &r.error))
        return r;
    r.ok = true;
    return r;
}

bool renameVariant(VariantSet &s, const QString &id, const QString &name, QString *error)
{
    if (s.pending) {
        if (error)
            *error = QCoreApplication::translate("slc", "an interrupted switch has to be finished first");
        return false;
    }
    Variant *v = findMut(s, id);
    if (!v) {
        if (error)
            *error = QCoreApplication::translate("slc", "no such variant");
        return false;
    }
    v->name = name;
    return save(s, error);
}

bool deleteVariant(VariantSet &s, const QString &id, QString *error)
{
    if (s.pending) {
        if (error)
            *error = QCoreApplication::translate("slc", "an interrupted switch has to be finished first");
        return false;
    }
    if (id == s.liveId) {
        if (error)
            *error = QCoreApplication::translate("slc", "the live variant is the game itself; switch to another one first");
        return false;
    }
    if (!s.find(id)) {
        if (error)
            *error = QCoreApplication::translate("slc", "no such variant");
        return false;
    }
    if (QFileInfo::exists(s.dataDir(id)) && !removeTree(s.dataDir(id), s.appDir(), error))
        return false;
    s.variants.removeIf([&id](const Variant &v) { return v.id == id; });
    // With only the live variant left there is nothing to switch to; keep it named anyway.
    return save(s, error);
}

UseCheck checkPathUse(const QString &path, const QString &procRoot)
{
    UseCheck u;
    const QString root = resolvePath(path);
    auto inside = [&root](const QString &p) {
        return !p.isEmpty() && (p == root || p.startsWith(root + QLatin1Char('/')));
    };
    const QDir proc(procRoot);
    for (const QString &pidText : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const int pid = pidText.toInt(&ok);
        if (!ok)
            continue;
        const QString base = proc.filePath(pidText);
        QFile commF(base + QStringLiteral("/comm"));
        const QString comm = commF.open(QIODevice::ReadOnly) ? QString::fromUtf8(commF.readAll()).trimmed() : QString();
        if (comm == QLatin1String("steam"))
            u.steamPids << pid;
        QString reason;
        if (inside(QFileInfo(base + QStringLiteral("/exe")).symLinkTarget()))
            reason = QCoreApplication::translate("slc", "runs a program from the game folder");
        else if (inside(QFileInfo(base + QStringLiteral("/cwd")).symLinkTarget()))
            reason = QCoreApplication::translate("slc", "works in the game folder");
        else {
            QFile cmd(base + QStringLiteral("/cmdline"));
            if (cmd.open(QIODevice::ReadOnly))
                for (QByteArray arg : cmd.readAll().split('\0')) {
                    // Wine sees the Linux root as Z:, so Z:\home\... is /home/...
                    if (arg.size() > 3 && (arg[0] == 'Z' || arg[0] == 'z') && arg[1] == ':' && arg[2] == '\\')
                        arg = arg.mid(2).replace('\\', '/');
                    if (arg.startsWith('/') && inside(QDir::cleanPath(QFile::decodeName(arg)))) {
                        reason = QCoreApplication::translate("slc", "was started with a file from the game folder");
                        break;
                    }
                }
        }
        if (!reason.isEmpty())
            u.users.append({pid, comm, reason});
    }
    return u;
}

QList<int> processesNamed(const QString &fileName, const QString &procRoot)
{
    QList<int> out;
    const QString want = fileName.toLower();
    if (want.isEmpty())
        return out;
    auto baseName = [](QString p) {
        p.replace(QLatin1Char('\\'), QLatin1Char('/'));
        return p.mid(p.lastIndexOf(QLatin1Char('/')) + 1).toLower();
    };
    const QDir proc(procRoot);
    for (const QString &pidText : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const int pid = pidText.toInt(&ok);
        if (!ok)
            continue;
        const QString base = proc.filePath(pidText);
        if (baseName(QFileInfo(base + QStringLiteral("/exe")).symLinkTarget()) == want) {
            out << pid;
            continue;
        }
        QFile cmd(base + QStringLiteral("/cmdline"));
        if (cmd.open(QIODevice::ReadOnly)) {
            const QByteArray argv0 = cmd.read(4096).split('\0').value(0);
            if (!argv0.isEmpty() && baseName(QString::fromUtf8(argv0)) == want) {
                out << pid;
                continue;
            }
        }
        // comm is cut to 15 characters, so it only tells for short names.
        QFile comm(base + QStringLiteral("/comm"));
        if (want.size() <= 15 && comm.open(QIODevice::ReadOnly)
            && QString::fromUtf8(comm.readAll()).trimmed().toLower() == want)
            out << pid;
    }
    return out;
}

} // namespace slc
