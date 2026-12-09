// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "performancepanel.h"

#include "telemetry.h"
#include "watcher.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

using namespace slc;

namespace {

QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

double niceCeil(double v)
{
    if (v <= 0)
        return 1;
    const double e = std::pow(10.0, std::floor(std::log10(v)));
    for (double m : {1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0})
        if (m * e >= v)
            return m * e;
    return 10 * e;
}

QString fmt(double v, int decimals) { return has(v) ? QLocale().toString(v, 'f', decimals) : QStringLiteral("—"); }

// Area under a series, filled with the accent fading down, and the line on top.
void drawSeries(QPainter &p, const QRectF &r, const QVector<QPointF> &pts, double x0, double x1, double floor, double ceiling,
                const QColor &accent, qreal width)
{
    if (pts.size() < 2 || x1 <= x0 || ceiling <= floor)
        return;
    auto map = [&](const QPointF &pt) {
        const double x = r.left() + (pt.x() - x0) / (x1 - x0) * r.width();
        const double y = r.bottom() - (qBound(floor, pt.y(), ceiling) - floor) / (ceiling - floor) * r.height();
        return QPointF(x, y);
    };
    QPainterPath line;
    bool first = true;
    for (const QPointF &pt : pts) {
        if (pt.x() < x0 - (x1 - x0) * 0.02)
            continue;
        if (first) {
            line.moveTo(map(pt));
            first = false;
        } else {
            line.lineTo(map(pt));
        }
    }
    if (first)
        return;
    QPainterPath area = line;
    area.lineTo(line.currentPosition().x(), r.bottom());
    area.lineTo(line.elementAt(0).x, r.bottom());
    area.closeSubpath();
    // An even, soft fill: a gradient down the chart made every peak a solid wedge.
    QColor fill = accent;
    fill.setAlphaF(0.16);
    p.save();
    p.setClipRect(r.adjusted(0, -2, 0, 0));
    p.fillPath(area, fill);
    p.setPen(QPen(accent, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(line);
    p.restore();
}

QFont scaled(const QFont &base, double factor, int weight = -1)
{
    QFont f = base;
    f.setPointSizeF(base.pointSizeF() * factor);
    if (weight >= 0)
        f.setWeight(QFont::Weight(weight));
    return f;
}

} // namespace

// --- card ------------------------------------------------------------------------------------

MetricCard::MetricCard(QWidget *parent) : QWidget(parent)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
}

void MetricCard::setData(const QString &caption, const QString &value, const QString &unit, const QVector<QPointF> &history,
                         double floor, double ceiling, const QString &footer, bool dim, double x0, double x1)
{
    m_x0 = x0;
    m_x1 = x1;
    m_caption = caption;
    m_value = value;
    m_unit = unit;
    m_points = history;
    m_floor = floor;
    m_ceiling = ceiling;
    m_footer = footer;
    m_dim = dim;
    update();
}

void MetricCard::setSelected(bool on)
{
    m_selected = on;
    update();
}

void MetricCard::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
        emit clicked();
}

