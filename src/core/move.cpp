// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "move.h"

#include "mounts.h"
#include "sizes.h"
#include "variants.h"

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

constexpr const char *kStaging = ".cairn-moving";

quint64 deviceOf(const QString &path)
{
    struct stat st {};
    return ::lstat(QFile::encodeName(path).constData(), &st) == 0 ? quint64(st.st_dev) : 0;
}

QString staging(const MoveItem &i) { return i.to + QLatin1String(kStaging); }

// Whether this folder is renamed (same filesystem) or copied.
bool renamed(const MoveItem &i, const QString &targetSteamapps)
{
    if (qEnvironmentVariableIntValue("CAIRN_MOVE_FORCE_COPY") == 1)
        return false; // tests: a temporary folder is one filesystem, but the copy path needs testing too
    const quint64 a = deviceOf(i.from), b = deviceOf(targetSteamapps);
    return a && a == b;
}

struct Journal {
    QString path;
    QString phase;               // "copy", "switch", "cleanup"
    quint32 appid = 0;
    QString name;
    QString targetSteamapps;
    QList<MoveItem> items;
    QList<bool> rename;
    QStringList manifestsFrom, manifestsTo;
};

bool writeJournal(const Journal &j, QString *error)
{
    QJsonArray items;
    for (int i = 0; i < j.items.size(); ++i)
        items.append(QJsonObject{{QStringLiteral("kind"), int(j.items[i].kind)},
                                 {QStringLiteral("from"), j.items[i].from},
                                 {QStringLiteral("to"), j.items[i].to},
                                 {QStringLiteral("rename"), j.rename.value(i)}});
    const QJsonObject o{{QStringLiteral("format"), 1},
                        {QStringLiteral("phase"), j.phase},
                        {QStringLiteral("appid"), double(j.appid)},
                        {QStringLiteral("name"), j.name},
                        {QStringLiteral("target"), j.targetSteamapps},
                        {QStringLiteral("items"), items},
                        {QStringLiteral("manifestsFrom"), QJsonArray::fromStringList(j.manifestsFrom)},
                        {QStringLiteral("manifestsTo"), QJsonArray::fromStringList(j.manifestsTo)}};
    QSaveFile f(j.path);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(o).toJson()) < 0 || !f.commit()) {
        if (error)
            *error = QCoreApplication::translate("slc", "cannot write %1: %2").arg(j.path, f.errorString());
        return false;
    }
    return true;
}

bool readJournal(const QString &path, Journal &j)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("format")).toInt() != 1)
        return false;
    j.path = path;
    j.phase = o.value(QStringLiteral("phase")).toString();
    j.appid = quint32(o.value(QStringLiteral("appid")).toDouble());
    j.name = o.value(QStringLiteral("name")).toString();
    j.targetSteamapps = o.value(QStringLiteral("target")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("items")).toArray()) {
        const QJsonObject i = v.toObject();
        MoveItem m;
        m.kind = ItemKind(i.value(QStringLiteral("kind")).toInt());
        m.from = i.value(QStringLiteral("from")).toString();
        m.to = i.value(QStringLiteral("to")).toString();
        j.items << m;
        j.rename << i.value(QStringLiteral("rename")).toBool();
    }
    for (const QJsonValue &v : o.value(QStringLiteral("manifestsFrom")).toArray())
        j.manifestsFrom << v.toString();
    for (const QJsonValue &v : o.value(QStringLiteral("manifestsTo")).toArray())
        j.manifestsTo << v.toString();
    return !j.items.isEmpty();
}

