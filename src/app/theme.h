// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QColor>
#include <QFont>
#include <QString>
#include <QStringList>

class QWidget;

// Colour themes, the same way B.LAIR_QT and HOARD do them: "Native" keeps the
// desktop's own style and palette; every other theme is a palette laid over it.
// A theme.json with a "colors" object (B.LAIR_QT's format) shows up as "Custom".
namespace Theme {

inline const QString kNative = QStringLiteral("Native");
inline const QString kCustom = QStringLiteral("Custom");

// Call once, after QApplication exists and before any window: remembers the
// system palette and style, then applies the saved choice.
void init();

QStringList names();              // Native, the built-in themes, Custom if its file exists
QString current();
void apply(const QString &name);  // applies live and saves the choice
QString customFile();             // <config>/cairn/theme.json

// Fonts. An empty family means the desktop's own font.
struct FontChoice {
    QString family;
    int pointSize = 0;      // 0 = the desktop's size
    QString monoFamily;     // for paths; empty = the desktop's fixed-width font
};
FontChoice fontChoice();
QFont systemFont();
QFont systemMonoFont();
void applyFont(const FontChoice &c, bool save = true);
QFont monoFont();           // the font for paths, at the interface size

// Colours for marks in the views, readable on the current palette.
QColor leftover();
QColor dimmed();

// One type scale for the whole window: 1 = a page's title, 2 = a section or card title.
void heading(QWidget *w, int level);

} // namespace Theme
