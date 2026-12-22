// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "appinfo.h"
#include "proton.h"
#include "protondb.h"
#include "vdf.h"

#include <QtEndian>
#include <QFileInfo>
#include <QDateTime>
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
    // Since December 2026 Steam keeps its app info in 256 files.
    void appInfoShards()
    {
        const auto n32 = [](quint32 v) { v = qToLittleEndian(v); return QByteArray(reinterpret_cast<const char *>(&v), 4); };
        const auto str = [&](quint32 key, const char *v) { return '\x01' + n32(key) + QByteArray(v) + '\0'; };
        const auto open = [&](quint32 key) { return QByteArray(1, '\0') + n32(key); };
        const QByteArray keys("appinfo\0common\0name\0oslist\0type\0", 32);
        const auto app = [&](const char *name, const char *os) {
            return QByteArray(20, 's') + open(0) + open(1) + str(2, name) + str(3, os) + str(4, "Game") + QByteArray("\x08\x08\x08\x08");
        };
        const auto shard = [&](const QList<QPair<quint32, QByteArray>> &apps, int extraInFirst) {
            QByteArray table, data;
            for (const auto &[id, kv] : apps) {
                QByteArray e = n32(id) + n32(quint32(data.size())) + n32(quint32(kv.size()));
                e += QByteArray(62 - e.size(), 'x');
                const int extra = table.isEmpty() ? extraInFirst : 0;
                e += n32(quint32(extra));
                e += QByteArray(80 - e.size() + 4 * extra, 'y');
                table += e;
                data += kv;
            }
            return n32(0x0756442a) + n32(1) + n32(7) + n32(256) + n32(quint32(apps.size())) + n32(quint32(table.size())) + n32(5)
                + n32(quint32(keys.size())) + n32(quint32(data.size())) + QByteArray(8, 'c') + table + keys + data;
        };
        QTemporaryDir t;
        const auto put = [&t](const QString &name, const QByteArray &d, const QDateTime &when) {
            QDir().mkpath(QFileInfo(t.path() + name).path());
            QFile f(t.path() + name);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(d);
            f.flush();
            QVERIFY(f.setFileTime(when, QFileDevice::FileModificationTime));
        };
        const QDateTime now = QDateTime::currentDateTime();
        // The first entry is longer than usual, as Baldur's Gate 3's is.
        const QByteArray a = shard({{1086940, app("Three", "windows,linux")}, {20, app("Twenty", "windows")}}, 2);
        put(QStringLiteral("/appcache/appinfo/appinfo_07.vdf"), a, now);
        put(QStringLiteral("/appcache/appinfo/appinfo_08.vdf"), shard({}, 0), now);
        put(QStringLiteral("/appcache/appinfo/appinfo_09.vdf"), a.left(a.size() - 1), now); // cut short
        put(QStringLiteral("/appcache/appinfo/appinfo_0a.vdf"), shard({{30, app("Thirty", "linux")}}, 0), now);
        QCOMPARE(appInfoFiles(t.path()).size(), 4);
        QString err;
        const QHash<quint32, AppInfo> got = readAppInfo(appInfoFiles(t.path()), {}, &err);
        QCOMPARE(got.size(), 3); // the damaged one costs only itself
        QVERIFY2(err.contains(QStringLiteral("appinfo_09.vdf")), qPrintable(err));
        QCOMPARE(got.value(1086940).name, QStringLiteral("Three"));
        QCOMPARE(got.value(1086940).oslist, QStringLiteral("windows,linux"));
        QCOMPARE(got.value(20).name, QStringLiteral("Twenty"));
        QCOMPARE(got.value(30).type, QStringLiteral("game"));
        QCOMPARE(readAppInfo(a, {20}).size(), 1);
        for (int cut = 0; cut < a.size(); ++cut) // never past the end, never stuck
            readAppInfo(a.left(cut), {});
        QByteArray wild = a;
        for (const int at : {16, 20, 24, 28, 32, 44 + 4, 44 + 8, 44 + 62}) {
            wild = a;
            wild.replace(at, 4, n32(0xfffffff0u));
            readAppInfo(wild, {});
        }

        // The old single file counts only when Steam wrote it last.
        put(QStringLiteral("/appcache/appinfo.vdf"), "old", now.addDays(-3));
        QCOMPARE(appInfoFiles(t.path()).size(), 4);
        put(QStringLiteral("/appcache/appinfo.vdf"), "old", now.addDays(3));
        QCOMPARE(appInfoFiles(t.path()), QStringList{t.path() + QStringLiteral("/appcache/appinfo.vdf")});
        QVERIFY(appInfoFiles(t.path() + QStringLiteral("/none")).isEmpty());
    }

    void missingTools()
    {
        ProtonInfo p;
        CompatTool custom;
        custom.name = QStringLiteral("GE-Proton11-12-x86_64");
        custom.installed = true;
        p.tools << custom;
        // Steam's own list not read: nothing is called missing.
        QVERIFY(!p.missing(QStringLiteral("proton_11")));
        QVERIFY(!p.missing(custom.name));
        CompatTool valve;
        valve.name = QStringLiteral("proton_10");
        valve.source = QStringLiteral("Steam");
        CompatTool runtime = valve;
        runtime.name = QStringLiteral("steamlinuxruntime");
        p.tools << valve << runtime;
        QVERIFY(p.missing(QStringLiteral("proton_10")));
        QVERIFY(p.missing(QStringLiteral("GE-Proton1-1")));
        QVERIFY(!p.missing(custom.name));
        QVERIFY(!p.missing(QString()));
        // A Linux runtime is not Proton, installed or not, listed or not.
        QVERIFY(!p.missing(QStringLiteral("steamlinuxruntime")));
        QVERIFY(!p.missing(QStringLiteral("SteamLinuxRuntime_sniper")));
        QVERIFY(!p.missing(QStringLiteral("legacysteamruntime")));
    }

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
