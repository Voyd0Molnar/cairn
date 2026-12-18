// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "charts.h"

#include <QApplication>
#include <QEasingCurve>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

// ---- ChartBase ----------------------------------------------------------------------------

ChartBase::ChartBase(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->setDuration(700);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_progress = v.toReal();
        update();
    });
}

void ChartBase::animate()
{
    m_anim->stop();
    m_progress = 0;
    m_anim->start();
}

QColor ChartBase::accent(int i) const
{
    // The theme's highlight, then its hue turned round the wheel for further series.
    QColor c = palette().color(QPalette::Highlight);
    if (i == 0)
        return c;
    float h, s, l, a;
    c.getHslF(&h, &s, &l, &a);
    return QColor::fromHslF(std::fmod(h + 0.13f * i + 1.0f, 1.0f), qMax(0.45f, s), qBound(0.35f, l, 0.65f), a);
}

QColor ChartBase::textColor() const { return palette().color(QPalette::WindowText); }

QColor ChartBase::gridColor() const
{
    QColor c = palette().color(QPalette::WindowText);
    c.setAlphaF(0.12f);
    return c;
}

void ChartBase::leaveEvent(QEvent *)
{
    m_hover = -1;
    update();
}

// ---- BarChart -----------------------------------------------------------------------------

BarChart::BarChart(QWidget *parent) : ChartBase(parent) {}

void BarChart::setBars(const QList<Bar> &bars)
{
    m_bars = bars;
    updateGeometry();
    animate();
}

int BarChart::rowHeight() const { return qMax(30, fontMetrics().height() * 2); }

QSize BarChart::sizeHint() const { return {600, int(m_bars.size()) * rowHeight() + 8}; }

int BarChart::rowAt(const QPoint &p) const
{
    const int r = (p.y() - 4) / rowHeight();
    return r >= 0 && r < m_bars.size() ? r : -1;
}

void BarChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_bars.isEmpty())
        return;
    double max = 0;
    for (const Bar &b : m_bars)
        max = qMax(max, b.value);
    if (max <= 0)
        max = 1;
    const int rh = rowHeight();
    const int picW = rh * 2 / 3 + 6;
    const int labelW = qMin(width() / 3, 220);
    const QFontMetrics fm = fontMetrics();
    // One scale for every row: the room left by the widest value, not each row's own.
    int valueW = 0;
    for (const Bar &b : m_bars)
        valueW = qMax(valueW, fm.horizontalAdvance(b.valueText) + 12);
    for (int i = 0; i < m_bars.size(); ++i) {
        const Bar &b = m_bars[i];
        const int y = 4 + i * rh;
        const bool hot = i == m_hover;
        if (hot) {
            QColor bg = palette().color(QPalette::Highlight);
            bg.setAlphaF(0.08f);
            p.fillRect(QRect(0, y, width(), rh), bg);
        }
        // Cover thumbnail, rounded.
        if (!b.picture.isNull()) {
            const QRect pic(2, y + 2, rh * 2 / 3, rh - 4);
            QPainterPath clip;
            clip.addRoundedRect(pic, 3, 3);
            p.save();
            p.setClipPath(clip);
            const QSize s = b.picture.size().scaled(pic.size(), Qt::KeepAspectRatioByExpanding);
            p.drawImage(QRect(pic.center() - QPoint(s.width() / 2, s.height() / 2), s), b.picture);
            p.restore();
        }
        p.setPen(textColor());
        p.drawText(QRect(picW, y, labelW - 8, rh), Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(b.label, Qt::ElideRight, labelW - 8));
        const int x0 = picW + labelW;
        const double full = qMax(10, width() - x0 - valueW - 6);
        // Each bar grows in a little after the one above it.
        const qreal local = qBound(0.0, progress() * 1.4 - i * 0.04, 1.0);
        const double w = full * b.value / max * local;
        const QRectF bar(x0, y + rh * 0.22, qMax(2.0, w), rh * 0.56);
        QLinearGradient g(bar.topLeft(), bar.topRight());
        QColor c1 = accent(0), c2 = accent(1);
        if (!hot) {
            c1.setAlphaF(0.85f);
            c2.setAlphaF(0.85f);
        }
        g.setColorAt(0, c1);
        g.setColorAt(1, c2);
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(bar, bar.height() / 2, bar.height() / 2);
        p.setPen(textColor());
        p.drawText(QRectF(bar.right() + 6, y, valueW, rh), Qt::AlignVCenter | Qt::AlignLeft, b.valueText);
    }
}

