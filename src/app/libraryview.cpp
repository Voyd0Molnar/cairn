// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "libraryview.h"

#include "telemetry.h"
#include "theme.h"

#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QVBoxLayout>
#include <QtConcurrent>

using namespace slc;

namespace {

constexpr int kPad = 6;

QColor nameColor(const QString &name, int shift)
{
    // A stable, muted colour per game for covers Steam has no art for.
    const uint h = qHash(name);
    return QColor::fromHsl(int(h % 360), 70, 70 + shift);
}

int pill(QPainter *p, const QPoint &at, const QString &text, const QColor &bg, bool alignRight = false)
{
    QFont f = p->font();
    f.setPointSizeF(qMax(6.5, f.pointSizeF() * 0.78));
    f.setBold(true);
    p->setFont(f);
    const QFontMetrics fm(f);
    const int w = fm.horizontalAdvance(text) + 10;
    const int h = fm.height() + 2;
    QRect r(alignRight ? at.x() - w : at.x(), at.y(), w, h);
    p->setPen(Qt::NoPen);
    p->setBrush(bg);
    p->drawRoundedRect(r, h / 2.0, h / 2.0);
    p->setPen(Qt::white);
    p->drawText(r, Qt::AlignCenter, text);
    return w;
}

// Leftovers worth a badge: something measured above zero, or not measured yet.
// Empty leftover folders still show in the Map and Problems, just not on the cover.
bool hasRealLeftovers(const AppEntry &a)
{
    for (const DataItem &d : a.items)
        if (d.leftover != Leftover::None && d.exists && (d.bytes < 0 || d.files != 0))
            return true;
    return false;
}

} // namespace

// ---- CoverCache ---------------------------------------------------------------------------

CoverCache::CoverCache(QObject *parent) : QObject(parent) {}

void CoverCache::setRoots(const QList<SteamRoot> &roots)
{
    m_roots = roots;
    clear();
}

void CoverCache::setTileWidth(int w)
{
    const qreal dpr = qApp->primaryScreen() ? qApp->primaryScreen()->devicePixelRatio() : 1.0;
    const int px = int(w * dpr);
    // Only decode again when tiles grow past what is loaded; shrinking just scales.
    if (px > m_width) {
        m_width = qMax(px, 120);
        clear();
    }
}

void CoverCache::clear()
{
    ++m_generation;
    m_images.clear();
    m_loading.clear();
    m_missing.clear();
}

void CoverCache::reload(quint32 appid)
{
    m_images.remove(appid);
    m_missing.remove(appid);
    m_loading.remove(appid);
    cover(appid);
}

QImage CoverCache::cover(quint32 appid)
{
    auto it = m_images.constFind(appid);
    if (it != m_images.constEnd())
        return *it;
    if (m_loading.contains(appid) || m_missing.contains(appid))
        return {};
    m_loading.insert(appid);
    const QList<SteamRoot> roots = m_roots;
    const int width = m_width;
    const int gen = m_generation;
    QPointer<CoverCache> self(this);
    (void)QtConcurrent::run([roots, appid, width, gen, self] {
        const QString path = findGameArt(roots, appid).capsule;
        QImage img;
        if (!path.isEmpty()) {
            QImageReader r(path);
            const QSize s = r.size();
            if (s.isValid() && s.width() > width)
                r.setScaledSize(QSize(width, s.height() * width / s.width()));
            img = r.read();
        }
        QMetaObject::invokeMethod(qApp, [self, appid, img, gen] {
            if (!self || gen != self->m_generation)
                return;
            self->m_loading.remove(appid);
            if (img.isNull())
                self->m_missing.insert(appid);
            else
                self->m_images.insert(appid, img);
            emit self->changed(appid);
        }, Qt::QueuedConnection);
    });
    return {};
}

// ---- GameDelegate -------------------------------------------------------------------------

GameDelegate::GameDelegate(CoverCache *covers, QObject *parent) : QStyledItemDelegate(parent), m_covers(covers) {}

