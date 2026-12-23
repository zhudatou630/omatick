#pragma once

#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QTimeZone>
#include <QVariantMap>
#include <QVector>
#include <algorithm>
#include <cmath>

#include "backend.h"
#include "markettypes.h"

// The intraday line or the daily candles of one security, with volume below.
// It draws no crosshair: QML asks inspectAt() what is under the pointer and
// draws the lines and the readout itself, so moving the pointer never repaints
// the chart.
class CandleChartItem : public QQuickPaintedItem {
    Q_OBJECT
    // When set, it supplies the data and every property about the security; the
    // colors and the font stay QML's.
    Q_PROPERTY(Backend *backend READ backend WRITE setBackend NOTIFY backendChanged)
    Q_PROPERTY(bool empty READ empty NOTIFY dataChanged)
    Q_PROPERTY(int chartMode READ chartMode WRITE setChartMode NOTIFY chartModeChanged)
    Q_PROPERTY(double prevClose READ prevClose WRITE setPrevClose NOTIFY prevCloseChanged)
    Q_PROPERTY(bool isIndex READ isIndex WRITE setIsIndex NOTIFY isIndexChanged)
    Q_PROPERTY(QString timeZoneId READ timeZoneId WRITE setTimeZoneId NOTIFY timeZoneIdChanged)
    Q_PROPERTY(int priceDecimals READ priceDecimals WRITE setPriceDecimals NOTIFY priceDecimalsChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY backgroundColorChanged)
    Q_PROPERTY(QColor foregroundColor READ foregroundColor WRITE setForegroundColor NOTIFY foregroundColorChanged)
    Q_PROPERTY(QColor mutedColor READ mutedColor WRITE setMutedColor NOTIFY mutedColorChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY accentColorChanged)
    // What reads on the accent, under the last price.
    Q_PROPERTY(QColor accentForegroundColor READ accentForegroundColor WRITE setAccentForegroundColor NOTIFY accentForegroundColorChanged)
    Q_PROPERTY(int cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY cornerRadiusChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontFamilyChanged)
    Q_PROPERTY(int labelPixelSize READ labelPixelSize WRITE setLabelPixelSize NOTIFY labelPixelSizeChanged)
    Q_PROPERTY(int paintCount READ paintCount NOTIFY paintCountChanged)

public:
    explicit CandleChartItem(QQuickItem *parent = nullptr) : QQuickPaintedItem(parent) {}

    // Both take oldest first, and drop entries whose prices aren't usable.
    void setDailyCandles(const QVector<omatick::CandleBar> &bars);
    void setIntradayPoints(const QVector<omatick::IntradayPoint> &points);

    // The bar or point nearest to x, or only {valid: false} when there is none.
    // `index` counts the entries the chart kept, and changePercent is in percent
    // (1.5 is 1.5%). A daily change is against the bar before, an intraday one
    // against prevClose; without either hasChange is false and it is 0.
    Q_INVOKABLE QVariantMap inspectAt(qreal x) const;

    void paint(QPainter *painter) override;

    Backend *backend() const { return m_backend; }
    // Whether the current mode has nothing to draw.
    bool empty() const { return daily() ? m_bars.isEmpty() : m_points.isEmpty(); }
    int chartMode() const { return int(m_chartMode); }
    double prevClose() const { return m_prevClose; }
    bool isIndex() const { return m_isIndex; }
    QString timeZoneId() const { return m_timeZoneId; }
    int priceDecimals() const { return m_priceDecimals; }
    QColor backgroundColor() const { return m_backgroundColor; }
    QColor foregroundColor() const { return m_foregroundColor; }
    QColor mutedColor() const { return m_mutedColor; }
    QColor accentColor() const { return m_accentColor; }
    QColor accentForegroundColor() const { return m_accentForegroundColor; }
    int cornerRadius() const { return m_cornerRadius; }
    QString fontFamily() const { return m_fontFamily; }
    int labelPixelSize() const { return m_labelPixelSize; }
    int paintCount() const { return m_paintCount; }

