#include "candlechartitem.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QImage>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QQuickWindow>
#include <limits>
#include <map>
#include <span>

#include "candleseries.h"
#include "symbolresolver.h"

using omatick::CandleBar;
using omatick::ChartPeriod;
using omatick::IndicatorOutput;
using omatick::IndicatorPlot;
using omatick::IntradayPoint;

namespace {

constexpr double MinimumStep = 1.0;
constexpr double MaximumStep = 32;
constexpr double DefaultStep = 8;
// Volume stands behind the prices, at the foot of the same pane. The room the
// prices leave there keeps all but the tallest of its bars clear of them.
constexpr double VolumeShare = 0.21;
constexpr double RoomForVolume = 0.09;
constexpr double MinimumPane = 8;
constexpr double MagnetReach = 16; // In QML's pixels.
// Older candles are asked for while this many are still to the left, enough for
// a yearly average (MA250) to reach the left edge. Longer ones may start inside
// the view; loading ever more for them isn't worth it.
constexpr qsizetype OlderMargin = 250;

QColor faded(QColor color, double alpha) {
    color.setAlphaF(float(color.alphaF() * alpha));
    return color;
}

QColor blended(const QColor &color, double alpha, const QColor &paper) {
    const auto mix = [&](int a, int b) { return qRound(a * alpha + b * (1.0 - alpha)); };
    return QColor(mix(color.red(), paper.red()), mix(color.green(), paper.green()), mix(color.blue(), paper.blue()));
}

// As Format.percent() writes it in QML.
QString percentText(double percent) {
    return QString(QChar(0x200e)) + (percent > 0 ? "+" : "") + QLocale().toString(percent, 'f', 2) + "%";
}

double finiteOrZero(double value) {
    return std::isfinite(value) ? value : 0.0;
}

template <typename Entries>
double largestVolume(const Entries &entries, qsizetype first, qsizetype count) {
    std::int64_t largest = 0;
    for (qsizetype i = first; i < first + count; ++i)
        largest = std::max(largest, entries[i].volume);
    return double(largest);
}

QRectF volumeBar(const QRectF &pane, double left, double width, std::int64_t volume, double largest, int thinnest) {
    if (volume <= 0)
        return {};
    const double height = std::max(double(thinnest), std::round(double(volume) / largest * pane.height()));
    return {left, pane.bottom() - height, width, height};
}

// An outline inside the rectangle, or all of it when there is no room for one.
// Made of fills, since a pen would straddle the pixels.
void paintFrame(QPainter *painter, const QRectF &rect, int line, const QColor &color, const QColor &inside) {
    painter->fillRect(rect, color);
    if (rect.width() > 2 * line && rect.height() > 2 * line)
        painter->fillRect(rect.adjusted(line, line, -line, -line), inside);
}

// In short pieces that share a point, since what a stroke costs the rasterizer
// grows faster than its length.
void paintLine(QPainter *painter, const QVector<QPointF> &points) {
    constexpr qsizetype piece = 32;
    for (qsizetype i = 0; i < points.size() - 1; i += piece)
        painter->drawPolyline(points.constData() + i, int(std::min(piece + 1, points.size() - i)));
}

// The same line straight into an opaque image, a lot faster than a stroke. How
// much of a pixel it covers comes from its distance to the nearest segment, so
// each is blended once however many segments meet there.
void paintLineDirect(QImage &image, const QRect &clip, const QVector<QPointF> &points, double width, const QColor &color) {
    if (points.size() < 2 || clip.isEmpty() || !(width > 0))
        return;
    struct Segment {
        double x0, y0, dx, dy, invDx, invLen2, xEnd;
    };
    const double r = width * 0.5 + 0.5;
    const double r2 = r * r;
    const double inner = std::max(0.0, r - 1.0);
    const double inner2 = inner * inner;
    QVector<Segment> segments;
    segments.reserve(points.size() - 1);
    for (qsizetype i = 1; i < points.size(); ++i) {
        const QPointF from = points[i - 1];
        const double dx = points[i].x() - from.x();
        const double dy = points[i].y() - from.y();
        if (dx > 0)
            segments.append({from.x(), from.y(), dx, dy, 1 / dx, 1 / (dx * dx + dy * dy), points[i].x() + r});
    }
    if (segments.isEmpty())
        return;

    const bool rgba = image.format() == QImage::Format_RGBA8888_Premultiplied;
    const auto red = std::uint32_t(color.red()), green = std::uint32_t(color.green()), blue = std::uint32_t(color.blue());
    const double alpha = color.alphaF();
    uchar *const bits = image.bits();
    const qsizetype stride = image.bytesPerLine();
    // Clamped before they are whole numbers: a script's values may be any size.
    const double left = clip.left(), right = clip.right(), top = clip.top(), bottom = clip.bottom();
    const int xMin = int(std::clamp(std::floor(segments.first().x0 - r), left, right));
    const int xMax = int(std::clamp(std::ceil(segments.last().xEnd), left, right));
    qsizetype activeFirst = 0, activeEnd = 0;
    for (int px = xMin; px <= xMax; ++px) {
        const double cx = px + 0.5;
        while (activeEnd < segments.size() && segments[activeEnd].x0 <= cx + r)
            ++activeEnd;
        while (activeFirst < activeEnd && segments[activeFirst].xEnd < cx)
            ++activeFirst;
        double yLo = std::numeric_limits<double>::max();
        double yHi = std::numeric_limits<double>::lowest();
        for (qsizetype i = activeFirst; i < activeEnd; ++i) {
            const Segment &s = segments[i];
            const double ya = s.y0 + std::clamp((cx - r - s.x0) * s.invDx, 0.0, 1.0) * s.dy;
            const double yb = s.y0 + std::clamp((cx + r - s.x0) * s.invDx, 0.0, 1.0) * s.dy;
            // In this order a NaN, from a place that overflowed, is left out.
            yLo = std::min(std::min(yLo, ya), yb);
            yHi = std::max(std::max(yHi, ya), yb);
        }
        if (yLo > yHi)
            continue;
        const int py0 = int(std::clamp(std::floor(yLo - r), top, bottom));
        const int py1 = int(std::clamp(std::ceil(yHi + r), top, bottom));
        for (int py = py0; py <= py1; ++py) {
            const double cy = py + 0.5;
            double minD2 = r2;
            for (qsizetype i = activeFirst; i < activeEnd; ++i) {
                const Segment &s = segments[i];
                const double x = cx - s.x0, y = cy - s.y0;
                const double t = std::clamp((x * s.dx + y * s.dy) * s.invLen2, 0.0, 1.0);
                const double ex = x - t * s.dx, ey = y - t * s.dy;
                minD2 = std::min(minD2, ex * ex + ey * ey);
            }
            if (minD2 >= r2)
                continue;
            const double cov = minD2 <= inner2 ? 1.0 : std::min(1.0, r - std::sqrt(minD2));
            const auto a = std::uint32_t(cov * alpha * 256.0 + 0.5);
            const auto mix = [a](std::uint32_t over, std::uint32_t under) { return (over * a + under * (256 - a) + 128) >> 8; };
            uchar *const pixel = bits + py * stride + px * 4;
            if (rgba) { // Bytes in this order on any machine.
                pixel[0] = uchar(mix(red, pixel[0]));
                pixel[1] = uchar(mix(green, pixel[1]));
                pixel[2] = uchar(mix(blue, pixel[2]));
                pixel[3] = 255;
            } else {
                QRgb &under = *reinterpret_cast<QRgb *>(pixel);
                under = QRgb(0xFF000000u | (mix(red, qRed(under)) << 16) | (mix(green, qGreen(under)) << 8) | mix(blue, qBlue(under)));
            }
        }
    }
}

} // namespace

CandleChartItem::CandleChartItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setSmooth(false);
    setOpaquePainting(true); // paint() fills the whole item, and every backgroundColor in use is opaque.
    const auto moved = [this] {
        ++m_layoutRevision;
        emit layoutChanged();
    };
    // A new size, period, scale or view is a dataChanged() too.
    connect(this, &CandleChartItem::dataChanged, this, moved);
    connect(this, &CandleChartItem::pixelRatioChanged, this, moved);
    connect(this, &CandleChartItem::labelPixelSizeChanged, this, moved);
    connect(this, &CandleChartItem::prevCloseChanged, this, moved);
}

