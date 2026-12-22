// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "launchpanel.h"
#include "theme.h"

#include "covers.h"
#include "gamelogs.h"
#include "libraryview.h"
#include "saves.h"
#include "service.h"
#include "sizes.h"
#include "sysmetrics.h"

#include <QCheckBox>
#include <QGridLayout>
#include <QGuiApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QToolButton>
#include <QLineEdit>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

using namespace slc;

namespace {

QColor tint(const QString &name, int lighter)
{
    const uint h = qHash(name);
    return QColor::fromHsl(int(h % 360), 90, qBound(30, 70 + lighter, 200));
}

// Fills `r` with `img`, cropping what does not fit; a coloured card with the name when there is none.
void drawCover(QPainter *p, const QRectF &r, const QImage &img, const QString &name)
{
    if (!img.isNull()) {
        const QSizeF scaled = QSizeF(img.size()).scaled(r.size(), Qt::KeepAspectRatioByExpanding);
        p->drawImage(QRectF(r.center() - QPointF(scaled.width() / 2, scaled.height() / 2), scaled), img);
        return;
    }
    QLinearGradient g(r.topLeft(), r.bottomRight());
    g.setColorAt(0, tint(name, 10));
    g.setColorAt(1, tint(name, -30));
    p->fillRect(r, g);
    QFont f = p->font();
    f.setBold(true);
    f.setPixelSize(int(qMax(12.0, r.width() / 9)));
    p->setFont(f);
    p->setPen(QColor(255, 255, 255, 230));
    p->drawText(r.adjusted(10, 10, -10, -10), Qt::AlignCenter | Qt::TextWordWrap, name);
}

// A wide tile for "Continue playing": the game's banner and its name.
class RecentTile : public QWidget {
public:
    RecentTile(const QImage &banner, const QString &name, const QString &sub, QWidget *parent = nullptr)
        : QWidget(parent), m_banner(banner), m_name(name), m_sub(sub)
    {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setMinimumSize(200, 110);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    std::function<void()> clicked;
    QSize sizeHint() const override { return {280, 131}; }

protected:
    void mousePressEvent(QMouseEvent *) override
    {
        if (clicked)
            clicked();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
        QPainterPath clip;
        clip.addRoundedRect(r, 8, 8);
        p.setClipPath(clip);
        drawCover(&p, r, m_banner, m_banner.isNull() ? m_name : QString());
        // A dark fade at the bottom so the text reads on any picture.
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0.45, QColor(0, 0, 0, 0));
        g.setColorAt(1, QColor(0, 0, 0, 200));
        p.fillRect(r, g);
        if (underMouse())
            p.fillRect(r, QColor(255, 255, 255, 22));
        QFont f = font();
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        const QFontMetricsF fm(f);
        p.drawText(QRectF(r.left() + 12, r.bottom() - 2 * fm.height() - 10, r.width() - 24, fm.height()), Qt::AlignLeft,
                   fm.elidedText(m_name, Qt::ElideRight, r.width() - 24));
        p.setFont(font());
        p.setPen(QColor(255, 255, 255, 190));
        p.drawText(QRectF(r.left() + 12, r.bottom() - fm.height() - 8, r.width() - 24, fm.height()), Qt::AlignLeft, m_sub);
    }

private:
    QImage m_banner;
    QString m_name, m_sub;
};

QString when(const QDateTime &d) { return d.isValid() ? QLocale().toString(d.date(), QLocale::ShortFormat) : QString(); }

} // namespace

// --- banner ----------------------------------------------------------------------------------

HeroBanner::HeroBanner(QWidget *parent) : QWidget(parent)
{
    setMinimumHeight(170);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void HeroBanner::setArt(const QImage &hero, const QImage &logo, const QString &name)
{
    m_hero = hero;
    m_logo = logo;
    m_name = name;
    update();
}

void HeroBanner::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF r = QRectF(rect()).adjusted(0, 0, 0, -1);
    QPainterPath clip;
    clip.addRoundedRect(r, 10, 10);
    p.setClipPath(clip);
    drawCover(&p, r, m_hero, m_hero.isNull() && m_logo.isNull() ? m_name : QString());
    if (!m_logo.isNull()) {
        const QSizeF s = QSizeF(m_logo.size()).scaled(QSizeF(r.width() * 0.55, r.height() * 0.45), Qt::KeepAspectRatio);
        p.drawImage(QRectF(r.left() + 18, r.bottom() - s.height() - 16, s.width(), s.height()), m_logo);
    }
}

// --- continue playing ------------------------------------------------------------------------

RecentStrip::RecentStrip(QWidget *parent) : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 6);
    auto *title = new QLabel(tr("Continue playing"));
    Theme::heading(title, 2);
    v->addWidget(title);
    m_row = new QHBoxLayout;
    m_row->setSpacing(10);
    v->addLayout(m_row);
}

void RecentStrip::setGames(const QList<SteamRoot> &roots, const QList<Entry> &games)
{
    while (QLayoutItem *it = m_row->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    m_tiles.clear();
    for (const Entry &g : games) {
        const GameArt art = findGameArt(roots, g.appid);
        QImage banner(!art.header.isEmpty() ? art.header : art.hero);
        if (!banner.isNull())
            banner = banner.scaledToWidth(480, Qt::SmoothTransformation);
        auto *tile = new RecentTile(banner, g.name, tr("%1 played · last %2").arg(formatMinutes(g.minutes), when(g.last)));
        const quint32 id = g.appid;
        tile->clicked = [this, id] { emit picked(id); };
        m_row->addWidget(tile);
        m_tiles << tile;
    }
    m_row->addStretch();
    setVisible(!games.isEmpty());
    fitTiles();
}

namespace {
constexpr int kTileMin = 200;
}

QSize RecentStrip::minimumSizeHint() const
{
    const QSize s = QWidget::minimumSizeHint();
    return {kTileMin, s.height()};
}

void RecentStrip::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    fitTiles();
}

void RecentStrip::fitTiles()
{
    const int gap = m_row->spacing();
    const int fit = qMax(1, (width() + gap) / (kTileMin + gap));
    for (int i = 0; i < m_tiles.size(); ++i)
        m_tiles[i]->setVisible(i < fit);
}

// --- play ------------------------------------------------------------------------------------

