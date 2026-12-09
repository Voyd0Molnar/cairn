// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QAbstractButton>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QCheckBox;
class QLabel;

// CAIRN's two background services, as user services of the init system:
// systemd (systemctl --user) or OpenRC 0.60+ (rc-update --user).
//   cairn-watch    `cairn --watch`    backs up saves when a game closes
//   cairn-monitor  `cairn --monitor`  records every game run: time, CPU, GPU, FPS
// When the package did not install a unit, one is written to the user's own
// config folder, pointing at this program.
namespace service {

enum class Init { None, Systemd, OpenRC };
enum class Unit { Saves, Games };

Init detect();
QString initName(Init i);           // "systemd", "OpenRC"
QString unitName(Unit u);           // cairn-watch, cairn-monitor
bool enabled(Init i, Unit u);       // starts with the session
bool running(Unit u);               // running now, however it was started
// Switches it on (and starts it) or off (and stops it). `commands` gets what was run.
bool setEnabled(Init i, Unit u, bool on, QString *error, QStringList *commands);
QString manualCommand(Init i, Unit u);  // how to switch it on by hand

// Frame times of every game: CAIRN_FRAMES=1 (and CAIRN_FRAMES_GAMES_ONLY=1, so only
// programs Steam starts are recorded) for the whole login session, through
// ~/.config/environment.d (systemd). Takes effect for programs started after the
// next login. Elsewhere the two lines go into the login profile by hand.
QString framesEnvFile();
bool framesForEveryGame();
bool setFramesForEveryGame(bool on, QString *error);
// The frame layer reads this file; until 0.17.2 the setting was framesEnvFile() in
// ~/.config/environment.d, which only some desktop sessions pass to programs.
QString framesFlagFile();
void migrateFramesSetting();
// The Proton log setting is still a session variable: false when this session did not get it.
bool protonLogsInThisSession();

// Proton logs of every game: PROTON_LOG=1 and PROTON_LOG_DIR (CAIRN's proton-logs folder)
// for the whole login session, the same way. Logs can grow to hundreds of MB.
QString protonLogEnvFile();
bool protonLogsForEveryGame();
bool setProtonLogsForEveryGame(bool on, QString *error);

} // namespace service

// An on/off switch.
class SwitchButton : public QAbstractButton {
public:
    explicit SwitchButton(QWidget *parent = nullptr);
    QSize sizeHint() const override { return {44, 24}; }

protected:
    void paintEvent(QPaintEvent *) override;
};

// One service: what it does, whether it runs, and a switch that acts at once.
class ServiceRow : public QWidget {
    Q_OBJECT
public:
    // `withTitle`: false where the card around it already names it.
    ServiceRow(service::Unit unit, bool withTitle = true, QWidget *parent = nullptr);
    void refresh();

signals:
    void changed(const QString &status);

private:
    void toggled(bool on);
    service::Unit m_unit;
    service::Init m_init;
    QLabel *m_state = nullptr;
    SwitchButton *m_switch = nullptr;
};

// Both services, one row each.
class ServicesBox : public QWidget {
    Q_OBJECT
public:
    explicit ServicesBox(QWidget *parent = nullptr);
    void refresh();

signals:
    void changed(const QString &status);

private:
    QList<ServiceRow *> m_rows;
};

// The services and their options, for Settings and Backup options. The switches act
// at once; the options below them are saved by apply().
class ServiceSettings : public QWidget {
    Q_OBJECT
public:
    explicit ServiceSettings(QWidget *parent = nullptr);
    // Saves the options; `status` gets a line for the status bar. Errors show in a dialog.
    void apply(QWidget *dialogParent, const std::function<void(const QString &)> &status);

signals:
    void changed(const QString &status);

private:
    service::Init m_init;
    bool m_framesWas = false;
    QCheckBox *m_every = nullptr;
    QCheckBox *m_frames = nullptr;
    QCheckBox *m_notify = nullptr;
    QCheckBox *m_notifySlow = nullptr;
};