void CandleChartItem::setController(ChartController *controller) {
    if (m_controller == controller)
        return;
    disconnect(m_indicatorsChanged);
    if (m_controller)
        disconnect(m_controller, nullptr, this, nullptr);
    m_controller = controller;
    emit controllerChanged();
    if (!controller) {
        clearData();
        return;
    }
    connect(controller, &QObject::destroyed, this, [this] {
        disconnect(m_indicatorsChanged);
        emit controllerChanged();
        clearData();
    });
    connect(controller, &ChartController::securityChanged, this, &CandleChartItem::readSecurity);
    connect(controller, &ChartController::periodChanged, this, &CandleChartItem::readSecurity);
    connect(controller, &ChartController::chartDataChanged, this, &CandleChartItem::readData);
    m_indicatorsChanged = connect(controller->indicators(), &IndicatorEngine::changed, this, [this] {
        evaluateIndicators();
        emit dataChanged();
        update();
    });
    readSecurity();
    readData();
}

void CandleChartItem::readSecurity() {
    setPeriod(m_controller->period());
    setPrevClose(m_controller->prevClose());
    setIsIndex(m_controller->isIndex());
    setPriceDecimals(m_controller->priceDecimals());
    setTimeZoneId(QString::fromLatin1(SymbolResolver::timeZoneId(m_controller->symbol())));
}

// Everything here sees the merged bars; the controller has the server's own.
void CandleChartItem::readData() {
    const QString shown = m_controller->symbol() + ":" + QString::number(m_controller->period());
    if (shown != m_shown) {
        m_shown = shown;
        m_bars.clear();
        m_resting = true;
        m_keptTime = 0;
        m_manualScale = false;
    }
    // Other prices of the same days: the axis starts anew, the view stays.
    if (m_shownAdjust != m_controller->adjustType()) {
        m_shownAdjust = m_controller->adjustType();
        m_manualScale = false;
        const Layout area = layout();
        if (m_keptTime == 0 && candles() && area.count > 0 && rightOffset() > 0)
            m_keptTime = m_bars[area.first + area.count - 1].timestamp;
    }
    setCandles(candles::mergeClosingAuction(m_controller->candles(), SymbolResolver::market(m_controller->symbol()),
                                            ChartPeriod(m_controller->period())));
    setIntradayPoints(m_controller->intraday());
    if (m_keptTime == 0 || m_bars.isEmpty()) {
        viewChanged();
        return;
    }
    // As far as there are candles, which asks for the older ones.
    const auto after = std::upper_bound(m_bars.cbegin(), m_bars.cend(), m_keptTime,
                                        [](qint64 time, const CandleBar &bar) { return time < bar.timestamp; });
    const double offset = double(m_bars.cend() - after);
    m_rightOffset = offset;
    m_resting = false;
    viewChanged();
    // Not yet at the very end: a newer candle would then move the view along.
    if (offset > 0 && m_rightOffset == offset)
        m_keptTime = 0;
}

void CandleChartItem::clearData() {
    m_shown.clear();
    setCandles({});
    setIntradayPoints({});
}

void CandleChartItem::setCandles(const QVector<CandleBar> &bars) {
    const qint64 newest = m_bars.isEmpty() ? std::numeric_limits<qint64>::max() : m_bars.last().timestamp;
    m_bars = bars;
    m_bars.removeIf([](const CandleBar &bar) {
        return !std::isfinite(bar.open) || !std::isfinite(bar.high) || !std::isfinite(bar.low)
            || !std::isfinite(bar.close);
    });
    if (rightOffset() > 0)
        for (qsizetype i = m_bars.size(); i > 0 && m_bars[i - 1].timestamp > newest; --i)
            ++m_rightOffset;
    evaluateIndicators();
    emit dataChanged();
    if (candles())
        update();
}

void CandleChartItem::evaluateIndicators() {
    assignIndicators(indicators() ? indicators()->evaluate(m_bars, m_period) : QVector<IndicatorOutput>());
}

void CandleChartItem::setIndicators(const QVector<IndicatorOutput> &indicators) {
    QVector<IndicatorOutput> fitting = indicators;
    for (IndicatorOutput &indicator : fitting)
        indicator.plots.removeIf([this](const IndicatorPlot &plot) {
            return plot.values.size() != m_bars.size() || (plot.kind == IndicatorPlot::Kind::Band && plot.values2.size() != m_bars.size());
        });
    assignIndicators(fitting);
    emit dataChanged();
    update();
}

void CandleChartItem::assignIndicators(const QVector<IndicatorOutput> &indicators) {
    m_indicators = indicators;
    QVariantList legend;
    for (const IndicatorOutput &indicator : m_indicators) {
        QVariantList series;
        for (const IndicatorPlot &plot : indicator.plots)
            if (!plot.label.isEmpty())
                series << QVariantMap{{"label", plot.label}, {"colorIndex", plot.colorIndex},
                                      {"color", plot.color.isValid() ? QVariant(plot.color) : QVariant()},
                                      {"hidden", plot.hidden}};
        legend << QVariantMap{{"id", indicator.id}, {"name", indicator.name}, {"error", indicator.error}, {"series", series}};
    }
    if (legend == m_indicatorLegend)
        return;
    m_indicatorLegend = legend;
    emit indicatorLegendChanged();
}

void CandleChartItem::zoomAt(qreal x, qreal steps) {
    const Layout area = layout();
    if (!candles() || area.count == 0 || !std::isfinite(x) || !std::isfinite(steps))
        return;
    m_keptTime = 0;
    const double fromRight = area.price.right() - std::clamp(x * m_pixelRatio, 0.0, area.price.right());
    // Candles are never drawn narrower than 2 device pixels; going below would only make zooming back in lag.
    const double minStep = std::max(MinimumStep, 2.0 / m_pixelRatio);
    const double shown = movingOffset();
    // From beside the newest candle there is nothing under x to keep in place.
    const bool beside = m_resting && fromRight <= -rightOffset() * area.step;
    m_barStep = std::clamp(m_barStep * std::pow(1.15, steps), minStep, MaximumStep);
    if (beside) {
        viewChanged();
        return;
    }
    // The rounded steps are what is on screen, so the anchor goes by them.
    m_rightOffset = std::clamp(shown, -std::floor(std::floor(area.price.width() / area.step) / 2), double(m_bars.size()));
    const double before = m_rightOffset;
    m_rightOffset += fromRight / area.step - fromRight / layout().step;
    const double room = usualRoom();
    m_rightOffset = std::max(m_rightOffset, m_resting ? -room : std::min(before, -room));
    m_resting = false;
    viewChanged();
}

void CandleChartItem::pan(qreal dx, qreal dy) {
    const Layout area = layout();
    if (!candles() || area.count == 0 || !std::isfinite(dx) || !std::isfinite(dy))
        return;
    m_keptTime = 0;
    m_rightOffset = movingOffset() + dx * m_pixelRatio / area.step;
    m_resting = m_resting && dx == 0;
    if (m_manualScale) {
        const double rise = area.span(dy * m_pixelRatio);
        m_manualLow += rise;
        m_manualHigh += rise;
    }
    viewChanged();
}

void CandleChartItem::scalePriceAxis(qreal dy) {
    const Layout area = layout();
    if (!candles() || !area.hasAxis || !std::isfinite(dy) || dy == 0)
        return;
    // Between a hundredth of a percent, below which places overflow, and where
    // the candles are flat and the labels no prices any more.
    const double least = area.log ? 1e-4 : std::max(std::abs(m_bars.last().close) * 1e-4, 1e-8);
    const double most = area.log ? 20 : least * 1e8;
    const double middle = (area.low + area.high) / 2;
    const double half = std::clamp((area.high - area.low) * std::exp(dy * 0.005), least, most) / 2;
    m_manualScale = true;
    m_manualLow = middle - half;
    m_manualHigh = middle + half;
    viewChanged();
}