// Puts every folder and manifest in its new place. Safe to run again: what is done is skipped.
QString switchOver(const Journal &j)
{
    for (int i = 0; i < j.items.size(); ++i) {
        const MoveItem &m = j.items[i];
        if (QFileInfo::exists(m.to) || QFileInfo(m.to).isSymLink())
            continue; // already in place
        QDir().mkpath(QFileInfo(m.to).path());
        QString err;
        if (j.rename.value(i) && QFileInfo::exists(m.from)) {
            if (!renamePath(m.from, m.to, &err))
                return QCoreApplication::translate("slc", "moving %1 failed: %2").arg(m.from, err);
        } else if (QFileInfo::exists(staging(m))) {
            if (!renamePath(staging(m), m.to, &err))
                return QCoreApplication::translate("slc", "moving %1 failed: %2").arg(staging(m), err);
        } else {
            return QCoreApplication::translate("slc", "neither %1 nor its copy is there any more").arg(m.from);
        }
    }
    for (int i = 0; i < j.manifestsFrom.size() && i < j.manifestsTo.size(); ++i) {
        const QString &from = j.manifestsFrom[i], &to = j.manifestsTo[i];
        if (!QFileInfo::exists(from))
            continue; // moved already
        QDir().mkpath(QFileInfo(to).path());
        if (!QFileInfo::exists(to) && !QFile::copy(from, to))
            return QCoreApplication::translate("slc", "cannot write %1").arg(to);
        // Two manifests would make Steam list the game twice: the old one has to go.
        if (!QFile::remove(from))
            return QCoreApplication::translate("slc", "%1 could not be removed").arg(from);
    }
    return {};
}

// Deletes the old copies of folders that were copied. Returns what could not go.
QString cleanUp(const Journal &j)
{
    QStringList left;
    for (int i = 0; i < j.items.size(); ++i) {
        const MoveItem &m = j.items[i];
        if (j.rename.value(i) || !QFileInfo::exists(m.from) || !QFileInfo::exists(m.to))
            continue;
        QString err;
        if (!removeTree(m.from, QFileInfo(m.from).path(), &err))
            left << QCoreApplication::translate("slc", "%1 (%2)").arg(m.from, err);
    }
    return left.isEmpty() ? QString()
                          : QCoreApplication::translate("slc", "the game was moved, but these old folders are still there: %1").arg(left.join(QStringLiteral("; ")));
}

} // namespace

QString MovePlan::journal() const
{
    return toLibrary + QStringLiteral("/steamapps/.cairn-move-%1.json").arg(appid);
}