void MetricCard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor text = pal.color(QPalette::WindowText);
    const QColor muted = mix(pal.color(QPalette::Base), text, 0.55);
    const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
    QColor fill = pal.color(QPalette::Base);
    if (underMouse())
        fill = mix(fill, text, 0.04);
    p.setPen(QPen(m_selected ? accent : mix(fill, text, 0.10), m_selected ? 2 : 1));
    p.setBrush(fill);
    p.drawRoundedRect(r, 6, 6);
    if (m_selected) { // a bar of the accent along the top, like a tab
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawRoundedRect(QRectF(r.left() + 10, r.top(), 34, 3), 1.5, 1.5);
    }

    const QRectF inner = r.adjusted(12, 10, -12, -8);
    p.setPen(muted);
    QFont cap = scaled(font(), 0.78, QFont::DemiBold);
    cap.setLetterSpacing(QFont::PercentageSpacing, 108);
    p.setFont(cap);
    p.drawText(inner, Qt::AlignLeft | Qt::AlignTop, QFontMetricsF(cap).elidedText(m_caption.toUpper(), Qt::ElideRight, inner.width()));

    const QFont big = scaled(font(), 2.0, QFont::DemiBold);
    p.setFont(big);
    p.setPen(m_dim ? muted : text);
    const QFontMetricsF bm(big);
    const QPointF valuePos(inner.left(), inner.top() + QFontMetricsF(cap).height() + bm.ascent() + 2);
    p.drawText(valuePos, m_value);
    if (!m_unit.isEmpty() && !m_dim) {
        p.setFont(scaled(font(), 0.95));
        p.setPen(muted);
        p.drawText(QPointF(valuePos.x() + bm.horizontalAdvance(m_value) + 5, valuePos.y()), m_unit);
    }

    const QFont small = scaled(font(), 0.75);
    const double footH = m_footer.isEmpty() ? 0 : QFontMetricsF(small).height(); // no footer: the line gets the room
    const QRectF spark(inner.left(), valuePos.y() + 8, inner.width(), inner.bottom() - footH - 4 - (valuePos.y() + 8));
    if (spark.height() > 8 && m_points.size() > 1)
        drawSeries(p, spark, m_points, m_x0, qMax(m_x1, m_x0 + 1), m_floor,
                   m_ceiling, m_dim ? muted : accent, 1.4);
    p.setFont(small);
    p.setPen(muted);
    p.drawText(QRectF(inner.left(), inner.bottom() - footH, inner.width(), footH), Qt::AlignLeft | Qt::AlignVCenter, m_footer);
}

// --- big graph -------------------------------------------------------------------------------

MetricGraph::MetricGraph(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumHeight(230);
}

void MetricGraph::setData(const QString &caption, const QString &value, const QString &unit, const QVector<QPointF> &history,
                          double now, double span, double floor, double ceiling, const QString &stats, int decimals)
{
    m_caption = caption;
    m_value = value;
    m_unit = unit;
    m_points = history;
    m_now = now;
    m_span = span;
    m_floor = floor;
    m_ceiling = ceiling;
    m_stats = stats;
    m_decimals = decimals;
    update();
}

QRectF MetricGraph::plot() const
{
    const QFontMetricsF fm(font());
    return QRectF(rect()).adjusted(16 + fm.horizontalAdvance(QStringLiteral("00000")), 88, -18, -14 - fm.height());
}

void MetricGraph::mouseMoveEvent(QMouseEvent *e)
{
    m_hoverX = plot().contains(e->position()) ? int(e->position().x()) : -1;
    update();
}

void MetricGraph::leaveEvent(QEvent *)
{
    m_hoverX = -1;
    update();
}