// Room for the title and one line of facts, in whatever font the app uses now.
static int textHeight(const QFont &f)
{
    QFont b = f;
    b.setBold(true);
    QFont s = f;
    s.setPointSizeF(s.pointSizeF() * 0.88);
    return 8 + QFontMetrics(b).height() + 1 + QFontMetrics(s).height() + 4;
}

QSize GameDelegate::sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &) const
{
    return QSize(m_w + 2 * kPad, m_w * 3 / 2 + textHeight(opt.font) + 2 * kPad);
}

void GameDelegate::paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const
{
    const int ai = index.data(Role::App).toInt();
    if (!m_r || ai < 0 || ai >= m_r->apps.size())
        return;
    const AppEntry &a = m_r->apps[ai];
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setRenderHint(QPainter::SmoothPixmapTransform);

    const QPalette &pal = opt.palette;
    const bool selected = opt.state & QStyle::State_Selected;
    const bool hover = opt.state & QStyle::State_MouseOver;
    const QRect cell = opt.rect.adjusted(kPad, kPad, -kPad, -kPad);
    const QRect cover(cell.left(), cell.top(), m_w, m_w * 3 / 2);
    const qreal radius = qMax(4, m_w / 28);

    // Card shadow, then the cover clipped to rounded corners.
    p->setPen(Qt::NoPen);
    p->setBrush(QColor(0, 0, 0, hover ? 70 : 40));
    p->drawRoundedRect(cover.translated(0, 3), radius, radius);
    QPainterPath clip;
    clip.addRoundedRect(cover, radius, radius);
    p->setClipPath(clip);
    const QImage img = a.status == AppStatus::Unmanaged ? QImage() : m_covers->cover(a.appid);
    if (!img.isNull()) {
        // Fill the 2:3 frame, cropping whatever does not fit.
        const QSize scaled = img.size().scaled(cover.size(), Qt::KeepAspectRatioByExpanding);
        const QRect target(cover.center() - QPoint(scaled.width() / 2, scaled.height() / 2), scaled);
        p->drawImage(target, img);
    } else {
        QLinearGradient g(cover.topLeft(), cover.bottomRight());
        g.setColorAt(0, nameColor(a.name, 10));
        g.setColorAt(1, nameColor(a.name, -30));
        p->fillRect(cover, g);
        QFont f = p->font();
        f.setBold(true);
        f.setPixelSize(qMax(12, m_w / 9));
        p->setFont(f);
        p->setPen(QColor(255, 255, 255, 230));
        p->drawText(cover.adjusted(10, 10, -10, -10), Qt::AlignCenter | Qt::TextWordWrap, a.name);
    }
    if (a.status != AppStatus::Installed) {
        p->fillRect(cover, QColor(0, 0, 0, 120));
    } else if (hover && !selected) {
        p->fillRect(cover, QColor(255, 255, 255, 18));
    }
    p->setClipping(false);

    // Badges.
    const int inset = qMax(5, m_w / 24);
    if (m_x) {
        bool fav = false;
        for (const DataItem &d : a.items)
            fav = fav || (d.kind == ItemKind::Prefix && m_x->favPaths.contains(d.path));
        if (fav)
            pill(p, QPoint(cover.right() - inset, cover.top() + inset), QStringLiteral("★"), QColor(0, 0, 0, 160), true);
        if (m_x->toolMissing.contains(a.appid))
            pill(p, QPoint(cover.right() - inset, cover.bottom() - inset - 18), QObject::tr("Proton missing"),
                 QColor(198, 40, 40, 230), true);
    }
    if (a.status != AppStatus::Installed)
        pill(p, QPoint(cover.left() + inset, cover.bottom() - inset - 18),
             a.status == AppStatus::Unverifiable ? QObject::tr("On unavailable disk") : QObject::tr("Not installed"),
             QColor(0, 0, 0, 190));
    else if (hasRealLeftovers(a))
        pill(p, QPoint(cover.left() + inset, cover.bottom() - inset - 18), QObject::tr("Leftovers"),
             QColor(Theme::leftover().red(), Theme::leftover().green(), Theme::leftover().blue(), 230));

    // Selection ring.
    if (selected) {
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(pal.color(QPalette::Highlight), 3));
        p->drawRoundedRect(cover.adjusted(-2, -2, 2, 2), radius + 2, radius + 2);
    }

    // Title and one line of facts.
    const QRect text(cell.left(), cover.bottom() + 6, m_w, textHeight(opt.font) - 6);
    QFont tf = opt.font;
    tf.setBold(true);
    p->setFont(tf);
    p->setPen(pal.color(selected ? QPalette::Highlight : QPalette::Text));
    const QFontMetrics fm(tf);
    p->drawText(QRect(text.left(), text.top(), text.width(), fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(a.name, Qt::ElideRight, text.width()));
    QFont sf = opt.font;
    sf.setPointSizeF(sf.pointSizeF() * 0.88);
    p->setFont(sf);
    p->setPen(Theme::dimmed());
    // The platform sits in front of the facts, under the cover: on the cover it hid the games' logos.
    int factsLeft = text.left();
    if (m_x) {
        QString name;
        QColor bg;
        switch (m_x->platform.value(a.appid, Platform::Unknown)) {
        case Platform::Linux:
            name = QObject::tr("Linux");
            bg = QColor(46, 125, 50, 225);
            break;
        case Platform::Windows:
            name = QObject::tr("Proton");
            bg = QColor(94, 53, 177, 225);
            break;
        case Platform::WindowsByChoice:
            name = QObject::tr("Proton*");
            bg = QColor(94, 53, 177, 225);
            break;
        case Platform::Unknown:
            break;
        }
        if (!name.isEmpty()) {
            p->setFont(sf);
            QFont pf = sf; // what pill() makes of it
            pf.setPointSizeF(qMax(6.5, sf.pointSizeF() * 0.78));
            pf.setBold(true);
            const int ph = QFontMetrics(pf).height() + 2;
            const int lineTop = text.top() + fm.height() + 1;
            factsLeft += pill(p, QPoint(text.left(), lineTop + (QFontMetrics(sf).height() - ph) / 2), name, bg) + 6;
            p->setFont(sf);
            p->setPen(Theme::dimmed());
        }
    }
    QStringList facts;
    if (a.totalBytes() >= 0)
        facts << formatBytes(a.totalBytes());
    else if (a.sizeOnDisk > 0)
        facts << formatBytes(a.sizeOnDisk);
    if (m_x && m_x->minutes.value(a.appid, 0) > 0)
        facts << formatMinutes(m_x->minutes.value(a.appid));
    const QFontMetrics sfm(sf);
    const int factsWidth = text.right() + 1 - factsLeft;
    p->drawText(QRect(factsLeft, text.top() + fm.height() + 1, factsWidth, sfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                sfm.elidedText(facts.join(QStringLiteral(" · ")), Qt::ElideRight, factsWidth));
    p->restore();
}

// ---- LibraryView --------------------------------------------------------------------------

LibraryView::LibraryView(QAbstractItemModel *model, QWidget *parent) : QWidget(parent)
{
    m_covers = new CoverCache(this);
    m_delegate = new GameDelegate(m_covers, this);

    m_count = new QLabel;
    m_sort = new QComboBox;
    m_sort->addItem(tr("Sort: Name"), int(MapModels::CName));
    m_sort->addItem(tr("Sort: Size on disk"), int(MapModels::CTotal));
    m_sort->addItem(tr("Sort: Playtime"), int(MapModels::CPlaytime));
    m_zoom = new QSlider(Qt::Horizontal);
    m_zoom->setRange(100, 300);
    m_zoom->setMaximumWidth(160);
    m_zoom->setToolTip(tr("Cover size"));
    m_getCovers = new QPushButton(QIcon::fromTheme(QStringLiteral("download")), tr("Get missing covers…"));
    m_getCovers->setToolTip(tr("Download covers Steam has not cached, from Steam's image server"));
    auto *bar = new QHBoxLayout;
    bar->addWidget(m_count);
    bar->addStretch();
    bar->addWidget(m_getCovers);
    bar->addWidget(m_sort);
    bar->addWidget(new QLabel(QStringLiteral("🔍")));
    bar->addWidget(m_zoom);

    m_view = new QListView;
    m_view->setModel(model);
    m_view->setItemDelegate(m_delegate);
    m_view->setViewMode(QListView::IconMode);
    m_view->setResizeMode(QListView::Adjust);
    m_view->setMovement(QListView::Static);
    m_view->setUniformItemSizes(true);
    m_view->setSpacing(4);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setMouseTracking(true);
    m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_view->verticalScrollBar()->setSingleStep(24);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 0);
    lay->addLayout(bar);
    lay->addWidget(m_view, 1);

    connect(m_covers, &CoverCache::changed, m_view->viewport(), qOverload<>(&QWidget::update));
    connect(m_covers, &CoverCache::changed, this, &LibraryView::updateCount);
    connect(m_zoom, &QSlider::valueChanged, this, [this](int v) {
        applyTileWidth(v);
        QSettings().setValue(QStringLiteral("library/tileWidth"), v);
    });
    connect(m_sort, &QComboBox::currentIndexChanged, this, [this, model] {
        const int col = m_sort->currentData().toInt();
        if (auto *proxy = qobject_cast<QSortFilterProxyModel *>(model))
            proxy->sort(col, col == MapModels::CName ? Qt::AscendingOrder : Qt::DescendingOrder);
        QSettings().setValue(QStringLiteral("library/sort"), m_sort->currentIndex());
    });
    connect(m_getCovers, &QPushButton::clicked, this, &LibraryView::downloadCoversRequested);
    connect(model, &QAbstractItemModel::rowsInserted, this, &LibraryView::updateCount);
    connect(model, &QAbstractItemModel::rowsRemoved, this, &LibraryView::updateCount);
    connect(model, &QAbstractItemModel::modelReset, this, &LibraryView::updateCount);
    connect(model, &QAbstractItemModel::layoutChanged, this, &LibraryView::updateCount);

    QSettings s;
    m_zoom->setValue(s.value(QStringLiteral("library/tileWidth"), 150).toInt());
    applyTileWidth(m_zoom->value());
    m_sort->setCurrentIndex(s.value(QStringLiteral("library/sort"), 0).toInt());
}

