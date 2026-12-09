// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "service.h"

#include "gamelogs.h"
#include "telemetry.h"
#include "watcher.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QTimer>
#include <QPainter>
#include <QCoreApplication>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>
#include <QVBoxLayout>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

namespace service {

using slc::serviceRunning;
using slc::monitorServiceRunning;

namespace {

QString unitFile(Unit u) { return unitName(u) + QStringLiteral(".service"); }
QString argOf(Unit u) { return u == Unit::Saves ? QStringLiteral("--watch") : QStringLiteral("--monitor"); }
QString describe(Unit u)
{
    return u == Unit::Saves ? QStringLiteral("CAIRN: back up game saves when a game closes")
                            : QStringLiteral("CAIRN: record every game run (time, CPU, GPU, FPS)");
}

struct Run {
    int code = -1;
    QString out;
};

Run run(const QString &program, const QStringList &args, QStringList *commands = nullptr)
{
    if (commands)
        *commands << program + QLatin1Char(' ') + args.join(QLatin1Char(' '));
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(program, args);
    if (!p.waitForFinished(15000)) {
        p.kill();
        return {-1, QCoreApplication::translate("service", "%1 did not answer").arg(program)};
    }
    return {p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1, QString::fromLocal8Bit(p.readAll()).trimmed()};
}

QString exe() { return QCoreApplication::applicationFilePath(); }

bool writeFile(const QString &path, const QByteArray &data, bool executable, QString *error)
{
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QCoreApplication::translate("service", "cannot write %1: %2").arg(path, f.errorString());
        return false;
    }
    if (executable)
        QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    return true;
}

QString configHome() { return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation); }

// The package installs the units; a build run from elsewhere gets its own, pointing at itself.
bool ensureSystemdUnit(Unit u, QString *error)
{
    for (const QString &dir : {QStringLiteral("/usr/lib/systemd/user"), QStringLiteral("/usr/local/lib/systemd/user"),
                               QStringLiteral("/etc/systemd/user")})
        if (QFileInfo::exists(dir + QLatin1Char('/') + unitFile(u)) && exe().startsWith(QStringLiteral("/usr/")))
            return true;
    const QByteArray text = QStringLiteral("[Unit]\nDescription=%1\nAfter=graphical-session.target\n\n[Service]\nType=simple\n"
                                           "ExecStart=\"%2\" %3\nRestart=on-failure\nRestartSec=30\nNice=10\n"
                                           "IOSchedulingClass=idle\n\n[Install]\nWantedBy=default.target\n")
                                .arg(describe(u), exe(), argOf(u))
                                .toUtf8();
    return writeFile(configHome() + QStringLiteral("/systemd/user/") + unitFile(u), text, false, error);
}

bool ensureOpenRcScript(Unit u, QString *error)
{
    if (QFileInfo::exists(QStringLiteral("/etc/user/init.d/") + unitName(u)) && exe().startsWith(QStringLiteral("/usr/")))
        return true;
    const QByteArray text = QStringLiteral("#!/sbin/openrc-run\ndescription=\"%1\"\ncommand=\"%2\"\ncommand_args=\"%3\"\n"
                                           "command_background=true\npidfile=\"${XDG_RUNTIME_DIR:-/tmp}/%4.pid\"\n")
                                .arg(describe(u), exe(), argOf(u), unitName(u))
                                .toUtf8();
    return writeFile(configHome() + QStringLiteral("/rc/init.d/") + unitName(u), text, true, error);
}

} // namespace

Init detect()
{
    if (QFileInfo(QStringLiteral("/run/systemd/system")).isDir() && !QStandardPaths::findExecutable(QStringLiteral("systemctl")).isEmpty())
        return Init::Systemd;
    if (QFileInfo::exists(QStringLiteral("/run/openrc")) && !QStandardPaths::findExecutable(QStringLiteral("rc-update")).isEmpty())
        return Init::OpenRC;
    return Init::None;
}

QString initName(Init i)
{
    return i == Init::Systemd ? QStringLiteral("systemd") : i == Init::OpenRC ? QStringLiteral("OpenRC") : QString();
}

QString unitName(Unit u) { return u == Unit::Saves ? QStringLiteral("cairn-watch") : QStringLiteral("cairn-monitor"); }

