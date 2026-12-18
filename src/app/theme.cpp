// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "theme.h"

#include <QApplication>
#include <QVariant>
#include <QWidget>
#include <QFontDatabase>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

namespace Theme {

namespace {

struct RoleEntry {
    const char *key;
    QPalette::ColorRole role;
};

// The keys B.LAIR_QT uses, so its theme files work here too.
constexpr RoleEntry kRoles[] = {
    {"window", QPalette::Window},           {"windowText", QPalette::WindowText},
    {"base", QPalette::Base},               {"alternateBase", QPalette::AlternateBase},
    {"text", QPalette::Text},               {"button", QPalette::Button},
    {"buttonText", QPalette::ButtonText},   {"brightText", QPalette::BrightText},
    {"highlight", QPalette::Highlight},     {"highlightedText", QPalette::HighlightedText},
    {"link", QPalette::Link},               {"linkVisited", QPalette::LinkVisited},
    {"placeholderText", QPalette::PlaceholderText},
    {"toolTipBase", QPalette::ToolTipBase}, {"toolTipText", QPalette::ToolTipText},
    {"light", QPalette::Light},             {"midlight", QPalette::Midlight},
    {"dark", QPalette::Dark},               {"mid", QPalette::Mid},
    {"shadow", QPalette::Shadow},
};

QPalette g_system;
QString g_systemStyle;
QString g_current;
QFont g_systemFont;
FontChoice g_font;

QColor blend(const QColor &a, const QColor &b)
{
    return QColor((a.red() + b.red()) / 2, (a.green() + b.green()) / 2, (a.blue() + b.blue()) / 2);
}

QJsonObject builtIn(const QString &name)
{
    QFile f(QStringLiteral(":/themes.json"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array())
        if (v.toObject().value(QStringLiteral("name")).toString() == name)
            return v.toObject().value(QStringLiteral("colors")).toObject();
    return {};
}

QJsonObject custom()
{
    QFile f(customFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("colors")).toObject();
}

// Built on the system palette every time, so themes never pile on each other.
QPalette paletteFrom(const QJsonObject &colors)
{
    QPalette p = g_system;
    for (const RoleEntry &e : kRoles) {
        const QColor c(colors.value(QLatin1String(e.key)).toString());
        if (!c.isValid())
            continue;
        p.setColor(QPalette::Active, e.role, c);
        p.setColor(QPalette::Inactive, e.role, c);
        p.setColor(QPalette::Disabled, e.role, c);
    }
    // Disabled text halfway between the text and what it sits on, so it reads as disabled.
    p.setColor(QPalette::Disabled, QPalette::WindowText,
               blend(p.color(QPalette::Active, QPalette::WindowText), p.color(QPalette::Active, QPalette::Window)));
    p.setColor(QPalette::Disabled, QPalette::Text,
               blend(p.color(QPalette::Active, QPalette::Text), p.color(QPalette::Active, QPalette::Base)));
    p.setColor(QPalette::Disabled, QPalette::ButtonText,
               blend(p.color(QPalette::Active, QPalette::ButtonText), p.color(QPalette::Active, QPalette::Button)));
    return p;
}

} // namespace

QString customFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/theme.json");
}

void init()
{
    g_system = QApplication::palette();
    g_systemStyle = QApplication::style() ? QApplication::style()->name() : QString();
    g_systemFont = QApplication::font();
    apply(QSettings().value(QStringLiteral("ui/theme"), kNative).toString());
    QSettings s;
    FontChoice f;
    f.family = s.value(QStringLiteral("ui/fontFamily")).toString();
    f.pointSize = s.value(QStringLiteral("ui/fontSize"), 0).toInt();
    f.monoFamily = s.value(QStringLiteral("ui/monoFamily")).toString();
    applyFont(f, false);
}

QStringList names()
{
    QStringList out{kNative};
    QFile f(QStringLiteral(":/themes.json"));
    if (f.open(QIODevice::ReadOnly))
        for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array())
            out << v.toObject().value(QStringLiteral("name")).toString();
    if (!custom().isEmpty())
        out << kCustom;
    return out;
}

QString current() { return g_current; }

void apply(const QString &name)
{
    QJsonObject colors;
    if (name == kCustom)
        colors = custom();
    else if (name != kNative)
        colors = builtIn(name);

    // Unknown or empty theme: fall back to the desktop's own look.
    if (colors.isEmpty()) {
        if (!g_systemStyle.isEmpty() && QApplication::style()->name() != g_systemStyle)
            QApplication::setStyle(QStyleFactory::create(g_systemStyle));
        QApplication::setPalette(g_system);
        g_current = kNative;
    } else {
        QApplication::setPalette(paletteFrom(colors));
        g_current = name;
    }
    QSettings().setValue(QStringLiteral("ui/theme"), g_current);
}

FontChoice fontChoice() { return g_font; }

QFont systemFont() { return g_systemFont; }

QFont systemMonoFont() { return QFontDatabase::systemFont(QFontDatabase::FixedFont); }

void applyFont(const FontChoice &c, bool save)
{
    g_font = c;
    QFont f = g_systemFont;
    if (!c.family.isEmpty())
        f.setFamily(c.family);
    if (c.pointSize > 0)
        f.setPointSize(c.pointSize);
    QApplication::setFont(f);
    // Headings hold a size of their own: they follow the new one at their level.
    for (QWidget *w : QApplication::allWidgets())
        if (const QVariant l = w->property("cairnHeading"); l.isValid())
            heading(w, l.toInt());
    if (save) {
        QSettings s;
        s.setValue(QStringLiteral("ui/fontFamily"), c.family);
        s.setValue(QStringLiteral("ui/fontSize"), c.pointSize);
        s.setValue(QStringLiteral("ui/monoFamily"), c.monoFamily);
    }
}

QFont monoFont()
{
    QFont m = systemMonoFont();
    if (!g_font.monoFamily.isEmpty())
        m.setFamily(g_font.monoFamily);
    m.setPointSizeF(QApplication::font().pointSizeF() * 0.92);
    return m;
}

QColor leftover()
{
    // Amber, darker on light backgrounds and lighter on dark ones.
    return QApplication::palette().color(QPalette::Base).lightness() > 128 ? QColor(0xb4, 0x5f, 0x06)
                                                                           : QColor(0xf0, 0xa4, 0x4b);
}

QColor dimmed() { return QApplication::palette().color(QPalette::Disabled, QPalette::Text); }

void heading(QWidget *w, int level)
{
    // Only weight and size are set: the family still follows the interface font.
    QFont f;
    f.setBold(true);
    f.setPointSizeF(QApplication::font().pointSizeF() * (level <= 1 ? 1.35 : 1.12));
    w->setFont(f);
    w->setProperty("cairnHeading", level);
}

} // namespace Theme
