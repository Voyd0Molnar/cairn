// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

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
