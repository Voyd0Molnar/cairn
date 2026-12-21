// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "restore.h"

#include "sizes.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace slc {

namespace {

QString readSmall(const QString &path, qint64 max = 4096)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.read(max)).trimmed();
}

bool writeJson(const QString &path, const RestorePoint &p, QString *error)
{
    const QJsonObject o{
        {QStringLiteral("format"), 1},
        {QStringLiteral("appid"), double(p.appid)},
        {QStringLiteral("appName"), p.appName},
        {QStringLiteral("label"), p.label},
        {QStringLiteral("kind"), p.kind},
        {QStringLiteral("created"), p.created.toString(Qt::ISODateWithMs)},
        {QStringLiteral("method"), p.method},
        {QStringLiteral("protonVersion"), p.protonVersion},
        {QStringLiteral("configInfo"), p.configInfo},
        {QStringLiteral("sourcePath"), p.sourcePath},
        {QStringLiteral("files"), double(p.files)},
        {QStringLiteral("bytes"), double(p.bytes)},
        {QStringLiteral("reflinked"), double(p.reflinked)},
        {QStringLiteral("copied"), double(p.copied)},
        {QStringLiteral("skipped"), double(p.skipped)},
    };
    QSaveFile f(path);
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

bool readJson(const QString &dir, RestorePoint &p)
{
    QFile f(dir + QStringLiteral("/point.json"));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("format")).toInt() != 1)
        return false;
    p.appid = quint32(o.value(QStringLiteral("appid")).toDouble());
    p.appName = o.value(QStringLiteral("appName")).toString();
    p.label = o.value(QStringLiteral("label")).toString();
    p.kind = o.value(QStringLiteral("kind")).toString();
    p.created = QDateTime::fromString(o.value(QStringLiteral("created")).toString(), Qt::ISODateWithMs);
    p.method = o.value(QStringLiteral("method")).toString();
    p.protonVersion = o.value(QStringLiteral("protonVersion")).toString();
    p.configInfo = o.value(QStringLiteral("configInfo")).toString();
    p.sourcePath = o.value(QStringLiteral("sourcePath")).toString();
    p.files = qint64(o.value(QStringLiteral("files")).toDouble());
    p.bytes = qint64(o.value(QStringLiteral("bytes")).toDouble());
    p.reflinked = qint64(o.value(QStringLiteral("reflinked")).toDouble());
    p.copied = qint64(o.value(QStringLiteral("copied")).toDouble());
    p.skipped = qint64(o.value(QStringLiteral("skipped")).toDouble());
    return QFileInfo(p.dataDir()).isDir();
}

// The nearest existing folder decides which filesystem a not-yet-created path lands on.
QString existingAncestor(QString path)
{
    while (!path.isEmpty() && !QFileInfo::exists(path))
        path = QFileInfo(path).path();
    return path;
}

bool sameFilesystem(const MountTable &mounts, const QString &a, const QString &b)
{
    const Mount ma = mounts.find(existingAncestor(a));
    const Mount mb = mounts.find(existingAncestor(b));
    return ma.valid && mb.valid && ma.source == mb.source && ma.fsType == mb.fsType;
}

} // namespace

qint64 copyCost(const QString &src, const QString &dst, const MountTable &mounts, qint64 knownBytes)
{
    if (sameFilesystem(mounts, src, dst) && mounts.find(existingAncestor(src)).supportsReflink()
        && probeClone(src, existingAncestor(dst)) != CloneProbe::Fails)
        return 0;
    return knownBytes >= 0 ? knownBytes : measureDirectory(src).apparent;
}

QString spaceShortage(const QString &dir, qint64 bytes)
{
    if (bytes <= 0)
        return {};
    constexpr qint64 margin = 256ll << 20;
    const SpaceInfo s = spaceFor(existingAncestor(dir));
    if (s.available < 0 || bytes + margin <= s.available)
        return {};
    return QCoreApplication::translate("slc", "not enough space in %1: %2 needed, %3 free")
        .arg(existingAncestor(dir), formatBytes(bytes + margin), formatBytes(s.available));
}