void CandleChartItem::resetAutoScale() {
    m_manualScale = false;
    viewChanged();
}

void CandleChartItem::jumpToLatest() {
    m_keptTime = 0;
    m_resting = true;
    viewChanged();
}

void CandleChartItem::resetTimeAxis() {
    m_barStep = DefaultStep;
    jumpToLatest();
}

void CandleChartItem::resetView() {
    m_manualScale = false;
    resetTimeAxis();
}

// Keeps the view on the candles there are, and asks for more near their start.
void CandleChartItem::viewChanged() {
    const Layout area = layout();
    if (candles() && area.count > 0) {
        const auto fit = qsizetype(area.price.width() / area.step);
        m_rightOffset = std::clamp(m_rightOffset, -double(fit / 2), double(std::max<qsizetype>(0, m_bars.size() - fit)));
        m_resting = m_resting || rightOffset() == -usualRoom(); // Back where it rests.
        if (m_controller && area.first < OlderMargin)
            m_controller->loadOlderCandles();
    }
    emit dataChanged();
    update();
}

void CandleChartItem::itemChange(ItemChange change, const ItemChangeData &data) {
    if (change == ItemDevicePixelRatioHasChanged)
        setPixelRatio(data.realValue);
    else if (change == ItemSceneChange && data.window)
        setPixelRatio(data.window->effectiveDevicePixelRatio());
    QQuickPaintedItem::itemChange(change, data);
}

void CandleChartItem::geometryChange(const QRectF &now, const QRectF &before) {
    QQuickPaintedItem::geometryChange(now, before);
    if (now.size() != before.size())
        viewChanged();
}

void CandleChartItem::setIntradayPoints(const QVector<IntradayPoint> &points) {
    m_points = points;
    m_points.removeIf([](const IntradayPoint &point) { return !std::isfinite(point.price) || point.price <= 0; });
    layOutDay();
    emit dataChanged();
    if (!candles())
        update();
}

// When the exchange with that clock trades; nothing where that isn't known.
static QList<std::pair<QTime, QTime>> tradingHours(const QString &timeZoneId) {
    if (timeZoneId == "Asia/Shanghai")
        return {{QTime(9, 30), QTime(11, 30)}, {QTime(13, 0), QTime(15, 0)}};
    if (timeZoneId == "Asia/Hong_Kong")
        return {{QTime(9, 30), QTime(12, 0)}, {QTime(13, 0), QTime(16, 0)}};
    if (timeZoneId == "America/New_York")
        return {{QTime(9, 30), QTime(16, 0)}};
    return {};
}

// Every minute the exchange trades on the day of the points, so that they keep
// their places as more of them come. Where that isn't known they fill the width.
// shortcut: half days, such as Christmas Eve, leave their afternoon empty; to
// know them takes the exchange's calendar, which is QuoteContext::trading_days.
void CandleChartItem::layOutDay() {
    m_day.clear();
    if (m_points.isEmpty())
        return;
    const QDate date = QDateTime::fromSecsSinceEpoch(m_points.first().timestamp, m_timeZone).date();
    for (const auto &[open, close] : tradingHours(m_timeZoneId)) {
        const qint64 end = QDateTime(date, close, m_timeZone).toSecsSinceEpoch();
        for (qint64 minute = QDateTime(date, open, m_timeZone).toSecsSinceEpoch(); minute < end; minute += 60)
            m_day << minute;
    }
    if (m_day.isEmpty())
        for (const IntradayPoint &point : m_points)
            m_day << point.timestamp;
    else if (m_timeZoneId != "America/New_York")
        m_day << m_day.last() + 60; // In Asia the closing auction has its own.
}

// shortcut: holidays count as trading days, so what is drawn past one moves
// left by that many candles once they are there; needs the exchange's calendar.
const QVector<qint64> &CandleChartItem::ahead() const {
    constexpr int most = 2000; // More than there is room for beside the newest, on any screen.
    const std::tuple of(m_bars.isEmpty() ? 0 : qint64(m_bars.last().timestamp), int(m_period), m_timeZoneId);
    if (of == m_aheadOf)
        return m_ahead;
    m_aheadOf = of;
    m_ahead.clear();
    if (m_bars.isEmpty() || !candles())
        return m_ahead;
    const qint64 newest = m_bars.last().timestamp;
    const QDateTime last = QDateTime::fromSecsSinceEpoch(newest, m_timeZone);
    const auto weekday = [](QDate day) { return day.addDays(day.dayOfWeek() > 5 ? 8 - day.dayOfWeek() : 0); };
    const int minutes = m_period == ChartPeriod::Min5 ? 5 : m_period == ChartPeriod::Min15 ? 15 : m_period == ChartPeriod::Min60 ? 60 : 0;
    const auto hours = tradingHours(m_timeZoneId);
    for (QDate day = last.date(); minutes && !hours.isEmpty() && m_ahead.size() < most; day = weekday(day.addDays(1)))
        for (const auto &[open, close] : hours) {
            const qint64 end = QDateTime(day, close, m_timeZone).toSecsSinceEpoch();
            for (qint64 time = QDateTime(day, open, m_timeZone).toSecsSinceEpoch(); time < end; time += minutes * 60)
                if (time > newest)
                    m_ahead << time;
        }
    QDate day = last.date();
    while (m_ahead.size() < most) {
        if (minutes) {
            m_ahead << newest + (m_ahead.size() + 1) * minutes * 60;
            continue;
        }
        day = m_period == ChartPeriod::Day ? weekday(day.addDays(1))
            : m_period == ChartPeriod::Week ? day.addDays(7)
                                            : QDate(day.year(), day.month(), 1).addMonths(1);
        m_ahead << QDateTime(day, last.time(), m_timeZone).toSecsSinceEpoch();
    }
    return m_ahead;
}

void CandleChartItem::setPeriod(int period) {
    if (period < int(ChartPeriod::Intraday) || period > int(ChartPeriod::Month) || period == int(m_period))
        return;
    assign(m_period, ChartPeriod(period), &CandleChartItem::periodChanged);
    // The controller's bars of the new period are still to come, and evaluated then.
    if (!m_controller)
        evaluateIndicators();
    emit dataChanged();
}

void CandleChartItem::setLogScale(bool log) {
    if (log == m_logScale)
        return;
    m_manualScale = false; // Its prices are on the other axis.
    assign(m_logScale, log, &CandleChartItem::logScaleChanged);
    emit dataChanged();
}

void CandleChartItem::setShowVolume(bool show) {
    if (show == m_showVolume)
        return;
    assign(m_showVolume, show, &CandleChartItem::showVolumeChanged);
    emit dataChanged();
}

void CandleChartItem::setRightMargin(int percent) {
    percent = std::clamp(percent, 0, omatick::MaximumRightMargin);
    if (percent == m_rightMargin)
        return;
    assign(m_rightMargin, percent, &CandleChartItem::rightMarginChanged);
    viewChanged();
}

void CandleChartItem::setVerticalMargin(int percent) {
    percent = std::clamp(percent, 0, omatick::MaximumVerticalMargin);
    if (percent == m_verticalMargin)
        return;
    assign(m_verticalMargin, percent, &CandleChartItem::verticalMarginChanged);
    emit dataChanged();
}

double CandleChartItem::roomBelow() const {
    return roomAbove() + (m_showVolume ? RoomForVolume : 0);
}

// The margins fit the default 11 px labels and grow with larger ones.
double CandleChartItem::textScale() const {
    return std::max(1.0, m_labelPixelSize / 11.0) * m_pixelRatio;
}

double CandleChartItem::plotLeft() const {
    return hasPercentAxis() ? std::round(62 * textScale()) : 0;
}

double CandleChartItem::plotWidth() const {
    return std::floor(width() * m_pixelRatio + 0.001) - std::round(68 * textScale()) - plotLeft();
}

int CandleChartItem::usualRoom() const {
    const double candles = std::max(0.0, plotWidth()) / candleStep();
    return std::min(qRound(candles * m_rightMargin / 100), int(candles) / 2);
}

