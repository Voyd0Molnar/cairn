// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "vdf.h"

#include <QFile>
#include <QtEndian>

namespace vdf {

const Node *Node::child(const QString &k) const
{
    for (const Node &c : children)
        if (c.key.compare(k, Qt::CaseInsensitive) == 0)
            return &c;
    return nullptr;
}

QString Node::str(const QString &k, const QString &def) const
{
    const Node *c = child(k);
    return (c && !c->isObject) ? c->value : def;
}

const Node *Node::at(std::initializer_list<QString> path) const
{
    const Node *n = this;
    for (const QString &k : path) {
        n = n->child(k);
        if (!n)
            return nullptr;
    }
    return n;
}

namespace {

class TextParser {
public:
    explicit TextParser(const QByteArray &d) : m_d(d) {}

    ParseResult run()
    {
        ParseResult r;
        Node root;
        root.isObject = true;
        if (!parseBody(root, /*topLevel=*/true)) {
            r.error = m_error;
            r.line = m_line;
            return r;
        }
        r.root = std::move(root);
        return r;
    }

private:
    enum class Tok { End, String, Open, Close, Error };

    void skipSpaceAndComments()
    {
        while (m_p < m_d.size()) {
            const char c = m_d[m_p];
            if (c == '\n') {
                ++m_line;
                ++m_p;
            } else if (c == ' ' || c == '\t' || c == '\r') {
                ++m_p;
            } else if (c == '/' && m_p + 1 < m_d.size() && m_d[m_p + 1] == '/') {
                while (m_p < m_d.size() && m_d[m_p] != '\n')
                    ++m_p;
            } else {
                break;
            }
        }
    }

    Tok next(QString &out)
    {
        skipSpaceAndComments();
        m_tokStart = m_p;
        if (m_p >= m_d.size())
            return Tok::End;
        const char c = m_d[m_p];
        if (c == '{') { ++m_p; return Tok::Open; }
        if (c == '}') { ++m_p; return Tok::Close; }
        QByteArray buf;
        if (c == '"') {
            ++m_p;
            while (true) {
                if (m_p >= m_d.size()) {
                    m_error = QStringLiteral("unterminated string");
                    return Tok::Error;
                }
                char ch = m_d[m_p++];
                if (ch == '"')
                    break;
                if (ch == '\n')
                    ++m_line;
                if (ch == '\\' && m_p < m_d.size()) {
                    const char e = m_d[m_p++];
                    switch (e) {
                    case 'n': ch = '\n'; break;
                    case 't': ch = '\t'; break;
                    case '\\': ch = '\\'; break;
                    case '"': ch = '"'; break;
                    default: buf.append('\\'); ch = e; break;
                    }
                }
                buf.append(ch);
            }
        } else {
            while (m_p < m_d.size()) {
                const char ch = m_d[m_p];
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '{' || ch == '}' || ch == '"')
                    break;
                buf.append(ch);
                ++m_p;
            }
        }
        out = QString::fromUtf8(buf);
        return Tok::String;
    }

    // Conditionals like [$WIN32] follow a value; they carry no meaning for us.
    void skipConditional()
    {
        skipSpaceAndComments();
        if (m_p < m_d.size() && m_d[m_p] == '[') {
            while (m_p < m_d.size() && m_d[m_p] != ']' && m_d[m_p] != '\n')
                ++m_p;
            if (m_p < m_d.size() && m_d[m_p] == ']')
                ++m_p;
        }
    }

    bool parseBody(Node &parent, bool topLevel)
    {
        if (++m_depth > 64) {
            m_error = QStringLiteral("nesting too deep");
            return false;
        }
        while (true) {
            QString key;
            const Tok t = next(key);
            if (t == Tok::Error)
                return false;
            if (t == Tok::End) {
                if (!topLevel) {
                    m_error = QStringLiteral("missing closing brace");
                    return false;
                }
                break;
            }
            if (t == Tok::Close) {
                if (topLevel) {
                    m_error = QStringLiteral("unexpected closing brace");
                    return false;
                }
                break;
            }
            if (t == Tok::Open) {
                m_error = QStringLiteral("block without a key");
                return false;
            }
            const qsizetype keyStart = m_tokStart;
            skipConditional();
            Node n;
            n.key = key;
            n.begin = keyStart;
            QString val;
            const Tok vt = next(val);
            if (vt == Tok::String) {
                n.value = val;
                n.end = m_p;
                skipConditional();
            } else if (vt == Tok::Open) {
                n.isObject = true;
                if (!parseBody(n, false))
                    return false;
                n.end = m_p; // just past the closing brace
            } else {
                if (vt != Tok::Error)
                    m_error = QStringLiteral("key \"%1\" has no value").arg(key);
                return false;
            }
            parent.children.append(std::move(n));
        }
        --m_depth;
        return true;
    }

