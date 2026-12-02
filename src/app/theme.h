#pragma once

#include <QColor>
#include <QString>
#include <QStringList>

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
QString customFile();             // <config>/steam-cartographer/theme.json

// Colours for marks in the views, readable on the current palette.
QColor leftover();
QColor dimmed();

} // namespace Theme
