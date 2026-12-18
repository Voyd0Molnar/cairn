// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "mapmodel.h"
#include "telemetry.h"

#include <QWidget>

class QGridLayout;
class QLabel;
class QVBoxLayout;

// The first page: a few cards that say what needs doing, each with the button
// that does it. Everything else lives behind "Show all tools".
class OverviewPanel : public QWidget {
    Q_OBJECT
public:
    explicit OverviewPanel(QWidget *parent = nullptr);

    struct Data {
        const slc::ScanResult *scan = nullptr;
        const AppExtras *extras = nullptr;
        QStringList gamesWithSaves;            // save keys with save folders found
        QString saveStore;
        bool measuring = false;
        bool allTools = false; // the full view is on: no "Show all tools" link
    };
    void setData(const Data &d);

signals:
    void cleanUpSafe();
    void cleanUpReview();
    void backUpAllSaves();
    void openSaves();
    void changeProton(int app);
    void showLibraryMap();
    void showAllTools();
    void status(const QString &message);

protected:
    void changeEvent(QEvent *e) override;

private:
    QWidget *card(const QString &title, const QString &icon, QWidget *body);
    void rebuild();

    Data m_d;
    QGridLayout *m_grid = nullptr;
    QLabel *m_headline = nullptr;
};