    const QByteArray &m_d;
    qsizetype m_p = 0;
    qsizetype m_tokStart = 0;
    int m_line = 1;
    int m_depth = 0;
    QString m_error;
};

class BinaryParser {
public:
    BinaryParser(const QByteArray &d, const QStringList *keys) : m_d(d), m_keys(keys) {}

    ParseResult run()
    {
        ParseResult r;
        Node root;
        root.isObject = true;
        if (!parseBody(root, 0)) {
            r.error = m_error.isEmpty() ? QStringLiteral("truncated binary VDF") : m_error;
            return r;
        }
        r.root = std::move(root);
        return r;
    }

private:
    bool readCString(QString &out)
    {
        const qsizetype end = m_d.indexOf('\0', m_p);
        if (end < 0)
            return false;
        out = QString::fromUtf8(m_d.constData() + m_p, end - m_p);
        m_p = end + 1;
        return true;
    }

    bool readKey(QString &out)
    {
        if (!m_keys)
            return readCString(out);
        if (m_p + 4 > m_d.size())
            return false;
        const qint32 idx = qFromLittleEndian<qint32>(m_d.constData() + m_p);
        m_p += 4;
        if (idx < 0 || idx >= m_keys->size()) {
            m_error = QStringLiteral("key index %1 outside the string table").arg(idx);
            return false;
        }
        out = m_keys->at(idx);
        return true;
    }

    bool parseBody(Node &parent, int depth)
    {
        if (depth > 64) {
            m_error = QStringLiteral("nesting too deep");
            return false;
        }
        while (m_p < m_d.size()) {
            const quint8 type = quint8(m_d[m_p++]);
            if (type == 0x08)
                return true;
            Node n;
            if (!readKey(n.key))
                return false;
            switch (type) {
            case 0x00:
                n.isObject = true;
                if (!parseBody(n, depth + 1))
                    return false;
                break;
            case 0x01:
                if (!readCString(n.value))
                    return false;
                break;
            case 0x02: // int32
            case 0x04: // colour
            case 0x06: // pointer
                if (m_p + 4 > m_d.size())
                    return false;
                n.value = QString::number(qFromLittleEndian<qint32>(m_d.constData() + m_p));
                m_p += 4;
                break;
            case 0x03: // float32
                if (m_p + 4 > m_d.size())
                    return false;
                n.value = QString::number(qFromLittleEndian<float>(m_d.constData() + m_p));
                m_p += 4;
                break;
            case 0x07: // uint64
                if (m_p + 8 > m_d.size())
                    return false;
                n.value = QString::number(qFromLittleEndian<quint64>(m_d.constData() + m_p));
                m_p += 8;
                break;
            default:
                m_error = QStringLiteral("unknown binary VDF type 0x%1").arg(type, 2, 16, QLatin1Char('0'));
                return false;
            }
            parent.children.append(std::move(n));
        }
        // Running out of data at the top level is the normal end of file.
        return depth == 0;
    }

    const QByteArray &m_d;
    const QStringList *m_keys = nullptr;
    qsizetype m_p = 0;
    QString m_error;
};

ParseResult readFailed(const QFile &f)
{
    ParseResult r;
    r.error = f.errorString();
    return r;
}

} // namespace

ParseResult parseText(const QByteArray &data) { return TextParser(data).run(); }
ParseResult parseBinary(const QByteArray &data, const QStringList *keyTable)
{
    return BinaryParser(data, keyTable).run();
}

ParseResult parseTextFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return readFailed(f);
    return parseText(f.readAll());
}

ParseResult parseBinaryFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return readFailed(f);
    return parseBinary(f.readAll(), nullptr);
}

} // namespace vdf
