#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QUrl>

namespace slc {

// A ProtonDB summary for one game: what players report, not a promise.
struct ProtonDbSummary {
    bool valid = false;
    QString tier;              // platinum, gold, silver, bronze, borked, pending
    QString trendingTier;
    QString bestReportedTier;
    QString confidence;        // strong, good, moderate, low, inadequate
    int total = 0;             // number of reports
    double score = -1;
    QDateTime fetched;

    // Enough reports to say anything? Otherwise the app shows no verdict.
    bool enoughData() const;
    QString verdict() const;   // one plain sentence
};

ProtonDbSummary parseProtonDbSummary(const QByteArray &json, const QDateTime &fetched);
QUrl protonDbSummaryUrl(quint32 appid);
QUrl protonDbPageUrl(quint32 appid);

} // namespace slc