void CandleChartItem::setTimeZoneId(const QString &id) {
    const QTimeZone zone(id.toUtf8());
    m_timeZone = zone.isValid() ? zone : QTimeZone::utc();
    if (id == m_timeZoneId)
        return;
    assign(m_timeZoneId, id, &CandleChartItem::timeZoneIdChanged);
    layOutDay();
    emit dataChanged();
}

// Longbridge's average for an index is in another unit than its price, so it is
// neither drawn, scaled to, nor reported.
bool CandleChartItem::hasAverage(const IntradayPoint &point) const {
    return !m_isIndex && std::isfinite(point.avgPrice) && point.avgPrice > 0;
}

CandleChartItem::Layout CandleChartItem::layout() const {
    Layout result;
    const double plotLeft = this->plotLeft();
    const double plotWidth = this->plotWidth();
    const double plotHeight = std::floor(height() * m_pixelRatio + 0.001) - std::round(20 * textScale());
    const double volumeHeight = std::round(plotHeight * VolumeShare);
    if (!(plotWidth >= MinimumPane) || !(volumeHeight >= 1))
        return result;
    result.price = QRectF(plotLeft, 0, plotWidth, plotHeight);
    result.volume = QRectF(plotLeft, plotHeight - volumeHeight, plotWidth, volumeHeight);
    result.line = candles() ? 1 : std::max(1, qRound(m_pixelRatio));

    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    auto include = [&](double value) {
        low = std::min(low, value);
        high = std::max(high, value);
    };

    if (candles()) {
        const int step = candleStep();
        // Hairline 1 px wicks and outlines let bodies stay odd, centered, and
        // airy when zoomed out to several years on high-DPI displays.
        int body = 1;
        if (step <= 3) {
            body = 1;
        } else if (step <= 5) {
            body = 3;
        } else {
            body = std::max(3, qRound(step * 0.64));
            if (body % 2 == 0)
                body += body + 1 <= step - 2 ? 1 : -1;
            body = std::clamp(body, 3, std::max(3, step - 2));
            if (body % 2 == 0)
                --body;
        }
        const qsizetype fit = qsizetype(plotWidth) / step;
        const qsizetype blank = std::clamp<qsizetype>(-rightOffset(), 0, fit / 2);
        const qsizetype hidden = std::clamp<qsizetype>(rightOffset(), 0, std::max<qsizetype>(0, m_bars.size() - fit));
        result.step = step;
        result.body = body;
        result.log = m_logScale;
        result.count = std::min(m_bars.size() - hidden, fit - blank);
        result.first = m_bars.size() - hidden - result.count;
        result.firstX = plotWidth - double(blank + result.count) * step;
        if (m_manualScale && result.count > 0) {
            result.low = m_manualLow;
            result.high = m_manualHigh;
            result.hasAxis = true;
            return result;
        }
        for (const CandleBar &bar : std::span(m_bars).subspan(size_t(result.first), size_t(result.count)))
            if (drawable(bar, result.log))
                for (double value : {bar.open, bar.high, bar.low, bar.close})
                    include(result.log ? std::log(value) : value);
    } else {
        result.count = m_points.size();
        result.firstX = plotLeft;
        result.step = plotWidth / double(std::max(m_day.size(), qsizetype(1)));
        for (const IntradayPoint &point : m_points) {
            include(point.price);
            if (hasAverage(point))
                include(point.avgPrice);
        }
        if (result.count > 0 && m_prevClose > 0) {
            const double reach = std::max(high - m_prevClose, m_prevClose - low);
            low = m_prevClose - reach;
            high = m_prevClose + reach;
        }
    }
    if (low > high) // Nothing visible has a place on the axis.
        return result;

    // A flat day still needs a range to divide by.
    if (!(high > low)) {
        const double some = result.log ? 0.01 : std::max(std::abs(high) * 0.01, 0.01);
        low -= some;
        high += some;
    }
    const double range = (high - low) / (1 - roomAbove() - roomBelow());
    result.low = low - range * roomBelow();
    result.high = high + range * roomAbove();
    result.hasAxis = true;
    return result;
}

double CandleChartItem::center(const Layout &area, qsizetype index) const {
    if (candles())
        return area.barLeft(index) + area.body / 2.0;
    // A point outside of the hours goes to the next minute within them.
    const auto minute = std::lower_bound(m_day.cbegin(), m_day.cend(), qint64(m_points[index].timestamp)) - m_day.cbegin();
    return area.firstX + (double(std::min(minute, m_day.size() - 1)) + 0.5) * area.step;
}

qsizetype CandleChartItem::nearest(const Layout &area, double x) const {
    const double slot = std::floor((x - area.firstX) / area.step);
    if (candles())
        return area.first + qsizetype(std::clamp(slot, 0.0, double(area.count - 1)));
    const qint64 minute = m_day[qsizetype(std::clamp(slot, 0.0, double(m_day.size() - 1)))];
    const auto after = std::upper_bound(m_points.cbegin(), m_points.cend(), minute,
                                        [](qint64 time, const IntradayPoint &point) { return time < point.timestamp; });
    return std::max<qsizetype>(after - m_points.cbegin() - 1, 0);
}

QString CandleChartItem::timeText(qint64 timestamp) const {
    const QDateTime time = QDateTime::fromSecsSinceEpoch(timestamp, m_timeZone);
    switch (m_period) {
    case ChartPeriod::Intraday: return time.toString("HH:mm");
    case ChartPeriod::Min5:
    case ChartPeriod::Min15:
    case ChartPeriod::Min60: return time.toString("MM-dd HH:mm");
    case ChartPeriod::Day:
    case ChartPeriod::Week: return time.toString("yyyy-MM-dd");
    case ChartPeriod::Month: return time.toString("yyyy-MM");
    }
    return {};
}

QFont CandleChartItem::labelFont() const {
    QFont font;
    if (!m_fontFamily.isEmpty())
        font.setFamily(m_fontFamily);
    font.setPixelSize(m_labelPixelSize);
    return font;
}

// `before` is the time of the entry before it, invalid for the first one.
CandleChartItem::Mark CandleChartItem::markOf(qsizetype index, const QDateTime &time, const QDateTime &before) const {
    const QDate day = time.date();
    const QDate last = before.isValid() ? before.date() : day;
    const int minute = time.time().minute();
    const bool newYear = day.year() != last.year();
    const bool newMonth = newYear || day.month() != last.month();
    const auto mark = [&](int weight, int every = 0) { return Mark{index, weight, day.month(), every}; };

    switch (m_period) {
    case ChartPeriod::Intraday:
        if (index == 0 || minute == 0)
            return mark(3);
        // Quarters come in all together or not at all.
        return minute == 30 ? mark(2) : mark(minute % 15 == 0 ? 1 : 0, 15);
    case ChartPeriod::Min5:
    case ChartPeriod::Min15:
    case ChartPeriod::Min60: {
        if (day != last)
            return mark(newYear ? 9 : newMonth ? 8 : 7);
        if (minute == 0)
            return mark(time.time().hour() == 13 ? 5 : 4);
        // Halves and quarters come in all together or not at all.
        const int length = m_period == ChartPeriod::Min5 ? 5 : 15;
        if (minute == 30)
            return mark(3, m_period == ChartPeriod::Min60 ? 0 : 30 / length);
        return mark(minute % 15 == 0 ? 2 : 0, 15 / length);
    }
    case ChartPeriod::Day:
        // So do the days.
        return newMonth ? mark(newYear ? 9 : 8) : mark(day != last ? 7 : 0, 8);
    case ChartPeriod::Week:
    case ChartPeriod::Month:
        return mark(newYear ? 9 : newMonth ? 8 : 0);
    }
    return mark(0);
}