void MetricGraph::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor text = pal.color(QPalette::WindowText);
    const QColor base = pal.color(QPalette::Base);
    const QColor muted = mix(base, text, 0.55);
    const QColor grid = mix(base, text, 0.09);
    const QRectF outer = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.setPen(QPen(mix(base, text, 0.10), 1));
    p.setBrush(base);
    p.drawRoundedRect(outer, 8, 8);

    QFont cap = scaled(font(), 0.85, QFont::DemiBold);
    cap.setLetterSpacing(QFont::PercentageSpacing, 108);
    p.setFont(cap);
    p.setPen(muted);
    p.drawText(QPointF(18, 26), m_caption.toUpper());
    const QFont big = scaled(font(), 2.6, QFont::DemiBold);
    p.setFont(big);
    p.setPen(text);
    p.drawText(QPointF(18, 26 + QFontMetricsF(big).ascent() + 4), m_value);
    p.setFont(scaled(font(), 1.1));
    p.setPen(muted);
    p.drawText(QPointF(18 + QFontMetricsF(big).horizontalAdvance(m_value) + 6, 26 + QFontMetricsF(big).ascent() + 4), m_unit);
    p.setFont(font());
    p.drawText(QRectF(outer.left(), 12, outer.width() - 18, 24), Qt::AlignRight | Qt::AlignVCenter, m_stats);

    const QRectF r = plot();
    const QFontMetricsF fm(font());
    for (int i = 0; i <= 4; ++i) {
        const double y = r.bottom() - r.height() * i / 4.0;
        p.setPen(QPen(grid, 1, i == 0 ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        p.setPen(muted);
        const double v = m_floor + (m_ceiling - m_floor) * i / 4.0;
        p.drawText(QRectF(outer.left(), y - fm.height() / 2, r.left() - outer.left() - 8, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                   QLocale().toString(v, 'f', m_ceiling - m_floor < 10 ? 1 : 0));
    }
    // Time axis: minutes before now.
    p.setPen(muted);
    for (int i = 0; i <= 4; ++i) {
        const double x = r.left() + r.width() * i / 4.0;
        const int secs = int(std::lround(m_span * (4 - i) / 4.0));
        const QString label = i == 4 ? tr("now") : QStringLiteral("−%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0'));
        p.drawText(QRectF(x - 40, r.bottom() + 4, 80, fm.height()), (i == 0 ? Qt::AlignLeft : i == 4 ? Qt::AlignRight : Qt::AlignHCenter)
                       | Qt::AlignTop, label);
    }
    if (m_points.size() < 2) {
        p.setPen(muted);
        p.drawText(r, Qt::AlignCenter, tr("Collecting…"));
        return;
    }
    drawSeries(p, r, m_points, m_now - m_span, m_now, m_floor, m_ceiling, accent, 2.0);
    // The newest point, as a dot.
    const QPointF last = m_points.last();
    const QPointF dot(r.right(), r.bottom() - (qBound(m_floor, last.y(), m_ceiling) - m_floor) / (m_ceiling - m_floor) * r.height());
    p.setPen(Qt::NoPen);
    QColor halo = accent;
    halo.setAlphaF(0.3);
    p.setBrush(halo);
    p.drawEllipse(dot, 7, 7);
    p.setBrush(accent);
    p.drawEllipse(dot, 3.5, 3.5);

    if (m_hoverX >= 0) {
        const double t = m_now - m_span + (m_hoverX - r.left()) / r.width() * m_span;
        const QPointF *best = nullptr;
        for (const QPointF &pt : m_points)
            if (!best || std::abs(pt.x() - t) < std::abs(best->x() - t))
                best = &pt;
        if (best) {
            const double x = r.left() + (best->x() - (m_now - m_span)) / m_span * r.width();
            const double y = r.bottom() - (qBound(m_floor, best->y(), m_ceiling) - m_floor) / (m_ceiling - m_floor) * r.height();
            p.setPen(QPen(mix(base, text, 0.35), 1));
            p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
            p.setPen(Qt::NoPen);
            p.setBrush(text);
            p.drawEllipse(QPointF(x, y), 3.5, 3.5);
            const int ago = int(std::lround(m_now - best->x()));
            const QString label = QStringLiteral("%1 %2 · −%3 s").arg(QLocale().toString(best->y(), 'f', m_decimals), m_unit).arg(ago);
            const QRectF box(qMin(x + 8, r.right() - fm.horizontalAdvance(label) - 16), r.top() + 4, fm.horizontalAdvance(label) + 14,
                             fm.height() + 8);
            p.setBrush(mix(base, text, 0.12));
            p.drawRoundedRect(box, 4, 4);
            p.setPen(text);
            p.drawText(box, Qt::AlignCenter, label);
        }
    }
}

// --- panel -----------------------------------------------------------------------------------

PerformancePanel::PerformancePanel(QWidget *parent) : QWidget(parent)
{
    m_sampler = std::make_unique<SystemSampler>(frameLogFolder());
    buildDefs();
    QSettings s;
    m_selected = s.value(QStringLiteral("perf/metric"), QStringLiteral("gpu_util")).toString();

    auto *title = new QLabel(tr("Metrics"));
    title->setFont(scaled(font(), 1.6, QFont::DemiBold));
    m_live = new QLabel;
    m_live->setTextFormat(Qt::RichText);
    m_live->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // the controls keep their room
    m_live->setMinimumWidth(160);
    m_gpuPick = new QComboBox;
    m_gpuPick->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    const QStringList gpus = m_sampler->gpuNames();
    for (int i = 0; i < gpus.size(); ++i)
        m_gpuPick->addItem(gpus[i], i);
    // A discrete card is where games run: start on it.
    int pick = s.value(QStringLiteral("perf/gpu"), -1).toInt();
    if (pick < 0 || pick >= gpus.size()) {
        pick = 0;
        for (int i = 0; i < gpus.size(); ++i)
            if (!gpus[i].contains(QLatin1String("integrated")))
                pick = i;
    }
    m_gpu = pick;
    m_gpuPick->setCurrentIndex(pick);
    m_gpuPick->setVisible(gpus.size() > 1);
    m_interval = new QComboBox;
    for (int ms : {500, 1000, 2000, 5000})
        m_interval->addItem(tr("every %1 s").arg(QLocale().toString(ms / 1000.0, 'g', 2)), ms);
    m_interval->setCurrentIndex(qMax(0, m_interval->findData(s.value(QStringLiteral("perf/interval"), 1000).toInt())));
    m_interval->setToolTip(tr("How often to sample"));
    m_span = new QComboBox;
    for (int sec : {60, 300, 900})
        m_span->addItem(tr("last %n min", nullptr, sec / 60), sec);
    m_span->setCurrentIndex(qMax(0, m_span->findData(s.value(QStringLiteral("perf/span"), 300).toInt())));
    m_record = new QPushButton;
    m_record->setObjectName(QStringLiteral("recordButton"));
    m_record->setCursor(Qt::PointingHandCursor);
    m_record->setToolTip(tr("Write every sample to a CSV file in %1").arg(metricsLogFolder()));
    auto *logs = m_logs = new QPushButton(QIcon::fromTheme(QStringLiteral("document-open-folder")), tr("Logs"));
    m_service = new QLabel;
    m_service->setTextFormat(Qt::RichText);
    m_allMetrics = new QPushButton(tr("All metrics"));
    m_allMetrics->setCheckable(true);
    m_allMetrics->setChecked(s.value(QStringLiteral("perf/all"), false).toBool());
    m_allMetrics->hide();
    logs->setToolTip(metricsLogFolder());

    auto *head = new QHBoxLayout;
    head->addWidget(title);
    head->addSpacing(12);
    head->addWidget(m_live, 1);
    head->addWidget(m_gpuPick);
    head->addWidget(m_interval);
    head->addWidget(m_span);
    head->addWidget(m_record);
    head->addWidget(logs);

    m_graph = new MetricGraph;
    m_grid = new QGridLayout;
    m_grid->setSpacing(10);
    for (const Def &d : std::as_const(m_defs)) {
        auto *c = new MetricCard;
        c->hide();
        m_cards.insert(d.key, c);
        connect(c, &MetricCard::clicked, this, [this, key = d.key] {
            m_selected = key;
            QSettings().setValue(QStringLiteral("perf/metric"), key);
            refresh();
        });
    }

    m_note = new QLabel(tr("Read from /proc and /sys, NVIDIA cards through NVML. A laptop's discrete GPU that is "
                               "asleep is not woken up to be read. FPS and frame times come from games started with "
                               "<code>%1</code>; while one runs, CPU and GPU metrics are recorded next to its frame times "
                               "and shown with its session under Games.").arg(frameLaunchOption()));
    m_note->setWordWrap(true);
    m_note->setTextFormat(Qt::RichText);

    auto *page = new QWidget;
    auto *pl = new QVBoxLayout(page);
    pl->setContentsMargins(16, 14, 16, 14);
    pl->setSpacing(12);
    pl->addLayout(head);
    pl->addWidget(m_graph);
    pl->addLayout(m_grid);
    auto *foot = new QHBoxLayout;
    foot->addWidget(m_allMetrics);
    foot->addWidget(m_service, 1);
    pl->addLayout(foot);
    pl->addWidget(m_note);
    pl->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidget(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(scroll);

    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &PerformancePanel::tick);
    m_lookTimer = new QTimer(this);
    connect(m_lookTimer, &QTimer::timeout, this, &PerformancePanel::look);
    m_lookTimer->start(5000);
    connect(m_gpuPick, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_gpu = i;
        QSettings().setValue(QStringLiteral("perf/gpu"), i);
        refresh();
    });
    connect(m_interval, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue(QStringLiteral("perf/interval"), m_interval->currentData());
        m_timer->setInterval(m_interval->currentData().toInt());
    });
    connect(m_span, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue(QStringLiteral("perf/span"), m_span->currentData());
        refresh();
    });
    connect(m_record, &QPushButton::clicked, this, &PerformancePanel::toggleRecord);
    connect(m_allMetrics, &QPushButton::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("perf/all"), on);
        m_logs->setVisible(!m_simple || on);
        refresh();
    });
    connect(logs, &QPushButton::clicked, this, [] {
        QDir().mkpath(metricsLogFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(metricsLogFolder()));
    });
    m_timer->setInterval(m_interval->currentData().toInt());
    restyle();
    look();
    refresh();
}

