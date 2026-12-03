// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QStringList>

// `cairn --watch`: no window. Looks once a minute whether a game with automatic
// backups has closed and backs its saves up, like the Saves tab does while the
// window is open. Meant to run as the cairn-watch user service.
int runWatch(const QStringList &extraRoots);

// `cairn --monitor`: no window. Records every game run (time, CPU, GPU, FPS when its
// frames are recorded) for Telemetry. Meant to run as the cairn-monitor user service.
int runMonitor();

// `cairn --list-saves`: every game and the save folders CAIRN would back up.
int listSaves(const QStringList &extraRoots, const QString &manifestPath = {});