QList<RestorePoint> restorePointsToPrune(const QStringList &stores, quint32 appid, int keepLast,
                                         const QStringList &protect, int upcoming)
{
    QList<RestorePoint> old;
    if (keepLast <= 0)
        return old;
    QStringList safe;
    for (const QString &dir : protect)
        safe << QFileInfo(dir).canonicalFilePath();
    int kept = upcoming;
    for (const RestorePoint &p : listRestorePoints(stores)) { // newest first
        if (p.appid != appid || p.kind != QLatin1String("before-restore"))
            continue;
        if (kept < keepLast || safe.contains(QFileInfo(p.dir).canonicalFilePath()))
            ++kept;
        else
            old << p;
    }
    return old;
}

PruneResult pruneRestorePoints(const QStringList &stores, quint32 appid, int keepLast, const QStringList &protect)
{
    PruneResult r;
    for (const RestorePoint &p : restorePointsToPrune(stores, appid, keepLast, protect)) {
        QString err;
        if (deleteRestorePoint(p, &err))
            r.deleted << p;
        else
            r.errors << QStringLiteral("%1: %2").arg(p.dir, err);
    }
    return r;
}

QString defaultUserStore()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/cairn/restore-points");
}

StoreChoice storeFor(const QString &prefixPath, const QString &libraryPath, const MountTable &mounts,
                     const QString &userStore)
{
    StoreChoice c;
    const QString user = userStore.isEmpty() ? defaultUserStore() : userStore;
    const Mount pm = mounts.find(prefixPath);
    if (sameFilesystem(mounts, user, prefixPath)) {
        c.store = user;
        c.reason = QCoreApplication::translate("slc", "your data folder is on the same filesystem as the prefix");
    } else {
        c.store = libraryPath + QStringLiteral("/.cairn/restore-points");
        c.reason = QCoreApplication::translate("slc", "next to the library, so the copy stays on the prefix's disk");
    }
    c.reflinkLikely = pm.supportsReflink();
    return c;
}

QList<RestorePoint> listRestorePoints(const QStringList &stores)
{
    QList<RestorePoint> out;
    QStringList seen;
    for (const QString &store : stores) {
        const QString canon = QFileInfo(store).canonicalFilePath();
        if (canon.isEmpty() || seen.contains(canon))
            continue;
        seen << canon;
        const QDir sd(store);
        for (const QString &app : sd.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QDir ad(sd.filePath(app));
            for (const QString &id : ad.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                if (id.endsWith(QLatin1String(".partial")))
                    continue;
                RestorePoint p;
                p.id = id;
                p.dir = ad.filePath(id);
                p.store = store;
                if (readJson(p.dir, p))
                    out.append(p);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const RestorePoint &a, const RestorePoint &b) {
        // Two points made within one millisecond keep their order through the id suffix.
        return a.created != b.created ? a.created > b.created : a.id > b.id;
    });
    return out;
}

QString readPrefixVersion(const QString &prefixPath)
{
    return readSmall(prefixPath + QStringLiteral("/version"), 256).section(QLatin1Char('\n'), 0, 0).trimmed();
}

CreateResult createRestorePoint(const QString &prefixPath, quint32 appid, const QString &appName,
                                const QString &label, const QString &kind, const QString &store,
                                const std::atomic_bool *cancel, const CopyProgress &progress)
{
    CreateResult r;
    if (!QFileInfo(prefixPath).isDir()) {
        r.error = QCoreApplication::translate("slc", "%1 is not a folder").arg(prefixPath);
        return r;
    }
    const QString appDir = store + QLatin1Char('/') + QString::number(appid);
    // Before anything is written: a copy that runs the disk full fails half-way and can take
    // other programs with it. Reflinked copies cost (almost) nothing.
    if (const QString no = spaceShortage(store, copyCost(prefixPath, store, MountTable::fromSystem())); !no.isEmpty()) {
        r.error = no;
        return r;
    }
    if (!QDir().mkpath(appDir)) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(appDir);
        return r;
    }
    const QDateTime now = QDateTime::currentDateTime();
    QString id = now.toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int n = 2; QFileInfo::exists(appDir + QLatin1Char('/') + id) || QFileInfo::exists(appDir + QLatin1Char('/') + id + QStringLiteral(".partial")); ++n)
        id = now.toString(QStringLiteral("yyyyMMdd-HHmmss")) + QLatin1Char('-') + QString::number(n);
    const QString partial = appDir + QLatin1Char('/') + id + QStringLiteral(".partial");
    if (!QDir().mkdir(partial)) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(partial);
        return r;
    }
    RestorePoint p;
    p.id = id;
    p.store = store;
    p.appid = appid;
    p.appName = appName;
    p.label = label;
    p.kind = kind;
    p.created = now;
    p.sourcePath = prefixPath;
    p.protonVersion = readPrefixVersion(prefixPath);
    p.configInfo = readSmall(prefixPath + QStringLiteral("/config_info"));

    const CopyResult c = copyTree(prefixPath, partial + QStringLiteral("/data"), cancel, progress);
    auto abandon = [&](const QString &why) {
        QString rmErr;
        if (!removeTree(partial, store, &rmErr))
            r.error = QCoreApplication::translate("slc", "%1; the unfinished copy is still at %2 (%3)").arg(why, partial, rmErr);
        else
            r.error = why;
        return r;
    };
    if (!c.ok)
        return abandon(c.error);
    p.method = c.method();
    p.files = c.files;
    p.bytes = c.bytes;
    p.reflinked = c.reflinked;
    p.copied = c.copied;
    p.skipped = c.skipped;
    QString err;
    if (!writeJson(partial + QStringLiteral("/point.json"), p, &err))
        return abandon(QCoreApplication::translate("slc", "cannot write point.json: %1").arg(err));
    p.dir = appDir + QLatin1Char('/') + id;
    if (!renamePath(partial, p.dir, &err))
        return abandon(err);
    r.ok = true;
    r.point = p;
    return r;
}