void BarChart::mouseMoveEvent(QMouseEvent *e)
{
    const int r = rowAt(e->position().toPoint());
    if (r != m_hover) {
        m_hover = r;
        update();
    }
    setCursor(r >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (r >= 0 && !m_bars[r].tooltip.isEmpty())
        QToolTip::showText(e->globalPosition().toPoint(), m_bars[r].tooltip, this);
}

void BarChart::mousePressEvent(QMouseEvent *e)
{
    const int r = rowAt(e->position().toPoint());
    if (r >= 0)
        emit barClicked(m_bars[r].id);
}

// ---- TimelineChart ------------------------------------------------------------------------

TimelineChart::TimelineChart(QWidget *parent) : ChartBase(parent) { setMinimumHeight(150); }

void TimelineChart::setDots(const QList<Dot> &dots)
{
    m_dots = dots;
    m_max = 1;
    m_from = m_to = QDateTime();
    for (const Dot &d : m_dots) {
        m_max = qMax(m_max, d.value);
        if (!m_from.isValid() || d.when < m_from)
            m_from = d.when;
        if (!m_to.isValid() || d.when > m_to)
            m_to = d.when;
    }
    // Start on the first of a month, end today, so the axis reads naturally.
    if (m_from.isValid()) {
        m_from = QDateTime(QDate(m_from.date().year(), m_from.date().month(), 1), QTime(0, 0));
        m_to = qMax(m_to, QDateTime::currentDateTime());
    }
    animate();
}

double TimelineChart::radius(double value) const { return 3 + 13 * std::sqrt(value / m_max); }

QList<QPointF> TimelineChart::positions() const
{
    QList<QPointF> out;
    const double span = qMax<qint64>(1, m_from.secsTo(m_to));
    const QRectF area(16, 14, width() - 32, height() - 48);
    for (int i = 0; i < m_dots.size(); ++i) {
        const double x = area.left() + area.width() * m_from.secsTo(m_dots[i].when) / span;
        // Spread dots up and down a little so neighbours do not hide each other.
        const double lane = ((i * 37) % 5 - 2) / 2.0;
        out << QPointF(x, area.center().y() + lane * area.height() * 0.28);
    }
    return out;
}

void TimelineChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_dots.isEmpty() || !m_from.isValid())
        return;
    const QRectF area(16, 14, width() - 32, height() - 48);
    const double span = qMax<qint64>(1, m_from.secsTo(m_to));
    // Month ticks; labels only as often as they fit.
    p.setPen(gridColor());
    p.drawLine(QPointF(area.left(), area.bottom() + 8), QPointF(area.right(), area.bottom() + 8));
    const QFontMetrics fm = fontMetrics();
    QDate d(m_from.date().year(), m_from.date().month(), 1);
    double lastLabel = -1e9;
    while (QDateTime(d, QTime(0, 0)) <= m_to) {
        const double x = area.left() + area.width() * m_from.secsTo(QDateTime(d, QTime(0, 0))) / span;
        p.setPen(gridColor());
        p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom() + 12));
        const QString label = d.month() == 1 ? QString::number(d.year()) : QLocale().monthName(d.month(), QLocale::ShortFormat);
        if (x - lastLabel > fm.horizontalAdvance(label) + 10) {
            QColor t = textColor();
            t.setAlphaF(d.month() == 1 ? 0.9f : 0.55f);
            p.setPen(t);
            p.drawText(QPointF(x + 3, area.bottom() + 12 + fm.ascent()), label);
            lastLabel = x;
        }
        d = d.addMonths(1);
    }
    const QList<QPointF> pos = positions();
    for (int i = 0; i < m_dots.size(); ++i) {
        const double r = radius(m_dots[i].value) * progress();
        QColor c = accent(i % 4);
        c.setAlphaF(i == m_hover ? 0.95f : 0.6f);
        p.setPen(QPen(c.darker(130), 1));
        p.setBrush(c);
        p.drawEllipse(pos[i], r, r);
    }
}

