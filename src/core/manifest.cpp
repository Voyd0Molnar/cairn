// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "manifest.h"

#include <QFile>
#include <QStandardPaths>

namespace slc {

namespace {

QString norm(const QString &s)
{
    QString out;
    for (const QChar c : s.toLower())
        if (c.isLetterOrNumber())
            out += c;
    return out;
}

// "quoted \"text\"", 'single ''quoted''' or plain.
QString unquote(QByteArray v)
{
    v = v.trimmed();
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
        QByteArray out;
        for (qsizetype i = 1; i + 1 < v.size(); ++i) {
            if (v[i] == '\\' && i + 2 < v.size()) {
                const char e = v[++i];
                out += e == 'n' ? '\n' : e == 't' ? '\t' : e;
            } else {
                out += v[i];
            }
        }
        return QString::fromUtf8(out);
    }
    if (v.size() >= 2 && v.front() == '\'' && v.back() == '\'')
        return QString::fromUtf8(v.mid(1, v.size() - 2).replace("''", "'"));
    return QString::fromUtf8(v);
}

// Splits `key: value` at the colon that ends the key (keys may be quoted and hold colons).
bool splitKey(const QByteArray &s, QString &key, QByteArray &value)
{
    qsizetype end = -1;
    if (!s.isEmpty() && (s[0] == '"' || s[0] == '\'')) {
        const char q = s[0];
        for (qsizetype i = 1; i < s.size(); ++i) {
            if (q == '"' && s[i] == '\\') {
                ++i;
                continue;
            }
            if (s[i] == q) {
                if (q == '\'' && i + 1 < s.size() && s[i + 1] == '\'') {
                    ++i;
                    continue;
                }
                end = i + 1;
                break;
            }
        }
        if (end < 0 || end >= s.size() || s[end] != ':')
            return false;
    } else {
        end = s.indexOf(": ");
        if (end < 0) {
            if (!s.endsWith(':'))
                return false;
            end = s.size() - 1;
        }
    }
    key = unquote(s.left(end));
    value = s.mid(end + 1).trimmed();
    return true;
}

} // namespace

QString SaveManifest::defaultPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/cairn/ludusavi-manifest.yaml");
}

QUrl SaveManifest::downloadUrl()
{
    return QUrl(QStringLiteral("https://raw.githubusercontent.com/mtkennerly/ludusavi-manifest/master/data/manifest.yaml"));
}

bool SaveManifest::load(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return parse(f.readAll(), error);
}

