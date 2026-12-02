// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QString>

#include <atomic>

namespace slc {

struct DirSize {
    qint64 allocated = 0;   // st_blocks * 512: what the files take on disk
    qint64 apparent = 0;    // sum of st_size
    qint64 files = 0;
    qint64 unreadable = 0;  // entries we could not open or stat (permissions, I/O)
    qint64 otherMounts = 0; // directories on another filesystem, not entered
    bool exists = false;
    bool cancelled = false;

    bool partial() const { return unreadable > 0 || otherMounts > 0 || cancelled; }
};

// Walks `path` without following symlinks and without leaving its filesystem.
// Hardlinked files are counted once. Only reads metadata.
DirSize measureDirectory(const QString &path, const std::atomic_bool *cancel = nullptr);

QString formatBytes(qint64 bytes);

} // namespace slc