PlayPanel::PlayPanel(LocalDb *db, QWidget *parent) : QWidget(parent), m_db(db)
{
    m_hero = new HeroBanner;
    m_name = new QLabel;
    QFont nf = m_name->font();
    nf.setBold(true);
    nf.setPointSizeF(nf.pointSizeF() * 1.45);
    m_name->setFont(nf);
    m_name->setWordWrap(true);
    m_meta = new QLabel;
    m_meta->setWordWrap(true);
    m_state = new QLabel;
    m_state->setTextFormat(Qt::RichText);
    m_state->setWordWrap(true);
    m_state->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_play = new QPushButton(tr("Play"));
    m_play->setObjectName(QStringLiteral("playButton"));
    m_play->setCursor(Qt::PointingHandCursor);
    m_play->setMinimumHeight(44);
    QFont pf = m_play->font();
    pf.setBold(true);
    pf.setPointSizeF(pf.pointSizeF() * 1.25);
    m_play->setFont(pf);
    m_facts = new QLabel;
    m_facts->setTextFormat(Qt::RichText);
    m_facts->setWordWrap(true);
    m_facts->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // the side panel's width, not the text's
    m_facts->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_facts->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_saves = new QPushButton(QIcon::fromTheme(QStringLiteral("document-save")), tr("Saves"));
    m_logs = new QPushButton(QIcon::fromTheme(QStringLiteral("text-x-log"), QIcon::fromTheme(QStringLiteral("text-plain"))), tr("Logs"));
    m_stats = new QPushButton(QIcon::fromTheme(QStringLiteral("office-chart-line")), tr("Telemetry"));
    m_steamPage = new QPushButton(QIcon::fromTheme(QStringLiteral("steam")), tr("Steam page"));
    auto *more = new QGridLayout;
    more->addWidget(m_saves, 0, 0);
    more->addWidget(m_logs, 0, 1);
    more->addWidget(m_stats, 1, 0);
    more->addWidget(m_steamPage, 1, 1);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(10, 10, 10, 10);
    v->setSpacing(10);
    v->addWidget(m_hero);
    v->addWidget(m_name);
    v->addWidget(m_meta);
    v->addWidget(m_state);
    v->addWidget(m_play);
    v->addWidget(m_facts);
    v->addLayout(more);
    m_options = new LaunchOptionsBox;
    connect(m_options, &LaunchOptionsBox::status, this, &PlayPanel::status);
    v->addWidget(m_options);
    v->addStretch();

    m_poll = new QTimer(this);
    m_poll->setInterval(5000);
    connect(m_poll, &QTimer::timeout, this, &PlayPanel::lookForRunning);
    connect(m_play, &QPushButton::clicked, this, &PlayPanel::play);
    connect(m_saves, &QPushButton::clicked, this, [this] { emit openSaves(m_appid); });
    connect(m_logs, &QPushButton::clicked, this, [this] { emit openLogs(m_appid); });
    connect(m_stats, &QPushButton::clicked, this, [this] { emit openTelemetry(m_appid); });
    connect(m_steamPage, &QPushButton::clicked, this, [this] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("steam://nav/games/details/%1").arg(m_appid)));
    });
    refresh();
}

void PlayPanel::setProtonPath(const std::function<QString(quint32)> &path) { m_options->setProtonPath(path); }

bool PlayPanel::playable(const AppEntry &a)
{
    return (a.kind == AppKind::Game || a.kind == AppKind::Shortcut) && a.status == AppStatus::Installed;
}

void PlayPanel::setData(const ScanResult *scan, const QHash<quint32, Platform> &platforms, const QList<Playtime> &playtime,
                        const QList<Session> &sessions)
{
    m_scan = scan;
    m_platforms = platforms;
    m_sessions = sessions;
    m_options->setRoots(scan ? scan->roots : QList<SteamRoot>{});
    m_played.clear();
    for (const Playtime &p : playtime) {
        auto &x = m_played[p.appid];
        x.first += p.minutes;
        if (p.lastPlayed > x.second)
            x.second = p.lastPlayed;
    }
    if (!scan)
        m_appid = 0;
    refresh();
}

QList<RecentStrip::Entry> PlayPanel::recent(int count) const
{
    QList<RecentStrip::Entry> out;
    if (!m_scan)
        return out;
    for (const AppEntry &a : m_scan->apps) {
        if (!playable(a))
            continue;
        const auto p = m_played.value(a.appid);
        if (p.second.isValid())
            out << RecentStrip::Entry{a.appid, a.name, p.first, p.second};
    }
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.last > b.last; });
    return out.mid(0, count);
}

void PlayPanel::showApp(quint32 appid)
{
    m_appid = appid;
    refresh();
}