bool deleteRestorePoint(const RestorePoint &p, QString *error)
{
    if (!QFileInfo::exists(p.dir + QStringLiteral("/point.json"))) {
        if (error)
            *error = QCoreApplication::translate("slc", "%1 does not look like a restore point").arg(p.dir);
        return false;
    }
    if (!removeTree(p.dir, p.store, error))
        return false;
    QDir().rmdir(QFileInfo(p.dir).path()); // the <appid> folder, if now empty
    return true;
}

UseCheck checkPrefixUse(const QString &prefixPath, const QString &procRoot)
{
    UseCheck u;
    const QString prefix = resolvePath(prefixPath);
    auto inside = [&prefix](QString p) {
        if (p.isEmpty())
            return false;
        p = resolvePath(p);
        return p == prefix || p.startsWith(prefix + QLatin1Char('/'));
    };
    const QDir proc(procRoot);
    for (const QString &pidText : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const int pid = pidText.toInt(&ok);
        if (!ok)
            continue;
        const QString base = proc.filePath(pidText);
        const QString comm = readSmall(base + QStringLiteral("/comm"), 64);
        if (comm == QLatin1String("steam"))
            u.steamPids << pid;
        QFile env(base + QStringLiteral("/environ"));
        QString reason;
        if (env.open(QIODevice::ReadOnly)) {
            for (const QByteArray &kv : env.readAll().split('\0')) {
                if (kv.startsWith("WINEPREFIX=") && inside(QFile::decodeName(kv.mid(11))))
                    reason = QCoreApplication::translate("slc", "runs with WINEPREFIX in this prefix");
                else if (kv.startsWith("STEAM_COMPAT_DATA_PATH=") && inside(QFile::decodeName(kv.mid(23))))
                    reason = QCoreApplication::translate("slc", "was started by Steam for this prefix");
            }
        }
        if (reason.isEmpty()) {
            const QString cwd = QFileInfo(base + QStringLiteral("/cwd")).symLinkTarget();
            if (inside(cwd))
                reason = QCoreApplication::translate("slc", "works in a folder inside this prefix");
        }
        if (!reason.isEmpty())
            u.users.append({pid, comm, reason});
    }
    return u;
}

