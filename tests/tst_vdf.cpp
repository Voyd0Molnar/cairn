// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "appinfo.h"
#include "vdf.h"

#include <QTest>

class TstVdf : public QObject {
    Q_OBJECT
private slots:
    void text()
    {
        const QByteArray d =
            "// comment\n"
            "\"libraryfolders\"\n"
            "{\n"
            "\t\"0\"\n"
            "\t{\n"
            "\t\t\"path\"\t\t\"/home/u/.local/share/Steam\"\n"
            "\t\t\"label\"\t\t\"say \\\"hi\\\"\\\\\"\n"
            "\t\t\"apps\"\n"
            "\t\t{\n"
            "\t\t\t\"228980\"\t\t\"1185384232\"\n"
            "\t\t}\n"
            "\t}\n"
            "\tunquoted value [$WIN32]\n"
            "}\n"
            "\n";
        const vdf::ParseResult r = vdf::parseText(d);
        QVERIFY2(r.root, qPrintable(r.error));
        const vdf::Node *lib = r.root->at({QStringLiteral("LibraryFolders"), QStringLiteral("0")});
        QVERIFY(lib);
        QCOMPARE(lib->str(QStringLiteral("PATH")), QStringLiteral("/home/u/.local/share/Steam"));
        QCOMPARE(lib->str(QStringLiteral("label")), QStringLiteral("say \"hi\"\\"));
        QCOMPARE(lib->child(QStringLiteral("apps"))->children.first().key, QStringLiteral("228980"));
        QCOMPARE(r.root->at({QStringLiteral("libraryfolders"), QStringLiteral("unquoted")})->value, QStringLiteral("value"));
    }

    void textErrors()
    {
        QVERIFY(!vdf::parseText("\"a\" { \"b\" \"c\"").root);
        QVERIFY(!vdf::parseText("\"a\" \"unterminated").root);
        QVERIFY(!vdf::parseText("}").root);
        const vdf::ParseResult r = vdf::parseText("\"a\"\n{\n\"b\"\n}");
        QVERIFY(!r.root);
        QCOMPARE(r.line, 4);
    }

    void binary()
    {
        QByteArray d;
        d.append('\0').append("shortcuts").append('\0');
        d.append('\0').append("0").append('\0');
        d.append('\x02').append("appid").append('\0').append("\xfe\xff\xff\xff", 4); // -2
        d.append('\x01').append("AppName").append('\0').append("Game").append('\0');
        d.append('\x08');
        d.append('\x08');
        d.append('\x08');
        const vdf::ParseResult r = vdf::parseBinary(d);
        QVERIFY2(r.root, qPrintable(r.error));
        const vdf::Node *s = r.root->at({QStringLiteral("shortcuts"), QStringLiteral("0")});
        QVERIFY(s);
        QCOMPARE(s->str(QStringLiteral("appname")), QStringLiteral("Game"));
        QCOMPARE(quint32(s->str(QStringLiteral("appid")).toLongLong()), 0xfffffffeu);
        QVERIFY(!vdf::parseBinary(d.left(20)).root);
    }

    void platformsFromLaunchOptions()
    {
        // Baldur's Gate 3: common/oslist says windows,macos; the Linux build is a launch option.
        const vdf::ParseResult r = vdf::parseText(
            "\"appinfo\" { \"common\" { \"oslist\" \"windows,macos\" }"
            " \"config\" { \"launch\" {"
            "   \"0\" { \"executable\" \"Launcher\\\\LariLauncher.exe\" \"config\" { \"oslist\" \"windows\" } }"
            "   \"2\" { \"executable\" \"bin\\\\bg3\" \"config\" { \"oslist\" \"linux\" } } } }"
            " \"depots\" { \"1086941\" { \"config\" { \"oslist\" \"windows\" } } } }");
        QVERIFY2(r.root, qPrintable(r.error));
        const QString os = slc::platformsOf(*r.root);
        QVERIFY(os.split(QLatin1Char(',')).contains(QStringLiteral("linux")));
        QVERIFY(os.split(QLatin1Char(',')).contains(QStringLiteral("windows")));
        // A Linux depot alone counts too.
        const vdf::ParseResult d = vdf::parseText(
            "\"appinfo\" { \"common\" { \"oslist\" \"windows\" } \"depots\" { \"5\" { \"config\" { \"oslist\" \"linux\" } } } }");
        QVERIFY(slc::platformsOf(*d.root).contains(QStringLiteral("linux")));
        const vdf::ParseResult w = vdf::parseText("\"appinfo\" { \"common\" { \"oslist\" \"windows\" } }");
        QCOMPARE(slc::platformsOf(*w.root), QStringLiteral("windows"));
    }

    void binaryKeyTable()
    {
        const QStringList keys{QStringLiteral("appinfo"), QStringLiteral("name")};
        QByteArray d;
        d.append('\0').append("\x00\x00\x00\x00", 4);
        d.append('\x01').append("\x01\x00\x00\x00", 4).append("Hades").append('\0');
        d.append('\x08').append('\x08');
        const vdf::ParseResult r = vdf::parseBinary(d, &keys);
        QVERIFY2(r.root, qPrintable(r.error));
        QCOMPARE(r.root->at({QStringLiteral("appinfo"), QStringLiteral("name")})->value, QStringLiteral("Hades"));
        QByteArray bad = d;
        bad[1] = 9;
        QVERIFY(!vdf::parseBinary(bad, &keys).root);
    }
};

QTEST_GUILESS_MAIN(TstVdf)
#include "tst_vdf.moc"
