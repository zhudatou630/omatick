#pragma once

#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QTimeZone>
#include <QVariantMap>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <tuple>

#include "chartcontroller.h"
#include "markettypes.h"

// The intraday line or the candles of one security, with volume below. The
// intraday chart is about the change since the previous close: that has the left
// axis, and the prices of the same places are on the right. It
// draws no crosshair: QML asks inspectAt() what is under the pointer and draws
// the lines and the readout itself, so moving the pointer never repaints the
// chart.
//
// Candles are laid out in whole device pixels, so on a fractionally scaled
// screen they are all equally wide and sharp. That takes an item whose position
// and size are whole device pixels too, which is up to QML and pixelRatio.
class CandleChartItem : public QQuickPaintedItem {
    Q_OBJECT
    // When set, it supplies the data and every property about the security; the
    // colors and the font stay QML's.
    Q_PROPERTY(ChartController *controller READ controller WRITE setController NOTIFY controllerChanged)
    Q_PROPERTY(bool empty READ empty NOTIFY dataChanged)
    // An omatick::ChartPeriod.
    Q_PROPERTY(int period READ period WRITE setPeriod NOTIFY periodChanged)
    // A logarithmic price axis, for candles only.
    Q_PROPERTY(bool logScale READ logScale WRITE setLogScale NOTIFY logScaleChanged)
    // Device pixels in one of QML's. The window's own: on Wayland the screen
    // reports a whole number for a fractional scale.
    Q_PROPERTY(qreal pixelRatio READ pixelRatio NOTIFY pixelRatioChanged)
    Q_PROPERTY(double prevClose READ prevClose WRITE setPrevClose NOTIFY prevCloseChanged)
    Q_PROPERTY(bool isIndex READ isIndex WRITE setIsIndex NOTIFY isIndexChanged)
    Q_PROPERTY(QString timeZoneId READ timeZoneId WRITE setTimeZoneId NOTIFY timeZoneIdChanged)
    Q_PROPERTY(int priceDecimals READ priceDecimals WRITE setPriceDecimals NOTIFY priceDecimalsChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY backgroundColorChanged)
    Q_PROPERTY(QColor foregroundColor READ foregroundColor WRITE setForegroundColor NOTIFY foregroundColorChanged)
    Q_PROPERTY(QColor mutedColor READ mutedColor WRITE setMutedColor NOTIFY mutedColorChanged)
    Q_PROPERTY(QColor upColor READ upColor WRITE setUpColor NOTIFY upColorChanged)
    Q_PROPERTY(QColor downColor READ downColor WRITE setDownColor NOTIFY downColorChanged)
    // Without the volume the prices take its room.
    Q_PROPERTY(bool showVolume READ showVolume WRITE setShowVolume NOTIFY showVolumeChanged)
    // The room beside the newest candle, in percent of the width at any zoom, and
    // that above and below the prices, each in percent of the height. The volume
    // has some more below.
    Q_PROPERTY(int rightMargin READ rightMargin WRITE setRightMargin NOTIFY rightMarginChanged)
    Q_PROPERTY(int verticalMargin READ verticalMargin WRITE setVerticalMargin NOTIFY verticalMarginChanged)
    // Only the line across the candles; its price stays on the axis.
    Q_PROPERTY(bool showLastPriceLine READ showLastPriceLine WRITE setShowLastPriceLine NOTIFY showLastPriceLineChanged)
    // Outlines a rising candle instead of filling it.
    Q_PROPERTY(bool hollowRises READ hollowRises WRITE setHollowRises NOTIFY hollowRisesChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY accentColorChanged)
    // What reads on the accent, under the last price.
    Q_PROPERTY(QColor accentForegroundColor READ accentForegroundColor WRITE setAccentForegroundColor NOTIFY accentForegroundColorChanged)
    Q_PROPERTY(int cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY cornerRadiusChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontFamilyChanged)
    Q_PROPERTY(int labelPixelSize READ labelPixelSize WRITE setLabelPixelSize NOTIFY labelPixelSizeChanged)
    // The colors indicators name by number. New ones only repaint; no script
    // runs. Final, as it takes the place of an Item's own palette.
    Q_PROPERTY(QVariantList palette READ palette WRITE setPalette NOTIFY paletteChanged FINAL)
    // What the indicators draw, but not its values, which are inspectAt()'s: a
    // list of {id, name, error, series: [{label, colorIndex, color, hidden}]}. A color
    // that is undefined is the palette's. Neither new prices nor moving the view
    // change it.
    Q_PROPERTY(QVariantList indicatorLegend READ indicatorLegend NOTIFY indicatorLegendChanged)
    // Whether the newest candle isn't where resetView() puts it: off the right
    // edge, or with more room beside it.
    Q_PROPERTY(bool awayFromLatest READ awayFromLatest NOTIFY dataChanged)
    // Whether the price axis fits the visible candles, not what the user made it.
    Q_PROPERTY(bool autoScale READ autoScale NOTIFY dataChanged)
    // For bindings on what plotGeometry(), pointAt() and the map functions
    // answer: it changes whenever that may.
    Q_PROPERTY(quint64 layoutRevision READ layoutRevision NOTIFY layoutChanged)
    Q_PROPERTY(int paintCount READ paintCount NOTIFY paintCountChanged)

public:
    explicit CandleChartItem(QQuickItem *parent = nullptr);