MovePlan planMove(const ScanResult &scan, const AppEntry &app, int target, QString *why)
{
    MovePlan p;
    auto fail = [why](const QString &w) {
        if (why)
            *why = w;
        return MovePlan{};
    };
    if (app.status != AppStatus::Installed || app.library < 0 || app.library >= scan.libraries.size())
        return fail(QCoreApplication::translate("slc", "the game is not installed"));
    if (app.kind != AppKind::Game)
        return fail(QCoreApplication::translate("slc", "only Steam games can be moved"));
    if (target < 0 || target >= scan.libraries.size() || target == app.library)
        return fail(QCoreApplication::translate("slc", "pick another library"));
    const Library &from = scan.libraries[app.library], &to = scan.libraries[target];
    if (!to.available)
        return fail(QCoreApplication::translate("slc", "%1 is not available").arg(to.path));
    // 4: fully installed. Anything else (an update, a download, a validation) is Steam's to finish first.
    if (app.stateFlags != 4)
        return fail(QCoreApplication::translate("slc", "Steam is busy with the game or it needs an update (%1); let Steam finish first")
                        .arg(stateFlagsText(app.stateFlags)));
    if (QFileInfo::exists(variantStoreFor(from.path) + QStringLiteral("/%1/variants.json").arg(app.appid)))
        return fail(QCoreApplication::translate("slc", "the game has variants, which live in its library; delete them or keep the game where it is"));
    p.appid = app.appid;
    p.name = app.name;
    p.fromLibrary = from.path;
    p.toLibrary = to.path;
    const QDir fromApps(from.steamapps());
    const QString toApps = to.steamapps();
    bool allRenamed = true;
    for (const DataItem &d : app.items) {
        if (d.leftover != Leftover::None || !d.exists || d.library != app.library || d.kind == ItemKind::Download)
            continue;
        const QString rel = fromApps.relativeFilePath(d.path);
        if (rel.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(rel))
            return fail(QCoreApplication::translate("slc", "%1 is not inside the library's steamapps folder").arg(d.path));
        if (QFileInfo(d.path).isSymLink())
            return fail(QCoreApplication::translate("slc", "%1 is a link; move what it points at by hand").arg(d.path));
        MoveItem m;
        m.kind = d.kind;
        m.from = QDir::cleanPath(d.path);
        m.to = QDir::cleanPath(toApps + QLatin1Char('/') + rel);
        m.bytes = d.apparentBytes >= 0 ? d.apparentBytes : d.bytes;
        if (QFileInfo::exists(m.to) || QFileInfo(m.to).isSymLink())
            return fail(QCoreApplication::translate("slc", "%1 is already there; clean it up first (it may be a leftover)").arg(m.to));
        if (!renamed(m, toApps)) {
            allRenamed = false;
            p.bytes = (p.bytes < 0 || m.bytes < 0) ? -1 : p.bytes + m.bytes;
        }
        p.items << m;
    }
    bool hasInstall = false;
    for (const MoveItem &m : std::as_const(p.items))
        hasInstall = hasInstall || m.kind == ItemKind::Install;
    if (!hasInstall)
        return fail(QCoreApplication::translate("slc", "the game's folder was not found"));
    const QString manifest = from.steamapps() + QStringLiteral("/appmanifest_%1.acf").arg(app.appid);
    if (!QFileInfo::exists(manifest))
        return fail(QCoreApplication::translate("slc", "%1 is missing").arg(manifest));
    if (QFileInfo::exists(toApps + QStringLiteral("/appmanifest_%1.acf").arg(app.appid)))
        return fail(QCoreApplication::translate("slc", "the target library already has a manifest for this game"));
    p.manifestsFrom << manifest;
    p.manifestsTo << toApps + QStringLiteral("/appmanifest_%1.acf").arg(app.appid);
    const QString workshop = from.steamapps() + QStringLiteral("/workshop/appworkshop_%1.acf").arg(app.appid);
    if (QFileInfo::exists(workshop)) {
        p.manifestsFrom << workshop;
        p.manifestsTo << toApps + QStringLiteral("/workshop/appworkshop_%1.acf").arg(app.appid);
    }
    p.sameFilesystem = allRenamed;
    p.freeAtTarget = spaceFor(toApps).available;
    if (!allRenamed && p.bytes > 0 && p.freeAtTarget >= 0 && p.bytes + p.bytes / 20 > p.freeAtTarget)
        return fail(QCoreApplication::translate("slc", "not enough space in %1: %2 needed, %3 free").arg(to.path, formatBytes(p.bytes), formatBytes(p.freeAtTarget)));
    if (QFileInfo::exists(p.journal()))
        return fail(QCoreApplication::translate("slc", "an earlier move of this game was interrupted; finish it first"));
    return p;
}