void PlayPanel::refresh()
{
    const AppEntry *app = nullptr;
    if (m_scan && m_appid)
        for (const AppEntry &a : m_scan->apps)
            if (a.appid == m_appid && a.status != AppStatus::Unmanaged)
                app = &a;
    for (QWidget *w : {static_cast<QWidget *>(m_play), static_cast<QWidget *>(m_saves), static_cast<QWidget *>(m_logs),
                       static_cast<QWidget *>(m_stats), static_cast<QWidget *>(m_steamPage)})
        w->setEnabled(app);
    if (!app) {
        m_hero->setArt({}, {}, tr("Pick a game"));
        m_name->setText(tr("Pick a game"));
        m_meta->setText(tr("Pick a game in the library to play it. Manage shows where its files are and what can be done "
                           "with them."));
        m_state->clear();
        m_facts->clear();
        m_options->showApp(0, false);
        return;
    }
    const GameArt art = findGameArt(m_scan->roots, app->appid);
    QImage hero(!art.hero.isEmpty() ? art.hero : art.header);
    if (!hero.isNull())
        hero = hero.scaledToWidth(900, Qt::SmoothTransformation);
    m_hero->setArt(hero, QImage(art.logo), app->name);
    m_name->setText(app->name);
    const auto played = m_played.value(app->appid);
    QStringList meta;
    meta << (played.first > 0 ? tr("%1 played").arg(formatMinutes(played.first)) : tr("Not played yet"));
    if (played.second.isValid())
        meta << tr("last %1").arg(when(played.second));
    m_meta->setText(meta.join(QStringLiteral(" · ")));

    const bool running = m_running.contains(app->appid);
    m_state->setText(running ? QStringLiteral("<span style='color:%1'>●</span> %2")
                                   .arg(palette().color(QPalette::Highlight).name(), tr("Running"))
                             : QString());
    m_play->setText(running ? tr("Running") : tr("Play"));
    m_play->setEnabled(!running);
    const bool shortcut = app->kind == AppKind::Shortcut;
    m_steamPage->setVisible(!shortcut);

    // What is worth knowing before playing.
    auto rowHtml = [](const QString &k, const QString &v) {
        return QStringLiteral("<tr><td style='padding-right:12px; opacity:0.7'>%1</td><td>%2</td></tr>").arg(k.toHtmlEscaped(), v);
    };
    QString facts = QStringLiteral("<table>");
    // The same total as the library's tile (game, prefix, shader cache, workshop), then the game's
    // own files when the rest adds something.
    qint64 size = 0;
    bool measured = false;
    for (const DataItem &d : app->items)
        if (d.kind == ItemKind::Install && d.leftover == Leftover::None && d.bytes >= 0) {
            size += d.bytes;
            measured = true;
        }
    const qint64 total = app->totalBytes();
    if (total >= 0) {
        QString v = formatBytes(total);
        if (measured && formatBytes(size) != v)
            v += QStringLiteral(" <span style='opacity:0.7'>%1</span>").arg(tr("(game files %1)").arg(formatBytes(size)).toHtmlEscaped());
        facts += rowHtml(tr("Size"), v);
    }
    const Platform pf = m_platforms.value(app->appid, Platform::Unknown);
    QString folder;
    for (const DataItem &d : app->items)
        if (d.kind == ItemKind::Install && d.leftover == Leftover::None)
            folder = d.path;
    m_options->showApp(shortcut ? 0 : app->appid, pf != Platform::Linux, folder, app->name);
    if (shortcut)
        facts += rowHtml(tr("Runs"), tr("non-Steam shortcut"));
    else if (pf == Platform::Linux)
        facts += rowHtml(tr("Runs"), tr("Linux native"));
    else if (pf == Platform::Windows || pf == Platform::WindowsByChoice)
        facts += rowHtml(tr("Runs"), tr("Windows, through Proton"));
    // Saves: the newest backup CAIRN keeps, and whether it backs up on its own.
    const QString key = steamSaveKey(app->appid);
    const QString store = QSettings().value(QStringLiteral("saves/store"), defaultSaveStore()).toString();
    QDateTime lastBackup;
    for (const SaveBackup &b : listSaveBackups(store, key))
        if (b.kind != QLatin1String("before-restore") && b.kind != QLatin1String("before-cleanup") && b.created > lastBackup)
            lastBackup = b.created;
    const bool autoOn = m_db && m_db->autoBackupKeys().contains(key);
    facts += rowHtml(tr("Saves"), (lastBackup.isValid() ? tr("backed up %1").arg(when(lastBackup)) : tr("never backed up"))
                                      + QStringLiteral(" · ") + (autoOn ? tr("automatic") : tr("by hand")));
    // The last run CAIRN recorded.
    for (const Session &s : m_sessions)
        if (s.appid == app->appid && s.error.isEmpty()) {
            QString run = tr("%1, %2").arg(when(s.started), formatMinutes(qint64(s.seconds / 60)));
            if (s.hasFrames && s.stats.avgFps > 0)
                run += tr(" · %1 FPS on average, 1% low %2").arg(QString::number(s.stats.avgFps, 'f', 0),
                                                                   QString::number(s.stats.low1Fps, 'f', 0));
            facts += rowHtml(tr("Last recorded run"), run.toHtmlEscaped());
            break; // newest first
        }
    m_facts->setText(facts + QStringLiteral("</table>"));

    // The accent for Play, from the theme.
    const QColor accent = palette().color(QPalette::Highlight), on = palette().color(QPalette::HighlightedText);
    m_play->setStyleSheet(QStringLiteral("QPushButton#playButton { background: %1; color: %2; border: none; border-radius: 8px; }"
                                         "QPushButton#playButton:hover { background: %3; }"
                                         "QPushButton#playButton:disabled { background: %4; color: %2; }")
                              .arg(accent.name(), on.name(), accent.lighter(115).name(), accent.darker(160).name()));
}

void PlayPanel::play()
{
    if (!m_appid)
        return;
    if (!QDesktopServices::openUrl(steamRunUrl(m_appid)))
        QMessageBox::warning(this, tr("Not started"), tr("Steam did not take the request. Is it installed?"));
    else
        emit status(tr("Asked Steam to start %1.").arg(m_name->text()));
    QTimer::singleShot(6000, this, &PlayPanel::lookForRunning);
}

void PlayPanel::lookForRunning()
{
    m_options->steamStateChanged();
    QSet<quint32> now;
    for (const RunningGame &r : runningSteamGames())
        now.insert(r.appid);
    if (now == m_running)
        return;
    m_running = now;
    refresh();
}

void PlayPanel::showEvent(QShowEvent *)
{
    lookForRunning();
    m_poll->start();
}

void PlayPanel::hideEvent(QHideEvent *) { m_poll->stop(); }

namespace {

// gamescope's filters other than the plain one (FSR, NIS, SGSR, nearest) crash it on NVIDIA cards, seen with 3.17.3 and
// driver 620, before the game shows anything; its plain scaling works there. Without a card named it takes the NVIDIA one.
bool canUseFsr(const Gamescope &g)
{
    if (!g.device.isEmpty())
        return !g.device.startsWith(QLatin1String("10de:"));
    for (const QString &card : graphicsCards())
        if (card.startsWith(QLatin1String("10de:")))
            return false;
    return true;
}

} // namespace

