// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

// Valve's KeyValues: the text form (libraryfolders.vdf, appmanifest_*.acf,
// config.vdf) and the binary form (shortcuts.vdf). Both parse into the same tree.
namespace vdf {

struct Node {
    QString key;
    QString value;            // leaf value (binary ints are stored as decimal text)
    QList<Node> children;     // non-empty or isObject=true for { ... } blocks
    bool isObject = false;
    // Text form only: byte range of `"key" value` or `"key" { ... }` in the source,
    // so a file can be edited in place without rewriting the rest.
    qsizetype begin = -1;
    qsizetype end = -1;

    // Keys are case-insensitive in Valve's files ("AppName" vs "appname").
    const Node *child(const QString &k) const;
    QString str(const QString &k, const QString &def = {}) const;
    // Walks a path of keys: node.at({"AppState", "installdir"}).
    const Node *at(std::initializer_list<QString> path) const;
};

struct ParseResult {
    std::optional<Node> root;   // a synthetic object holding the top-level pairs
    QString error;              // empty on success
    int line = 0;
};

ParseResult parseText(const QByteArray &data);
// `keyTable`: appinfo.vdf v29 stores keys as int32 indexes into a string table.
ParseResult parseBinary(const QByteArray &data, const QStringList *keyTable = nullptr);

ParseResult parseTextFile(const QString &path);
ParseResult parseBinaryFile(const QString &path);

} // namespace vdf
