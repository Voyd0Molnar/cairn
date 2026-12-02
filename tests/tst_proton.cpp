// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "proton.h"
#include "protondb.h"
#include "vdf.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace slc;

namespace {

const QByteArray kConfig =
    "\"InstallConfigStore\"\n"
    "{\n"
    "\t\"Software\"\n"
    "\t{\n"
    "\t\t\"Valve\"\n"
    "\t\t{\n"
    "\t\t\t\"Steam\"\n"
    "\t\t\t{\n"
    "\t\t\t\t\"AutoUpdateWindowEnabled\"\t\t\"0\"\n"
    "\t\t\t\t\"CompatToolMapping\"\n"
    "\t\t\t\t{\n"
    "\t\t\t\t\t\"0\"\n"
    "\t\t\t\t\t{\n"
    "\t\t\t\t\t\t\"name\"\t\t\"proton_experimental\"\n"
    "\t\t\t\t\t\t\"config\"\t\t\"\"\n"
    "\t\t\t\t\t\t\"priority\"\t\t\"75\"\n"
    "\t\t\t\t\t}\n"
    "\t\t\t\t\t\"397540\"\n"
    "\t\t\t\t\t{\n"
    "\t\t\t\t\t\t\"name\"\t\t\"GE-Proton11-11\"\n"
    "\t\t\t\t\t\t\"config\"\t\t\"\"\n"
    "\t\t\t\t\t\t\"priority\"\t\t\"250\"\n"
    "\t\t\t\t\t}\n"
    "\t\t\t\t}\n"
    "\t\t\t\t\"Other\"\t\t\"keep me \\\"quoted\\\"\"\n"
    "\t\t\t}\n"
    "\t\t}\n"
    "\t}\n"
    "}\n";

QString mapped(const QByteArray &text, quint32 appid)
{
    const vdf::ParseResult r = vdf::parseText(text);
    const vdf::Node *m = r.root->at({QStringLiteral("InstallConfigStore"), QStringLiteral("Software"), QStringLiteral("Valve"),
                                     QStringLiteral("Steam"), QStringLiteral("CompatToolMapping")});
    const vdf::Node *e = m ? m->child(QString::number(appid)) : nullptr;
    return e ? e->str(QStringLiteral("name")) : QString();
}

} // namespace

class TstProton : public QObject {
    Q_OBJECT
private slots:
    void replaceExisting()
    {
        const ConfigEdit e = editCompatMapping(kConfig, 397540, QStringLiteral("proton_10"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QCOMPARE(e.before, QStringLiteral("GE-Proton11-11"));
        QCOMPARE(mapped(e.newText, 397540), QStringLiteral("proton_10"));
        QCOMPARE(mapped(e.newText, 0), QStringLiteral("proton_experimental"));
        // Only the one entry changed.
        QByteArray expected = kConfig;
        expected.replace("\"GE-Proton11-11\"", "\"proton_10\"");
        QCOMPARE(e.newText, expected);
    }

    void keepsConfigAndPriority()
    {
        QByteArray cfg = kConfig;
        cfg.replace("\"config\"\t\t\"\"\n\t\t\t\t\t\t\"priority\"\t\t\"250\"", "\"config\"\t\t\"dxvk\"\n\t\t\t\t\t\t\"priority\"\t\t\"100\"");
        QVERIFY(cfg.contains("dxvk"));
        const ConfigEdit e = editCompatMapping(cfg, 397540, QStringLiteral("proton_10"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QVERIFY(e.newText.contains("\"config\"\t\t\"dxvk\""));
        QVERIFY(e.newText.contains("\"priority\"\t\t\"100\""));
    }

    void addNewAndRemove()
    {
        const ConfigEdit add = editCompatMapping(kConfig, 1091500, QStringLiteral("GE-Proton10-26"));
        QVERIFY2(add.ok, qPrintable(add.error));
        QVERIFY(add.before.isEmpty());
        QCOMPARE(mapped(add.newText, 1091500), QStringLiteral("GE-Proton10-26"));
        QVERIFY(add.newText.contains("\t\t\t\t\t\"1091500\"\n\t\t\t\t\t{\n\t\t\t\t\t\t\"name\""));
        QVERIFY(add.newText.contains("keep me \\\"quoted\\\""));

        const ConfigEdit rm = editCompatMapping(add.newText, 1091500, {});
        QVERIFY2(rm.ok, qPrintable(rm.error));
        QCOMPARE(rm.newText, kConfig); // back to the original, byte for byte
    }

    void createMappingBlock()
    {
        QByteArray noMap = kConfig;
        const qsizetype a = noMap.indexOf("\t\t\t\t\"CompatToolMapping\"");
        const qsizetype b = noMap.indexOf("\t\t\t\t\"Other\"");
        noMap.remove(a, b - a);
        const ConfigEdit e = editCompatMapping(noMap, 70, QStringLiteral("proton_9"));
        QVERIFY2(e.ok, qPrintable(e.error));
        QCOMPARE(mapped(e.newText, 70), QStringLiteral("proton_9"));
    }

    void broken()
    {
        QVERIFY(!editCompatMapping("\"InstallConfigStore\" {", 1, QStringLiteral("x")).ok);
        QVERIFY(!editCompatMapping("\"Something\" { }", 1, QStringLiteral("x")).ok);
    }

    void applyNeedsSteamClosed()
    {
        QTemporaryDir t;
        const QString cfg = t.path() + QStringLiteral("/config.vdf");
        QFile f(cfg);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(kConfig);
        f.close();
        const QString proc = t.path() + QStringLiteral("/proc");
        QDir().mkpath(proc + QStringLiteral("/42"));
        QFile comm(proc + QStringLiteral("/42/comm"));
        QVERIFY(comm.open(QIODevice::WriteOnly));
        comm.write("steam\n");
        comm.close();

        ApplyResult r = applyCompatMapping(cfg, 397540, QStringLiteral("proton_10"), t.path() + QStringLiteral("/bak"), proc);
        QVERIFY(!r.ok);
        QVERIFY(r.error.contains(QStringLiteral("Steam is running")));

        QFile::remove(proc + QStringLiteral("/42/comm"));
        r = applyCompatMapping(cfg, 397540, QStringLiteral("proton_10"), t.path() + QStringLiteral("/bak"), proc);
        QVERIFY2(r.ok, qPrintable(r.error));
        QFile b(r.backup);
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), kConfig);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(mapped(f.readAll(), 397540), QStringLiteral("proton_10"));
    }

    void protonDb()
    {
        const QByteArray json = R"({"bestReportedTier":"platinum","confidence":"strong","score":0.77,"tier":"gold","total":2813,"trendingTier":"platinum"})";
        const ProtonDbSummary s = parseProtonDbSummary(json, QDateTime::currentDateTime());
        QVERIFY(s.valid);
        QVERIFY(s.enoughData());
        QVERIFY(s.verdict().contains(QStringLiteral("gold")));
        QVERIFY(s.verdict().contains(QStringLiteral("platinum")));
        const ProtonDbSummary thin = parseProtonDbSummary(R"({"tier":"gold","confidence":"low","total":2})", {});
        QVERIFY(thin.valid);
        QVERIFY(!thin.enoughData());
        QVERIFY(!parseProtonDbSummary("not json", {}).valid);
        QCOMPARE(protonDbPageUrl(70).toString(), QStringLiteral("https://www.protondb.com/app/70"));
    }
};

QTEST_GUILESS_MAIN(TstProton)
#include "tst_proton.moc"