    // Both take oldest first, and drop entries whose prices aren't usable.
    // Bars added at the end don't move a view of older ones, nor do bars added
    // in front.
    void setCandles(const QVector<omatick::CandleBar> &bars);
    void setIntradayPoints(const QVector<omatick::IntradayPoint> &points);
    // The controller's do this by themselves. For a chart without one, which
    // forgets them with every setCandles(); what doesn't fit the bars is dropped.
    void setIndicators(const QVector<omatick::IndicatorOutput> &indicators);

    // The bar or point nearest to x, or only {valid: false} when there is none.
    // `index` counts the entries the chart kept, and changePercent is in percent
    // (1.5 is 1.5%). A candle's change is against the bar before, an intraday one
    // against prevClose; without either hasChange is false and it is 0. A candle
    // also has `indicatorValues`, one for each series of indicatorLegend in turn,
    // undefined where there is none.
    Q_INVOKABLE QVariantMap inspectAt(qreal x) const;

    // Between prices and places on the candles, for lines drawn over them, all in
    // QML's pixels. The answers are {valid: false} where there is no such place.
    Q_INVOKABLE QVariantMap plotGeometry() const;
    // The price at y and the visible candle, or intraday point, nearest to x.
    // Beside the newest candle it is one that is still to come, by its time.
    // With the magnet, `price` and `y` are those of the candle's open, high, low
    // or close when one is near, and `snapped` is true.
    Q_INVOKABLE QVariantMap pointAt(qreal x, qreal y, bool magnet = false) const;
    Q_INVOKABLE QVariantMap mapHorizontal(double price) const;
    // The two points, the earlier first, and where the line through them leaves
    // on the right. Neither can be before the loaded candles, nor both on one.
    // It has everything mapRange() has.
    Q_INVOKABLE QVariantMap mapTrend(qint64 time1, double price1, qint64 time2, double price2) const;
    // From the first point to the second, in that order and maybe on one candle:
    // their places and times, how many candles and calendar days are between
    // them, and the change in price, `percent` like changePercent.
    Q_INVOKABLE QVariantMap mapRange(qint64 time1, double price1, qint64 time2, double price2) const;
    // The {time1, price1, time2, price2} of a drawing moved by so many pixels.
    // It moves by whole candles, also past the newest, and keeps its shape; a
    // horizontal one only moves up and down.
    Q_INVOKABLE QVariantMap translateDrawing(bool horizontal, qint64 time1, double price1, qint64 time2, double price2, qreal dx, qreal dy) const;

    // The view of the candles; the intraday chart always has room for its whole day.
    // Zooming keeps what is under x in place, but never makes more room on the right.
    Q_INVOKABLE void zoomAt(qreal x, qreal steps);
    // Drags the chart by dx, to the right for older candles, and by dy unless the
    // price axis is automatic.
    Q_INVOKABLE void pan(qreal dx, qreal dy = 0);
    // Drags the price axis, down to fit more prices, and up for fewer.
    Q_INVOKABLE void scalePriceAxis(qreal dy);
    Q_INVOKABLE void resetAutoScale();
    // Back to the newest candle, as zoomed as it is.
    Q_INVOKABLE void jumpToLatest();
    // The usual zoom, at the newest candle.
    Q_INVOKABLE void resetTimeAxis();
    // The automatic price axis as well.
    Q_INVOKABLE void resetView();
    bool awayFromLatest() const { return candles() && (rightOffset() > 0 || rightOffset() < -(usualRoom() + 2)); }
    bool autoScale() const { return !m_manualScale; }
    // How many candles are off the right edge; below zero, how many more would
    // fit beside the newest one.
    int rightOffset() const { return m_resting ? -usualRoom() : int(std::lround(m_rightOffset)); }
    double barStep() const { return m_barStep; }

