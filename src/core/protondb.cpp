#include "protondb.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace slc {

bool ProtonDbSummary::enoughData() const
{
    return valid && total >= 5 && confidence != QLatin1String("inadequate") && confidence != QLatin1String("low")
        && tier != QLatin1String("pending");
}

QString ProtonDbSummary::verdict() const
{
    if (!valid)
        return QStringLiteral("No ProtonDB data.");
    if (!enoughData())
        return QStringLiteral("Too few reports on ProtonDB (%1, confidence %2) to say anything.")
            .arg(total)
            .arg(confidence.isEmpty() ? QStringLiteral("unknown") : confidence);
    QString s = QStringLiteral("ProtonDB players rate it %1 (%2 reports, %3 confidence)").arg(tier).arg(total).arg(confidence);
    if (!trendingTier.isEmpty() && trendingTier != tier)
        s += QStringLiteral("; recent reports lean %1").arg(trendingTier);
    return s + QLatin1Char('.');
}

ProtonDbSummary parseProtonDbSummary(const QByteArray &json, const QDateTime &fetched)
{
    ProtonDbSummary s;
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    if (o.isEmpty() || !o.contains(QStringLiteral("tier")))
        return s;
    s.valid = true;
    s.tier = o.value(QStringLiteral("tier")).toString();
    s.trendingTier = o.value(QStringLiteral("trendingTier")).toString();
    s.bestReportedTier = o.value(QStringLiteral("bestReportedTier")).toString();
    s.confidence = o.value(QStringLiteral("confidence")).toString();
    s.total = o.value(QStringLiteral("total")).toInt();
    s.score = o.value(QStringLiteral("score")).toDouble(-1);
    s.fetched = fetched;
    return s;
}

QUrl protonDbSummaryUrl(quint32 appid)
{
    return QUrl(QStringLiteral("https://www.protondb.com/api/v1/reports/summaries/%1.json").arg(appid));
}

QUrl protonDbPageUrl(quint32 appid)
{
    return QUrl(QStringLiteral("https://www.protondb.com/app/%1").arg(appid));
}

} // namespace slc
