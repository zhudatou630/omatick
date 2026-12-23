#include "candlechartitem.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <limits>
#include <span>

#include "candleseries.h"
#include "symbolresolver.h"

using omatick::CandleBar;
using omatick::ChartPeriod;
using omatick::IntradayPoint;

namespace {

constexpr double MinimumStep = 3;
constexpr double MaximumStep = 32;
constexpr double DefaultStep = 8;
constexpr double PaneGap = 6;
constexpr double MinimumPane = 8;
// Older candles are asked for while this many are still to the left.
constexpr qsizetype OlderMargin = 20;

QColor faded(QColor color, double alpha) {
    color.setAlphaF(float(color.alphaF() * alpha));
    return color;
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

} // namespace

void CandleChartItem::setBackend(Backend *backend) {
    if (m_backend == backend)
        return;
    if (m_backend)
        disconnect(m_backend, nullptr, this, nullptr);
    m_backend = backend;
    emit backendChanged();
    if (!backend)
        return;
    connect(backend, &Backend::selectedSymbolChanged, this, &CandleChartItem::readSecurity);
    connect(backend, &Backend::selectedQuoteChanged, this, &CandleChartItem::readSecurity);
    connect(backend, &Backend::chartPeriodChanged, this, &CandleChartItem::readSecurity);
    connect(backend, &Backend::chartDataChanged, this, &CandleChartItem::readData);
    readSecurity();
    readData();
}

void CandleChartItem::readSecurity() {
    setPeriod(m_backend->chartPeriod());
    setPrevClose(m_backend->selectedPrevClose());
    setIsIndex(m_backend->selectedIsIndex());
    setPriceDecimals(m_backend->selectedPriceDecimals());
    setTimeZoneId(QString::fromLatin1(SymbolResolver::timeZoneId(m_backend->selectedSymbol())));
}

// Everything here sees the merged bars; the backend keeps the server's own.
void CandleChartItem::readData() {
    const QString shown = m_backend->selectedSymbol() + ":" + QString::number(m_backend->chartPeriod());
    if (shown != m_shown) {
        m_shown = shown;
        m_bars.clear();
        m_rightOffset = 0;
    }
    setCandles(candles::mergeClosingAuction(m_backend->currentCandles(), SymbolResolver::market(m_backend->selectedSymbol()),
                                            ChartPeriod(m_backend->chartPeriod())));
    setIntradayPoints(m_backend->currentIntraday());
    viewChanged();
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
    emit dataChanged();
    if (candles())
        update();
}

void CandleChartItem::zoomAt(qreal x, qreal steps) {
    const Layout area = layout();
    if (!candles() || area.count == 0 || !std::isfinite(x) || !std::isfinite(steps))
        return;
    const double fromRight = area.price.right() - std::clamp(x * m_pixelRatio, 0.0, area.price.right());
    m_barStep = std::clamp(m_barStep * std::pow(1.15, steps), MinimumStep, MaximumStep);
    // The rounded steps are what is on screen, so the anchor goes by them.
    m_rightOffset = std::clamp(m_rightOffset, 0.0, double(m_bars.size()));
    m_rightOffset += fromRight / area.step - fromRight / layout().step;
    viewChanged();
}

void CandleChartItem::pan(qreal dx) {
    const Layout area = layout();
    if (!candles() || area.count == 0 || !std::isfinite(dx))
        return;
    m_rightOffset += dx * m_pixelRatio / area.step;
    viewChanged();
}

void CandleChartItem::resetView() {
    m_barStep = DefaultStep;
    m_rightOffset = 0;
    viewChanged();
}

// Keeps the view on the candles there are, and asks for more near their start.
void CandleChartItem::viewChanged() {
    const Layout area = layout();
    if (candles() && area.count > 0) {
        const auto fit = qsizetype(area.price.width() / area.step);
        m_rightOffset = std::clamp(m_rightOffset, 0.0, double(std::max<qsizetype>(0, m_bars.size() - fit)));
        if (m_backend && area.first < OlderMargin)
            m_backend->loadOlderCandles();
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
    emit dataChanged();
    if (!candles())
        update();
}

void CandleChartItem::setPeriod(int period) {
    if (period < int(ChartPeriod::Intraday) || period > int(ChartPeriod::Month) || period == int(m_period))
        return;
    assign(m_period, ChartPeriod(period), &CandleChartItem::periodChanged);
    emit dataChanged();
}

void CandleChartItem::setLogScale(bool log) {
    if (log == m_logScale)
        return;
    assign(m_logScale, log, &CandleChartItem::logScaleChanged);
    emit dataChanged();
}

void CandleChartItem::setTimeZoneId(const QString &id) {
    const QTimeZone zone(id.toUtf8());
    m_timeZone = zone.isValid() ? zone : QTimeZone::utc();
    assign(m_timeZoneId, id, &CandleChartItem::timeZoneIdChanged);
}

// Longbridge's average for an index is in another unit than its price, so it is
// neither drawn, scaled to, nor reported.
bool CandleChartItem::hasAverage(const IntradayPoint &point) const {
    return !m_isIndex && std::isfinite(point.avgPrice) && point.avgPrice > 0;
}

CandleChartItem::Layout CandleChartItem::layout() const {
    Layout result;
    // The margins fit the default 11 px labels and grow with larger ones.
    const double textScale = std::max(1.0, m_labelPixelSize / 11.0) * m_pixelRatio;
    const double plotWidth = std::floor(width() * m_pixelRatio + 0.001) - std::round(68 * textScale);
    const double gap = std::round(PaneGap * m_pixelRatio);
    const double plotHeight = std::floor(height() * m_pixelRatio + 0.001) - std::round(20 * textScale) - gap;
    const double priceHeight = std::round(plotHeight * 0.81);
    if (!(plotWidth >= MinimumPane) || !(plotHeight - priceHeight >= 1))
        return result;
    result.price = QRectF(0, 0, plotWidth, priceHeight);
    result.volume = QRectF(0, priceHeight + gap, plotWidth, plotHeight - priceHeight);
    result.line = std::max(1, qRound(m_pixelRatio));

    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    auto include = [&](double value) {
        low = std::min(low, value);
        high = std::max(high, value);
    };

    if (candles()) {
        const int step = std::max(2, qRound(m_barStep * m_pixelRatio));
        // As odd or even as the wick, or that couldn't be in the middle.
        int body = std::max(result.line, qRound(step * 0.64));
        if ((body - result.line) % 2 != 0)
            body += body + 1 < step ? 1 : -1;
        const qsizetype fit = qsizetype(plotWidth) / step;
        const qsizetype offset = std::clamp<qsizetype>(rightOffset(), 0, std::max<qsizetype>(0, m_bars.size() - fit));
        result.step = step;
        result.body = body;
        result.log = m_logScale;
        result.count = std::min(m_bars.size() - offset, fit);
        result.first = m_bars.size() - offset - result.count;
        result.firstX = plotWidth - double(result.count) * step;
        for (const CandleBar &bar : std::span(m_bars).subspan(size_t(result.first), size_t(result.count)))
            if (drawable(bar, result.log))
                for (double value : {bar.open, bar.high, bar.low, bar.close})
                    include(result.log ? std::log(value) : value);
    } else {
        // shortcut: the points fill the width, so a running session doesn't show
        // how much of it is left; needs the trading hours of each market.
        result.count = m_points.size();
        result.step = plotWidth / double(std::max(result.count, qsizetype(1)));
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
    const double padding = high > low ? (high - low) * 0.05 : result.log ? 0.01 : std::max(std::abs(high) * 0.01, 0.01);
    result.low = low - padding;
    result.high = high + padding;
    return result;
}

double CandleChartItem::center(const Layout &area, qsizetype index) const {
    return candles() ? area.barLeft(index) + area.body / 2.0 : area.firstX + (double(index - area.first) + 0.5) * area.step;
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

QVariantMap CandleChartItem::inspectAt(qreal x) const {
    const Layout area = layout();
    if (area.count == 0 || !std::isfinite(x))
        return {{"valid", false}};

    const double offset = std::clamp(std::floor((x * m_pixelRatio - area.firstX) / area.step), 0.0, double(area.count - 1));
    const qsizetype index = area.first + qsizetype(offset);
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

    return {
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
    // The dark falling color needs more of itself to show as volume.
    const QColor fallenVolume = faded(m_downColor, m_hollowRises ? 0.5 : 0.85);
    const QColor risenVolume = m_hollowRises ? m_upColor : faded(m_upColor, 0.45);
    for (qsizetype i = area.first; i < area.first + area.count; ++i) {
        const CandleBar &bar = m_bars[i];
        const bool up = bar.close >= bar.open;
        const bool hollow = up && m_hollowRises;
        const double left = area.barLeft(i);
        const QRectF volume = volumeBar(area.volume, left, area.body, bar.volume, largest, area.line);
        if (hollow)
            paintFrame(painter, volume, area.line, risenVolume, m_backgroundColor);
        else
            painter->fillRect(volume, up ? risenVolume : fallenVolume);
        if (!drawable(bar, area.log))
            continue;

        const QColor color = up ? m_upColor : m_downColor;
        const double wick = left + (area.body - area.line) / 2;
        const double top = std::round(area.y(std::max(bar.open, bar.close)));
        const double bottom = std::max(top + area.line, std::round(area.y(std::min(bar.open, bar.close))));
        const double high = std::min(top, std::round(area.y(bar.high)));
        const double low = std::max(bottom, std::round(area.y(bar.low)));
        painter->fillRect(QRectF(wick, high, area.line, low - high), color);
        const QRectF body(left, top, area.body, bottom - top);
        if (hollow)
            paintFrame(painter, body, area.line, color, m_backgroundColor);
        else
            painter->fillRect(body, color);
    }
}

void CandleChartItem::paintIntraday(QPainter *painter, const Layout &area) const {
    painter->setRenderHint(QPainter::Antialiasing, false);
    const double largest = largestVolume(m_points, 0, area.count);
    const double barWidth = std::clamp(std::floor(area.step) - area.line, 1.0, std::round(5 * m_pixelRatio));
    for (qsizetype i = 0; i < area.count; ++i)
        painter->fillRect(volumeBar(area.volume, std::round(center(area, i) - barWidth / 2), barWidth, m_points[i].volume,
                                    largest, area.line),
                          faded(m_foregroundColor, 0.3));

    if (m_prevClose > 0) {
        const double y = std::floor(area.y(m_prevClose)) + area.line / 2.0;
        QPen dashes(faded(m_mutedColor, 0.7), area.line);
        dashes.setDashPattern({4, 4});
        dashes.setCapStyle(Qt::FlatCap);
        painter->setPen(dashes);
        painter->drawLine(QPointF(area.price.left(), y), QPointF(area.price.right(), y));
    }

    painter->setRenderHint(QPainter::Antialiasing, true);
    QPainterPath line;
    QPainterPath average;
    bool joined = false;
    for (qsizetype i = 0; i < area.count; ++i) {
        const QPointF at(center(area, i), area.y(m_points[i].price));
        if (i == 0)
            line.moveTo(at);
        else
            line.lineTo(at);
        if (!hasAverage(m_points[i])) {
            joined = false;
            continue;
        }
        const QPointF averageAt(center(area, i), area.y(m_points[i].avgPrice));
        if (joined)
            average.lineTo(averageAt);
        else
            average.moveTo(averageAt);
        joined = true;
    }

    if (area.count == 1) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(m_foregroundColor);
        painter->drawEllipse(line.currentPosition(), 2 * m_pixelRatio, 2 * m_pixelRatio);
        return;
    }

    QPainterPath under = line;
    under.lineTo(center(area, area.count - 1), area.price.bottom());
    under.lineTo(center(area, 0), area.price.bottom());
    under.closeSubpath();
    QLinearGradient shade(area.price.topLeft(), area.price.bottomLeft());
    shade.setColorAt(0, faded(m_foregroundColor, 0.1));
    shade.setColorAt(1, faded(m_foregroundColor, 0));
    painter->fillPath(under, shade);

    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(faded(m_accentColor, 0.75), m_pixelRatio));
    painter->drawPath(average);
    painter->setPen(QPen(m_foregroundColor, 1.5 * m_pixelRatio, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawPath(line);
}

void CandleChartItem::paintLabels(QPainter *painter, const Layout &area) const {
    QFont font = painter->font();
    if (!m_fontFamily.isEmpty())
        font.setFamily(m_fontFamily);
    font.setPixelSize(m_labelPixelSize);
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

    // Five prices, the middle one being prevClose on the intraday chart. Those
    // crowding the last price, or that round to the one before, are left out.
    const double clearance = std::max(16.0, labelHeight + 4);
    painter->setPen(m_mutedColor);
    QString previous;
    double previousY = -labelHeight;
    for (double at : {0.1, 0.3, 0.5, 0.7, 0.9}) {
        const double y = at * plotBottom;
        const QString text = QLocale().toString(area.priceAt(at * area.price.bottom()), 'f', m_priceDecimals);
        if (text == previous || std::abs(y - lastY) < clearance || y - previousY < labelHeight)
            continue;
        painter->drawText(QRectF(left, y - labelHeight / 2, labelWidth, labelHeight), Qt::AlignCenter, text);
        previous = text;
        previousY = y;
    }

    double free = 0;
    const double volumeBottom = area.volume.bottom() / m_pixelRatio;
    for (int tick = 0; tick < 5; ++tick) {
        const qsizetype index = area.first + std::min(area.count * tick / 4, area.count - 1);
        const QString text = timeText(candles() ? m_bars[index].timestamp : m_points[index].timestamp);
        const double textWidth = std::ceil(metrics.horizontalAdvance(text));
        const double x = std::clamp(center(area, index) / m_pixelRatio - textWidth / 2, 0.0, std::max(0.0, plotRight - textWidth));
        if (x < free || textWidth > plotRight)
            continue;
        painter->drawText(QRectF(x, volumeBottom, textWidth + 1, height() - volumeBottom),
                          Qt::AlignCenter, text);
        free = x + textWidth + 16;
    }

    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(m_accentColor);
    const QRectF capsule(left, std::round(lastY - labelHeight / 2), labelWidth, labelHeight);
    painter->drawRoundedRect(capsule, m_cornerRadius, m_cornerRadius);
    painter->setPen(m_accentForegroundColor);
    painter->drawText(capsule, Qt::AlignCenter, QLocale().toString(last, 'f', m_priceDecimals));
}
