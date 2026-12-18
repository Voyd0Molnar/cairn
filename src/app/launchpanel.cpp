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
#include "sizes.h"
#include "sysmetrics.h"

#include <QCheckBox>
#include <QGridLayout>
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
    m_options->showApp(shortcut ? 0 : app->appid, pf != Platform::Linux);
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
        {QStringLiteral("hdr"), {QT_TR_NOOP("HDR (with native Wayland)"), QT_TR_NOOP("Needs native Wayland and an HDR screen.")}},
        {QStringLiteral("wined3d"), {QT_TR_NOOP("WineD3D instead of DXVK"),
                                     QT_TR_NOOP("OpenGL-based Direct3D: slower, sometimes starts games DXVK cannot.")}},
    };
    auto *bv = new QVBoxLayout(m_body);
    bv->setContentsMargins(8, 0, 0, 0);
    bv->setSpacing(4);
    bv->addWidget(m_account);
    for (const LaunchToggle &t : launchToggles()) {
        const auto txt = texts.value(t.id);
        auto *c = new QCheckBox(tr(txt.first));
        QString tip = tr(txt.second) + QStringLiteral("\n") + (t.wrapper.isEmpty() ? t.env : t.wrapper);
        c->setToolTip(tip);
        connect(c, &QCheckBox::toggled, this, [this, t](bool on) {
            QString line = setToggle(m_line->text(), t, on);
            // Proton's HDR works only with its Wayland driver: one brings the other along.
            for (const LaunchToggle &o : launchToggles())
                if ((on && t.id == QLatin1String("hdr") && o.id == QLatin1String("wayland"))
                    || (!on && t.id == QLatin1String("wayland") && o.id == QLatin1String("hdr")))
                    line = setToggle(line, o, on);
            m_line->setText(line);
            syncChecks();
            updateState();
        });
        m_checks << c;
        bv->addWidget(c);
    }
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
    if (before == after && !m_accounts.isEmpty() && m_line->text().trimmed() != m_saved.trimmed())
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

void LaunchOptionsBox::showApp(quint32 appid, bool proton)
{
    if (appid == m_appid && proton == m_proton)
        return;
    m_appid = appid;
    m_proton = proton;
    setVisible(appid && !m_accounts.isEmpty());
    const QList<LaunchToggle> &all = launchToggles();
    for (int i = 0; i < all.size(); ++i)
        m_checks[i]->setVisible(proton || !all[i].protonOnly);
    load();
}

void LaunchOptionsBox::load()
{
    m_saved.clear();
    QString err;
    const QString file = m_account->currentData().toString();
    if (m_appid && !file.isEmpty())
        m_saved = readLaunchOptions(file, m_appid, &err);
    m_line->setText(m_saved);
    m_line->setCursorPosition(0);
    m_line->setEnabled(err.isEmpty());
    syncChecks();
    m_steamRunning = !steamPids().isEmpty();
    updateState();
    if (!err.isEmpty())
        m_note->setText(err);
}

void LaunchOptionsBox::syncChecks()
{
    const QList<LaunchToggle> &all = launchToggles();
    const bool gamemode = !QStandardPaths::findExecutable(QStringLiteral("gamemoderun")).isEmpty();
    for (int i = 0; i < all.size(); ++i) {
        const QSignalBlocker b(m_checks[i]);
        const bool on = toggleOn(m_line->text(), all[i]);
        m_checks[i]->setChecked(on);
        // Without GameMode installed it can only be switched off.
        m_checks[i]->setEnabled(m_line->isEnabled() && (all[i].id != QLatin1String("gamemode") || gamemode || on));
    }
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
    if (!running && m_line->text() == m_saved)
        load();
    else
        updateState();
}

void LaunchOptionsBox::updateState()
{
    const bool changed = m_line->text().trimmed() != m_saved.trimmed();
    m_apply->setEnabled(changed && !m_steamRunning && m_line->isEnabled());
    if (m_steamRunning)
        m_note->setText(changed ? tr("Close Steam to save: it rewrites its settings when it exits and would undo the change.")
                                : tr("Steam is running: changes can be saved once it is closed."));
    else
        m_note->setText(changed ? tr("Not saved yet.") : QString());
}

void LaunchOptionsBox::apply()
{
    const QString file = m_account->currentData().toString();
    const QString options = m_line->text().trimmed();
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
