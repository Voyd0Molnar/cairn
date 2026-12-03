// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace slc {

// Where games keep their saves, from the Ludusavi manifest (built from
// PCGamingWiki). Read with a small parser for the plain YAML the manifest is
// written in, so no YAML library is needed.
class SaveManifest {
public:
    struct When {
        QString os;      // windows, linux, mac, or empty for any
        QString store;   // steam, gog, … or empty for any
    };
    struct File {
        QString path;    // with placeholders: <base>, <home>, <winAppData>, <xdgData>, …
        QStringList tags;// save, config
        QList<When> when;
    };
    struct Game {
        QString name;
        quint32 steamId = 0;
        QStringList installDirs;
        QList<File> files;
    };

    bool load(const QString &path, QString *error = nullptr);
    bool parse(const QByteArray &yaml, QString *error = nullptr);
    bool isEmpty() const { return m_games.isEmpty(); }
    int size() const { return int(m_games.size()); }

    // By Steam AppID first, then by install folder name, then by name.
    const Game *find(quint32 steamId, const QString &installDir, const QString &name) const;

    static QString defaultPath();     // ~/.local/share/cairn/ludusavi-manifest.yaml
    static QUrl downloadUrl();

private:
    QList<Game> m_games;
    QHash<quint32, int> m_bySteam;
    QHash<QString, int> m_byDir;
    QHash<QString, int> m_byName;
};

} // namespace slc