RestoreResult restorePoint(const RestorePoint &point, const QString &prefixPath, const QString &appName,
                           const QString &safetyStore, const std::atomic_bool *cancel, const CopyProgress &progress)
{
    RestoreResult r;
    const QString prefix = QDir::cleanPath(prefixPath);
    const QString compat = QFileInfo(prefix).path();
    const QString staging = prefix + QStringLiteral(".cairn-restoring");
    if (!QFileInfo(point.dataDir()).isDir()) {
        r.error = QCoreApplication::translate("slc", "the restore point has no data folder: %1").arg(point.dataDir());
        return r;
    }
    if (QFileInfo::exists(staging) || QFileInfo(staging).isSymLink()) {
        r.error = QStringLiteral("%1 already exists, probably from an interrupted restore. "
                                 "Look inside and remove it by hand before restoring again.").arg(staging);
        return r;
    }
    const bool hadPrefix = QFileInfo(prefix).isDir();
    {
        // Two copies: the current prefix into the safety store, then the point next to the
        // prefix. Both checked before either starts; on one disk they add up.
        const MountTable mounts = MountTable::fromSystem();
        const qint64 staged = copyCost(point.dataDir(), staging, mounts, point.bytes > 0 ? point.bytes : -1);
        const qint64 safety = hadPrefix ? copyCost(prefix, safetyStore, mounts) : 0;
        QString no;
        if (sameFilesystem(mounts, staging, safetyStore))
            no = spaceShortage(compat, staged + safety);
        else if (no = spaceShortage(compat, staged); no.isEmpty())
            no = spaceShortage(safetyStore, safety);
        if (!no.isEmpty()) {
            r.error = QCoreApplication::translate("slc", "nothing was changed: %1").arg(no);
            return r;
        }
    }
    if (hadPrefix) {
        const CreateResult safety = createRestorePoint(
            prefix, point.appid, appName, QCoreApplication::translate("slc", "Before restoring %1").arg(point.id),
            QStringLiteral("before-restore"), safetyStore, cancel, {});
        if (!safety.ok) {
            r.error = QCoreApplication::translate("slc", "could not save the current prefix first, nothing was changed: %1").arg(safety.error);
            return r;
        }
        r.safetyPoint = safety.point;
    } else if (!QDir().mkpath(compat)) {
        r.error = QCoreApplication::translate("slc", "cannot create %1").arg(compat);
        return r;
    }

    const CopyResult c = copyTree(point.dataDir(), staging, cancel, progress);
    if (!c.ok) {
        QString rmErr;
        if (QFileInfo::exists(staging) && !removeTree(staging, compat, &rmErr))
            r.warning = QCoreApplication::translate("slc", "the unfinished copy is still at %1 (%2)").arg(staging, rmErr);
        r.error = QCoreApplication::translate("slc", "copying the restore point failed, the prefix was not changed: %1").arg(c.error);
        return r;
    }
    QString err;
    if (hadPrefix) {
        if (!exchangePaths(staging, prefix, &err)) {
            QString rmErr;
            if (!removeTree(staging, compat, &rmErr))
                r.warning = QCoreApplication::translate("slc", "the prepared copy is still at %1 (%2)").arg(staging, rmErr);
            r.error = QCoreApplication::translate("slc", "swapping folders failed, the prefix was not changed: %1").arg(err);
            return r;
        }
        r.prefixChanged = true;
        // `staging` now holds the old prefix, already saved as the safety point.
        if (!removeTree(staging, compat, &err))
            r.warning = QCoreApplication::translate("slc", "the old prefix is still at %1 (%2); it is also saved as restore point %3")
                            .arg(staging, err, r.safetyPoint.id);
    } else {
        if (!renamePath(staging, prefix, &err)) {
            r.error = QCoreApplication::translate("slc", "moving the restored prefix into place failed: %1 (the copy is at %2)").arg(err, staging);
            return r;
        }
        r.prefixChanged = true;
    }
    r.ok = true;
    return r;
}

} // namespace slc