    // A label under the chart, in QML's pixels.
    struct TimeTick {
        qsizetype index;
        QString text;
        double left;
        double width;
        bool major = false; // Bold: of a higher level than the finest there is.
    };
    // Where years, months, days and round hours begin, as many as fit, each
    // saying only what is new: "2026", "Feb", "9" or "10:30". Which ones doesn't
    // depend on the view, so they stick to their candles in a drag.
    QVector<TimeTick> timeTicks() const;

    // A round change since the previous close, beside the intraday chart, and the
    // price it is, at y in QML's pixels.
    struct ChangeTick {
        double percent;
        double price;
        double y;
    };
    QVector<ChangeTick> changeTicks() const;

    void paint(QPainter *painter) override;

    ChartController *controller() const { return m_controller; }
    // Whether the current mode has nothing to draw.
    bool empty() const { return candles() ? m_bars.isEmpty() : m_points.isEmpty(); }
    int period() const { return int(m_period); }
    bool logScale() const { return m_logScale; }
    qreal pixelRatio() const { return m_pixelRatio; }
    double prevClose() const { return m_prevClose; }
    bool isIndex() const { return m_isIndex; }
    QString timeZoneId() const { return m_timeZoneId; }
    int priceDecimals() const { return m_priceDecimals; }
    QColor backgroundColor() const { return m_backgroundColor; }
    QColor foregroundColor() const { return m_foregroundColor; }
    QColor mutedColor() const { return m_mutedColor; }
    QColor upColor() const { return m_upColor; }
    QColor downColor() const { return m_downColor; }
    bool showVolume() const { return m_showVolume; }
    int rightMargin() const { return m_rightMargin; }
    int verticalMargin() const { return m_verticalMargin; }
    bool showLastPriceLine() const { return m_showLastPriceLine; }
    bool hollowRises() const { return m_hollowRises; }
    QColor accentColor() const { return m_accentColor; }
    QColor accentForegroundColor() const { return m_accentForegroundColor; }
    int cornerRadius() const { return m_cornerRadius; }
    QString fontFamily() const { return m_fontFamily; }
    int labelPixelSize() const { return m_labelPixelSize; }
    QVariantList palette() const { return m_palette; }
    QVariantList indicatorLegend() const { return m_indicatorLegend; }
    quint64 layoutRevision() const { return m_layoutRevision; }
    int paintCount() const { return m_paintCount; }

