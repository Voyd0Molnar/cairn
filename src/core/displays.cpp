// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "displays.h"

#include <QDir>
#include <QFile>
#include <QMap>

#include <cerrno>
#include <cstring>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace slc {

namespace {

QByteArray readLine(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readLine().trimmed() : QByteArray();
}

bool ask(int fd, unsigned long request, void *arg)
{
    int r;
    do
        r = ioctl(fd, request, arg);
    while (r < 0 && (errno == EINTR || errno == EAGAIN));
    return r == 0;
}

quint64 address(void *p) { return quint64(reinterpret_cast<quintptr>(p)); }

bool vrrCapable(int fd, const std::vector<quint32> &props, const std::vector<quint64> &values)
{
    for (size_t i = 0; i < props.size(); ++i) {
        drm_mode_get_property p{};
        p.prop_id = props[i];
        if (ask(fd, DRM_IOCTL_MODE_GETPROPERTY, &p) && std::strncmp(p.name, "vrr_capable", DRM_PROP_NAME_LEN) == 0)
            return values[i] == 1;
    }
    return false;
}

// What the card shows on `connectorId` now.
bool currentMode(int fd, quint32 connectorId, DisplayMode *out)
{
    // Room for one mode: with none, the kernel would probe the screen again (slow, can flicker).
    drm_mode_modeinfo one{};
    drm_mode_get_connector c{};
    c.connector_id = connectorId;
    c.count_modes = 1;
    c.modes_ptr = address(&one);
    if (!ask(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.encoder_id)
        return false;
    std::vector<quint32> props(c.count_props);
    std::vector<quint64> values(c.count_props);
    drm_mode_get_connector again{};
    again.connector_id = connectorId;
    again.count_modes = 1;
    again.modes_ptr = address(&one);
    again.count_props = quint32(props.size());
    again.props_ptr = address(props.data());
    again.prop_values_ptr = address(values.data());
    if (ask(fd, DRM_IOCTL_MODE_GETCONNECTOR, &again) && again.count_props <= props.size())
        out->vrr = vrrCapable(fd, props, values);

    drm_mode_get_encoder e{};
    e.encoder_id = c.encoder_id;
    drm_mode_crtc crtc{};
    if (!ask(fd, DRM_IOCTL_MODE_GETENCODER, &e) || !e.crtc_id)
        return false;
    crtc.crtc_id = e.crtc_id;
    if (!ask(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) || !crtc.mode_valid)
        return false;
    const drm_mode_modeinfo &m = crtc.mode;
    out->width = m.hdisplay;
    out->height = m.vdisplay;
    if (m.htotal && m.vtotal)
        out->refresh = qRound(double(m.clock) * 1000.0 / m.htotal / m.vtotal);
    return out->width > 0 && out->height > 0;
}

// "1002:15bf" from card1/device/{vendor,device}, which say 0x1002 and 0x15bf.
QString cardId(const QDir &sys, const QString &card)
{
    const QByteArray v = readLine(sys.filePath(card + QStringLiteral("/device/vendor"))),
                     d = readLine(sys.filePath(card + QStringLiteral("/device/device")));
    if (!v.startsWith("0x") || !d.startsWith("0x"))
        return {};
    return QString::fromLatin1(v.mid(2) + ':' + d.mid(2));
}

} // namespace

QStringList graphicsCards(const QString &sysRoot)
{
    QStringList out;
    const QDir sys(sysRoot);
    for (const QString &card : sys.entryList({QStringLiteral("card*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (!card.contains(QLatin1Char('-')))
            if (const QString id = cardId(sys, card); !id.isEmpty())
                out << id;
    return out;
}

QList<DisplayMode> activeDisplays(const QString &sysRoot, const QString &devRoot)
{
    // card1-eDP-1/{status,enabled,connector_id,modes}, by card.
    QMap<QString, QStringList> byCard;
    const QDir sys(sysRoot);
    for (const QString &entry : sys.entryList({QStringLiteral("card*-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (readLine(sys.filePath(entry + QStringLiteral("/status"))) == "connected"
            && readLine(sys.filePath(entry + QStringLiteral("/enabled"))) == "enabled")
            byCard[entry.section(QLatin1Char('-'), 0, 0)] << entry;

    QList<DisplayMode> out;
    for (auto it = byCard.cbegin(); it != byCard.cend(); ++it) {
        const int fd = open(QFile::encodeName(devRoot + QLatin1Char('/') + it.key()).constData(), O_RDWR | O_CLOEXEC);
        for (const QString &entry : it.value()) {
            DisplayMode d;
            d.connector = entry.section(QLatin1Char('-'), 1);
            d.gpu = cardId(sys, it.key());
            const quint32 id = readLine(sys.filePath(entry + QStringLiteral("/connector_id"))).toUInt();
            if (fd < 0 || !id || !currentMode(fd, id, &d)) {
                const QList<QByteArray> wh = readLine(sys.filePath(entry + QStringLiteral("/modes"))).split('x');
                if (wh.size() != 2)
                    continue;
                d.width = wh[0].toInt();
                d.height = wh[1].toInt(); // "1080i" gives 0: skipped below
            }
            if (d.width > 0 && d.height > 0)
                out << d;
        }
        if (fd >= 0)
            close(fd);
    }
    return out;
}

} // namespace slc
