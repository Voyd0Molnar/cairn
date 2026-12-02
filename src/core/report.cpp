// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "report.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

namespace slc {

namespace {

QString sizeCell(const DataItem &i)
{
    if (i.bytes < 0)
        return QStringLiteral("-");
    if (i.files == 0)
        return QStringLiteral("empty folder");
    return formatBytes(i.bytes) + (i.sizePartial ? QStringLiteral("+") : QString());
}

QJsonValue bytesOrNull(qint64 b) { return b < 0 ? QJsonValue() : QJsonValue(double(b)); }

} // namespace

QString textReport(const ScanResult &r)
{
    QString out;
    QTextStream s(&out);
    s << "CAIRN " << SLC_VERSION << " - scan of "
      << r.finished.toString(Qt::ISODate) << "\n\n";

    s << "Steam installations:\n";
    for (const SteamRoot &root : r.roots)
        s << "  " << root.path << "  [" << root.flavour << "]\n";
    s << "\nLibraries:\n";
    for (int li = 0; li < r.libraries.size(); ++li) {
        const Library &l = r.libraries[li];
        s << "  [" << li << "] " << l.path << "\n";
        if (!l.available) {
            s << "      UNAVAILABLE: " << l.unavailableReason << " (" << l.listedApps.size()
              << " app(s) listed)\n";
            continue;
        }
        s << "      " << l.mount.describe() << ", mounted at " << l.mount.mountPoint << "\n";
        if (l.space.total >= 0)
            s << "      " << formatBytes(l.space.available) << " free of " << formatBytes(l.space.total) << "\n";
    }

    s << "\nApps:\n";
    for (const AppEntry &a : r.apps) {
        s << "  " << a.name;
        if (a.status != AppStatus::Unmanaged)
            s << " (" << a.appid << ")";
        s << " - " << appKindText(a.kind) << ", " << appStatusText(a.status);
        if (a.totalBytes() >= 0)
            s << ", " << formatBytes(a.totalBytes());
        s << "\n";
        for (const DataItem &i : a.items) {
            s << "      " << itemKindText(i.kind) << ": " << i.path << "  " << sizeCell(i);
            if (!i.protonVersion.isEmpty())
                s << "  proton " << i.protonVersion;
            if (!i.exists)
                s << "  MISSING";
            if (i.leftover != Leftover::None)
                s << "  LEFTOVER: " << leftoverText(i.leftover);
            s << "\n";
        }
        for (const QString &n : a.notes)
            s << "      note: " << n << "\n";
    }

    s << "\nProblems (" << r.problems.size() << "):\n";
    for (const Problem &p : r.problems) {
        s << "  " << severityText(p.severity) << " [" << p.category << "] " << p.message;
        if (!p.path.isEmpty())
            s << "\n      " << p.path;
        s << "\n";
    }
    return out;
}

QByteArray jsonReport(const ScanResult &r)
{
    QJsonObject root;
    root[QStringLiteral("version")] = QStringLiteral(SLC_VERSION);
    root[QStringLiteral("scanned")] = r.finished.toString(Qt::ISODate);

    QJsonArray roots;
    for (const SteamRoot &sr : r.roots)
        roots.append(QJsonObject{{QStringLiteral("path"), sr.path}, {QStringLiteral("flavour"), sr.flavour}});
    root[QStringLiteral("steamRoots")] = roots;

    QJsonArray libs;
    for (const Library &l : r.libraries) {
        QJsonObject o{{QStringLiteral("path"), l.path},
                      {QStringLiteral("available"), l.available},
                      {QStringLiteral("steamRoot"), l.steamRoot}};
        if (!l.available) {
            o[QStringLiteral("unavailableReason")] = l.unavailableReason;
        } else {
            o[QStringLiteral("fsType")] = l.mount.fsType;
            o[QStringLiteral("device")] = l.mount.source;
            o[QStringLiteral("mountPoint")] = l.mount.mountPoint;
            o[QStringLiteral("subvolume")] = l.mount.subvolume();
            o[QStringLiteral("bytesTotal")] = bytesOrNull(l.space.total);
            o[QStringLiteral("bytesFree")] = bytesOrNull(l.space.available);
        }
        QJsonArray listed;
        for (quint32 a : l.listedApps)
            listed.append(double(a));
        o[QStringLiteral("listedApps")] = listed;
        libs.append(o);
    }
    root[QStringLiteral("libraries")] = libs;

    QJsonArray apps;
    for (const AppEntry &a : r.apps) {
        QJsonObject o{{QStringLiteral("appid"), a.status == AppStatus::Unmanaged ? QJsonValue() : QJsonValue(double(a.appid))},
                      {QStringLiteral("name"), a.name},
                      {QStringLiteral("kind"), appKindText(a.kind)},
                      {QStringLiteral("status"), appStatusText(a.status)},
                      {QStringLiteral("library"), a.library},
                      {QStringLiteral("manifestSize"), bytesOrNull(a.sizeOnDisk)},
                      {QStringLiteral("stateFlags"), double(a.stateFlags)},
                      {QStringLiteral("buildId"), a.buildId}};
        QJsonArray items;
        for (const DataItem &i : a.items) {
            QJsonObject io{{QStringLiteral("kind"), itemKindText(i.kind)},
                           {QStringLiteral("path"), i.path},
                           {QStringLiteral("library"), i.library},
                           {QStringLiteral("exists"), i.exists},
                           {QStringLiteral("bytes"), bytesOrNull(i.bytes)},
                           {QStringLiteral("apparentBytes"), bytesOrNull(i.apparentBytes)},
                           {QStringLiteral("entries"), bytesOrNull(i.files)},
                           {QStringLiteral("sizePartial"), i.sizePartial}};
            if (!i.protonVersion.isEmpty())
                io[QStringLiteral("protonVersion")] = i.protonVersion;
            if (i.leftover != Leftover::None)
                io[QStringLiteral("leftover")] = leftoverText(i.leftover);
            if (!i.sizeNote.isEmpty())
                io[QStringLiteral("sizeNote")] = i.sizeNote;
            items.append(io);
        }
        o[QStringLiteral("items")] = items;
        if (!a.notes.isEmpty())
            o[QStringLiteral("notes")] = QJsonArray::fromStringList(a.notes);
        apps.append(o);
    }
    root[QStringLiteral("apps")] = apps;

    QJsonArray probs;
    for (const Problem &p : r.problems)
        probs.append(QJsonObject{{QStringLiteral("severity"), severityText(p.severity)},
                                 {QStringLiteral("category"), p.category},
                                 {QStringLiteral("message"), p.message},
                                 {QStringLiteral("path"), p.path}});
    root[QStringLiteral("problems")] = probs;
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

} // namespace slc