PerformancePanel::~PerformancePanel() = default;

void PerformancePanel::buildDefs()
{
    auto gpu = [](const MetricSample &s, int i) { return i >= 0 && i < s.gpus.size() ? s.gpus[i] : GpuSample{}; };
    auto none = [](const MetricSample &, int) { return kNoValue; };
    auto fixed = [](double v) { return [v](const MetricSample &, int) { return v; }; };
    m_defs = {
        {QStringLiteral("fps"), tr("FPS"), QString(), 0, false, [](const MetricSample &s, int) { return s.fps; }, none},
        {QStringLiteral("frametime"), tr("Frame time"), tr("ms"), 1, false, [](const MetricSample &s, int) { return s.frameMs; }, none},
        {QStringLiteral("low1"), tr("1% low"), tr("FPS"), 0, false, [](const MetricSample &s, int) { return s.low1Fps; }, none},
        {QStringLiteral("gpu_util"), tr("GPU utilization"), tr("%"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).util; }, fixed(100)},
        {QStringLiteral("gpu_clock"), tr("GPU clock"), tr("MHz"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).clockMHz; }, none},
        {QStringLiteral("gpu_temp"), tr("GPU temperature"), tr("°C"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).tempC; }, fixed(100)},
        {QStringLiteral("gpu_power"), tr("GPU power"), tr("W"), 1, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).powerW; }, none},
        {QStringLiteral("vram"), tr("VRAM"), tr("GiB"), 2, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).vramUsedMiB; },
         [gpu](const MetricSample &s, int i) { return gpu(s, i).vramTotalMiB; }, 1.0 / 1024.0},
        {QStringLiteral("gpu_mem_clock"), tr("VRAM clock"), tr("MHz"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).memClockMHz; }, none},
        {QStringLiteral("gpu_fan"), tr("GPU fan"), tr("RPM"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).fanRpm; }, none},
        {QStringLiteral("gpu_fan_pct"), tr("GPU fan"), tr("%"), 0, true, [gpu](const MetricSample &s, int i) { return gpu(s, i).fanPercent; }, fixed(100)},
        {QStringLiteral("cpu_util"), tr("CPU utilization"), tr("%"), 0, false, [](const MetricSample &s, int) { return s.cpuUtil; }, fixed(100)},
        {QStringLiteral("cpu_core"), tr("Busiest CPU core"), tr("%"), 0, false, [](const MetricSample &s, int) { return s.cpuCoreMax; }, fixed(100)},
        {QStringLiteral("cpu_clock"), tr("CPU clock"), tr("MHz"), 0, false, [](const MetricSample &s, int) { return s.cpuClockMHz; }, none},
        {QStringLiteral("cpu_temp"), tr("CPU temperature"), tr("°C"), 0, false, [](const MetricSample &s, int) { return s.cpuTempC; }, fixed(100)},
        {QStringLiteral("ram"), tr("RAM"), tr("GiB"), 1, false, [](const MetricSample &s, int) { return s.ramUsedMiB; },
         [](const MetricSample &s, int) { return s.ramTotalMiB; }, 1.0 / 1024.0},
    };
}

