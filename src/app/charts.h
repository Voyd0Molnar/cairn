// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QDateTime>
#include <QFrame>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QVector>
#include <QWidget>

class QVariantAnimation;

// Small charts drawn with QPainter in the colours of the current theme. Each
// grows in when its data changes and answers the mouse with a tooltip.

class ChartBase : public QWidget {
    Q_OBJECT
public:
    explicit ChartBase(QWidget *parent = nullptr);

protected:
    void animate();              // call after new data
    qreal progress() const { return m_progress; }
    QColor accent(int i = 0) const;
    QColor textColor() const;
    QColor gridColor() const;
    void leaveEvent(QEvent *) override;

    int m_hover = -1;

private:
    QVariantAnimation *m_anim = nullptr;
    qreal m_progress = 1;
};

// Horizontal bars, one row per item, with an optional picture at the start.
class BarChart : public ChartBase {
    Q_OBJECT
public:
    struct Bar {
        QString label;
        double value = 0;
        QString valueText;
        QImage picture;
        quint32 id = 0;
        QString tooltip;
    };
    explicit BarChart(QWidget *parent = nullptr);
    void setBars(const QList<Bar> &bars);
    QSize sizeHint() const override;

signals:
    void barClicked(quint32 id);

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;

private:
    int rowHeight() const;
    int rowAt(const QPoint &p) const;
    QList<Bar> m_bars;
};

// Dots on a time axis; dot size follows the value.
class TimelineChart : public ChartBase {
    Q_OBJECT
public:
    struct Dot {
        QDateTime when;
        double value = 0;
        QString label;
        quint32 id = 0;
    };
    explicit TimelineChart(QWidget *parent = nullptr);
    void setDots(const QList<Dot> &dots);
    QSize sizeHint() const override { return {600, 170}; }

signals:
    void dotClicked(quint32 id);

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;

private:
    QList<QPointF> positions() const;
    double radius(double value) const;
    QList<Dot> m_dots;
    QDateTime m_from, m_to;
    double m_max = 1;
};

// One series over time (frametime in ms over seconds), filled underneath,
// with reference lines.
class LineChart : public ChartBase {
    Q_OBJECT
public:
    explicit LineChart(QWidget *parent = nullptr);
    // `ceiling` > 0: the value axis ends there and higher points are drawn at the top, so a few
    // huge values (a game paused for seconds) do not flatten everything else.
    void setSeries(const QVector<QPointF> &points, const QString &unit, double ceiling = 0);
    void setReferences(const QList<QPair<double, QString>> &lines);   // value, label
    void setEmptyText(const QString &text) { m_empty = text; update(); }
    QSize sizeHint() const override { return {600, 220}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;

private:
    QRectF plotRect() const;
    QVector<QPointF> m_points;
    QList<QPair<double, QString>> m_refs;
    QString m_unit;
    QString m_empty;
    double m_maxY = 1, m_maxX = 1;
    bool m_capped = false;
    int m_hoverX = -1;
};

// At most `maxPoints` points, each the average of its stretch: a run of hours sampled every
// second reads as a line, not as noise.
QVector<QPointF> thinned(const QVector<QPointF> &points, int maxPoints = 600);
// Where a frame-time chart's axis should end so the usual frames can be read: 0 when the
// largest value fits anyway.
double readableCeiling(const QVector<QPointF> &points);

// Vertical bars over equal value ranges.
class Histogram : public ChartBase {
    Q_OBJECT
public:
    explicit Histogram(QWidget *parent = nullptr);
    void setValues(const QVector<double> &values, int bins, const QString &unit);
    QSize sizeHint() const override { return {320, 220}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *e) override;

private:
    QVector<int> m_counts;
    double m_lo = 0, m_hi = 1;
    QString m_unit;
};

// A big number with a caption, as a card.
class StatTile : public QFrame {
public:
    StatTile(const QString &caption, QWidget *parent = nullptr);
    void setValue(const QString &value, const QString &note = {});

protected:
    void paintEvent(QPaintEvent *) override;
    void changeEvent(QEvent *e) override;

private:
    void tint();
    class QLabel *m_cap;
    class QLabel *m_value;
    class QLabel *m_note;
};