const QVector<CandleChartItem::Mark> &CandleChartItem::marks() const {
    const auto mark = [this](const auto &entries, const auto &timeOf) {
        const std::tuple of(m_shown, int(m_period), m_timeZoneId, entries.size(), qint64(entries.isEmpty() ? 0 : timeOf(entries.first())),
                            qint64(entries.isEmpty() ? 0 : timeOf(entries.last())));
        if (of == m_marksOf)
            return;
        m_marksOf = of;
        m_marks.clear();
        QDateTime before;
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const QDateTime time = QDateTime::fromSecsSinceEpoch(timeOf(entries[i]), m_timeZone);
            if (const Mark found = markOf(i, time, before); found.weight > 0)
                m_marks << found;
            before = time;
        }
        if (m_period != ChartPeriod::Min5 && m_period != ChartPeriod::Min15 && m_period != ChartPeriod::Min60)
            return;
        // Times wait until a day is wide enough for its date and one of them, or
        // they would turn up here and there in the gaps between dates. The longest
        // day counts, as one that has just begun would shorten an average.
        qsizetype longest = 0;
        qsizetype began = 0;
        for (const Mark &m : m_marks)
            if (m.weight >= 7) {
                longest = std::max(longest, m.index - began);
                began = m.index;
            }
        longest = std::max(longest, entries.size() - began);
        const int half = std::max(1, int(longest / 2)); // Of an odd day the smaller, as both sides need it.
        for (Mark &m : m_marks)
            if (m.weight < 7)
                m.every = m.every > 0 ? std::min(m.every, half) : half; // Fewer candles are the stricter demand.
    };
    if (candles())
        mark(m_bars, [](const CandleBar &bar) { return bar.timestamp; });
    else
        mark(m_day, [](qint64 minute) { return minute; });
    return m_marks;
}

QVector<CandleChartItem::TimeTick> CandleChartItem::timeTicks() const {
    const Layout area = layout();
    if (area.count == 0)
        return {};
    QFont bold = labelFont();
    bold.setBold(true);
    const QFontMetricsF metrics(labelFont());
    const QFontMetricsF boldMetrics(bold);
    const double plotRight = area.price.right() / m_pixelRatio;
    // Of the candles, or of the day's minutes, whether they have a point yet or not.
    const auto timestamp = [&](qsizetype index) { return candles() ? qint64(m_bars[index].timestamp) : m_day[index]; };
    const auto middle = [&](qsizetype index) { return candles() ? center(area, index) : area.firstX + (double(index) + 0.5) * area.step; };
    const auto left = [&](double center, double width) { return center / m_pixelRatio - width / 2; };

    // From the middle of one label to the next, whatever they say. In device
    // pixels like the candles, so that no rounding depends on the view.
    const double pitch = (m_labelPixelSize + 4) * 5 * m_pixelRatio;
    // Every so many months get a label, by the fewest candles that takes. A month
    // of 14 trading days, with a long holiday, still has room for its own.
    int months = 1;
    if (m_period == ChartPeriod::Day || m_period == ChartPeriod::Week || m_period == ChartPeriod::Month) {
        const int bars = m_period == ChartPeriod::Day ? 16 : m_period == ChartPeriod::Week ? 4 : 1;
        const int fewer = m_period == ChartPeriod::Day ? 2 : m_period == ChartPeriod::Week ? 1 : 0;
        for (int each : {1, 2, 3, 6, 12}) { // The last leaves only the years.
            months = each;
            if ((bars * each - fewer) * area.step >= pitch)
                break;
        }
    }

    // The heavier first, and of the equals the older, but of the years the newer.
    // So moving the view changes nothing, nor does loading older candles after
    // the first heavier label.
    std::map<double, const Mark *> taken; // By their middles.
    const QVector<Mark> &all = marks();
    const double inset = candles() ? 0 : std::ceil(metrics.horizontalAdvance("88:88")) / 2 * m_pixelRatio;
    for (int weight = 9; weight > 0; --weight) {
        for (qsizetype i = 0; i < all.size(); ++i) {
            const Mark &mark = weight == 9 ? all[all.size() - 1 - i] : all[i];
            if (mark.weight != weight || (weight == 8 && (mark.month - 1) % months != 0) || (mark.every > 0 && mark.every * area.step < pitch))
                continue;
            double at = middle(mark.index);
            if (!candles()) // Which doesn't move, so its ends can be nudged into view.
                at = std::clamp(at, area.price.left() + inset, std::max(area.price.left() + inset, area.price.right() - inset));
            const auto next = taken.lower_bound(at);
            if ((next != taken.end() && next->first - at < pitch) || (next != taken.begin() && at - std::prev(next)->first < pitch))
                continue;
            taken.emplace(at, &mark);
        }
    }

    const auto level = [](const Mark *mark) { return std::max(mark->weight, 6); }; // All times are one.
    int finest = 9;
    for (const auto &[at, mark] : taken)
        finest = std::min(finest, level(mark));

    QVector<TimeTick> ticks;
    for (const auto &[at, mark] : taken) {
        if (at < 0 || at > area.price.right())
            continue;
        const QDateTime time = QDateTime::fromSecsSinceEpoch(timestamp(mark->index), m_timeZone);
        const QString text = mark->weight == 8 ? QLocale().standaloneMonthName(mark->month, QLocale::ShortFormat)
                                               : time.toString(mark->weight == 9 ? "yyyy" : mark->weight == 7 ? "d" : "HH:mm");
        const bool major = level(mark) > finest;
        const double width = std::ceil((major ? boldMetrics : metrics).horizontalAdvance(text));
        const double from = left(at, width);
        if (from >= 0 && from + width <= plotRight)
            ticks << TimeTick{mark->index, text, from, width, major};
    }
    if (!ticks.isEmpty())
        return ticks;

    // Too few candles for anything to begin: at least say where this is.
    for (qsizetype index : {area.first, candles() ? area.first + area.count - 1 : m_day.size() - 1}) {
        const QString text = timeText(timestamp(index));
        const double width = std::ceil(metrics.horizontalAdvance(text));
        const double from = std::clamp(left(middle(index), width), 0.0, std::max(0.0, plotRight - width));
        if (width <= plotRight && (ticks.isEmpty() || from - ticks.last().left >= std::max(pitch / m_pixelRatio, width + 8)))
            ticks << TimeTick{index, text, from, width};
    }
    return ticks;
}

QVariantMap CandleChartItem::inspectAt(qreal x) const {
    const Layout area = layout();
    if (area.count == 0 || !std::isfinite(x))
        return {{"valid", false}};

    const qsizetype index = nearest(area, x * m_pixelRatio);
    CandleBar bar;
    double average = 0;
    double base = 0;
    if (candles()) {
        bar = m_bars[index];
        if (index > 0)
            base = m_bars[index - 1].close;
    } else {
        const IntradayPoint &point = m_points[index];
        bar = {point.timestamp, point.price, point.price, point.price, point.price, point.volume, point.turnover};
        if (hasAverage(point))
            average = point.avgPrice;
        base = std::max(m_prevClose, 0.0);
    }
    const double change = base != 0 ? bar.close - base : 0.0;

    QVariantMap found{
        {"valid", true},
        {"index", int(index)},
        {"snapX", center(area, index) / m_pixelRatio},
        {"snapY", (drawable(bar, area.log) ? area.y(bar.close) : area.price.bottom()) / m_pixelRatio},
        {"plotLeft", area.price.left() / m_pixelRatio},
        {"plotRight", area.price.right() / m_pixelRatio},
        {"plotTop", area.price.top() / m_pixelRatio},
        {"plotBottom", area.price.bottom() / m_pixelRatio},
        {"timestamp", qint64(bar.timestamp)},
        {"timeText", timeText(bar.timestamp)},
        {"open", bar.open},
        {"high", bar.high},
        {"low", bar.low},
        {"close", bar.close},
        {"price", bar.close},
        {"avgPrice", average},
        {"volume", qint64(bar.volume)},
        {"turnover", finiteOrZero(bar.turnover)},
        {"hasChange", base != 0},
        {"change", change},
        {"changePercent", base != 0 ? change / std::abs(base) * 100 : 0.0},
    };
    if (candles()) {
        QVariantList values;
        for (const IndicatorOutput &indicator : m_indicators)
            for (const IndicatorPlot &plot : indicator.plots)
                if (!plot.label.isEmpty())
                    values << (std::isfinite(plot.values[index]) ? QVariant(plot.values[index]) : QVariant());
        found["indicatorValues"] = values;
    }
    return found;
}

