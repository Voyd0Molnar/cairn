// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// The translations: English plural forms read right, every language is complete,
// and no translation loses or invents a placeholder.

#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTest>
#include <QTranslator>
#include <QXmlStreamReader>

namespace {

struct Message {
    QString context, source;
    bool numerus = false;
    bool unfinished = false;
    QStringList forms; // one, or one per plural form
};

QList<Message> readTs(const QString &path)
{
    QList<Message> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    QXmlStreamReader x(&f);
    QString context;
    Message m;
    bool inMessage = false;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isStartElement()) {
            const auto n = x.name();
            if (n == QLatin1String("name") && !inMessage) {
                context = x.readElementText();
            } else if (n == QLatin1String("message")) {
                m = Message{context, {}, x.attributes().value(QLatin1String("numerus")) == QLatin1String("yes"), false, {}};
                inMessage = true;
            } else if (n == QLatin1String("source")) {
                m.source = x.readElementText();
            } else if (n == QLatin1String("translation")) {
                m.unfinished = x.attributes().value(QLatin1String("type")) == QLatin1String("unfinished");
                if (!m.numerus)
                    m.forms << x.readElementText();
            } else if (n == QLatin1String("numerusform")) {
                m.forms << x.readElementText();
            }
        } else if (x.isEndElement() && x.name() == QLatin1String("message")) {
            out << m;
            inMessage = false;
        }
    }
    return out;
}

// %1…%9 and %n, as a set: a translation may reorder them but not lose or add one.
QSet<QString> placeholders(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("%(\\d|n)"));
    QSet<QString> out;
    for (auto it = re.globalMatch(s); it.hasNext();)
        out << it.next().captured(0);
    return out;
}

QString ts(const QString &lang) { return QStringLiteral(CAIRN_TS_DIR "/cairn_%1.ts").arg(lang); }

} // namespace

class TstI18n : public QObject {
    Q_OBJECT
private slots:
    void englishPluralsRead()
    {
        QTranslator t;
        QVERIFY(t.load(QStringLiteral(CAIRN_QM_DIR "/cairn_en.qm")));
        QCoreApplication::installTranslator(&t);
        auto tr = [](const char *ctx, const char *src, int n) { return QCoreApplication::translate(ctx, src, nullptr, n); };
        QCOMPARE(tr("OverviewPanel", "%n game(s)", 1), QStringLiteral("1 game"));
        QCOMPARE(tr("OverviewPanel", "%n game(s)", 58), QStringLiteral("58 games"));
        QCOMPARE(tr("OverviewPanel", "%n game(s)", 0), QStringLiteral("0 games"));
        QCOMPARE(tr("LibraryView", "%n game(s)", 2), QStringLiteral("2 games"));
        QCOMPARE(tr("OverviewPanel", "%n library(ies)", 1), QStringLiteral("1 library"));
        QCOMPARE(tr("MainWindow", "%n library(ies)", 3), QStringLiteral("3 libraries"));
        QCOMPARE(tr("CleanupDialog", "%n item(s) were left as they are.", 1), QStringLiteral("1 item was left as it is."));
        QCOMPARE(tr("CleanupDialog", "%n item(s) were left as they are.", 4), QStringLiteral("4 items were left as they are."));
        QCOMPARE(tr("MainWindow", "%n entries could not be read", 1), QStringLiteral("1 entry could not be read"));
        QCoreApplication::removeTranslator(&t);
    }

    void englishFormsAreWhole()
    {
        const QList<Message> all = readTs(ts(QStringLiteral("en")));
        QVERIFY(all.size() > 40);
        static const QRegularExpression marker(QStringLiteral("\\((s|es|ies)\\)"));
        for (const Message &m : all) {
            QVERIFY2(m.numerus, qPrintable(m.source)); // the English file holds only plurals
            QCOMPARE(m.forms.size(), 2);
            for (const QString &f : m.forms) {
                QVERIFY2(!f.isEmpty(), qPrintable(m.source));
                QVERIFY2(!marker.match(f).hasMatch(), qPrintable(f));
                QCOMPARE(placeholders(f), placeholders(m.source));
            }
        }
    }

    void languagesComplete_data()
    {
        QTest::addColumn<QString>("lang");
        QTest::addColumn<int>("plurals");
        QTest::newRow("pl") << QStringLiteral("pl") << 3;
        QTest::newRow("de") << QStringLiteral("de") << 2;
        QTest::newRow("ru") << QStringLiteral("ru") << 3;
        QTest::newRow("da") << QStringLiteral("da") << 2;
    }
    void languagesComplete()
    {
        QFETCH(QString, lang);
        QFETCH(int, plurals);
        const QList<Message> all = readTs(ts(lang));
        QVERIFY(all.size() > 1000);
        for (const Message &m : all) {
            const QString where = lang + QLatin1Char(' ') + m.context + QLatin1String(": ") + m.source;
            QVERIFY2(!m.unfinished, qPrintable(where));
            QCOMPARE(m.forms.size(), m.numerus ? plurals : 1);
            for (const QString &f : m.forms) {
                QVERIFY2(!f.trimmed().isEmpty() || m.source.trimmed().isEmpty(), qPrintable(where));
                QVERIFY2(placeholders(f) == placeholders(m.source), qPrintable(where + QLatin1String(" → ") + f));
            }
        }
        QVERIFY(QFile::exists(QStringLiteral(CAIRN_QM_DIR "/cairn_%1.qm").arg(lang)));
    }
};

QTEST_GUILESS_MAIN(TstI18n)
#include "tst_i18n.moc"