bool SaveManifest::parse(const QByteArray &yaml, QString *error)
{
    m_games.clear();
    m_bySteam.clear();
    m_byDir.clear();
    m_byName.clear();

    // The manifest is block YAML, two spaces per level:
    //   Game:                      (0)
    //     files:                   (2)
    //       "<path>":              (4)
    //         tags: / when:        (6)
    //           - save / - os: x   (8)
    //             store: steam     (10)
    //     steam:  / installDir:    (2)
    //       id: 123 / "Dir": {}    (4)
    enum Section { None, Files, Steam, InstallDir, Other };
    Game *game = nullptr;
    Section section = None;
    File *file = nullptr;
    enum Sub { SubNone, SubTags, SubWhen } sub = SubNone;
    SaveManifest::When *when = nullptr;

    auto flushGame = [&] {
        if (!game)
            return;
        if (!game->files.isEmpty()) {
            const int i = int(m_games.size()) - 1;
            if (game->steamId && !m_bySteam.contains(game->steamId))
                m_bySteam.insert(game->steamId, i);
            for (const QString &d : game->installDirs)
                if (!m_byDir.contains(norm(d)))
                    m_byDir.insert(norm(d), i);
            if (!m_byName.contains(norm(game->name)))
                m_byName.insert(norm(game->name), i);
        } else {
            m_games.removeLast(); // nothing to back up: not worth keeping
        }
        game = nullptr;
    };

    qsizetype pos = 0;
    while (pos < yaml.size()) {
        qsizetype nl = yaml.indexOf('\n', pos);
        if (nl < 0)
            nl = yaml.size();
        QByteArray line = yaml.mid(pos, nl - pos);
        pos = nl + 1;
        if (line.endsWith('\r'))
            line.chop(1);
        int indent = 0;
        while (indent < line.size() && line[indent] == ' ')
            ++indent;
        const QByteArray s = line.mid(indent);
        if (s.isEmpty() || s.startsWith('#') || s == "---")
            continue;

        if (indent == 0) {
            flushGame();
            QString key;
            QByteArray value;
            if (!splitKey(s, key, value))
                continue;
            m_games.append(Game{});
            game = &m_games.last();
            game->name = key;
            section = None;
            continue;
        }
        if (!game)
            continue;
        if (indent == 2) {
            QString key;
            QByteArray value;
            splitKey(s, key, value);
            section = key == QLatin1String("files") ? Files
                : key == QLatin1String("steam")     ? Steam
                : key == QLatin1String("installDir") ? InstallDir
                                                     : Other;
            file = nullptr;
            continue;
        }
        switch (section) {
        case Steam:
            if (indent == 4 && s.startsWith("id:"))
                game->steamId = s.mid(3).trimmed().toUInt();
            break;
        case InstallDir:
            if (indent == 4) {
                QString key;
                QByteArray value;
                if (splitKey(s, key, value))
                    game->installDirs << key;
            }
            break;
        case Files:
            if (indent == 4) {
                QString key;
                QByteArray value;
                if (splitKey(s, key, value)) {
                    game->files.append(File{key, {}, {}});
                    file = &game->files.last();
                    sub = SubNone;
                }
            } else if (file && indent == 6) {
                sub = s.startsWith("tags:") ? SubTags : s.startsWith("when:") ? SubWhen : SubNone;
                // Flow form: tags: [save, config]
                if (sub == SubTags) {
                    const qsizetype a = s.indexOf('['), b = s.indexOf(']');
                    if (a >= 0 && b > a)
                        for (const QByteArray &t : s.mid(a + 1, b - a - 1).split(','))
                            if (!t.trimmed().isEmpty())
                                file->tags << unquote(t);
                }
            } else if (file && indent == 8 && s.startsWith("- ")) {
                const QByteArray item = s.mid(2).trimmed();
                if (sub == SubTags) {
                    file->tags << unquote(item);
                } else if (sub == SubWhen) {
                    file->when.append(SaveManifest::When{});
                    when = &file->when.last();
                    QString key;
                    QByteArray value;
                    if (splitKey(item, key, value)) {
                        if (key == QLatin1String("os"))
                            when->os = unquote(value);
                        else if (key == QLatin1String("store"))
                            when->store = unquote(value);
                    }
                }
            } else if (file && sub == SubWhen && when && indent == 10) {
                QString key;
                QByteArray value;
                if (splitKey(s, key, value)) {
                    if (key == QLatin1String("os"))
                        when->os = unquote(value);
                    else if (key == QLatin1String("store"))
                        when->store = unquote(value);
                }
            }
            break;
        case None:
        case Other:
            break;
        }
    }
    flushGame();
    if (m_games.isEmpty()) {
        if (error)
            *error = QStringLiteral("no games with save locations in the manifest");
        return false;
    }
    return true;
}

const SaveManifest::Game *SaveManifest::find(quint32 steamId, const QString &installDir, const QString &name) const
{
    if (steamId && m_bySteam.contains(steamId))
        return &m_games[m_bySteam.value(steamId)];
    if (!installDir.isEmpty() && m_byDir.contains(norm(installDir)))
        return &m_games[m_byDir.value(norm(installDir))];
    if (!name.isEmpty() && m_byName.contains(norm(name)))
        return &m_games[m_byName.value(norm(name))];
    return nullptr;
}

} // namespace slc