void TimelineChart::mouseMoveEvent(QMouseEvent *e)
{
    const QList<QPointF> pos = positions();
    int best = -1;
    double bestD = 1e9;
    for (int i = 0; i < pos.size(); ++i) {
        const double dist = QLineF(pos[i], e->position()).length();
        if (dist < radius(m_dots[i].value) + 4 && dist < bestD) {
            best = i;
            bestD = dist;
        }
    }
    if (best != m_hover) {
        m_hover = best;
        update();
    }
    setCursor(best >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (best >= 0)
        QToolTip::showText(e->globalPosition().toPoint(), m_dots[best].label, this);
    else
        QToolTip::hideText();
}

void TimelineChart::mousePressEvent(QMouseEvent *e)
{
    Q_UNUSED(e)
    if (m_hover >= 0)
        emit dotClicked(m_dots[m_hover].id);
}

// ---- LineChart ----------------------------------------------------------------------------

// Rounds up to 1, 2, 2.5 or 5 times a power of ten, so the axis has round steps.
static double niceCeil(double v)
{
    const double p = std::pow(10.0, std::floor(std::log10(qMax(v, 1e-9))));
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (m * p >= v)
            return m * p;
    return 10 * p;
}

LineChart::LineChart(QWidget *parent) : ChartBase(parent) { setMinimumHeight(180); }

void LineChart::setSeries(const QVector<QPointF> &points, const QString &unit, double ceiling)
{
    m_points = points;
    m_unit = unit;
    m_maxY = 1;
    m_maxX = 1;
    m_capped = false;
    // Scale to the 99.5th percentile so one hitch does not flatten the rest.
    QVector<double> ys;
    for (const QPointF &pt : m_points) {
        ys << pt.y();
        m_maxX = qMax(m_maxX, pt.x());
    }
    if (!ys.isEmpty()) {
        std::sort(ys.begin(), ys.end());
        m_maxY = qMax(1.0, ys[qMin<qsizetype>(ys.size() - 1, qsizetype(ys.size() * 0.995))] * 1.15);
    }
    m_maxY = niceCeil(m_maxY);
    if (ceiling > 0 && ceiling < m_maxY) {
        m_maxY = niceCeil(ceiling);
        m_capped = true;
    }
    // A share is out of 100: the headroom above would turn a 90 % load into a 200 % axis.
    if (m_unit == QLatin1String("%") && (ys.isEmpty() || ys.last() <= 100.5))
        m_maxY = 100;
    animate();
}

void LineChart::setReferences(const QList<QPair<double, QString>> &lines)
{
    m_refs.clear();
    for (const auto &r : lines) {
        // On a capped axis a line above the top is left out rather than stretching the axis again.
        if (m_capped && r.first > m_maxY)
            continue;
        m_refs << r;
        m_maxY = qMax(m_maxY, niceCeil(r.first * 1.15));
    }
    update();
}

QVector<QPointF> thinned(const QVector<QPointF> &points, int maxPoints)
{
    if (points.size() <= maxPoints || maxPoints < 2)
        return points;
    QVector<QPointF> out;
    out.reserve(maxPoints);
    const double per = double(points.size()) / maxPoints;
    for (int b = 0; b < maxPoints; ++b) {
        const qsizetype from = qsizetype(b * per), to = qMin<qsizetype>(points.size(), qsizetype((b + 1) * per));
        if (to <= from)
            continue;
        double x = 0, y = 0;
        for (qsizetype i = from; i < to; ++i) {
            x += points[i].x();
            y += points[i].y();
        }
        out << QPointF(x / (to - from), y / (to - from));
    }
    return out;
}

double readableCeiling(const QVector<QPointF> &points)
{
    if (points.size() < 20)
        return 0;
    QVector<double> ys;
    ys.reserve(points.size());
    for (const QPointF &p : points)
        ys << p.y();
    std::sort(ys.begin(), ys.end());
    const double median = ys[ys.size() / 2], p90 = ys[qsizetype(ys.size() * 0.9)];
    const double ceiling = qMax(3 * median, 1.3 * p90);
    return ys.last() > ceiling ? ceiling : 0;
}

QRectF LineChart::plotRect() const
{
    // Room for the widest label on the value axis (the top one), e.g. "2500 MHz".
    const QString widest = QStringLiteral("%1.8 %2").arg(QString::number(m_maxY, 'f', 0), m_unit);
    const int left = qMax(fontMetrics().horizontalAdvance(QStringLiteral("888 ms")), fontMetrics().horizontalAdvance(widest)) + 10;
    return QRectF(left, 10, width() - left - 10, height() - 10 - fontMetrics().height() - 10);
}

void LineChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF pr = plotRect();
    if (m_points.size() < 2) {
        QColor t = textColor();
        t.setAlphaF(0.6f);
        p.setPen(t);
        p.drawText(rect().adjusted(20, 10, -20, -10), Qt::AlignCenter | Qt::TextWordWrap, m_empty);
        return;
    }
    const QFontMetrics fm = fontMetrics();
    auto X = [&](double x) { return pr.left() + pr.width() * x / m_maxX; };
    auto Y = [&](double y) { return pr.bottom() - pr.height() * qMin(y, m_maxY) / m_maxY; };
    // Horizontal grid with values.
    const double step = niceCeil(m_maxY / 5);
    for (int i = 0; i * step <= m_maxY + 1e-9; ++i) {
        const double v = i * step;
        p.setPen(gridColor());
        p.drawLine(QPointF(pr.left(), Y(v)), QPointF(pr.right(), Y(v)));
        QColor t = textColor();
        t.setAlphaF(0.6f);
        p.setPen(t);
        p.drawText(QRectF(0, Y(v) - fm.height() / 2.0, pr.left() - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("%1 %2").arg(QString::number(v, 'f', step < 1 ? 1 : 0), m_unit));
    }
    // Time axis: as many labels as fit without touching (a narrow chart gets three).
    auto timeLabel = [&](double x) {
        return m_maxX < 120 ? QStringLiteral("%1 s").arg(int(x))
                            : QStringLiteral("%1 min").arg(QString::number(x / 60, 'f', x < 600 && int(x) % 60 ? 1 : 0));
    };
    const int ticks = qBound(2, int(pr.width() / (fm.horizontalAdvance(timeLabel(m_maxX)) * 1.8)), 5);
    for (int i = 0; i <= ticks; ++i) {
        const double x = m_maxX * i / ticks;
        QColor t = textColor();
        t.setAlphaF(0.6f);
        p.setPen(t);
        const QString label = timeLabel(x);
        const double w = fm.horizontalAdvance(label);
        const double lx = i == 0 ? X(x) : i == ticks ? X(x) - w : X(x) - w / 2;
        p.drawText(QPointF(lx, pr.bottom() + fm.ascent() + 4), label);
    }
    // The series, revealed left to right.
    const int shown = qMax(2, int(m_points.size() * progress()));
    QPainterPath line;
    line.moveTo(X(m_points[0].x()), Y(m_points[0].y()));
    for (int i = 1; i < shown; ++i)
        line.lineTo(X(m_points[i].x()), Y(m_points[i].y()));
    QPainterPath area = line;
    area.lineTo(X(m_points[shown - 1].x()), pr.bottom());
    area.lineTo(X(m_points[0].x()), pr.bottom());
    area.closeSubpath();
    QLinearGradient g(pr.topLeft(), pr.bottomLeft());
    QColor top = accent(0), bottom = accent(0);
    top.setAlphaF(0.35f);
    bottom.setAlphaF(0.02f);
    g.setColorAt(0, top);
    g.setColorAt(1, bottom);
    p.fillPath(area, g);
    p.setPen(QPen(accent(0), 1.6));
    p.drawPath(line);
    // Reference lines (average, 1% low).
    int k = 1;
    for (const auto &r : m_refs) {
        const QColor c = accent(k++ * 2);
        p.setPen(QPen(c, 1.2, Qt::DashLine));
        p.drawLine(QPointF(pr.left(), Y(r.first)), QPointF(pr.right(), Y(r.first)));
        // Label on a small plate so the series does not run through it.
        const QRectF plate(pr.right() - fm.horizontalAdvance(r.second) - 12, Y(r.first) - fm.height() - 3,
                           fm.horizontalAdvance(r.second) + 8, fm.height() + 2);
        QColor bg = palette().color(QPalette::Window);
        bg.setAlphaF(0.85f);
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(plate, 3, 3);
        p.setPen(c);
        p.drawText(plate, Qt::AlignCenter, r.second);
    }
    // Crosshair under the mouse.
    if (m_hoverX >= pr.left() && m_hoverX <= pr.right()) {
        const double x = (m_hoverX - pr.left()) / pr.width() * m_maxX;
        const auto it = std::lower_bound(m_points.begin(), m_points.end(), x,
                                         [](const QPointF &a, double v) { return a.x() < v; });
        if (it != m_points.end()) {
            QColor c = textColor();
            c.setAlphaF(0.4f);
            p.setPen(QPen(c, 1));
            p.drawLine(QPointF(X(it->x()), pr.top()), QPointF(X(it->x()), pr.bottom()));
            p.setPen(Qt::NoPen);
            p.setBrush(accent(0));
            p.drawEllipse(QPointF(X(it->x()), Y(it->y())), 4, 4);
        }
    }
}

void LineChart::mouseMoveEvent(QMouseEvent *e)
{
    m_hoverX = int(e->position().x());
    update();
    const QRectF pr = plotRect();
    if (m_points.size() < 2 || m_hoverX < pr.left() || m_hoverX > pr.right())
        return;
    const double x = (m_hoverX - pr.left()) / pr.width() * m_maxX;
    const auto it = std::lower_bound(m_points.begin(), m_points.end(), x, [](const QPointF &a, double v) { return a.x() < v; });
    if (it != m_points.end())
        QToolTip::showText(e->globalPosition().toPoint(),
                           QStringLiteral("%1 %2 · %3 FPS · %4:%5")
                               .arg(QString::number(it->y(), 'f', 2), m_unit, QString::number(1000.0 / it->y(), 'f', 0),
                                    QString::number(int(it->x()) / 60), QStringLiteral("%1").arg(int(it->x()) % 60, 2, 10, QLatin1Char('0'))),
                           this);
}

// ---- Histogram ----------------------------------------------------------------------------

Histogram::Histogram(QWidget *parent) : ChartBase(parent) { setMinimumHeight(180); }

void Histogram::setValues(const QVector<double> &values, int bins, const QString &unit)
{
    m_unit = unit;
    m_counts.clear();
    if (values.isEmpty() || bins < 1) {
        update();
        return;
    }
    QVector<double> v = values;
    std::sort(v.begin(), v.end());
    m_lo = v[qsizetype(v.size() * 0.01)];
    m_hi = v[qMin<qsizetype>(v.size() - 1, qsizetype(v.size() * 0.99))];
    if (m_hi <= m_lo)
        m_hi = m_lo + 1;
    m_counts.fill(0, bins);
    for (double x : v) {
        const int b = qBound(0, int((x - m_lo) / (m_hi - m_lo) * bins), bins - 1);
        ++m_counts[b];
    }
    animate();
}

void Histogram::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_counts.isEmpty())
        return;
    const QFontMetrics fm = fontMetrics();
    const QRectF pr(6, 8, width() - 12, height() - 16 - fm.height());
    const int max = *std::max_element(m_counts.begin(), m_counts.end());
    const double bw = pr.width() / m_counts.size();
    for (int i = 0; i < m_counts.size(); ++i) {
        const double h = pr.height() * m_counts[i] / qMax(1, max) * progress();
        const QRectF r(pr.left() + i * bw + 1, pr.bottom() - h, bw - 2, h);
        QColor c = accent(i * 3 / qMax(1, int(m_counts.size())));
        c.setAlphaF(i == m_hover ? 1.0f : 0.75f);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawRoundedRect(r, 2, 2);
    }
    QColor t = textColor();
    t.setAlphaF(0.6f);
    p.setPen(t);
    p.drawText(QPointF(pr.left(), pr.bottom() + fm.ascent() + 2), QStringLiteral("%1 %2").arg(QString::number(m_lo, 'f', 0), m_unit));
    const QString hi = QStringLiteral("%1 %2").arg(QString::number(m_hi, 'f', 0), m_unit);
    p.drawText(QPointF(pr.right() - fm.horizontalAdvance(hi), pr.bottom() + fm.ascent() + 2), hi);
}