MoveResult moveGame(const MovePlan &plan, const std::atomic_bool *cancel, const CopyProgress &progress)
{
    MoveResult r;
    Journal j;
    j.path = plan.journal();
    j.phase = QStringLiteral("copy");
    j.appid = plan.appid;
    j.name = plan.name;
    j.targetSteamapps = plan.toLibrary + QStringLiteral("/steamapps");
    j.items = plan.items;
    for (const MoveItem &m : plan.items)
        j.rename << renamed(m, j.targetSteamapps);
    j.manifestsFrom = plan.manifestsFrom;
    j.manifestsTo = plan.manifestsTo;
    // Sizes not measured yet: measure what has to be copied, and check the room again.
    qint64 need = 0;
    for (int i = 0; i < j.items.size(); ++i)
        if (!j.rename[i])
            need += j.items[i].bytes >= 0 ? j.items[i].bytes : measureDirectory(j.items[i].from, cancel).apparent;
    const qint64 free = spaceFor(j.targetSteamapps).available;
    if (need > 0 && free >= 0 && need + need / 20 > free) {
        r.error = QCoreApplication::translate("slc", "not enough space in %1: %2 needed, %3 free").arg(plan.toLibrary, formatBytes(need), formatBytes(free));
        return r;
    }
    if (!writeJournal(j, &r.error))
        return r;

    // 1. Copies first, next to their new places; the game stays where it was until all are done.
    qint64 doneFiles = 0, doneBytes = 0;
    for (int i = 0; i < j.items.size(); ++i) {
        if (j.rename[i])
            continue;
        const MoveItem &m = j.items[i];
        QString err;
        if (QFileInfo::exists(staging(m)) && !removeTree(staging(m), QFileInfo(m.to).path(), &err)) {
            r.error = err;
            break;
        }
        QDir().mkpath(QFileInfo(m.to).path());
        const CopyResult c = copyTree(m.from, staging(m), cancel, [&](qint64 f, qint64 b) {
            if (progress)
                progress(doneFiles + f, doneBytes + b);
        });
        if (!c.ok) {
            r.error = QCoreApplication::translate("slc", "copying %1 failed: %2").arg(m.from, c.error);
            break;
        }
        doneFiles += c.files;
        doneBytes += c.bytes;
    }
    if (!r.error.isEmpty()) {
        // Nothing was switched: take the copies away and forget the move.
        for (int i = 0; i < j.items.size(); ++i)
            if (!j.rename[i] && QFileInfo::exists(staging(j.items[i]))) {
                QString err;
                if (!removeTree(staging(j.items[i]), QFileInfo(j.items[i].to).path(), &err))
                    r.warning = QCoreApplication::translate("slc", "the unfinished copy is still at %1 (%2)").arg(staging(j.items[i]), err);
            }
        QFile::remove(j.path);
        return r;
    }

    // 2. Switch: every folder and the manifest into the new library.
    j.phase = QStringLiteral("switch");
    if (!writeJournal(j, &r.error))
        return r;
    r.changed = true;
    if (const QString err = switchOver(j); !err.isEmpty()) {
        r.error = QCoreApplication::translate("slc", "%1. The move is half done; CAIRN offers to finish it on the next scan.").arg(err);
        return r;
    }
    // 3. The old copies of what was copied.
    j.phase = QStringLiteral("cleanup");
    writeJournal(j, nullptr);
    r.warning = cleanUp(j);
    QFile::remove(j.path);
    r.ok = true;
    return r;
}

QStringList interruptedMoves(const ScanResult &scan)
{
    QStringList out;
    for (const Library &l : scan.libraries) {
        if (!l.available)
            continue;
        const QDir d(l.steamapps());
        for (const QString &f : d.entryList({QStringLiteral(".cairn-move-*.json")}, QDir::Files | QDir::Hidden))
            out << d.filePath(f);
    }
    return out;
}

MoveResult finishMove(const QString &journal)
{
    MoveResult r;
    Journal j;
    if (!readJournal(journal, j)) {
        r.error = QCoreApplication::translate("slc", "%1 cannot be read").arg(journal);
        return r;
    }
    if (j.phase == QLatin1String("copy")) {
        // Stopped while copying: the game is untouched where it was. Take the copies away.
        for (int i = 0; i < j.items.size(); ++i)
            if (!j.rename.value(i) && QFileInfo::exists(staging(j.items[i]))) {
                QString err;
                if (!removeTree(staging(j.items[i]), QFileInfo(j.items[i].to).path(), &err)) {
                    r.error = err;
                    return r;
                }
            }
        QFile::remove(journal);
        r.ok = true;
        return r;
    }
    r.changed = true;
    if (const QString err = switchOver(j); !err.isEmpty()) {
        r.error = err;
        return r;
    }
    j.phase = QStringLiteral("cleanup");
    writeJournal(j, nullptr);
    r.warning = cleanUp(j);
    QFile::remove(journal);
    r.ok = true;
    return r;
}

} // namespace slc
