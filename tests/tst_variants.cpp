// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "variants.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <sys/stat.h>

using namespace slc;

namespace {

void write(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

QByteArray read(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}

quint64 inode(const QString &p)
{
    struct stat st {};
    lstat(QFile::encodeName(p).constData(), &st);
    return st.st_ino;
}

} // namespace

class TstVariants : public QObject {
    Q_OBJECT
private slots:
    void lifecycle()
    {
        QTemporaryDir t;
        const QString lib = t.path() + QStringLiteral("/lib");
        const QString game = lib + QStringLiteral("/steamapps/common/Game");
        write(game + QStringLiteral("/Data/Skyrim.esm"), "vanilla");
        write(game + QStringLiteral("/game.exe"), "MZ");
        const QString store = variantStoreFor(lib);

        VariantSet s = loadVariants(store, 489830, QStringLiteral("Game"), game);
        QVERIFY(!s.started());
        QString err;
        QVERIFY(!duplicateLive(s, QStringLiteral("x"), QStringLiteral("1")).ok); // must name current files first
        QVERIFY2(startVariants(s, QStringLiteral("Original"), QStringLiteral("100"), &err), qPrintable(err));
        QVERIFY(!startVariants(s, QStringLiteral("again"), QStringLiteral("100")));
        const QString original = s.liveId;
        QVERIFY(QFileInfo::exists(game)); // nothing moved

        VariantCopyResult d = duplicateLive(s, QStringLiteral("Modded"), QStringLiteral("100"));
        QVERIFY2(d.ok, qPrintable(d.error));
        const QString modded = d.variant.id;
        QCOMPARE(read(s.dataDir(modded) + QStringLiteral("/Data/Skyrim.esm")), QByteArray("vanilla"));
        QCOMPARE(s.variants.size(), 2);

        // Switch to Modded and install a "mod" into the live folder.
        const quint64 gameIno = inode(game);
        SwitchResult sw = switchVariant(s, modded, QStringLiteral("100"));
        QVERIFY2(sw.ok, qPrintable(sw.error));
        QCOMPARE(s.liveId, modded);
        QVERIFY(inode(game) != gameIno);                      // a different folder is in place
        QCOMPARE(inode(s.dataDir(original)), gameIno);         // the old one is stored, not copied
        QVERIFY(!QFileInfo::exists(s.dataDir(modded)));
        write(game + QStringLiteral("/Data/Mod.esp"), "mod");

        // Steam updated the game meanwhile (build 101); back to Original.
        sw = switchVariant(s, original, QStringLiteral("101"));
        QVERIFY2(sw.ok, qPrintable(sw.error));
        QVERIFY(!QFileInfo::exists(game + QStringLiteral("/Data/Mod.esp")));
        QCOMPARE(read(s.dataDir(modded) + QStringLiteral("/Data/Mod.esp")), QByteArray("mod"));
        QCOMPARE(s.find(modded)->buildId, QStringLiteral("101"));

        // Reload from disk.
        VariantSet again = loadVariants(store, 489830, QStringLiteral("Game"), game);
        QCOMPARE(again.liveId, original);
        QCOMPARE(again.variants.size(), 2);
        QVERIFY(again.live()->live);
        QVERIFY(again.note.isEmpty());

        QVERIFY2(renameVariant(again, modded, QStringLiteral("Modded (SKSE)"), &err), qPrintable(err));
        QVERIFY(!deleteVariant(again, original, &err)); // live
        QVERIFY2(deleteVariant(again, modded, &err), qPrintable(err));
        QVERIFY(!QFileInfo::exists(again.dataDir(modded)));
        QCOMPARE(read(game + QStringLiteral("/Data/Skyrim.esm")), QByteArray("vanilla"));
    }

    void interruptedSwitchIsFinished()
    {
        QTemporaryDir t;
        const QString lib = t.path() + QStringLiteral("/lib");
        const QString game = lib + QStringLiteral("/steamapps/common/Game");
        write(game + QStringLiteral("/a.txt"), "A");
        VariantSet s = loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game);
        QVERIFY(startVariants(s, QStringLiteral("A"), QStringLiteral("1")));
        const QString a = s.liveId;
        VariantCopyResult d = duplicateLive(s, QStringLiteral("B"), QStringLiteral("1"));
        QVERIFY(d.ok);
        const QString b = d.variant.id;
        write(s.dataDir(b) + QStringLiteral("/a.txt"), "B");

        // Do the first half of a switch by hand: journal + exchange, no rename.
        QFile idx(s.appDir() + QStringLiteral("/variants.json"));
        QVERIFY(idx.open(QIODevice::ReadOnly));
        QJsonObject o = QJsonDocument::fromJson(idx.readAll()).object();
        idx.close();
        o.insert(QStringLiteral("switching"), QJsonObject{{QStringLiteral("from"), a}, {QStringLiteral("to"), b},
                                                          {QStringLiteral("liveIno"), double(inode(game))},
                                                          {QStringLiteral("buildId"), QStringLiteral("7")}});
        QVERIFY(idx.open(QIODevice::WriteOnly));
        idx.write(QJsonDocument(o).toJson());
        idx.close();
        QVERIFY(exchangePaths(game, s.dataDir(b)));