void Histogram::mouseMoveEvent(QMouseEvent *e)
{
    if (m_counts.isEmpty())
        return;
    const double bw = (width() - 12.0) / m_counts.size();
    const int b = int((e->position().x() - 6) / bw);
    m_hover = b >= 0 && b < m_counts.size() ? b : -1;
    update();
    if (m_hover >= 0) {
        const double from = m_lo + (m_hi - m_lo) * m_hover / m_counts.size();
        const double to = m_lo + (m_hi - m_lo) * (m_hover + 1) / m_counts.size();
        QToolTip::showText(e->globalPosition().toPoint(),
                           QStringLiteral("%1–%2 %3: %4").arg(QString::number(from, 'f', 0), QString::number(to, 'f', 0), m_unit,
                                                             QString::number(m_counts[m_hover])),
                           this);
    }
}

// ---- StatTile -----------------------------------------------------------------------------

StatTile::StatTile(const QString &caption, QWidget *parent) : QFrame(parent)
{
    m_cap = new QLabel(caption);
    m_value = new QLabel;
    QFont f = m_value->font();
    f.setPointSizeF(f.pointSizeF() * 1.9);
    f.setBold(true);
    m_value->setFont(f);
    m_note = new QLabel;
    m_note->setWordWrap(true);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(14, 10, 14, 10);
    v->addWidget(m_cap);
    v->addWidget(m_value);
    v->addWidget(m_note);
    tint();
}

// Caption and note in a softer colour, from whatever palette the tile has now.
void StatTile::tint()
{
    QColor c = palette().color(QPalette::WindowText);
    c.setAlphaF(0.65f);
    for (QLabel *l : {m_cap, m_note}) {
        QPalette pal = l->palette();
        pal.setColor(QPalette::WindowText, c);
        l->setPalette(pal);
    }
}

void StatTile::changeEvent(QEvent *e)
{
    QFrame::changeEvent(e);
    if (e->type() == QEvent::PaletteChange)
        tint();
}

void StatTile::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(palette().color(QPalette::AlternateBase));
    p.drawRoundedRect(QRectF(rect()), 10, 10);
}

void StatTile::setValue(const QString &value, const QString &note)
{
    m_value->setText(value);
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
}
