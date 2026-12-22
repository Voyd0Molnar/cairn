// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace slc {

// A screen in use, as the kernel drives it: real pixels, whatever scale the desktop draws at.
struct DisplayMode {
    QString connector;    // eDP-1, DP-2, HDMI-A-1: the name Wayland desktops use too
    int width = 0;
    int height = 0;
    int refresh = 0;      // Hz, rounded; 0 = not known
    bool vrr = false;     // the screen can vary its refresh rate
    QString gpu;          // the card that drives it, vendor:device, e.g. "1002:15bf"
};

// The graphics cards of this computer, vendor:device.
QStringList graphicsCards(const QString &sysRoot = QStringLiteral("/sys/class/drm"));

// The screens that are on. Asks a graphics card only when it drives one of them, so a
// sleeping laptop GPU is not woken. When the card cannot be asked, the screen's preferred
// mode from sysfs is taken, without the refresh rate.
QList<DisplayMode> activeDisplays(const QString &sysRoot = QStringLiteral("/sys/class/drm"),
                                  const QString &devRoot = QStringLiteral("/dev/dri"));

} // namespace slc