QVariantMap CandleChartItem::plotGeometry() const {
    const QRectF plot = layout().price;
    return {
        {"valid", !plot.isEmpty()},
        {"left", plot.left() / m_pixelRatio},
        {"top", plot.top() / m_pixelRatio},
        {"width", plot.width() / m_pixelRatio},
        {"height", plot.height() / m_pixelRatio},
        {"right", plot.right() / m_pixelRatio},
        {"bottom", plot.bottom() / m_pixelRatio},
    };
}

QVariantMap CandleChartItem::pointAt(qreal x, qreal y, bool magnet) const {
    const Layout area = layout();
    if (!area.hasAxis || !std::isfinite(x) || !std::isfinite(y))
        return {{"valid", false}};
    double price = area.priceAt(y * m_pixelRatio);
    if (!std::isfinite(price) || (area.log && price <= 0))
        return {{"valid", false}};
    qsizetype index = nearest(area, x * m_pixelRatio);
    if (candles() && index == m_bars.size() - 1) { // Beside the newest is room for those to come.
        const auto slot = [&](double at) { return qsizetype(std::floor((at - area.firstX) / area.step)); };
        const qsizetype beside = std::min(slot(x * m_pixelRatio), slot(area.price.right()) - 1) - (area.count - 1);
        index += std::clamp<qsizetype>(beside, 0, ahead().size());
    }
    const bool inPlot = area.price.contains(QPointF(x, y) * m_pixelRatio);
    const double pointerY = y * m_pixelRatio;
    bool snapped = false;
    if (magnet && inPlot && candles() && index < m_bars.size() && drawable(m_bars[index], area.log)) {
        const CandleBar &bar = m_bars[index];
        double nearest = MagnetReach * m_pixelRatio;
        for (double value : {bar.open, bar.high, bar.low, bar.close}) {
            const double at = area.y(value);
            if (at < area.price.top() || at > area.price.bottom() || std::abs(at - pointerY) > nearest)
                continue;
            nearest = std::abs(at - pointerY);
            price = value;
            y = at / m_pixelRatio;
            snapped = true;
        }
    }
    const qint64 timestamp = candles() ? timeAt(index) : qint64(m_points[index].timestamp);
    return {
        {"valid", true},
        {"inPlot", inPlot},
        {"timestamp", timestamp},
        {"timeText", timeText(timestamp)},
        {"price", price},
        {"snapX", center(area, index) / m_pixelRatio},
        {"y", y},
        {"snapped", snapped},
    };
}

QVariantMap CandleChartItem::mapHorizontal(double price) const {
    const Layout area = layout();
    if (!candles() || !area.hasAxis || !std::isfinite(price) || (area.log && price <= 0))
        return {{"valid", false}};
    return {{"valid", true}, {"y", std::round(area.y(price)) / m_pixelRatio}};
}

qsizetype CandleChartItem::indexAt(qint64 time) const {
    if (m_bars.isEmpty())
        return -1;
    if (time > m_bars.last().timestamp) {
        const QVector<qint64> &next = ahead();
        if (next.isEmpty() || time > next.last())
            return -1;
        return m_bars.size() - 1 + (std::upper_bound(next.cbegin(), next.cend(), time) - next.cbegin());
    }
    return std::upper_bound(m_bars.cbegin(), m_bars.cend(), time, [](qint64 t, const CandleBar &b) { return t < b.timestamp; })
        - m_bars.cbegin() - 1;
}

qint64 CandleChartItem::timeAt(qsizetype index) const {
    return index < m_bars.size() ? qint64(m_bars[index].timestamp) : ahead()[index - m_bars.size()];
}

QVariantMap CandleChartItem::mapTrend(qint64 time1, double price1, qint64 time2, double price2) const {
    if (time1 > time2) {
        std::swap(time1, time2);
        std::swap(price1, price2);
    }
    QVariantMap line = mapRange(time1, price1, time2, price2);
    if (!line["valid"].toBool() || line["bars"].toInt() == 0)
        return {{"valid", false}};
    const double x1 = line["x1"].toDouble();
    const double y1 = line["y1"].toDouble();
    const double x2 = line["x2"].toDouble();
    const double endX = std::max(x2, layout().price.right() / m_pixelRatio);
    line["endX"] = endX;
    line["endY"] = y1 + (line["y2"].toDouble() - y1) * (endX - x1) / (x2 - x1);
    return line;
}

QVariantMap CandleChartItem::mapRange(qint64 time1, double price1, qint64 time2, double price2) const {
    const Layout area = layout();
    const qsizetype index1 = indexAt(time1);
    const qsizetype index2 = indexAt(time2);
    if (!candles() || !area.hasAxis || !std::isfinite(price1) || !std::isfinite(price2)
        || (area.log && std::min(price1, price2) <= 0) || index1 < 0 || index2 < 0)
        return {{"valid", false}};
    const auto dayOf = [this](qsizetype index) { return QDateTime::fromSecsSinceEpoch(timeAt(index), m_timeZone).date(); };
    return {
        {"valid", true},
        {"x1", center(area, index1) / m_pixelRatio},
        {"y1", area.y(price1) / m_pixelRatio},
        {"x2", center(area, index2) / m_pixelRatio},
        {"y2", area.y(price2) / m_pixelRatio},
        {"timeText1", timeText(timeAt(index1))},
        {"timeText2", timeText(timeAt(index2))},
        {"bars", int(std::abs(index2 - index1))},
        {"days", int(std::abs(dayOf(index1).daysTo(dayOf(index2))))},
        {"priceDiff", price2 - price1},
        {"percent", price1 != 0 ? (price2 - price1) / std::abs(price1) * 100 : 0.0},
    };
}

QVariantMap CandleChartItem::translateDrawing(bool horizontal, qint64 time1, double price1, qint64 time2, double price2, qreal dx, qreal dy) const {
    const Layout area = layout();
    if (!candles() || !area.hasAxis || !std::isfinite(dx) || !std::isfinite(dy)
        || (area.log && (price1 <= 0 || (!horizontal && price2 <= 0))))
        return {{"valid", false}};
    const double rise = -area.span(dy * m_pixelRatio);
    // Adding to a logarithm is multiplying the price.
    const auto moved = [&](double price) { return area.log ? price * std::exp(rise) : price + rise; };
    price1 = moved(price1);
    if (!horizontal) {
        price2 = moved(price2);
        const qsizetype index1 = indexAt(time1);
        const qsizetype index2 = indexAt(time2);
        if (index1 < 0 || index2 < 0)
            return {{"valid", false}};
        const auto bars = qsizetype(std::clamp(std::round(dx * m_pixelRatio / area.step), -double(std::min(index1, index2)),
                                               double(m_bars.size() - 1 + ahead().size() - std::max(index1, index2))));
        time1 = timeAt(index1 + bars);
        time2 = timeAt(index2 + bars);
    }
    if (!std::isfinite(price1) || (!horizontal && !std::isfinite(price2)))
        return {{"valid", false}};
    return {{"valid", true}, {"time1", time1}, {"price1", price1}, {"time2", time2}, {"price2", price2}};
}

void CandleChartItem::paint(QPainter *painter) {
    ++m_paintCount;
    // Queued, because Qt Quick paints in the middle of a frame, on its render
    // thread, where a binding must not run.
    QMetaObject::invokeMethod(this, &CandleChartItem::paintCountChanged, Qt::QueuedConnection);

    if (!(width() > 0) || !(height() > 0))
        return;
    painter->fillRect(QRectF(0, 0, width(), height()), m_backgroundColor);
    const Layout area = layout();
    if (area.count == 0)
        return;
    painter->save();
    painter->scale(1 / m_pixelRatio, 1 / m_pixelRatio);
    if (candles())
        paintCandles(painter, area);
    else
        paintIntraday(painter, area);
    painter->restore();
    paintLabels(painter, area);
}