bool enabled(Init i, Unit u)
{
    if (i == Init::Systemd)
        return run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("is-enabled"), QStringLiteral("--quiet"), unitFile(u)}).code == 0;
    if (i == Init::OpenRC)
        return run(QStringLiteral("rc-update"), {QStringLiteral("--user"), QStringLiteral("show"), QStringLiteral("default")})
            .out.contains(unitName(u));
    return false;
}

bool running(Unit u) { return u == Unit::Saves ? serviceRunning() : monitorServiceRunning(); }

QString manualCommand(Init i, Unit u)
{
    if (i == Init::Systemd)
        return QStringLiteral("systemctl --user enable --now %1").arg(unitFile(u));
    if (i == Init::OpenRC)
        return QStringLiteral("rc-update --user add %1 default").arg(unitName(u));
    return QStringLiteral("cairn %1").arg(argOf(u));
}

bool setEnabled(Init i, Unit u, bool on, QString *error, QStringList *commands)
{
    const QString unit = unitFile(u), rcName = unitName(u);
    auto fail = [error](const Run &r, const QString &what) {
        if (error)
            *error = r.out.isEmpty() ? QCoreApplication::translate("service", "%1 failed").arg(what) : r.out;
        return false;
    };
    if (i == Init::Systemd) {
        if (on && !ensureSystemdUnit(u, error))
            return false;
        run(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("daemon-reload")}, commands);
        const Run r = run(QStringLiteral("systemctl"),
                          {QStringLiteral("--user"), on ? QStringLiteral("enable") : QStringLiteral("disable"), QStringLiteral("--now"), unit},
                          commands);
        return r.code == 0 || fail(r, QStringLiteral("systemctl"));
    }
    if (i == Init::OpenRC) {
        if (on) {
            if (!ensureOpenRcScript(u, error))
                return false;
            const Run a = run(QStringLiteral("rc-update"), {QStringLiteral("--user"), QStringLiteral("add"), rcName, QStringLiteral("default")}, commands);
            if (a.code != 0)
                return fail(a, QStringLiteral("rc-update"));
            const Run s = run(QStringLiteral("rc-service"), {QStringLiteral("--user"), rcName, QStringLiteral("start")}, commands);
            return s.code == 0 || fail(s, QStringLiteral("rc-service"));
        }
        run(QStringLiteral("rc-service"), {QStringLiteral("--user"), rcName, QStringLiteral("stop")}, commands);
        const Run d = run(QStringLiteral("rc-update"), {QStringLiteral("--user"), QStringLiteral("del"), rcName, QStringLiteral("default")}, commands);
        return d.code == 0 || fail(d, QStringLiteral("rc-update"));
    }
    if (error)
        *error = QCoreApplication::translate("service", "Neither systemd nor OpenRC runs here.");
    return false;
}

QString framesEnvFile() { return configHome() + QStringLiteral("/environment.d/60-cairn-frames.conf"); }

QString framesFlagFile() { return configHome() + QStringLiteral("/cairn/frames-every-game"); }

bool framesForEveryGame() { return QFileInfo::exists(framesFlagFile()); }

void migrateFramesSetting()
{
    if (!QFileInfo::exists(framesEnvFile()))
        return;
    QString err;
    if (QFileInfo::exists(framesFlagFile()) || writeFile(framesFlagFile(), QByteArray("# Written by CAIRN: record the frame times of every game Steam starts.\n"), false, &err))
        QFile::remove(framesEnvFile());
}

bool protonLogsInThisSession() { return qgetenv("PROTON_LOG") == "1"; }

QString protonLogEnvFile() { return configHome() + QStringLiteral("/environment.d/61-cairn-proton-log.conf"); }

bool protonLogsForEveryGame() { return QFileInfo::exists(protonLogEnvFile()); }

bool setProtonLogsForEveryGame(bool on, QString *error)
{
    if (!on) {
        if (QFileInfo::exists(protonLogEnvFile()) && !QFile::remove(protonLogEnvFile())) {
            if (error)
                *error = QCoreApplication::translate("service", "cannot remove %1").arg(protonLogEnvFile());
            return false;
        }
        return true;
    }
    QDir().mkpath(slc::protonLogFolder());
    return writeFile(protonLogEnvFile(),
                     QStringLiteral("# Written by CAIRN: Proton writes a log for every game (Game logs tab).\n"
                                    "PROTON_LOG=1\nPROTON_LOG_DIR=%1\n").arg(slc::protonLogFolder()).toUtf8(),
                     false, error);
}

