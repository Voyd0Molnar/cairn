// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "fsops.h"
#include "sizes.h"

#include <QApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QPointer>
#include <QProgressDialog>
#include <QtConcurrent>

#include <memory>

namespace slc {

// Runs `fn(cancel, progress)` in a worker thread behind a modal progress dialog.
template<typename R, typename F>
R runWithProgress(QWidget *parent, const QString &title, F fn)
{
    QProgressDialog dlg(title, QCoreApplication::translate("slc", "Cancel"), 0, 0, parent);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(300);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    auto cancel = std::make_shared<std::atomic_bool>(false);
    QObject::connect(&dlg, &QProgressDialog::canceled, [cancel] { cancel->store(true); });
    QPointer<QProgressDialog> guard(&dlg);
    CopyProgress progress = [guard, title](qint64 files, qint64 bytes) {
        QMetaObject::invokeMethod(qApp, [guard, title, files, bytes] {
            if (guard)
                guard->setLabelText(QCoreApplication::translate("slc", "%1\n%n file(s), %2", nullptr, int(files)).arg(title, formatBytes(bytes)));
        }, Qt::QueuedConnection);
    };
    QFutureWatcher<R> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<R>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([fn, cancel, progress] { return fn(cancel.get(), progress); }));
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return watcher.result();
}


} // namespace slc