void CandleChartItem::paintCandles(QPainter *painter, const Layout &area) const {
    painter->setRenderHint(QPainter::Antialiasing, false);
    const double largest = largestVolume(m_bars, area.first, area.count);
    // Lighten dense zoomed-out volume bars so hundreds of them do not clump visually.
    const double densityFade = area.step <= 2 ? 0.55 : area.step <= 4 ? 0.75 : 1.0;
    // All of the volume first, so that no candle is ever behind any of it.
    const QColor risenVolume = faded(m_upColor, (m_hollowRises ? 44 : 64) / 255.0 * densityFade);
    const QColor fallenVolume = faded(m_downColor, (m_hollowRises ? 92 : 138) / 255.0 * densityFade);
    for (qsizetype i = area.first; m_showVolume && i < area.first + area.count; ++i)
        painter->fillRect(volumeBar(area.volume, area.barLeft(i), area.body, m_bars[i].volume, largest, area.line),
                          m_bars[i].close >= m_bars[i].open ? risenVolume : fallenVolume);

    painter->save();
    painter->setClipRect(area.price); // The user's own price axis may not reach every candle.
    // Opaque, so that it is one color over the volume too.
    if (const double last = m_bars.last().close; m_showLastPriceLine && area.hasAxis && (!area.log || last > 0)
        && last >= area.priceAt(area.price.bottom()) && last <= area.priceAt(area.price.top())) {
        const double y = std::floor(area.y(last)) + 0.5;
        QPen dashes(blended(m_mutedColor, 0.5, m_backgroundColor), area.line);
        dashes.setDashPattern({4, 4});
        dashes.setCapStyle(Qt::FlatCap);
        painter->setPen(dashes);
        painter->drawLine(QPointF(area.price.left(), y), QPointF(area.price.right(), y));
    }

    const bool hairline = area.body == 1;
    // When zoomed out to 1 px wide, hollow light rises cannot show a white interior;
    // draw them as an opaque mid-tone hairline so dense multi-year charts stay airy.
    const QColor upColor = (hairline && m_hollowRises) ? blended(m_upColor, 0.52, m_backgroundColor) : m_upColor;
    for (qsizetype i = area.first; i < area.first + area.count; ++i) {
        const CandleBar &bar = m_bars[i];
        const bool up = bar.close >= bar.open;
        const double left = area.barLeft(i);
        if (!drawable(bar, area.log))
            continue;

        const QColor color = up ? upColor : m_downColor;
        const double wick = left + (area.body - area.line) / 2;
        double top = std::round(area.y(std::max(bar.open, bar.close)));
        if (top == area.price.bottom()) // A flat one with no room below would be cut off.
            top -= area.line;
        const double bottom = std::max(top + area.line, std::round(area.y(std::min(bar.open, bar.close))));
        const double high = std::min(top, std::round(area.y(bar.high)));
        const double low = std::max(bottom, std::round(area.y(bar.low)));
        painter->fillRect(QRectF(wick, high, area.line, low - high), color);
        if (hairline)
            continue;
        const QRectF body(left, top, area.body, bottom - top);
        if (up && m_hollowRises)
            paintFrame(painter, body, area.line, color, m_backgroundColor);
        else
            painter->fillRect(body, color);
    }
    painter->restore();
    if (area.hasAxis)
        paintIndicators(painter, area);
}

// They don't count for the price axis, so the pane may cut them off.
void CandleChartItem::paintIndicators(QPainter *painter, const Layout &area) const {
    // The runs of bars that have a place, from the one before the first visible
    // one, to reach the left edge.
    const auto eachRun = [&](const auto &has, const auto &draw) {
        const qsizetype end = area.first + area.count;
        for (qsizetype from = std::max<qsizetype>(0, area.first - 1), to; from < end; from = to + 1) {
            to = from;
            while (to < end && has(to))
                ++to;
            if (to > from)
                draw(from, to);
        }
    };
    const auto has = [&](double value) { return std::isfinite(value) && (!area.log || value > 0); };
    const auto eachPlot = [&](IndicatorPlot::Kind kind, const auto &draw) {
        for (const IndicatorOutput &indicator : m_indicators)
            for (const IndicatorPlot &plot : indicator.plots)
                if (plot.kind == kind && !plot.hidden)
                    draw(plot, plot.color.isValid() ? plot.color : m_palette.value(plot.colorIndex).value<QColor>());
    };

    painter->save();
    painter->setClipRect(area.price);
    QVector<QPointF> points;
    // The bands first, so that no line is ever behind one. The lines along their
    // edges are smooth, so these needn't be, which is a lot faster.
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setPen(Qt::NoPen);
    eachPlot(IndicatorPlot::Kind::Band, [&](const IndicatorPlot &plot, const QColor &color) {
        painter->setBrush(faded(color, 0.10));
        eachRun([&](qsizetype bar) { return has(plot.values[bar]) && has(plot.values2[bar]); },
                [&](qsizetype from, qsizetype to) {
                    points.clear();
                    points.reserve(2 * (to - from));
                    for (qsizetype bar = from; bar < to; ++bar)
                        points << QPointF(center(area, bar), area.y(plot.values[bar]));
                    for (qsizetype bar = to - 1; bar >= from; --bar)
                        points << QPointF(center(area, bar), area.y(plot.values2[bar]));
                    painter->drawPolygon(points.constData(), int(points.size()));
                });
    });
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setBrush(Qt::NoBrush);
    // Only where a pixel of the layout is one of an image known to be opaque.
    const QTransform xf = painter->combinedTransform();
    auto *image = dynamic_cast<QImage *>(painter->device());
    const bool direct = m_backgroundColor.alpha() == 255 && image
        && (image->format() == QImage::Format_RGBA8888_Premultiplied || image->format() == QImage::Format_ARGB32_Premultiplied)
        && xf.type() <= QTransform::TxScale && std::abs(xf.m11() - 1.0) < 1e-6 && std::abs(xf.m22() - 1.0) < 1e-6
        && std::abs(xf.dx()) < 1e-6 && std::abs(xf.dy()) < 1e-6;
    const QRect clip = direct ? image->rect().intersected(QRect(0, 0, int(area.price.width()), int(area.price.height()))) : QRect();
    eachPlot(IndicatorPlot::Kind::Line, [&](const IndicatorPlot &plot, const QColor &color) {
        const double width = plot.width * m_pixelRatio;
        const QColor ink = faded(color, 0.85);
        const auto stroke = [&](const QVector<QPointF> &line) {
            if (direct && width >= 1.0)
                paintLineDirect(*image, clip, line, width, ink);
            else
                paintLine(painter, line);
        };
        const double top = area.price.top() - width - 2;
        const double bottom = area.price.bottom() + width + 2;
        painter->setPen(QPen(ink, width, Qt::SolidLine, Qt::FlatCap, Qt::BevelJoin));
        eachRun([&](qsizetype bar) { return has(plot.values[bar]); },
                [&](qsizetype from, qsizetype to) {
                    points.clear();
                    for (qsizetype bar = from; bar < to; ++bar) {
                        const QPointF at(center(area, bar), area.y(plot.values[bar]));
                        // Nothing of the way here shows.
                        if (!points.isEmpty() && (std::max(points.last().y(), at.y()) < top || std::min(points.last().y(), at.y()) > bottom)) {
                            stroke(points);
                            points.clear();
                        }
                        points << at;
                    }
                    stroke(points);
                });
    });
    painter->restore();
}