    void setController(ChartController *controller);
    void setPeriod(int period);
    void setLogScale(bool log);
    // Follows the window; for a chart without one.
    void setPixelRatio(qreal ratio) { assign(m_pixelRatio, ratio > 0 ? ratio : 1.0, &CandleChartItem::pixelRatioChanged); }
    void setPrevClose(double price) { assign(m_prevClose, std::isfinite(price) ? price : 0.0, &CandleChartItem::prevCloseChanged); }
    void setIsIndex(bool index) { assign(m_isIndex, index, &CandleChartItem::isIndexChanged); }
    void setTimeZoneId(const QString &id);
    void setPriceDecimals(int decimals) { assign(m_priceDecimals, std::clamp(decimals, 0, 8), &CandleChartItem::priceDecimalsChanged); }
    void setBackgroundColor(const QColor &color) { assign(m_backgroundColor, color, &CandleChartItem::backgroundColorChanged); }
    void setForegroundColor(const QColor &color) { assign(m_foregroundColor, color, &CandleChartItem::foregroundColorChanged); }
    void setMutedColor(const QColor &color) { assign(m_mutedColor, color, &CandleChartItem::mutedColorChanged); }
    void setUpColor(const QColor &color) { assign(m_upColor, color, &CandleChartItem::upColorChanged); }
    void setDownColor(const QColor &color) { assign(m_downColor, color, &CandleChartItem::downColorChanged); }
    void setShowVolume(bool show);
    void setRightMargin(int percent);
    void setVerticalMargin(int percent);
    void setShowLastPriceLine(bool show) { assign(m_showLastPriceLine, show, &CandleChartItem::showLastPriceLineChanged); }
    void setHollowRises(bool hollow) { assign(m_hollowRises, hollow, &CandleChartItem::hollowRisesChanged); }
    void setAccentColor(const QColor &color) { assign(m_accentColor, color, &CandleChartItem::accentColorChanged); }
    void setAccentForegroundColor(const QColor &color) { assign(m_accentForegroundColor, color, &CandleChartItem::accentForegroundColorChanged); }
    void setCornerRadius(int radius) { assign(m_cornerRadius, radius, &CandleChartItem::cornerRadiusChanged); }
    void setFontFamily(const QString &family) { assign(m_fontFamily, family, &CandleChartItem::fontFamilyChanged); }
    void setLabelPixelSize(int size) { assign(m_labelPixelSize, std::max(size, 1), &CandleChartItem::labelPixelSizeChanged); }
    void setPalette(const QVariantList &colors) { assign(m_palette, colors, &CandleChartItem::paletteChanged); }

signals:
    void controllerChanged();
    // What inspectAt() answers may be different now.
    void dataChanged();
    void periodChanged();
    void logScaleChanged();
    void pixelRatioChanged();
    void prevCloseChanged();
    void isIndexChanged();
    void timeZoneIdChanged();
    void priceDecimalsChanged();
    void backgroundColorChanged();
    void foregroundColorChanged();
    void mutedColorChanged();
    void upColorChanged();
    void downColorChanged();
    void showVolumeChanged();
    void rightMarginChanged();
    void verticalMarginChanged();
    void showLastPriceLineChanged();
    void hollowRisesChanged();
    void accentColorChanged();
    void accentForegroundColorChanged();
    void cornerRadiusChanged();
    void fontFamilyChanged();
    void labelPixelSizeChanged();
    void paletteChanged();
    void indicatorLegendChanged();
    void layoutChanged();
    void paintCountChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData &data) override;
    void geometryChange(const QRectF &now, const QRectF &before) override;

