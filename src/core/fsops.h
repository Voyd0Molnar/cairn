// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QString>

#include <atomic>
#include <functional>

namespace slc {

struct CopyResult {
    bool ok = false;
    QString error;
    qint64 files = 0;       // regular files
    qint64 dirs = 0;
    qint64 symlinks = 0;
    qint64 hardlinks = 0;   // extra names for a file already copied
    qint64 skipped = 0;     // sockets, fifos, devices: not copied
    qint64 bytes = 0;       // file contents (apparent size)
    qint64 reflinked = 0;   // files cloned with FICLONE (share blocks with the source)
    qint64 copied = 0;      // files copied byte by byte

    // "reflink", "copy" or "reflink+copy"
    QString method() const;
};

using CopyProgress = std::function<void(qint64 files, qint64 bytes)>;

// Copies the directory tree `src` to `dst` (which must not exist yet) on the
// same machine: modes and times kept, symlinks copied as symlinks (never
// followed), hardlinks kept. Each file is cloned with FICLONE when the
// filesystem can, and copied otherwise. A regular file `src` is copied as one
// file. On failure or cancel `dst` may be left
// half-written; the caller removes it.
CopyResult copyTree(const QString &src, const QString &dst, const std::atomic_bool *cancel = nullptr,
                    const CopyProgress &progress = {});

// Tries a real clone: one file of `src` into an unnamed temporary file in the folder `dstDir`
// (nothing stays behind). The filesystem's name does not settle it: btrfs folders with
// `chattr +C`, XFS made without reflink and ZFS without block cloning all copy in full.
enum class CloneProbe { Works, Fails, Unknown }; // Unknown: no file to try with, or no temporary file possible
CloneProbe probeClone(const QString &src, const QString &dstDir);

// Deletes `path` and everything below it. Refuses unless `path` lies strictly
// inside `mustBeInside`. Never follows symlinks and never enters another
// filesystem: a prefix holds links to / and to the game folder.
bool removeTree(const QString &path, const QString &mustBeInside, QString *error = nullptr);

// rename(2) with RENAME_EXCHANGE: swaps two paths atomically.
bool exchangePaths(const QString &a, const QString &b, QString *error = nullptr);

// rename(2); fails with EXDEV between filesystems (and btrfs subvolumes).
bool renamePath(const QString &from, const QString &to, QString *error = nullptr, bool *crossDevice = nullptr);

} // namespace slc