        VariantSet r = loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game);
        QVERIFY(!r.note.isEmpty());
        QCOMPARE(r.liveId, b);
        QCOMPARE(read(game + QStringLiteral("/a.txt")), QByteArray("B"));
        QCOMPARE(read(r.dataDir(a) + QStringLiteral("/a.txt")), QByteArray("A"));
        QCOMPARE(r.find(a)->buildId, QStringLiteral("7"));
        // The journal is gone after recovery.
        QVERIFY(loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game).note.isEmpty());
    }

    void stuckSwitchKeepsItsJournal()
    {
        QTemporaryDir t;
        const QString lib = t.path() + QStringLiteral("/lib");
        const QString game = lib + QStringLiteral("/steamapps/common/Game");
        write(game + QStringLiteral("/a.txt"), "A");
        VariantSet s = loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game);
        QVERIFY(startVariants(s, QStringLiteral("A"), QStringLiteral("1")));
        const QString a = s.liveId;
        VariantCopyResult d = duplicateLive(s, QStringLiteral("B"), QStringLiteral("1"));
        QVERIFY(d.ok);
        const QString b = d.variant.id;
        write(s.dataDir(b) + QStringLiteral("/a.txt"), "B");
        QFile idx(s.appDir() + QStringLiteral("/variants.json"));
        QVERIFY(idx.open(QIODevice::ReadOnly));
        QJsonObject o = QJsonDocument::fromJson(idx.readAll()).object();
        idx.close();
        o.insert(QStringLiteral("switching"), QJsonObject{{QStringLiteral("from"), a}, {QStringLiteral("to"), b},
                                                          {QStringLiteral("liveIno"), double(inode(game))},
                                                          {QStringLiteral("buildId"), QStringLiteral("7")}});
        QVERIFY(idx.open(QIODevice::WriteOnly));
        idx.write(QJsonDocument(o).toJson());
        idx.close();
        QVERIFY(exchangePaths(game, s.dataDir(b)));
        // Something in the way: the second rename cannot happen.
        write(s.dataDir(a) + QStringLiteral("/blocker"), "x");

        QString err;
        VariantSet r = loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game, &err);
        QVERIFY(r.pending);
        QVERIFY(!err.isEmpty());
        QCOMPARE(r.liveId, b);                 // what the game folder really holds
        QVERIFY(!renameVariant(r, a, QStringLiteral("x"), &err));  // nothing may drop the journal
        QVERIFY(!switchVariant(r, a, QStringLiteral("7")).ok);
        // Still pending on the next look: the journal was kept.
        QVERIFY(loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game).pending);
        // Out of the way, and the next load finishes it.
        QFile::remove(s.dataDir(a) + QStringLiteral("/blocker"));
        QDir().rmdir(s.dataDir(a));
        VariantSet done = loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game);
        QVERIFY(!done.pending);
        QCOMPARE(done.liveId, b);
        QCOMPARE(read(done.dataDir(a) + QStringLiteral("/a.txt")), QByteArray("A"));
        QVERIFY(loadVariants(variantStoreFor(lib), 1, QStringLiteral("Game"), game).note.isEmpty());
    }

    void pathUse()
    {
        QTemporaryDir t;
        const QString game = t.path() + QStringLiteral("/common/Game");
        QDir().mkpath(game + QStringLiteral("/bin"));
        const QString proc = t.path() + QStringLiteral("/proc");
        QDir().mkpath(proc + QStringLiteral("/10"));
        QVERIFY(QFile::link(game + QStringLiteral("/bin"), proc + QStringLiteral("/10/cwd")));
        write(proc + QStringLiteral("/10/comm"), "Game.exe\n");
        QDir().mkpath(proc + QStringLiteral("/11"));
        write(proc + QStringLiteral("/11/comm"), "wine64-preload\n");
        write(proc + QStringLiteral("/11/cmdline"), QByteArrayLiteral("wine\0Z:") + QFile::encodeName(game).replace('/', '\\') + QByteArrayLiteral("\\bin\\Game.exe\0"));
        QDir().mkpath(proc + QStringLiteral("/12"));
        write(proc + QStringLiteral("/12/comm"), "bash\n");
        write(proc + QStringLiteral("/12/cmdline"), QByteArrayLiteral("bash\0") + QFile::encodeName(game) + QByteArrayLiteral("-other/x\0"));
        const UseCheck u = checkPathUse(game, proc);
        QCOMPARE(u.users.size(), 2);
    }

    void differentFilesystem()
    {
        QTemporaryDir t; // /tmp is usually tmpfs; the build folder is on the real disk
        QTemporaryDir other(QDir::currentPath() + QStringLiteral("/variants-XXXXXX"));
        const QString game = t.path() + QStringLiteral("/common/Game");
        QDir().mkpath(game);
        VariantSet s = loadVariants(other.path() + QStringLiteral("/store"), 1, {}, game);
        QString why;
        struct stat a {}, b {};
        lstat(QFile::encodeName(game).constData(), &a);
        lstat(QFile::encodeName(other.path()).constData(), &b);
        if (a.st_dev == b.st_dev)
            QSKIP("temp and build folders share a filesystem here");
        QVERIFY(!canSwap(s, &why));
        QVERIFY(why.contains(QStringLiteral("different filesystems")));
    }
};

QTEST_GUILESS_MAIN(TstVariants)
#include "tst_variants.moc"