LaunchOptionsBox::LaunchOptionsBox(QWidget *parent) : QWidget(parent)
{
    m_head = new QToolButton;
    m_head->setText(tr("Launch options"));
    m_head->setCheckable(true);
    m_head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_head->setAutoRaise(true);
    m_head->setChecked(QSettings().value(QStringLiteral("play/launchOptions"), false).toBool());
    m_body = new QWidget;
    m_account = new QComboBox;
    m_account->setToolTip(tr("Launch options are kept per Steam account."));
    static const QHash<QString, QPair<const char *, const char *>> texts{
        {QStringLiteral("frames"), {QT_TR_NOOP("Record frame times (CAIRN)"),
                                    QT_TR_NOOP("CAIRN's own recorder: FPS, 1% lows and frame times in Telemetry.")}},
        {QStringLiteral("protonlog"), {QT_TR_NOOP("Write a Proton log"),
                                       QT_TR_NOOP("steam-<appid>.log in your home folder, shown in Game logs. Large; switch it "
                                                  "off when you are done.")}},
        {QStringLiteral("gamemode"), {QT_TR_NOOP("Feral GameMode"),
                                      QT_TR_NOOP("Runs the game through gamemoderun: CPU governor and priorities for games.")}},
        {QStringLiteral("wayland"), {QT_TR_NOOP("Native Wayland (Proton 10 and newer)"),
                                     QT_TR_NOOP("Proton's Wayland driver instead of XWayland.")}},
        {QStringLiteral("hdr"), {QT_TR_NOOP("HDR (native Wayland or gamescope)"),
                                 QT_TR_NOOP("Needs an HDR screen, and native Wayland or gamescope.")}},
        {QStringLiteral("wined3d"), {QT_TR_NOOP("WineD3D instead of DXVK"),
                                     QT_TR_NOOP("OpenGL-based Direct3D: slower, sometimes starts games DXVK cannot.")}},
        {QStringLiteral("dlss"), {QT_TR_NOOP("Newest DLSS"),
                                  QT_TR_NOOP("The game uses a newer DLSS than the one it came with. For games that have DLSS.")}},
        {QStringLiteral("fsr4"), {QT_TR_NOOP("FSR 4 instead of FSR 3.1"),
                                  QT_TR_NOOP("For games with FSR 3.1. Made for the Radeon RX 9000; slower on the RX 7000.")}},
        {QStringLiteral("xess"), {QT_TR_NOOP("Newest XeSS"),
                                  QT_TR_NOOP("The game uses a newer XeSS than the one it came with. For games that have XeSS.")}},
        {QStringLiteral("optiscaler"), {QT_TR_NOOP("OptiScaler"),
                                        QT_TR_NOOP("Lets you choose another upscaler than the game offers, such as FSR in a game with only "
                                                   "DLSS. Insert opens its menu in the game.")}},
        {QStringLiteral("upscalehud"), {QT_TR_NOOP("Show which upscaler runs"),
                                        QT_TR_NOOP("DLSS and FSR 4 write their name and version in a corner of the picture.")}},
        {QStringLiteral("systemlibs"), {QT_TR_NOOP("System libraries, no Steam Runtime"),
                                        QT_TR_NOOP("Starts the game outside Steam's container, with the libraries of this system. Can help "
                                                   "with sound, input or graphics drivers; a game that needs an older library will not start.")}},
        {QStringLiteral("systemsdl"), {QT_TR_NOOP("System SDL instead of the game's"),
                                       QT_TR_NOOP("For older games with a built-in SDL 2: newer controllers and Wayland. Needs the system "
                                                  "libraries.")}},
        {QStringLiteral("sdlwayland"), {QT_TR_NOOP("Native Wayland (SDL games)"),
                                        QT_TR_NOOP("Without XWayland, for games made with SDL. The Steam overlay does not work then.")}},
        {QStringLiteral("glthread"), {QT_TR_NOOP("OpenGL on its own thread"),
                                      QT_TR_NOOP("Can speed up OpenGL games held back by the processor. Switch it off if the picture breaks.")}},
        {QStringLiteral("decimal"), {QT_TR_NOOP("Decimal point, not comma"),
                                     QT_TR_NOOP("For games that misread their own files in languages that write 1,5: wrong sizes, missing "
                                                "objects, crashes on loading.")}},
    };
    auto *bv = new QVBoxLayout(m_body);
    bv->setContentsMargins(8, 0, 0, 0);
    bv->setSpacing(4);
    bv->addWidget(m_account);
    // Upscaling folds away: five switches that only some games and Protons can use.
    m_upHead = new QToolButton;
    m_upHead->setText(tr("Upscaling"));
    m_upHead->setCheckable(true);
    m_upHead->setAutoRaise(true);
    m_upHead->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_upBody = new QWidget;
    auto *uv = new QVBoxLayout(m_upBody);
    uv->setContentsMargins(20, 0, 0, 0);
    uv->setSpacing(4);
    const auto foldUp = [this](bool open) {
        m_upHead->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        m_upBody->setVisible(open);
    };
    connect(m_upHead, &QToolButton::toggled, this, foldUp);
    foldUp(false);
    for (const LaunchToggle &t : launchToggles()) {
        const auto txt = texts.value(t.id);
        auto *c = new QCheckBox(tr(txt.first));
        QString tip = tr(txt.second) + QStringLiteral("\n") + (t.wrapper.isEmpty() ? t.env : t.wrapper);
        m_tips << tip;
        connect(c, &QCheckBox::toggled, this, [this, t](bool on) {
            QString line = setToggle(m_line->text(), t, on);
            // The system's SDL is not there inside Steam's container: it needs the system libraries.
            for (const LaunchToggle &o : launchToggles())
                if ((on && t.id == QLatin1String("systemsdl") && o.id == QLatin1String("systemlibs"))
                    || (!on && t.id == QLatin1String("systemlibs") && o.id == QLatin1String("systemsdl")))
                    line = setToggle(line, o, on);
            Gamescope g = gamescopeIn(line);
            if (g.on && t.id == QLatin1String("hdr")) {
                g.hdr = on; // gamescope shows HDR itself
                line = setGamescope(line, g);
            } else {
                // The Wayland driver would put the game on the desktop, past gamescope.
                if (g.on && on && (t.id == QLatin1String("wayland") || t.id == QLatin1String("sdlwayland")))
                    line = setGamescope(line, {});
                // Without gamescope, Proton's HDR works only with its Wayland driver: one brings the other along.
                for (const LaunchToggle &o : launchToggles())
                    if ((on && t.id == QLatin1String("hdr") && o.id == QLatin1String("wayland"))
                        || (!on && t.id == QLatin1String("wayland") && o.id == QLatin1String("hdr")))
                        line = setToggle(line, o, on);
            }
            setLine(line);
        });
        m_checks << c;
        if (t.upscaling)
            uv->addWidget(c);
        else
            bv->addWidget(c);
        if (t.id == QLatin1String("systemlibs")) {
            m_libsNote = new QLabel;
            m_libsNote->setWordWrap(true);
            m_libsNote->setContentsMargins(20, 0, 0, 0);
            m_libsNote->setTextInteractionFlags(Qt::TextSelectableByMouse);
            m_libsNote->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            bv->addWidget(m_libsNote);
        }
    }
    bv->addWidget(m_upHead);
    bv->addWidget(m_upBody);
    m_gamescope = new QCheckBox(tr("Gamescope"));
    m_gsTip = tr("Runs the game full screen in a small compositor of its own: it sees one screen of a fixed size, "
                 "whatever the desktop does. Used instead of native Wayland.");
    connect(m_gamescope, &QCheckBox::toggled, this, &LaunchOptionsBox::switchGamescope);
    bv->addWidget(m_gamescope);
    m_gsBox = new QWidget;
    m_gsScreen = new QComboBox;
    m_gsScreen->setToolTip(tr("The screen the game gets: its real resolution and refresh rate, found by CAIRN. They are written "
                              "into the options, so choose again after changing the monitor."));
    m_gsSize = new QComboBox;
    m_gsSize->setToolTip(tr("What the game renders at. Less than the screen is faster; gamescope scales it up, with FSR where the graphics card allows."));
    m_gsFilter = new QComboBox;
    m_gsFilter->setToolTip(tr("How gamescope scales the smaller picture up. On NVIDIA cards only the smooth one works: the others "
                              "crash gamescope."));
    for (QComboBox *c : {m_gsScreen, m_gsSize, m_gsFilter}) {
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(12);
        c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    m_gsGrab = new QCheckBox(tr("Keep the cursor in the game"));
    m_gsGrab->setToolTip(tr("For games whose mouse slips out of the window or stops turning at its edge. Switch it off if the "
                            "pointer misbehaves in menus.") + QStringLiteral("\n--force-grab-cursor"));
    m_gsVrr = new QCheckBox(tr("Variable refresh rate"));
    m_gsVrr->setToolTip(tr("The screen follows the game's frame rate, if both the screen and the desktop allow it.")
                        + QStringLiteral("\n--adaptive-sync"));
    auto *gv = new QVBoxLayout(m_gsBox);
    gv->setContentsMargins(20, 0, 0, 0);
    gv->setSpacing(4);
    for (QWidget *w : std::initializer_list<QWidget *>{m_gsScreen, m_gsSize, m_gsFilter, m_gsGrab, m_gsVrr})
        gv->addWidget(w);
    bv->addWidget(m_gsBox);
    connect(m_gsScreen, &QComboBox::activated, this, [this] {
        const QVariantList v = m_gsScreen->currentData().toList();
        if (v.size() != 4)
            return;
        DisplayMode d;
        d.width = v[0].toInt();
        d.height = v[1].toInt();
        d.refresh = v[2].toInt();
        d.gpu = v[3].toString();
        changeGamescope([&d](Gamescope &g) { useScreen(g, d); });
    });
    connect(m_gsSize, &QComboBox::activated, this, [this] {
        const QSize s = m_gsSize->currentData().toSize();
        changeGamescope([s](Gamescope &g) {
            g.gameWidth = qMax(0, s.width());
            g.gameHeight = qMax(0, s.height());
            if (g.gameWidth > 0 && g.filter.isEmpty() && canUseFsr(g))
                g.filter = QStringLiteral("fsr");
            else if (g.gameWidth <= 0)
                g.filter.clear(); // nothing to scale
        });
    });
    connect(m_gsFilter, &QComboBox::activated, this, [this] {
        const QString f = m_gsFilter->currentData().toString();
        changeGamescope([f](Gamescope &g) { g.filter = f; });
    });
    connect(m_gsGrab, &QCheckBox::toggled, this, [this](bool on) { changeGamescope([on](Gamescope &g) { g.grabCursor = on; }); });
    connect(m_gsVrr, &QCheckBox::toggled, this, [this](bool on) { changeGamescope([on](Gamescope &g) { g.vrr = on; }); });
    m_line = new QLineEdit;
    m_line->setPlaceholderText(tr("No launch options"));
    m_line->setToolTip(tr("Everything Steam passes, as in the game's Properties → General → Launch Options. "
                          "The switches above change only their own part."));
    connect(m_line, &QLineEdit::textEdited, this, [this] {
        syncChecks();
        updateState();
    });
    bv->addWidget(m_line);
    m_note = new QLabel;
    m_note->setWordWrap(true);
    m_note->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // wraps beside the button, never widens the panel
    m_apply = new QPushButton(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")), tr("Save to Steam"));
    connect(m_apply, &QPushButton::clicked, this, &LaunchOptionsBox::apply);
    auto *row = new QHBoxLayout;
    row->addWidget(m_note, 1);
    row->addWidget(m_apply, 0, Qt::AlignTop);
    bv->addLayout(row);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    v->addWidget(m_head);
    v->addWidget(m_body);
    auto fold = [this](bool open) {
        m_head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        m_body->setVisible(open);
        QSettings().setValue(QStringLiteral("play/launchOptions"), open);
    };
    connect(m_head, &QToolButton::toggled, this, fold);
    fold(m_head->isChecked());
    connect(m_account, &QComboBox::currentIndexChanged, this, &LaunchOptionsBox::load);
    m_queue = new QTimer(this);
    m_queue->setInterval(3000);
    connect(m_queue, &QTimer::timeout, this, &LaunchOptionsBox::lookAtQueue);
    if (!readPendingOptions(pendingOptionsFile()).isEmpty())
        m_queue->start(); // left from last time
    hide();
}

void LaunchOptionsBox::setRoots(const QList<SteamRoot> &roots)
{
    const QString was = m_account->currentData().toString();
    const QList<SteamAccount> found = steamAccounts(roots);
    QStringList before, after;
    for (const SteamAccount &a : std::as_const(m_accounts))
        before << a.localConfig;
    for (const SteamAccount &a : found)
        after << a.localConfig;
    // A rescan with the same accounts: what is being edited stays.
    if (before == after && !m_accounts.isEmpty() && m_line->text().trimmed() != m_shown.trimmed())
        return;
    m_accounts = found;
    const QSignalBlocker b(m_account);
    m_account->clear();
    for (const SteamAccount &a : std::as_const(m_accounts))
        m_account->addItem(tr("Account: %1").arg(a.persona.isEmpty() ? a.id : a.persona), a.localConfig);
    m_account->setCurrentIndex(qMax(0, m_account->findData(was)));
    m_account->setVisible(m_accounts.size() > 1);
    load();
}

void LaunchOptionsBox::showApp(quint32 appid, bool proton, const QString &folder, const QString &name)
{
    m_folder = folder;
    m_name = name;
    if (appid == m_appid && proton == m_proton)
        return;
    m_appid = appid;
    m_proton = proton;
    setVisible(appid && !m_accounts.isEmpty());
    const QList<LaunchToggle> &all = launchToggles();
    for (int i = 0; i < all.size(); ++i)
        m_checks[i]->setVisible(proton ? !all[i].nativeOnly
                                       : !all[i].protonOnly && (all[i].id != QLatin1String("systemsdl") || !systemSdl().isEmpty()));
    m_upHead->setVisible(proton);
    m_upBody->setVisible(proton && m_upHead->isChecked());
    load();
}

void LaunchOptionsBox::load()
{
    m_saved.clear();
    m_libsFor = 0; // look again: something may have been installed
    m_screens = activeDisplays();
    // A screen turned on its side: the kernel gives the panel's own, unturned size.
    for (DisplayMode &m : m_screens)
        for (const QScreen *s : QGuiApplication::screens())
            if (s->name() == m.connector && (s->size().height() > s->size().width()) != (m.height > m.width))
                std::swap(m.width, m.height);
    QString err;
    const QString file = m_account->currentData().toString();
    if (m_appid && !file.isEmpty())
        m_saved = readLaunchOptions(file, m_appid, &err);
    m_shown = m_saved;
    m_waits = false;
    for (const PendingOptions &p : readPendingOptions(pendingOptionsFile()))
        if (p.appid == m_appid && p.localConfig == file) {
            m_shown = p.options;
            m_waits = true;
        }
    m_line->setText(m_shown);
    m_line->setCursorPosition(0);
    m_line->setEnabled(err.isEmpty());
    syncChecks();
    m_steamRunning = !steamPids().isEmpty();
    updateState();
    if (!err.isEmpty())
        m_note->setText(err);
}

void LaunchOptionsBox::useScreen(Gamescope &g, const DisplayMode &d)
{
    // A smaller game picture keeps its share of the screen.
    if (g.gameWidth > 0 && g.width > 0) {
        const double share = double(g.gameWidth) / g.width;
        g.gameWidth = qRound(d.width * share / 2) * 2;
        g.gameHeight = qRound(d.height * share / 2) * 2;
    }
    g.width = d.width;
    g.height = d.height;
    g.refresh = d.refresh;
    // With two cards (a laptop) gamescope takes the faster one, which need not be the one the
    // screen is on; every frame would then be copied between them. The game chooses its own.
    g.device = graphicsCards().size() > 1 ? d.gpu : QString();
    if (!g.filter.isEmpty() && !canUseFsr(g))
        g.filter.clear();
}

void LaunchOptionsBox::setLine(const QString &line)
{
    m_line->setText(line);
    m_line->setCursorPosition(0); // the start says more than the end
    syncChecks();
    updateState();
}

DisplayMode LaunchOptionsBox::ownScreen() const
{
    const QScreen *here = screen();
    DisplayMode d;
    for (const DisplayMode &m : m_screens)
        if (d.width == 0 || (here && m.connector == here->name()))
            d = m;
    if (d.width == 0 && here) { // the kernel would not say: what the desktop thinks
        d.connector = here->name();
        d.width = qRound(here->size().width() * here->devicePixelRatio());
        d.height = qRound(here->size().height() * here->devicePixelRatio());
    }
    if (here && d.connector == here->name() && !d.refresh)
        d.refresh = qRound(here->refreshRate());
    return d;
}

void LaunchOptionsBox::switchGamescope(bool on)
{
    QString line = m_line->text();
    const LaunchToggle *hdr = nullptr, *wayland = nullptr;
    for (const LaunchToggle &t : launchToggles()) {
        if (t.id == QLatin1String("hdr"))
            hdr = &t;
        else if (t.id == QLatin1String("wayland"))
            wayland = &t;
    }
    const bool wantsHdr = m_proton && toggleOn(line, *hdr);
    Gamescope g;
    if (on) {
        const DisplayMode d = ownScreen();
        g.on = g.grabCursor = true;
        useScreen(g, d);
        g.vrr = d.vrr;
        g.hdr = wantsHdr;
        line = setToggle(line, *wayland, false); // it would put the game past gamescope
        for (const LaunchToggle &t : launchToggles())
            if (t.id == QLatin1String("sdlwayland"))
                line = setToggle(line, t, false);
    } else if (wantsHdr) {
        line = setToggle(line, *wayland, true); // HDR needs one of the two
    }
    setLine(setGamescope(line, g));
}

void LaunchOptionsBox::changeGamescope(const std::function<void(Gamescope &)> &change)
{
    Gamescope g = gamescopeIn(m_line->text());
    if (!g.on)
        return;
    change(g);
    setLine(setGamescope(m_line->text(), g));
}

void LaunchOptionsBox::syncGamescope()
{
    const Gamescope g = gamescopeIn(m_line->text());
    const QString config = m_account->currentData().toString();
    const bool installed = steamFinds(QStringLiteral("gamescope"), config);
    m_gamescope->setToolTip(installed || steamHomeOf(config) != SteamHome::Flatpak
                                ? m_gsTip
                                : m_gsTip + QStringLiteral("\n\n") + tr("For Steam from Flatpak:")
                                      + QStringLiteral("\nflatpak install flathub org.freedesktop.Platform.VulkanLayer.gamescope"));
    const QSignalBlocker b1(m_gamescope), b2(m_gsScreen), b3(m_gsSize), b4(m_gsGrab), b5(m_gsVrr), b6(m_gsFilter);
    m_gamescope->setChecked(g.on);
    m_gamescope->setEnabled(m_line->isEnabled() && (installed || g.on));
    m_gamescope->setText(installed ? tr("Gamescope") : tr("Gamescope (not installed)"));
    m_gsBox->setVisible(g.on);
    if (!g.on)
        return;

    const auto sizeText = [](int w, int h) { return QStringLiteral("%1×%2").arg(w).arg(h); };
    const auto add = [&](const DisplayMode &d) {
        QString text = d.connector.isEmpty() ? sizeText(d.width, d.height) : d.connector + QStringLiteral(": ") + sizeText(d.width, d.height);
        if (d.refresh > 0)
            text += QStringLiteral(", ") + tr("%1 Hz").arg(d.refresh);
        m_gsScreen->addItem(text, QVariantList{d.width, d.height, d.refresh, d.gpu});
    };
    m_gsScreen->clear();
    const DisplayMode own = ownScreen();
    add(own);
    for (const DisplayMode &d : std::as_const(m_screens))
        if (d.connector != own.connector)
            add(d);
    const QVariantList now{g.width, g.height, g.refresh};
    int at = -1;
    for (int i = 0; i < m_gsScreen->count() && at < 0; ++i)
        if (m_gsScreen->itemData(i).toList().mid(0, 3) == now)
            at = i;
    if (at < 0) { // typed by hand, or another monitor's
        const QString size = g.width > 0 && g.height > 0 ? sizeText(g.width, g.height) : tr("size not set");
        m_gsScreen->addItem(tr("In the options: %1").arg(g.refresh > 0 ? size + QStringLiteral(", ") + tr("%1 Hz").arg(g.refresh) : size));
        at = m_gsScreen->count() - 1;
    }
    m_gsScreen->setCurrentIndex(at);

    m_gsSize->clear();
    m_gsSize->addItem(tr("Game resolution: the screen's"), QSize(0, 0));
    if (g.width > 0 && g.height > 0)
        for (const double by : {1.3, 1.5, 1.7, 2.0}) { // FSR's own steps
            const QSize s(qRound(g.width / by / 2) * 2, qRound(g.height / by / 2) * 2);
            m_gsSize->addItem(tr("Game resolution: %1 (%2 %)").arg(sizeText(s.width(), s.height())).arg(qRound(100 / by)), s);
        }
    at = 0;
    if (g.gameWidth > 0 || g.gameHeight > 0) {
        const QSize s(g.gameWidth, g.gameHeight);
        at = m_gsSize->findData(s);
        if (at < 0) {
            m_gsSize->addItem(tr("Game resolution: %1").arg(sizeText(s.width(), s.height())), s);
            at = m_gsSize->count() - 1;
        }
    }
    m_gsSize->setCurrentIndex(at);
    m_gsGrab->setChecked(g.grabCursor);
    m_gsVrr->setChecked(g.vrr);
    for (QWidget *w : std::initializer_list<QWidget *>{m_gsScreen, m_gsSize, m_gsGrab, m_gsVrr})
        w->setEnabled(m_line->isEnabled());

    m_gsFilter->setVisible(g.gameWidth > 0 || g.gameHeight > 0 || !g.filter.isEmpty());
    m_gsFilter->clear();
    m_gsFilter->addItem(tr("Scaling: smooth"), QString());
    if (canUseFsr(g)) {
        m_gsFilter->addItem(tr("Scaling: FSR 1"), QStringLiteral("fsr"));
        m_gsFilter->addItem(tr("Scaling: NIS"), QStringLiteral("nis"));
        m_gsFilter->addItem(tr("Scaling: SGSR"), QStringLiteral("sgsr"));
        m_gsFilter->addItem(tr("Scaling: sharp pixels"), QStringLiteral("nearest"));
    }
    at = g.filter == QLatin1String("linear") ? 0 : m_gsFilter->findData(g.filter);
    if (at < 0) {
        m_gsFilter->addItem(tr("Scaling: %1").arg(g.filter), g.filter);
        at = m_gsFilter->count() - 1;
    }
    m_gsFilter->setCurrentIndex(at);
    m_gsFilter->setEnabled(m_line->isEnabled() && m_gsFilter->count() > 1);
}

void LaunchOptionsBox::syncChecks()
{
    syncGamescope();
    const QList<LaunchToggle> &all = launchToggles();
    const QString proton = m_proton && m_appid && m_protonPath ? m_protonPath(m_appid) : QString();
    bool nvidia = false, amd = false, upscaling = false;
    for (const QString &card : graphicsCards()) {
        nvidia = nvidia || card.startsWith(QLatin1String("10de:"));
        amd = amd || card.startsWith(QLatin1String("1002:"));
    }
    // A Steam from Flatpak or Snap does not see the system's programs and libraries.
    const QString config = m_account->currentData().toString();
    const bool sandboxed = steamHomeOf(config) != SteamHome::System;
    for (int i = 0; i < all.size(); ++i) {
        const LaunchToggle &t = all[i];
        const bool on = toggleOn(m_line->text(), t);
        upscaling = upscaling || (on && t.upscaling);
        QString why; // it cannot be switched on; off always works
        if (sandboxed && (t.id == QLatin1String("systemlibs") || t.id == QLatin1String("systemsdl") || t.id == QLatin1String("frames")))
            why = tr("Not with Steam from Flatpak or Snap: it does not see the system.");
        else if (!t.wrapper.isEmpty() && !steamFinds(t.wrapper, config))
            why = sandboxed ? tr("Steam runs in a sandbox here, and %1 is not in it.").arg(t.wrapper) : tr("%1 is not installed.").arg(t.wrapper);
        else if (t.upscaling && !protonReads(proton, t.env))
            why = tr("The Proton this game runs with does not know it. GE-Proton and proton-cachyos do; choose one under Manage.");
        else if ((t.id == QLatin1String("dlss") && !nvidia) || (t.id == QLatin1String("fsr4") && !amd))
            why = tr("No graphics card here can run it.");
        const QSignalBlocker b(m_checks[i]);
        m_checks[i]->setChecked(on);
        m_checks[i]->setEnabled(m_line->isEnabled() && (why.isEmpty() || on));
        QString tip = m_tips[i];
        if (t.upscaling && t.id != QLatin1String("upscalehud"))
            tip += QStringLiteral("\n\n") + tr("Proton downloads the files when the game starts. Not for online games: anti-cheat may "
                                              "take the changed files for cheating.");
        m_checks[i]->setToolTip(why.isEmpty() ? tip : tip + QStringLiteral("\n\n") + why);
    }
    bool outside = false;
    for (const LaunchToggle &t : all)
        outside = outside || (t.id == QLatin1String("systemlibs") && !m_proton && toggleOn(m_line->text(), t));
    if (outside && m_appid && m_libsFor != m_appid) {
        m_libsFor = m_appid;
        m_libsMissing = m_folder.isEmpty() ? QStringList() : missingLibraries(m_folder);
    }
    m_libsNote->setVisible(outside && !m_libsMissing.isEmpty());
    m_libsNote->setText(tr("This system lacks %1. Without it the game will probably not start.").arg(m_libsMissing.join(QStringLiteral(", "))));
    if (upscaling && !m_upHead->isChecked())
        m_upHead->setChecked(true); // never hide what is on
}

void LaunchOptionsBox::steamStateChanged()
{
    if (!isVisible())
        return;
    const bool running = !steamPids().isEmpty();
    if (running == m_steamRunning)
        return;
    m_steamRunning = running;
    // Steam may have changed them itself while it ran.
    if (!running && m_line->text() == m_shown)
        load();
    else
        updateState();
}

void LaunchOptionsBox::updateState()
{
    const QString line = m_line->text().trimmed();
    const bool changed = line != m_saved.trimmed();
    // While Steam runs it would overwrite the file when it exits, so the change waits for that.
    const bool takeBack = m_waits && (line == m_shown.trimmed() || !changed);
    m_apply->setText(takeBack && m_steamRunning ? tr("Do not save") : m_steamRunning ? tr("Save when Steam closes") : tr("Save to Steam"));
    m_apply->setIcon(QIcon::fromTheme(takeBack && m_steamRunning ? QStringLiteral("edit-undo") : QStringLiteral("dialog-ok-apply")));
    m_apply->setEnabled(m_line->isEnabled() && (changed || (takeBack && m_steamRunning)));
    if (m_steamRunning && m_waits && line == m_shown.trimmed())
        m_note->setText(service::running(service::Unit::Saves) ? tr("Will be saved when Steam closes.")
                                                               : tr("Will be saved when Steam closes, if CAIRN is open then."));
    else
        m_note->setText(changed ? tr("Not saved yet.") : QString());
}

void LaunchOptionsBox::lookAtQueue()
{
    const QString file = pendingOptionsFile();
    const QList<PendingResult> done = applyPendingOptions(file, defaultConfigBackupDir());
    QStringList failed;
    for (const PendingResult &r : done) {
        const QString game = r.entry.name.isEmpty() ? QStringLiteral("AppID %1").arg(r.entry.appid) : r.entry.name;
        if (r.ok)
            emit status(tr("%1: launch options saved.").arg(game));
        else
            failed << QStringLiteral("%1: %2").arg(game, r.error);
    }
    if (!failed.isEmpty()) {
        auto *m = new QMessageBox(QMessageBox::Warning, tr("Launch options not saved"), failed.join(QStringLiteral("\n\n")),
                                  QMessageBox::Ok, window());
        m->setAttribute(Qt::WA_DeleteOnClose);
        m->open();
    }
    const QList<PendingOptions> left = readPendingOptions(file);
    bool waits = false; // cairn-watch may have written it instead
    for (const PendingOptions &p : left)
        waits = waits || (p.appid == m_appid && p.localConfig == m_account->currentData().toString());
    if (m_waits && !waits) {
        const QString typed = m_line->text();
        const bool editing = typed.trimmed() != m_shown.trimmed();
        load();
        if (editing) // keep what is being typed now
            setLine(typed);
    }
    if (left.isEmpty())
        m_queue->stop();
}

void LaunchOptionsBox::apply()
{
    const QString file = m_account->currentData().toString();
    const QString options = m_line->text().trimmed();
    m_steamRunning = !steamPids().isEmpty();
    if (m_steamRunning) {
        QString why;
        // Taking it back, by the button or by typing the old options again.
        const bool drop = m_waits && (options == m_shown.trimmed() || options == m_saved.trimmed());
        const bool ok = drop ? dropPendingOptions(pendingOptionsFile(), file, m_appid)
                             : queueOptions(pendingOptionsFile(), {file, m_appid, m_name, m_saved, options}, &why);
        if (!ok)
            QMessageBox::warning(this, tr("Launch options"), why.isEmpty() ? tr("The list of waiting changes is in use. Try again.") : why);
        else
            load();
        if (!readPendingOptions(pendingOptionsFile()).isEmpty())
            m_queue->start();
        updateState();
        return;
    }
    // Changed in Steam since they were read here: say so rather than overwrite it unseen.
    QString err;
    const QString now = readLaunchOptions(file, m_appid, &err);
    if (err.isEmpty() && now.trimmed() != m_saved.trimmed()
        && QMessageBox::question(this, tr("Launch options"),
                                 tr("Steam changed this game's launch options since CAIRN read them:\n\n%1\n\n"
                                    "Replace them with yours?").arg(now.isEmpty() ? tr("(none)") : now),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
               != QMessageBox::Yes) {
        load();
        return;
    }
    const ApplyResult r = applyLaunchOptions(file, m_appid, options, defaultConfigBackupDir());
    if (!r.ok) {
        // What was typed stays, to be saved once the cause is gone (Steam closed, say).
        QMessageBox::warning(this, tr("Launch options"), r.error);
        m_steamRunning = !steamPids().isEmpty();
        updateState();
        return;
    }
    dropPendingOptions(pendingOptionsFile(), file, m_appid); // an older wish
    if (r.backup.isEmpty())
        emit status(tr("Launch options unchanged."));
    else
        emit status(options.isEmpty() ? tr("Launch options removed. A copy of the old settings: %1").arg(r.backup)
                                      : tr("Launch options saved: %1. A copy of the old settings: %2").arg(options, r.backup));
    load();
}

QString startCustomGame(QWidget *parent, const QString &name, const QString &program, bool recordFrames)
{
    const LaunchPlan plan = planCustomLaunch(program, recordFrames);
    if (plan.how.isEmpty()) {
        QMessageBox::warning(parent, QCoreApplication::translate("PlayPanel", "Not started"),
                             QFileInfo(program).suffix().compare(QLatin1String("exe"), Qt::CaseInsensitive) == 0
                                 ? QCoreApplication::translate("PlayPanel", "%1 is a Windows program, and neither umu-run nor Wine is installed.").arg(program)
                                 : QCoreApplication::translate("PlayPanel", "%1 cannot be started: it is not a program (or not marked executable).").arg(program));
        return {};
    }
    QProcess p;
    p.setProgram(plan.program);
    p.setArguments(plan.args);
    p.setWorkingDirectory(plan.workingDir);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &kv : plan.env)
        env.insert(kv.section(QLatin1Char('='), 0, 0), kv.section(QLatin1Char('='), 1));
    p.setProcessEnvironment(env);
    if (!p.startDetached()) {
        QMessageBox::warning(parent, QCoreApplication::translate("PlayPanel", "Not started"), p.errorString());
        return {};
    }
    return plan.how == QLatin1String("native") ? QCoreApplication::translate("PlayPanel", "Started %1.").arg(name)
                                               : QCoreApplication::translate("PlayPanel", "Started %1 with %2.").arg(name, plan.how);
}