bool setFramesForEveryGame(bool on, QString *error)
{
    // The old session variable goes either way: the layer reads the file now.
    if (QFileInfo::exists(framesEnvFile()) && !QFile::remove(framesEnvFile())) {
        if (error)
            *error = QCoreApplication::translate("service", "cannot remove %1").arg(framesEnvFile());
        return false;
    }
    if (!on) {
        if (QFileInfo::exists(framesFlagFile()) && !QFile::remove(framesFlagFile())) {
            if (error)
                *error = QCoreApplication::translate("service", "cannot remove %1").arg(framesFlagFile());
            return false;
        }
        return true;
    }
    return writeFile(framesFlagFile(), QByteArray("# Written by CAIRN: record the frame times of every game Steam starts.\n"),
                     false, error);
}

} // namespace service

// --- switch ---------------------------------------------------------------------------------

SwitchButton::SwitchButton(QWidget *parent) : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
}

void SwitchButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QRectF track = QRectF(rect()).adjusted(1, 3, -1, -3);
    // Off: a track that stands out from any background, light or dark.
    const QColor text = pal.color(QPalette::WindowText), base = pal.color(QPalette::Window);
    auto mixed = [](const QColor &a, const QColor &b, double t) {
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t);
    };
    QColor on = pal.color(QPalette::Highlight), off = mixed(base, text, 0.32);
    if (!isEnabled()) {
        on.setAlphaF(0.4);
        off.setAlphaF(0.4);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? on : off);
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const double d = track.height() - 4;
    const double x = isChecked() ? track.right() - d - 2 : track.left() + 2;
    p.setBrush(isChecked() ? pal.color(QPalette::HighlightedText) : mixed(base, text, 0.85));
    p.drawEllipse(QRectF(x, track.top() + 2, d, d));
    if (hasFocus()) {
        p.setPen(QPen(on, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5), track.height() / 2 + 1, track.height() / 2 + 1);
    }
}

// --- one service -----------------------------------------------------------------------------

ServiceRow::ServiceRow(service::Unit unit, bool withTitle, QWidget *parent) : QWidget(parent), m_unit(unit), m_init(service::detect())
{
    auto *title = new QLabel(unit == service::Unit::Saves ? tr("<b>Save backups</b>") : tr("<b>Game monitor</b>"));
    auto *what = new QLabel(unit == service::Unit::Saves
                                ? tr("Backs up the saves of games set to back up automatically, when they close.")
                                : tr("Records every game you start: how long it ran, CPU, GPU, and FPS when frame times "
                                     "are on. Shown in Telemetry → Games."));
    what->setWordWrap(true);
    m_state = new QLabel;
    m_state->setTextFormat(Qt::RichText);
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_switch = new SwitchButton;
    m_switch->setToolTip(m_init == service::Init::None
                             ? tr("Needs systemd or OpenRC 0.60+. Without them, start <code>%1</code> at login yourself.")
                                   .arg(service::manualCommand(m_init, unit))
                             : tr("A %1 user service: starts with your login and runs with CAIRN closed.").arg(service::initName(m_init)));
    auto *text = new QVBoxLayout;
    text->setSpacing(2);
    text->addWidget(title);
    title->setVisible(withTitle);
    text->addWidget(what);
    text->addWidget(m_state);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 4, 0, 4);
    row->addLayout(text, 1);
    row->addWidget(m_switch, 0, Qt::AlignTop);
    connect(m_switch, &SwitchButton::toggled, this, &ServiceRow::toggled);
    refresh();
}

void ServiceRow::refresh()
{
    const bool on = m_init != service::Init::None && service::enabled(m_init, m_unit);
    const bool runs = service::running(m_unit);
    {
        const QSignalBlocker b(m_switch);
        m_switch->setChecked(on || (m_init == service::Init::None && runs));
    }
    m_switch->setEnabled(m_init != service::Init::None);
    const QColor accent = palette().color(QPalette::Highlight);
    const QString dot = QStringLiteral("<span style='color:%1'>●</span> ").arg(runs ? accent.name() : QStringLiteral("#888888"));
    QString state;
    if (on && runs)
        state = tr("On · running");
    else if (on)
        state = tr("On at login · not running now");
    else if (runs)
        state = tr("Off at login · running now (started by hand)");
    else
        state = tr("Off");
    QString detail = QStringLiteral(" <small>(%1)</small>").arg(service::unitName(m_unit));
    m_state->setText(dot + state + detail);
}