QString PerformancePanel::historyKey(const Def &d) const
{
    return d.gpu ? d.key + QLatin1Char('#') + QString::number(m_gpu) : d.key;
}

QVector<QPointF> PerformancePanel::history(const Def &d) const
{
    return m_hist.value(historyKey(d));
}

void PerformancePanel::changeEvent(QEvent *e)
{
    QWidget::changeEvent(e);
    if (e->type() == QEvent::PaletteChange && m_note)
        restyle();
}

// Colours from the theme: the accent for the record button, a softer text for notes.
void PerformancePanel::restyle()
{
    const QPalette p = palette();
    const QColor muted = mix(p.color(QPalette::Window), p.color(QPalette::WindowText), 0.55);
    for (QLabel *l : {m_note, m_service}) {
        QPalette np = l->palette();
        np.setColor(QPalette::WindowText, muted);
        l->setPalette(np);
    }
    const QColor accent = p.color(QPalette::Highlight), on = p.color(QPalette::HighlightedText);
    m_record->setStyleSheet(QStringLiteral("QPushButton#recordButton { background: %1; color: %2; border: none; border-radius: 13px;"
                                           " padding: 5px 16px; font-weight: 600; } QPushButton#recordButton:hover { background: %3; }")
                                .arg(accent.name(), on.name(), accent.lighter(115).name()));
}