private:
    // Where everything goes, in device pixels, shared by paint() and
    // inspectAt() so the crosshair lands on what was drawn.
    struct Layout {
        QRectF price;
        QRectF volume;
        qsizetype first = 0; // The first visible entry.
        qsizetype count = 0; // Visible entries; 0 when there is nothing to draw.
        double firstX = 0;   // The left edge of the first entry's slot.
        double step = 0;     // The width of a slot, a whole number for candles.
        int line = 1;        // How thick a wick or an outline is.
        int body = 1;        // How wide a candle is.
        bool log = false;
        bool hasAxis = false; // Without one no price has a place: nothing visible can be drawn.
        double low = 0; // On the axis: of the logarithm, when log.
        double high = 1;

        double barLeft(qsizetype index) const { return firstX + double(index - first) * step + std::floor((step - body) / 2); }
        double y(double value) const { return price.top() + (high - (log ? std::log(value) : value)) / (high - low) * price.height(); }
        double priceAt(double y) const {
            const double value = high - (y - price.top()) / price.height() * (high - low);
            return log ? std::exp(value) : value;
        }
        // How much of the axis so many pixels are.
        double span(double pixels) const { return pixels / price.height() * (high - low); }
    };

    template <typename T>
    void assign(T &field, const T &value, void (CandleChartItem::*changed)()) {
        if (field == value)
            return;
        field = value;
        emit (this->*changed)();
        update();
    }

    IndicatorEngine *indicators() const { return m_controller ? m_controller->indicators() : nullptr; }
    void readSecurity();
    void readData();
    void clearData(); // As there is no controller any more.
    void evaluateIndicators();
    void assignIndicators(const QVector<omatick::IndicatorOutput> &indicators);
    bool candles() const { return m_period != omatick::ChartPeriod::Intraday; }
    // A logarithm has no place for the prices of zero and less that adjusting
    // for dividends gives very old bars. Those keep their slot, empty.
    static bool drawable(const omatick::CandleBar &bar, bool log) { return !log || std::min({bar.open, bar.high, bar.low, bar.close}) > 0; }
    void viewChanged();
    double roomAbove() const { return m_verticalMargin / 100.0; }
    double roomBelow() const;
    double textScale() const; // Of the margins for the labels, in device pixels.
    double plotLeft() const;
    double plotWidth() const;
    int candleStep() const { return std::max(2, qRound(m_barStep * m_pixelRatio)); }
    int usualRoom() const; // The right margin in candles, as wide as they are now.
    // Where a move of the view begins, with the part of a candle that isn't seen yet.
    double movingOffset() const { return std::lround(m_rightOffset) == rightOffset() ? m_rightOffset : rightOffset(); }
    bool hasPercentAxis() const { return !candles() && m_prevClose > 0; }
    double center(const Layout &layout, qsizetype index) const;
    // The visible candle or point nearest to x, in device pixels.
    qsizetype nearest(const Layout &layout, double x) const;
    void layOutDay();
    // The candle of that time, or else the one before; -1 before the loaded ones.
    // From the number of candles on it is one of those to come, as far as those go.
    qsizetype indexAt(qint64 time) const;
    qint64 timeAt(qsizetype index) const;
    const QVector<qint64> &ahead() const; // When the candles to come begin.
    bool hasAverage(const omatick::IntradayPoint &point) const;
    Layout layout() const;
    QString timeText(qint64 timestamp) const;
    QFont labelFont() const;
    // An entry that begins something, the more important the higher its weight.
    struct Mark {
        qsizetype index;
        int weight; // 9 for a year, 8 for a month, 7 for a day, and less for a time.
        int month;
        int every; // Only shown when this many candles leave room for a label, 0 for always.
    };
    Mark markOf(qsizetype index, const QDateTime &time, const QDateTime &before) const;
    const QVector<Mark> &marks() const;
    void paintCandles(QPainter *painter, const Layout &layout) const;
    void paintIndicators(QPainter *painter, const Layout &layout) const;
    void paintIntraday(QPainter *painter, const Layout &layout) const;
    void paintLabels(QPainter *painter, const Layout &layout) const;
    void paintPercentLabels(QPainter *painter, double lastY, double labelHeight) const;

    QPointer<ChartController> m_controller;
    QMetaObject::Connection m_indicatorsChanged; // To the engine, which outlives a controller.
    QVector<omatick::CandleBar> m_bars;
    QVector<omatick::IndicatorOutput> m_indicators; // Of these bars.
    QVariantList m_indicatorLegend;
    QVector<omatick::IntradayPoint> m_points;
    QVector<qint64> m_day; // The minutes across the intraday chart, also those still to come.
    omatick::ChartPeriod m_period = omatick::ChartPeriod::Intraday;
    QString m_shown; // The symbol and period the candles are of.
    int m_shownAdjust = 0; // The omatick::AdjustType they have.
    bool m_logScale = false;
    qreal m_pixelRatio = 1;
    // Neither is rounded until it is drawn, so rounding never adds up.
    double m_barStep = 8; // In QML's pixels.
    double m_rightOffset = 0; // While resting, only where it was when that began.
    bool m_resting = true; // At the newest candle with the usual room beside it, however much that is.
    // The last candle in view when the adjustment changed, until the view is back
    // there; 0 when there is nothing to go back to.
    qint64 m_keptTime = 0;
    bool m_manualScale = false;
    double m_manualLow = 0; // On the axis, as in Layout.
    double m_manualHigh = 1;
    double m_prevClose = 0.0;
    bool m_isIndex = false;
    QString m_timeZoneId;
    QTimeZone m_timeZone = QTimeZone::utc();
    int m_priceDecimals = 2;
    QColor m_backgroundColor{"#101010"};
    QColor m_foregroundColor{"#f0f0f0"};
    QColor m_mutedColor{"#8a8a8a"};
    QColor m_upColor{"#B5B5B5"};
    QColor m_downColor{"#28579C"};
    bool m_showVolume = true;
    int m_rightMargin = omatick::DefaultRightMargin;
    int m_verticalMargin = omatick::DefaultVerticalMargin;
    bool m_showLastPriceLine = true;
    bool m_hollowRises = false;
    QColor m_accentColor{"#FFD60A"};
    QColor m_accentForegroundColor{"#000000"};
    int m_cornerRadius = 0;
    QString m_fontFamily;
    int m_labelPixelSize = 11;
    QVariantList m_palette{"#E2B76A", "#7AB8D9", "#C48EC4", "#8E97A4", "#7BBF9A", "#D98A6C"};
    quint64 m_layoutRevision = 0;
    int m_paintCount = 0;
    // Finding the marks takes a time zone lookup for every entry, so they are
    // kept until the entries change by more than their prices.
    mutable QVector<Mark> m_marks;
    mutable QVector<qint64> m_ahead;
    mutable std::tuple<qint64, int, QString> m_aheadOf;
    mutable std::tuple<QString, int, QString, qsizetype, qint64, qint64> m_marksOf;
};