void LibraryView::setData(const ScanResult *r, const AppExtras *x)
{
    m_r = r;
    m_delegate->setData(r, x);
    if (r)
        m_covers->setRoots(r->roots);
    if (auto *proxy = qobject_cast<QSortFilterProxyModel *>(m_view->model())) {
        const int col = m_sort->currentData().toInt();
        proxy->sort(col, col == MapModels::CName ? Qt::AscendingOrder : Qt::DescendingOrder);
    }
    updateCount();
}

void LibraryView::applyTileWidth(int w)
{
    m_delegate->setTileWidth(w);
    m_covers->setTileWidth(w);
    // Ask the view to lay out again with the new size.
    m_view->setGridSize(QSize());
    m_view->setIconSize(QSize(w, w * 3 / 2));
    m_view->doItemsLayout();
}

void LibraryView::updateCount()
{
    const int n = m_view->model() ? m_view->model()->rowCount() : 0;
    int missing = 0;
    if (m_r)
        for (int i = 0; i < n; ++i) {
            const int ai = m_view->model()->index(i, 0).data(Role::App).toInt();
            if (ai >= 0 && ai < m_r->apps.size() && m_covers->missing(m_r->apps[ai].appid))
                ++missing;
        }
    m_count->setText(tr("%n game(s)", nullptr, n) + (missing ? tr(" · %n without a cover", nullptr, missing) : QString()));
    m_getCovers->setVisible(missing > 0);
}