void PerformancePanel::setSimple(bool simple)
{
    m_simple = simple;
    m_allMetrics->setVisible(simple);
    m_logs->setVisible(!simple || m_allMetrics->isChecked());
    m_span->setVisible(!simple);
    m_interval->setVisible(!simple);
    m_note->setVisible(!simple);
    refresh();
}

void PerformancePanel::showEvent(QShowEvent *)
{
    m_visible = true;
    if (!m_timer->isActive())
        tick(); // something to show straight away
    updateTimer();
}

void PerformancePanel::hideEvent(QHideEvent *)
{
    m_visible = false;
    updateTimer();
}

void PerformancePanel::look()
{
    m_serviceOn = monitorServiceRunning();
    m_gameLive = !m_sampler->liveFrameLog().isEmpty();
    // What runs, for the header (always) and for recording (when the service is not there to).
    const QList<RunningGame> steam = runningSteamGames();
    m_steam = !m_serviceOn && monitorEveryGame() ? steam : QList<RunningGame>();
    m_runningNames.clear();
    for (const RunningGame &g : steam)
        m_runningNames << m_names.value(g.appid, g.program.isEmpty() ? tr("AppID %1").arg(g.appid) : g.program);
    bool custom = false;
    for (const WatchGame &g : std::as_const(m_games))
        if (g.game.custom && !g.program.isEmpty() && gameRunning(g)) {
            m_runningNames << g.game.name;
            custom = custom || (!m_serviceOn && monitorEveryGame());
        }
    m_gamesRunning = !m_steam.isEmpty() || custom;
    updateTimer();
    if (!m_visible)
        return;
    refresh();
}

void PerformancePanel::updateTimer()
{
    // Sample while someone looks, while recording, or while a game is recorded and the
    // background service is not there to log its metrics.
    const bool need = m_visible || m_manual.recording() || m_monitor.recording() || (!m_serviceOn && (m_gameLive || m_gamesRunning));
    if (need && !m_timer->isActive())
        m_timer->start(m_interval->currentData().toInt());
    else if (!need && m_timer->isActive())
        m_timer->stop();
}