void CandleChartItem::paintIntraday(QPainter *painter, const Layout &area) const {
    painter->setRenderHint(QPainter::Antialiasing, false);
    const double largest = largestVolume(m_points, 0, area.count);
    const double barWidth = std::clamp(std::floor(area.step) - area.line, 1.0, std::round(5 * m_pixelRatio));
    for (qsizetype i = 0; m_showVolume && i < area.count; ++i)
        painter->fillRect(volumeBar(area.volume, std::round(center(area, i) - barWidth / 2), barWidth, m_points[i].volume,
                                    largest, area.line),
                          faded(m_upColor, (m_hollowRises ? 58 : 68) / 255.0));

    if (m_prevClose > 0) {
        const double y = std::floor(area.y(m_prevClose)) + area.line / 2.0;
        QPen dashes(faded(m_mutedColor, 0.7), area.line);
        dashes.setDashPattern({4, 4});
        dashes.setCapStyle(Qt::FlatCap);
        painter->setPen(dashes);
        painter->drawLine(QPointF(area.price.left(), y), QPointF(area.price.right(), y));
    }

    QVector<QPointF> points;
    points.reserve(area.count + 2);
    for (qsizetype i = 0; i < area.count; ++i)
        points << QPointF(center(area, i), area.y(m_points[i].price));

    if (area.count == 1) {
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(m_foregroundColor);
        painter->drawEllipse(points.first(), 2 * m_pixelRatio, 2 * m_pixelRatio);
        return;
    }

    // Its upper edge is under the line, which is smooth.
    points << QPointF(points.last().x(), area.price.bottom()) << QPointF(points.first().x(), area.price.bottom());
    QLinearGradient shade(area.price.topLeft(), area.price.bottomLeft());
    shade.setColorAt(0, faded(m_foregroundColor, 0.1));
    shade.setColorAt(1, faded(m_foregroundColor, 0));
    painter->setPen(Qt::NoPen);
    painter->setBrush(shade);
    painter->drawPolygon(points.constData(), int(points.size()));
    points.resize(area.count);

    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(faded(m_accentColor, 0.75), m_pixelRatio, Qt::SolidLine, Qt::FlatCap, Qt::BevelJoin));
    QVector<QPointF> average;
    average.reserve(area.count);
    for (qsizetype i = 0; i < area.count; ++i) {
        if (hasAverage(m_points[i])) {
            average << QPointF(points[i].x(), area.y(m_points[i].avgPrice));
            continue;
        }
        paintLine(painter, average);
        average.clear();
    }
    paintLine(painter, average);
    // Round, as this one is thick enough for a bevel to visibly cut its peaks.
    painter->setPen(QPen(m_foregroundColor, 1.5 * m_pixelRatio, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    paintLine(painter, points);
}

void CandleChartItem::paintLabels(QPainter *painter, const Layout &area) const {
    const QFont font = labelFont();
    painter->setFont(font);
    const QFontMetricsF metrics(font);
    const double labelHeight = std::ceil(metrics.height()) + 4;
    const double plotRight = area.price.right() / m_pixelRatio;
    const double plotBottom = area.price.bottom() / m_pixelRatio;
    const double left = plotRight + 4;
    const double labelWidth = width() - left - 2;

    const double last = candles() ? m_bars.last().close : m_points.last().price;
    const double atLast = area.log && last <= 0 ? plotBottom : area.y(last) / m_pixelRatio;
    const double lastY = std::clamp(atLast, labelHeight / 2, std::max(labelHeight / 2, plotBottom - labelHeight / 2));

    if (hasPercentAxis()) {
        paintPercentLabels(painter, lastY, labelHeight);
    } else {
        // Five prices down the whole pane. Those
        // crowding the last price, or that round to the one before, are left out.
        const double clearance = std::max(16.0, labelHeight + 4);
        // The room below a cheap share's prices may reach under zero, which has none.
        const auto shown = std::span(m_bars).subspan(size_t(candles() ? area.first : 0), size_t(candles() ? area.count : 0));
        const bool positive = candles() ? std::all_of(shown.begin(), shown.end(), [](const CandleBar &bar) { return bar.low > 0; })
                                        : area.low + roomBelow() * (area.high - area.low) > 0;
        painter->setPen(m_mutedColor);
        QString previous;
        double previousY = -labelHeight;
        for (double at : {0.1, 0.3, 0.5, 0.7, 0.9}) {
            const double y = at * plotBottom;
            const double price = area.priceAt(at * area.price.bottom());
            const QString text = QLocale().toString(price, 'f', m_priceDecimals);
            if (!area.hasAxis || (positive && !area.log && price <= 0) || text == previous || std::abs(y - lastY) < clearance || y - previousY < labelHeight)
                continue;
            painter->drawText(QRectF(left, y - labelHeight / 2, labelWidth, labelHeight), Qt::AlignCenter, text);
            previous = text;
            previousY = y;
        }
    }

    const double volumeBottom = area.volume.bottom() / m_pixelRatio;
    QFont bold = font;
    bold.setBold(true);
    painter->setPen(m_mutedColor);
    for (const TimeTick &tick : timeTicks()) {
        painter->setFont(tick.major ? bold : font);
        painter->drawText(QRectF(tick.left, volumeBottom, tick.width + 1, height() - volumeBottom), Qt::AlignCenter, tick.text);
    }
    painter->setFont(font);

    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(m_accentColor);
    QRectF capsule(left, std::round(lastY - labelHeight / 2), labelWidth, labelHeight);
    const QString price = QLocale().toString(last, 'f', m_priceDecimals);
    if (hasPercentAxis()) { // The change is what stands out, and the price only has an outline.
        const QRectF change(2, capsule.top(), area.price.left() / m_pixelRatio - 6, labelHeight);
        painter->drawRoundedRect(change, m_cornerRadius, m_cornerRadius);
        painter->setPen(m_accentForegroundColor);
        painter->drawText(change, Qt::AlignCenter, percentText((last / m_prevClose - 1) * 100));
        painter->setPen(m_mutedColor);
        painter->setBrush(m_backgroundColor);
        painter->drawRoundedRect(capsule.adjusted(0.5, 0.5, -0.5, -0.5), m_cornerRadius, m_cornerRadius);
        painter->setPen(m_foregroundColor);
        painter->drawText(capsule, Qt::AlignCenter, price);
        return;
    }
    painter->drawRoundedRect(capsule, m_cornerRadius, m_cornerRadius);
    painter->setPen(m_accentForegroundColor);
    painter->drawText(capsule, Qt::AlignCenter, price);
}

QVector<CandleChartItem::ChangeTick> CandleChartItem::changeTicks() const {
    const Layout area = layout();
    if (!hasPercentAxis() || !area.hasAxis)
        return {};
    const double labelHeight = std::ceil(QFontMetricsF(labelFont()).height()) + 4;
    const double bottom = area.price.bottom() / m_pixelRatio;
    const double percentHigh = (area.high / m_prevClose - 1) * 100;
    const double percentLow = (area.low / m_prevClose - 1) * 100;
    // The smallest of 1, 2 and 5 times a power of ten that leaves room between them.
    const double least = std::max((percentHigh - percentLow) / bottom * std::max(44.0, labelHeight * 2), 0.01);
    const double power = std::pow(10, std::floor(std::log10(least) + 1e-9));
    double step = 10 * power;
    for (double each : {5.0, 2.0, 1.0})
        if (each * power >= least * (1 - 1e-9))
            step = each * power;

    QVector<ChangeTick> ticks;
    for (double i = std::ceil(percentLow / step); i * step <= percentHigh; ++i) {
        const double percent = i == 0 ? 0 : i * step; // Not a negative zero.
        const double price = m_prevClose * (1 + percent / 100);
        const double y = area.y(price) / m_pixelRatio;
        if (price > 0 && y >= labelHeight / 2 && y <= bottom - labelHeight / 2)
            ticks << ChangeTick{percent, price, y};
    }
    return ticks;
}

// The changes on the left, and what they are in price on the right.
void CandleChartItem::paintPercentLabels(QPainter *painter, double lastY, double labelHeight) const {
    const QVariantMap plot = plotGeometry();
    const double changeWidth = plot["left"].toDouble() - 6;
    const double priceLeft = plot["right"].toDouble() + 4;
    QString previous;
    for (const ChangeTick &tick : changeTicks()) {
        if (std::abs(tick.y - lastY) < labelHeight)
            continue;
        const double top = tick.y - labelHeight / 2;
        painter->setPen(tick.percent == 0 ? m_foregroundColor : m_mutedColor);
        painter->drawText(QRectF(2, top, changeWidth, labelHeight), Qt::AlignCenter, percentText(tick.percent));
        const QString text = QLocale().toString(tick.price, 'f', m_priceDecimals);
        if (text == previous) // Of a cheap share several may round to the same.
            continue;
        painter->setPen(m_mutedColor);
        painter->drawText(QRectF(priceLeft, top, width() - priceLeft - 2, labelHeight), Qt::AlignCenter, text);
        previous = text;
    }
}
