#include "candlechartitem.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <limits>
#include <span>

#include "symbolresolver.h"

using omatick::CandleBar;
using omatick::ChartMode;
using omatick::IntradayPoint;

namespace {

constexpr double CandleStep = 8;
constexpr double CandleWidth = 5;
constexpr double PaneGap = 6;
constexpr double MinimumPane = 8;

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

void paintVolume(QPainter *painter, const QRectF &pane, double left, double width, std::int64_t volume,
                 double largest, const QColor &color) {
    if (volume <= 0)
        return;
    const double height = std::max(1.0, std::round(double(volume) / largest * pane.height()));
    painter->fillRect(QRectF(left, pane.bottom() - height, width, height), color);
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
    connect(backend, &Backend::chartModeChanged, this, &CandleChartItem::readSecurity);
    connect(backend, &Backend::chartDataChanged, this, &CandleChartItem::readData);
    readSecurity();
    readData();
}

void CandleChartItem::readSecurity() {
    setChartMode(m_backend->chartMode());
    setPrevClose(m_backend->selectedPrevClose());
    setIsIndex(m_backend->selectedIsIndex());
    setPriceDecimals(m_backend->selectedPriceDecimals());
    setTimeZoneId(QString::fromLatin1(SymbolResolver::timeZoneId(m_backend->selectedSymbol())));
}

// The vectors are shared with the backend, not copied.
void CandleChartItem::readData() {
    setDailyCandles(m_backend->currentCandles());
    setIntradayPoints(m_backend->currentIntraday());
}

void CandleChartItem::setDailyCandles(const QVector<CandleBar> &bars) {
    m_bars = bars;
    m_bars.removeIf([](const CandleBar &bar) {
        return !std::isfinite(bar.open) || !std::isfinite(bar.high) || !std::isfinite(bar.low)
            || !std::isfinite(bar.close);
    });
    emit dataChanged();
    if (daily())
        update();
}

void CandleChartItem::setIntradayPoints(const QVector<IntradayPoint> &points) {
    m_points = points;
    m_points.removeIf([](const IntradayPoint &point) { return !std::isfinite(point.price) || point.price <= 0; });
    emit dataChanged();
    if (!daily())
        update();
}

void CandleChartItem::setChartMode(int mode) {
    if (mode != int(m_chartMode) && (mode == int(ChartMode::Intraday) || mode == int(ChartMode::Daily))) {
        assign(m_chartMode, ChartMode(mode), &CandleChartItem::chartModeChanged);
        emit dataChanged();
    }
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
    const double textScale = std::max(1.0, m_labelPixelSize / 11.0);
    const double plotWidth = std::floor(width() - 68 * textScale);
    const double plotHeight = std::floor(height() - 20 * textScale) - PaneGap;
    const double priceHeight = std::round(plotHeight * 0.81);
    if (!(plotWidth >= MinimumPane) || !(plotHeight - priceHeight >= 1))
        return result;
    result.price = QRectF(0, 0, plotWidth, priceHeight);
    result.volume = QRectF(0, priceHeight + PaneGap, plotWidth, plotHeight - priceHeight);

    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    auto include = [&](double value) {
        low = std::min(low, value);
        high = std::max(high, value);
    };

    if (daily()) {
        result.count = std::min(m_bars.size(), qsizetype(plotWidth / CandleStep));
        result.first = m_bars.size() - result.count;
        result.step = CandleStep;
        // Half a pixel in, so the one pixel wick covers a whole pixel.
        result.firstX = plotWidth - double(result.count) * CandleStep + 3.5;
        for (const CandleBar &bar : std::span(m_bars).last(size_t(result.count)))
            for (double value : {bar.open, bar.high, bar.low, bar.close})
                include(value);
    } else {
        // shortcut: the points fill the width, so a running session doesn't show
        // how much of it is left; needs the trading hours of each market.
        result.count = m_points.size();
        result.step = plotWidth / double(std::max(result.count, qsizetype(1)));
        result.firstX = result.step / 2;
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
    if (result.count == 0)
        return result;

    // A flat day still needs a range to divide by.
    const double padding = high > low ? (high - low) * 0.05 : std::max(std::abs(high) * 0.01, 0.01);
    result.low = low - padding;
    result.high = high + padding;
    return result;
}

QString CandleChartItem::timeText(qint64 timestamp) const {
    return QDateTime::fromSecsSinceEpoch(timestamp, m_timeZone).toString(daily() ? "yyyy-MM-dd" : "HH:mm");
}

QVariantMap CandleChartItem::inspectAt(qreal x) const {
    const Layout area = layout();
    if (area.count == 0 || !std::isfinite(x))
        return {{"valid", false}};

    const double offset = std::clamp(std::round((x - area.firstX) / area.step), 0.0, double(area.count - 1));
    const qsizetype index = area.first + qsizetype(offset);
    CandleBar bar;
    double average = 0;
    double base = 0;
    if (daily()) {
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
        {"snapX", area.x(index)},
        {"snapY", area.y(bar.close)},
        {"plotLeft", area.price.left()},
        {"plotRight", area.price.right()},
        {"plotTop", area.price.top()},
        {"plotBottom", area.price.bottom()},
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
    if (daily())
        paintDaily(painter, area);
    else
        paintIntraday(painter, area);
    paintLabels(painter, area);
}

void CandleChartItem::paintDaily(QPainter *painter, const Layout &area) const {
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setBrush(Qt::NoBrush);
    const double largest = largestVolume(m_bars, area.first, area.count);
    for (qsizetype i = area.first; i < area.first + area.count; ++i) {
        const CandleBar &bar = m_bars[i];
        const bool up = bar.close >= bar.open;
        // Fading the foreground, unlike a theme's muted color, is sure to read
        // on both light and dark backgrounds.
        const QColor color = faded(m_foregroundColor, up ? 1.0 : 0.58);
        const double wick = area.x(i) - 0.5;
        const double left = wick - (CandleWidth - 1) / 2;
        const double top = std::round(area.y(std::max(bar.open, bar.close)));
        const double bottom = std::max(top + 1, std::round(area.y(std::min(bar.open, bar.close))));
        const double high = std::min(top, std::round(area.y(bar.high)));
        const double low = std::max(bottom, std::round(area.y(bar.low)));

        // The wick stops at the body, which may be hollow or translucent.
        painter->fillRect(QRectF(wick, high, 1, top - high), color);
        painter->fillRect(QRectF(wick, bottom, 1, low - bottom), color);
        if (up && bottom - top >= 3) {
            painter->setPen(QPen(color, 1, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
            painter->drawRect(QRectF(left + 0.5, top + 0.5, CandleWidth - 1, bottom - top - 1));
        } else {
            painter->fillRect(QRectF(left, top, CandleWidth, bottom - top), color);
        }
        paintVolume(painter, area.volume, left, CandleWidth, bar.volume, largest, faded(color, 0.4));
    }
}

void CandleChartItem::paintIntraday(QPainter *painter, const Layout &area) const {
    painter->setRenderHint(QPainter::Antialiasing, false);
    const double largest = largestVolume(m_points, 0, area.count);
    const double barWidth = std::clamp(std::floor(area.step) - 1, 1.0, CandleWidth);
    for (qsizetype i = 0; i < area.count; ++i) {
        paintVolume(painter, area.volume, std::round(area.x(i) - barWidth / 2), barWidth, m_points[i].volume, largest,
                    faded(m_foregroundColor, 0.3));
    }

    if (m_prevClose > 0) {
        const double y = std::floor(area.y(m_prevClose)) + 0.5;
        QPen dashes(faded(m_mutedColor, 0.7), 1);
        dashes.setDashPattern({4, 4});
        painter->setPen(dashes);
        painter->drawLine(QPointF(area.price.left(), y), QPointF(area.price.right(), y));
    }

    painter->setRenderHint(QPainter::Antialiasing, true);
    QPainterPath line;
    QPainterPath average;
    bool joined = false;
    for (qsizetype i = 0; i < area.count; ++i) {
        const QPointF at(area.x(i), area.y(m_points[i].price));
        if (i == 0)
            line.moveTo(at);
        else
            line.lineTo(at);
        if (!hasAverage(m_points[i])) {
            joined = false;
            continue;
        }
        const QPointF averageAt(area.x(i), area.y(m_points[i].avgPrice));
        if (joined)
            average.lineTo(averageAt);
        else
            average.moveTo(averageAt);
        joined = true;
    }

    if (area.count == 1) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(m_foregroundColor);
        painter->drawEllipse(line.currentPosition(), 2, 2);
        return;
    }

    QPainterPath under = line;
    under.lineTo(area.x(area.count - 1), area.price.bottom());
    under.lineTo(area.x(0), area.price.bottom());
    under.closeSubpath();
    QLinearGradient shade(area.price.topLeft(), area.price.bottomLeft());
    shade.setColorAt(0, faded(m_foregroundColor, 0.1));
    shade.setColorAt(1, faded(m_foregroundColor, 0));
    painter->fillPath(under, shade);

    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(faded(m_accentColor, 0.75), 1));
    painter->drawPath(average);
    painter->setPen(QPen(m_foregroundColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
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
    const double left = area.price.right() + 4;
    const double labelWidth = width() - left - 2;

    const double last = daily() ? m_bars.last().close : m_points.last().price;
    const double lastY = std::clamp(area.y(last), labelHeight / 2, std::max(labelHeight / 2, area.price.bottom() - labelHeight / 2));

    // Five prices, the middle one being prevClose on the intraday chart. Those
    // crowding the last price, or that round to the one before, are left out.
    const double clearance = std::max(16.0, labelHeight + 4);
    painter->setPen(m_mutedColor);
    QString previous;
    double previousY = -labelHeight;
    for (double at : {0.1, 0.3, 0.5, 0.7, 0.9}) {
        const double y = area.price.top() + at * area.price.height();
        const QString text = QLocale().toString(area.high - at * (area.high - area.low), 'f', m_priceDecimals);
        if (text == previous || std::abs(y - lastY) < clearance || y - previousY < labelHeight)
            continue;
        painter->drawText(QRectF(left, y - labelHeight / 2, labelWidth, labelHeight), Qt::AlignCenter, text);
        previous = text;
        previousY = y;
    }

    double free = area.price.left();
    for (int tick = 0; tick < 5; ++tick) {
        const qsizetype index = area.first + std::min(area.count * tick / 4, area.count - 1);
        const QString text = timeText(daily() ? m_bars[index].timestamp : m_points[index].timestamp);
        const double textWidth = std::ceil(metrics.horizontalAdvance(text));
        const double x = std::clamp(area.x(index) - textWidth / 2, 0.0, std::max(0.0, area.price.right() - textWidth));
        if (x < free || textWidth > area.price.width())
            continue;
        painter->drawText(QRectF(x, area.volume.bottom(), textWidth + 1, height() - area.volume.bottom()),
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