void PerformancePanel::tick()
{
    const MetricSample s = m_sampler->sample();
    if (m_t0 < 0)
        m_t0 = s.when.toMSecsSinceEpoch() / 1000.0;
    m_now = s.when.toMSecsSinceEpoch() / 1000.0 - m_t0;
    m_last = s;
    if (m_serviceOn)
        m_monitor.stopAll(); // the service records; two writers would clash
    else
        m_monitor.feed(s, runningGames(m_games, s, monitorEveryGame(), &m_steam));
    m_manual.append(s);
    m_gameLive = !s.liveFrameLog.isEmpty();

    for (const Def &d : std::as_const(m_defs)) {
        const int gpus = d.gpu ? int(s.gpus.size()) : 1;
        for (int i = 0; i < gpus; ++i) {
            const double v = d.get(s, i);
            const QString k = d.gpu ? d.key + QLatin1Char('#') + QString::number(i) : d.key;
            QVector<QPointF> &h = m_hist[k];
            if (has(v))
                h << QPointF(m_now, v * d.scale);
            while (!h.isEmpty() && h.first().x() < m_now - 960)
                h.removeFirst();
        }
    }
    // NVML gives the real card name after the first look.
    for (int i = 0; i < s.gpus.size() && i < m_gpuPick->count(); ++i) {
        const QString n = s.gpus[i].asleep ? tr("%1 (asleep)").arg(s.gpus[i].name) : s.gpus[i].name;
        if (m_gpuPick->itemText(i) != n) {
            m_gpuPick->setItemText(i, n);
            m_gpuPick->updateGeometry();
        }
    }
    updateTimer();
    if (m_visible)
        refresh();
}

void PerformancePanel::toggleRecord()
{
    if (m_manual.recording()) {
        const QString path = m_manual.path();
        m_manual.stop();
        m_record->setToolTip(tr("Saved to %1").arg(path));
    } else {
        const QString path = metricsLogFolder() + QStringLiteral("/manual_")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")) + QStringLiteral(".csv");
        QString err;
        if (!m_manual.start(path, m_sampler->sample(), {}, &err))
            m_record->setToolTip(tr("Cannot record: %1").arg(err));
    }
    updateTimer();
    refresh();
}

