// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "sizes.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <unistd.h>

class TstSizes : public QObject {
    Q_OBJECT
private slots:
    void hardlinksAndSymlinks()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = dir.path() + QStringLiteral("/m");
        QVERIFY(QDir().mkpath(root + QStringLiteral("/sub")));
        QFile f(root + QStringLiteral("/sub/a.bin"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(100000, 'x'));
        f.close();
        QVERIFY(::link(QFile::encodeName(f.fileName()).constData(),
                       QFile::encodeName(root + QStringLiteral("/b.bin")).constData()) == 0);
        QFile big(dir.path() + QStringLiteral("/outside.bin"));
        QVERIFY(big.open(QIODevice::WriteOnly));
        big.write(QByteArray(1000000, 'y'));
        big.close();
        QVERIFY(QFile::link(dir.path(), root + QStringLiteral("/loop")));

        const slc::DirSize s = slc::measureDirectory(root);
        QVERIFY(s.exists);
        // The folders and the link add a little: next to nothing on btrfs, 4096 per folder on ext4.
        QVERIFY2(s.apparent >= 100000, qPrintable(QString::number(s.apparent)));
        QVERIFY(s.apparent < 200000);                               // hardlink counted once, symlink not followed
        QCOMPARE(s.files, qint64(4)); // m, sub, loop and one of the two hardlinked names
        QVERIFY(!s.partial());

        QVERIFY(!slc::measureDirectory(dir.path() + QStringLiteral("/nope")).exists);
    }

    void cancel()
    {
        std::atomic_bool stop{true};
        QTemporaryDir dir;
        QVERIFY(QDir().mkpath(dir.path() + QStringLiteral("/x")));
        QVERIFY(slc::measureDirectory(dir.path(), &stop).cancelled);
    }
};

QTEST_GUILESS_MAIN(TstSizes)
#include "tst_sizes.moc"