void ServiceRow::toggled(bool on)
{
    QString err;
    QStringList ran;
    if (!service::setEnabled(m_init, m_unit, on, &err, &ran)) {
        QMessageBox mb(QMessageBox::Warning, tr("Background service"),
                       (on ? tr("%1 could not be switched on: %2") : tr("%1 could not be switched off: %2")).arg(service::unitName(m_unit), err),
                       QMessageBox::Ok, this);
        mb.setDetailedText(ran.join(QLatin1Char('\n')));
        mb.exec();
    } else {
        emit changed(on ? tr("%1 is on.").arg(service::unitName(m_unit)) : tr("%1 is off.").arg(service::unitName(m_unit)));
    }
    // The service needs a moment to start (or stop) and take its lock.
    refresh();
    QTimer::singleShot(1500, this, &ServiceRow::refresh);
}

ServicesBox::ServicesBox(QWidget *parent) : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    for (service::Unit u : {service::Unit::Saves, service::Unit::Games}) {
        auto *r = new ServiceRow(u);
        connect(r, &ServiceRow::changed, this, &ServicesBox::changed);
        m_rows << r;
        v->addWidget(r);
    }
}

void ServicesBox::refresh()
{
    for (ServiceRow *r : std::as_const(m_rows))
        r->refresh();
}

// --- settings --------------------------------------------------------------------------------

ServiceSettings::ServiceSettings(QWidget *parent) : QWidget(parent)
{
    m_init = service::detect();
    m_framesWas = service::framesForEveryGame();
    QSettings s;
    auto *box = new ServicesBox;
    connect(box, &ServicesBox::changed, this, &ServiceSettings::changed);
    m_every = new QCheckBox(tr("Record every game I start (not only games whose frame times are recorded)"));
    m_every->setChecked(s.value(QStringLiteral("monitor/everyGame"), true).toBool());
    m_frames = new QCheckBox(tr("Also record the frame times of every game Steam starts"));
    m_frames->setChecked(m_framesWas);
    m_frames->setToolTip(tr("CAIRN's frame recorder then records every game Steam starts, in any desktop session, without "
                            "%1 in each game's Launch Options. Only programs Steam starts for a game are recorded. Takes "
                            "effect the next time a game starts.").arg(slc::frameLaunchOption()));
    m_notify = new QCheckBox(tr("Show a notification when the service backs saves up"));
    m_notify->setChecked(s.value(QStringLiteral("saves/notify"), true).toBool());
    m_notifySlow = new QCheckBox(tr("Show a notification when a game ran clearly slower than its earlier runs"));
    m_notifySlow->setToolTip(tr("After a run with recorded frame times, 2 minutes or longer: average FPS down 15 % or more, "
                                "or the 1% low down 25 % or more, against the runs before."));
    m_notifySlow->setChecked(s.value(QStringLiteral("telemetry/notifySlowdown"), true).toBool());
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(box);
    v->addWidget(m_every);
    v->addWidget(m_frames);
    v->addWidget(m_notify);
    v->addWidget(m_notifySlow);
}

void ServiceSettings::apply(QWidget *dialogParent, const std::function<void(const QString &)> &status)
{
    QSettings s;
    s.setValue(QStringLiteral("monitor/everyGame"), m_every->isChecked());
    s.setValue(QStringLiteral("saves/notify"), m_notify->isChecked());
    s.setValue(QStringLiteral("telemetry/notifySlowdown"), m_notifySlow->isChecked());
    s.sync(); // the services read the same file
    QStringList lines;
    if (m_frames->isChecked() != m_framesWas) {
        QString err;
        if (service::setFramesForEveryGame(m_frames->isChecked(), &err)) {
            m_framesWas = m_frames->isChecked();
            lines << (m_framesWas ? tr("Frame times of every game Steam starts are recorded from the next game on.")
                                  : tr("Frame times are recorded only for games with %1 again, from the next game on.")
                                        .arg(slc::frameLaunchOption()));
        } else {
            QMessageBox::warning(dialogParent, tr("Frame times of every game"), err);
        }
    }
    if (!lines.isEmpty() && status)
        status(lines.join(QLatin1Char(' ')));
}