void PerformancePanel::refresh()
{
    // The graph grows from the left until it has the chosen span of history.
    const double span = qMin(m_span->currentData().toDouble(), qMax(60.0, std::ceil(m_now / 15.0) * 15.0));
    const GpuSample cur = m_gpu < m_last.gpus.size() ? m_last.gpus[m_gpu] : GpuSample{};

    // Header: what game is live, recording state.
    const QColor accent = palette().color(QPalette::Highlight);
    if (!m_last.liveFrameLog.isEmpty())
        m_live->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(accent.name(),
                            tr("<b>%1</b> is being recorded%2").arg(m_last.liveProgram.toHtmlEscaped(),
                                m_last.liveAppId ? QStringLiteral(" · AppID %1").arg(m_last.liveAppId) : QString())));
    else if (!m_runningNames.isEmpty())
        // Running, recorded without frames: CPU and GPU yes, FPS needs the frame recorder.
        m_live->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(accent.name(),
                            m_simple ? tr("<b>%1</b> is running · CPU and GPU are recorded, FPS is not")
                                           .arg(m_runningNames.join(QStringLiteral(", ")).toHtmlEscaped())
                                     : tr("<b>%1</b> is running · CPU and GPU are recorded · FPS needs <code>%2</code>")
                                           .arg(m_runningNames.join(QStringLiteral(", ")).toHtmlEscaped(), frameLaunchOption())));
    else
        m_live->setText(m_simple ? tr("No game is running.")
                                 : tr("No game is being recorded. Start one with <code>%1</code> to see its FPS here.").arg(frameLaunchOption()));
    m_live->setToolTip(m_simple && m_last.liveFrameLog.isEmpty()
                           ? tr("FPS is recorded for games with %1 in their launch options (Library → Play → Launch options), or "
                                "for every game when Settings say so.").arg(frameLaunchOption())
                           : m_last.liveFrameLog);
    if (m_manual.recording()) {
        const qint64 secs = m_manual.started().secsTo(QDateTime::currentDateTime());
        m_record->setText(tr("■  Stop  %1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QLatin1Char('0')));
    } else {
        m_record->setText(tr("●  Record"));
    }

    // Who records game runs: the service, this window, or nobody.
    m_service->setText(m_serviceOn ? tr("Game monitor on: every game you start is recorded, even with CAIRN closed.")
                       : monitorEveryGame() ? tr("Games you start are recorded while CAIRN is open. Switch the game monitor on "
                                                 "(Overview or Settings) to record them always.")
                                            : tr("Only games with recorded frame times are recorded (Settings)."));

    // Cards: those with something to show.
    QList<MetricCard *> shown;
    for (const Def &d : std::as_const(m_defs)) {
        MetricCard *c = m_cards.value(d.key);
        QVector<QPointF> h = history(d);
        const bool asleep = d.gpu && cur.asleep;
        static const QStringList core{QStringLiteral("fps"), QStringLiteral("low1"), QStringLiteral("gpu_util"), QStringLiteral("gpu_temp"),
                                      QStringLiteral("vram"), QStringLiteral("cpu_util"), QStringLiteral("cpu_temp"), QStringLiteral("ram")};
        const bool wanted = !m_simple || m_allMetrics->isChecked() || core.contains(d.key);
        const bool visible = wanted && (!h.isEmpty() || (asleep && d.key == QLatin1String("gpu_util")));
        if (!visible) {
            c->hide();
            continue;
        }
        // The card's graph: the last minute.
        QVector<QPointF> recent;
        for (const QPointF &pt : std::as_const(h))
            if (pt.x() >= m_now - 60)
                recent << pt;
        double lo = 0, hi = 0, sum = 0;
        int n = 0;
        for (const QPointF &pt : std::as_const(h))
            if (pt.x() >= m_now - span) {
                lo = n ? qMin(lo, pt.y()) : pt.y();
                hi = n ? qMax(hi, pt.y()) : pt.y();
                sum += pt.y();
                ++n;
            }
        double ceilFixed = d.ceiling(m_last, m_gpu);
        if (has(ceilFixed))
            ceilFixed *= d.scale;
        const double ceiling = has(ceilFixed) && ceilFixed > 0 ? ceilFixed : niceCeil(hi * 1.15);
        const double now = d.get(m_last, m_gpu);
        const QString value = asleep ? tr("asleep") : fmt(has(now) ? now * d.scale : kNoValue, d.decimals);
        // The basic view keeps the cards to a name, a number and a line; the large graph has the range.
        const bool plain = m_simple && !m_allMetrics->isChecked();
        const QString footer = n && !plain ? tr("min %1 · avg %2 · max %3").arg(fmt(lo, d.decimals), fmt(sum / n, d.decimals), fmt(hi, d.decimals))
                                           : QString();
        // The last minute on a fixed time axis, like the big graph: a few seconds are not stretched over the card.
        c->setData(d.caption, value, d.unit, recent, 0, ceiling, footer, asleep || !has(now), m_now - 60, m_now);
        c->setSelected(d.key == m_selected);
        c->setToolTip(d.gpu ? cur.name : QString());
        shown << c;

        if (d.key == m_selected) {
            QVector<QPointF> inSpan;
            for (const QPointF &pt : std::as_const(h))
                if (pt.x() >= m_now - span - 2)
                    inSpan << pt;
            m_graph->setData(d.gpu ? QStringLiteral("%1 · %2").arg(d.caption, cur.name) : d.caption, value, asleep ? QString() : d.unit,
                             inSpan, m_now, span, 0, ceiling,
                             n ? tr("min %1 · avg %2 · max %3").arg(fmt(lo, d.decimals), fmt(sum / n, d.decimals), fmt(hi, d.decimals))
                               : QString(),
                             d.decimals);
        }
    }
    // The chosen metric may have nothing (a game ended): show the first card instead.
    bool selectedShown = false;
    for (MetricCard *c : std::as_const(shown))
        selectedShown = selectedShown || c == m_cards.value(m_selected);
    if (!selectedShown && !shown.isEmpty()) {
        m_selected = m_cards.key(shown.first());
        refresh();
        return;
    }
    // Lay the shown cards out four to a row (only when the set changes).
    QList<QWidget *> current;
    for (int i = 0; i < m_grid->count(); ++i)
        current << m_grid->itemAt(i)->widget();
    QList<QWidget *> wanted(shown.begin(), shown.end());
    if (current != wanted) {
        while (m_grid->count())
            m_grid->takeAt(0);
        for (int i = 0; i < shown.size(); ++i) {
            m_grid->addWidget(shown[i], i / 4, i % 4);
            shown[i]->show();
        }
    }
}