    void setBackend(Backend *backend);
    void setChartMode(int mode);
    void setPrevClose(double price) { assign(m_prevClose, std::isfinite(price) ? price : 0.0, &CandleChartItem::prevCloseChanged); }
    void setIsIndex(bool index) { assign(m_isIndex, index, &CandleChartItem::isIndexChanged); }
    void setTimeZoneId(const QString &id);
    void setPriceDecimals(int decimals) { assign(m_priceDecimals, std::clamp(decimals, 0, 8), &CandleChartItem::priceDecimalsChanged); }
    void setBackgroundColor(const QColor &color) { assign(m_backgroundColor, color, &CandleChartItem::backgroundColorChanged); }
    void setForegroundColor(const QColor &color) { assign(m_foregroundColor, color, &CandleChartItem::foregroundColorChanged); }
    void setMutedColor(const QColor &color) { assign(m_mutedColor, color, &CandleChartItem::mutedColorChanged); }
    void setAccentColor(const QColor &color) { assign(m_accentColor, color, &CandleChartItem::accentColorChanged); }
    void setAccentForegroundColor(const QColor &color) { assign(m_accentForegroundColor, color, &CandleChartItem::accentForegroundColorChanged); }
    void setCornerRadius(int radius) { assign(m_cornerRadius, radius, &CandleChartItem::cornerRadiusChanged); }
    void setFontFamily(const QString &family) { assign(m_fontFamily, family, &CandleChartItem::fontFamilyChanged); }
    void setLabelPixelSize(int size) { assign(m_labelPixelSize, std::max(size, 1), &CandleChartItem::labelPixelSizeChanged); }

signals:
    void backendChanged();
    // What inspectAt() answers may be different now.
    void dataChanged();
    void chartModeChanged();
    void prevCloseChanged();
    void isIndexChanged();
    void timeZoneIdChanged();
    void priceDecimalsChanged();
    void backgroundColorChanged();
    void foregroundColorChanged();
    void mutedColorChanged();
    void accentColorChanged();
    void accentForegroundColorChanged();
    void cornerRadiusChanged();
    void fontFamilyChanged();
    void labelPixelSizeChanged();
    void paintCountChanged();

private:
    // Where everything goes, shared by paint() and inspectAt() so the crosshair
    // lands on what was drawn.
    struct Layout {
        QRectF price;
        QRectF volume;
        qsizetype first = 0; // The first visible entry.
        qsizetype count = 0; // Visible entries; 0 when there is nothing to draw.
        double firstX = 0;   // The center of the first visible entry.
        double step = 0;
        double low = 0;
        double high = 0;

        double x(qsizetype index) const { return firstX + double(index - first) * step; }
        double y(double value) const { return price.top() + (high - value) / (high - low) * price.height(); }
    };

    template <typename T>
    void assign(T &field, const T &value, void (CandleChartItem::*changed)()) {
        if (field == value)
            return;
        field = value;
        emit (this->*changed)();
        update();
    }

    void readSecurity();
    void readData();
    bool daily() const { return m_chartMode == omatick::ChartMode::Daily; }
    bool hasAverage(const omatick::IntradayPoint &point) const;
    Layout layout() const;
    QString timeText(qint64 timestamp) const;
    void paintDaily(QPainter *painter, const Layout &layout) const;
    void paintIntraday(QPainter *painter, const Layout &layout) const;
    void paintLabels(QPainter *painter, const Layout &layout) const;

    QPointer<Backend> m_backend;
    QVector<omatick::CandleBar> m_bars;
    QVector<omatick::IntradayPoint> m_points;
    omatick::ChartMode m_chartMode = omatick::ChartMode::Intraday;
    double m_prevClose = 0.0;
    bool m_isIndex = false;
    QString m_timeZoneId;
    QTimeZone m_timeZone = QTimeZone::utc();
    int m_priceDecimals = 2;
    QColor m_backgroundColor{"#101010"};
    QColor m_foregroundColor{"#f0f0f0"};
    QColor m_mutedColor{"#8a8a8a"};
    QColor m_accentColor{"#FFD60A"};
    QColor m_accentForegroundColor{"#000000"};
    int m_cornerRadius = 0;
    QString m_fontFamily;
    int m_labelPixelSize = 11;
    int m_paintCount = 0;
};
