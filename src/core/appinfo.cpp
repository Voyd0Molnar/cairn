// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "appinfo.h"

#include "vdf.h"

#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QStringList>
#include <QtEndian>

namespace slc {

namespace {

constexpr quint32 kV27 = 0x07564427;
constexpr quint32 kV28 = 0x07564428;
constexpr quint32 kV29 = 0x07564429;
constexpr quint32 kShard = 0x0756442a; // one of 256 files

template<typename T>
bool readAt(const QByteArray &d, qsizetype pos, T &out)
{
    if (pos < 0 || pos + qsizetype(sizeof(T)) > d.size())
        return false;
    out = qFromLittleEndian<T>(d.constData() + pos);
    return true;
}

bool readStringTable(const QByteArray &d, qint64 offset, QStringList &out)
{
    quint32 count = 0;
    if (!readAt(d, offset, count))
        return false;
    qsizetype p = offset + 4;
    out.reserve(count);
    for (quint32 i = 0; i < count; ++i) {
        const qsizetype end = d.indexOf('\0', p);
        if (end < 0)
            return false;
        out.append(QString::fromUtf8(d.constData() + p, end - p));
        p = end + 1;
    }
    return true;
}

// A shard, little endian:
//   magic, universe, shard number, number of shards, entries, bytes of the entry table,
//   strings, bytes of the strings, bytes of the data, 8 bytes (a checksum)    = 44 bytes
//   the entry table; each entry: appid, offset and size in the data, state(4), changeNumber(4),
//     lastUpdated(4), picsToken(8), a flag byte, sha1(20), ...; at 62 a count of further
//     32-bit numbers, which make the entry longer than its usual 80 bytes
//   the strings, each ending in a zero byte: the keys, by index
//   the data: for each app sha1(20) of what follows, then binary VDF as in v29
bool forEachInShard(const QByteArray &d, const QSet<quint32> &wanted,
                    const std::function<void(quint32, const vdf::Node &)> &fn, QString *error)
{
    const auto fail = [&](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    constexpr qint64 headerSize = 44, entrySize = 80, countAt = 62, shaSize = 20;
    quint32 entries = 0, tableSize = 0, strings = 0, stringsSize = 0, dataSize = 0;
    if (!readAt(d, 16, entries) || !readAt(d, 20, tableSize) || !readAt(d, 24, strings) || !readAt(d, 28, stringsSize)
        || !readAt(d, 32, dataSize) || headerSize + tableSize + stringsSize + dataSize != d.size())
        return fail(QStringLiteral("broken header"));
    QStringList keys;
    qsizetype p = headerSize + tableSize;
    const qsizetype dataAt = p + stringsSize;
    while (p < dataAt) {
        const qsizetype end = d.indexOf('\0', p);
        if (end < 0 || end >= dataAt)
            return fail(QStringLiteral("broken string table"));
        keys << QString::fromUtf8(d.constData() + p, end - p);
        p = end + 1;
    }
    if (keys.size() != qsizetype(strings))
        return fail(QStringLiteral("broken string table"));
    qint64 e = headerSize;
    const qint64 tableEnd = headerSize + tableSize;
    for (quint32 i = 0; i < entries; ++i) {
        quint32 appid = 0, offset = 0, size = 0, more = 0;
        if (e + entrySize > tableEnd || !readAt(d, e, appid) || !readAt(d, e + 4, offset) || !readAt(d, e + 8, size)
            || !readAt(d, e + countAt, more))
            return fail(QStringLiteral("truncated entry"));
        e += entrySize + 4 * qint64(more);
        if (e > tableEnd || size < shaSize || qint64(offset) + size > dataSize)
            return fail(QStringLiteral("entry for %1 runs past the end of the file").arg(appid));
        if (!wanted.isEmpty() && !wanted.contains(appid))
            continue;
        const vdf::ParseResult pr = vdf::parseBinary(d.mid(dataAt + offset + shaSize, size - shaSize), &keys);
        if (pr.root)
            fn(appid, *pr.root);
    }
    return e == tableEnd || fail(QStringLiteral("broken entry table"));
}

} // namespace

QStringList appInfoFiles(const QString &steamRoot)
{
    const QFileInfo single(steamRoot + QStringLiteral("/appcache/appinfo.vdf"));
    const QDir dir(steamRoot + QStringLiteral("/appcache/appinfo"));
    QStringList shards;
    QDateTime newest;
    for (const QFileInfo &f : dir.entryInfoList({QStringLiteral("appinfo_*.vdf")}, QDir::Files, QDir::Name)) {
        shards << f.filePath();
        newest = newest.isValid() ? qMax(newest, f.lastModified()) : f.lastModified();
    }
    if (single.exists() && (shards.isEmpty() || single.lastModified() > newest))
        return {single.filePath()};
    return shards;
}

bool forEachAppInfo(const QByteArray &d, const QSet<quint32> &wanted,
                    const std::function<void(quint32, const vdf::Node &)> &fn, QString *error)
{
    auto fail = [&](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    quint32 magic = 0;
    if (!readAt(d, 0, magic))
        return fail(QStringLiteral("file is too short"));
    if (magic == kShard)
        return forEachInShard(d, wanted, fn, error);
    if (magic != kV27 && magic != kV28 && magic != kV29)
        return fail(QStringLiteral("unknown appinfo.vdf format 0x%1").arg(magic, 8, 16, QLatin1Char('0')));

    qsizetype p = 8; // magic + universe
    QStringList keys;
    if (magic == kV29) {
        qint64 tableOffset = 0;
        if (!readAt(d, p, tableOffset) || !readStringTable(d, tableOffset, keys))
            return fail(QStringLiteral("broken string table"));
        p += 8;
    }
    // appid, size, then: infoState(4) lastUpdated(4) picsToken(8) sha1(20) changeNumber(4) [binarySha1(20)]
    const qsizetype headerAfterSize = magic == kV27 ? 40 : 60;

    while (true) {
        quint32 appid = 0, size = 0;
        if (!readAt(d, p, appid))
            return fail(QStringLiteral("truncated entry"));
        if (appid == 0)
            break;
        if (!readAt(d, p + 4, size))
            return fail(QStringLiteral("truncated entry"));
        const qsizetype body = p + 8;
        if (size < headerAfterSize || body + qsizetype(size) > d.size())
            return fail(QStringLiteral("entry for %1 runs past the end of the file").arg(appid));
        if (wanted.isEmpty() || wanted.contains(appid)) {
            const QByteArray kv = d.mid(body + headerAfterSize, size - headerAfterSize);
            const vdf::ParseResult pr = vdf::parseBinary(kv, magic == kV29 ? &keys : nullptr);
            if (pr.root)
                fn(appid, *pr.root);
        }
        p = body + size;
    }
    return true;
}

QString platformsOf(const vdf::Node &root)
{
    QStringList os;
    auto add = [&os](const QString &list) {
        for (const QString &o : list.toLower().split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (!os.contains(o.trimmed()))
                os << o.trimmed();
    };
    if (const vdf::Node *common = root.at({QStringLiteral("appinfo"), QStringLiteral("common")}))
        add(common->str(QStringLiteral("oslist")));
    if (const vdf::Node *launch = root.at({QStringLiteral("appinfo"), QStringLiteral("config"), QStringLiteral("launch")}))
        for (const vdf::Node &l : launch->children)
            if (const vdf::Node *cfg = l.child(QStringLiteral("config")))
                add(cfg->str(QStringLiteral("oslist")));
    if (const vdf::Node *depots = root.at({QStringLiteral("appinfo"), QStringLiteral("depots")}))
        for (const vdf::Node &dp : depots->children)
            if (const vdf::Node *cfg = dp.child(QStringLiteral("config")))
                add(cfg->str(QStringLiteral("oslist")));
    return os.join(QLatin1Char(','));
}

QHash<quint32, AppInfo> readAppInfo(const QByteArray &d, const QSet<quint32> &wanted, QString *error)
{
    QHash<quint32, AppInfo> out;
    forEachAppInfo(d, wanted, [&out](quint32 appid, const vdf::Node &root) {
        const vdf::Node *common = root.at({QStringLiteral("appinfo"), QStringLiteral("common")});
        if (!common)
            return;
        AppInfo ai{common->str(QStringLiteral("name")), common->str(QStringLiteral("type")).toLower(), {},
                   platformsOf(root)};
        if (const vdf::Node *config = root.at({QStringLiteral("appinfo"), QStringLiteral("config")}))
            ai.installDir = config->str(QStringLiteral("installdir"));
        if (!ai.name.isEmpty())
            out.insert(appid, ai);
    }, error);
    return out;
}

QHash<quint32, AppInfo> readAppInfo(const QStringList &files, const QSet<quint32> &wanted, QString *error)
{
    QHash<quint32, AppInfo> out;
    for (const QString &path : files) { // one bad shard does not lose the others
        QFile f(path);
        QString err;
        if (f.open(QIODevice::ReadOnly))
            out.insert(readAppInfo(f.readAll(), wanted, &err));
        else
            err = f.errorString();
        if (error && error->isEmpty() && !err.isEmpty())
            *error = files.size() > 1 ? QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), err) : err;
    }
    return out;
}

} // namespace slc
