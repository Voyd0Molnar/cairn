#include "appinfo.h"

#include "vdf.h"

#include <QFile>
#include <QStringList>
#include <QtEndian>

namespace slc {

namespace {

constexpr quint32 kV27 = 0x07564427;
constexpr quint32 kV28 = 0x07564428;
constexpr quint32 kV29 = 0x07564429;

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

} // namespace

QHash<quint32, AppInfo> readAppInfo(const QByteArray &d, const QSet<quint32> &wanted, QString *error)
{
    QHash<quint32, AppInfo> out;
    auto fail = [&](const QString &e) {
        if (error)
            *error = e;
        return out;
    };
    quint32 magic = 0;
    if (!readAt(d, 0, magic))
        return fail(QStringLiteral("file is too short"));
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
            if (pr.root) {
                if (const vdf::Node *common = pr.root->at({QStringLiteral("appinfo"), QStringLiteral("common")})) {
                    AppInfo ai{common->str(QStringLiteral("name")), common->str(QStringLiteral("type")).toLower(), {}};
                    if (const vdf::Node *config = pr.root->at({QStringLiteral("appinfo"), QStringLiteral("config")}))
                        ai.installDir = config->str(QStringLiteral("installdir"));
                    if (!ai.name.isEmpty())
                        out.insert(appid, ai);
                }
            }
        }
        p = body + size;
    }
    return out;
}

QHash<quint32, AppInfo> readAppInfo(const QString &path, const QSet<quint32> &wanted, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return {};
    }
    return readAppInfo(f.readAll(), wanted, error);
}

} // namespace slc
