#pragma once

#include <QColor>
#include <QMetaType>
#include <QString>
#include <QVector>
#include <cstdint>

namespace omatick {

enum class Market {
    Unknown = 0,
    HK,
    US,
    SH,
    SZ,
};

enum class TradeSession {
    Regular = 0,
    PreMarket,
    PostMarket,
    Overnight,
};

enum class ConnectionState {
    Disconnected = 0,
    Connecting,
    Connected,
    Degraded,
    MissingCredentials,
    AuthError,
};

// The room a chart leaves free, in percent of its width and height.
inline constexpr int DefaultRightMargin = 7;
inline constexpr int MaximumRightMargin = 50;
inline constexpr int DefaultVerticalMargin = 8;
inline constexpr int MaximumVerticalMargin = 30;

// Everything after Intraday is drawn as candles.
enum class ChartPeriod {
    Intraday = 0,
    Min5,
    Min15,
    Min60,
    Day,
    Week,
    Month,
};

// What candles make of splits and dividends.
enum class AdjustType {
    Forward = 0, // Older prices are brought in line with today's.
    None,        // Every price as it was traded.
};

struct QuoteSnapshot {
    QString symbol;
    QString name;
    double lastPrice = 0.0;
    double prevClose = 0.0;
    double openPrice = 0.0;
    double highPrice = 0.0;
    double lowPrice = 0.0;
    double turnover = 0.0;
    std::int64_t volume = 0;
    std::int64_t timestamp = 0; // Unix seconds
    TradeSession session = TradeSession::Regular;

    // Extended-hours snapshot for US stocks (kept separate from regular OHLC).
    bool hasExtendedQuote = false;
    double extendedPrice = 0.0;
    double extendedPrevClose = 0.0;
    std::int64_t extendedTimestamp = 0;
    TradeSession extendedSession = TradeSession::Regular;

    bool hasValidQuote = false;

    bool operator==(const QuoteSnapshot &) const = default;
};

struct StaticSecurityInfo {
    QString symbol;
    QString name;
    QString exchange;
    QString currency;
    QString board;
    bool isIndex = false;
};

struct CandleBar {
    std::int64_t timestamp = 0; // Unix seconds
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    std::int64_t volume = 0;
    double turnover = 0.0;

    bool operator==(const CandleBar &) const = default;
};

struct IntradayPoint {
    std::int64_t timestamp = 0; // Unix seconds
    double price = 0.0;
    double avgPrice = 0.0;
    std::int64_t volume = 0;
    double turnover = 0.0;
};

// Of "#RRGGBB" and nothing else.
inline QColor hexColor(const QString &text) {
    return text.size() == 7 && text.startsWith('#') ? QColor::fromString(text) : QColor();
}

// One of a retracement's lines.
struct FibLevel {
    double ratio = 0.0;
    bool shown = true;
    bool operator==(const FibLevel &) const = default;
};

// How a drawing looks. A kind that hasn't one of these has its default.
struct DrawingStyle {
    // Into the palette for drawings, below zero for the kind's own, or from
    // CustomColor on that and a color's RGB.
    static constexpr int CustomColor = 0x1000000;
    int color = -1;
    int color2 = -1; // Of a ratio's part under the entry, the other being for that above it.
    int width = 1;   // 1 to 3.
    bool dashed = false;
    bool border = true; // Of a rectangle or channel, which has this or the fill.
    bool fill = true;
    // Of a retracement: its lines, always as many, what is written on them, and
    // whether its two points are joined.
    QVector<FibLevel> levels;
    bool ratios = true;
    bool percents = false;
    bool prices = true;
    bool joined = true;
    bool operator==(const DrawingStyle &) const = default;
};

// A line or a shape the user drew on the candles.
struct ChartDrawing {
    enum class Kind { Line, Rect, Vertical, Channel, Fib, Ratio };
    int period = 0; // 0 for a horizontal line, on every period; else on that ChartPeriod only.
    double price1 = 0.0;
    std::int64_t time1 = 0; // Unix seconds, the earlier end; a horizontal line has no times.
    double price2 = 0.0;
    std::int64_t time2 = 0;
    // Of a rectangle the ends are opposite corners; a vertical line has one end
    // twice. A ratio's prices are the entry and the stop.
    Kind kind = Kind::Line;
    bool extendRight = false; // Whether a line, channel or retracement goes on past its later end.
    double offset = 0.0;      // How far above the line between its ends a channel's other line is, or above the entry a ratio's target.
    quint64 id = 0;           // Among its symbol's, in the order they were drawn. Not saved, and never used again.
    DrawingStyle style{};

    bool isHorizontal() const { return period == 0; }
    bool operator==(const ChartDrawing &) const = default;
};

// Something an indicator draws over the candles.
struct IndicatorPlot {
    enum class Kind { Line, Band };
    Kind kind = Kind::Line;
    QString label;           // In the legend; without one it isn't there.
    QVector<double> values;  // One for each bar, NaN where there is none.
    QVector<double> values2; // A band's lower edge; the values are its upper one.
    int colorIndex = 0;      // Into the chart's palette, unless the color is valid.
    QColor color;
    double width = 1.0; // In QML's pixels, 0.5 to 4.
    bool hidden = false; // By the user: only the legend and the readout have it.
};

struct IndicatorOutput {
    QString id;
    QString name;
    QString error; // What is wrong with the script, or nothing.
    QVector<IndicatorPlot> plots;
};

struct SymbolCandidate {
    QString symbol;
    QString name;
    QString board;
    bool isIndex = false;
};

} // namespace omatick

Q_DECLARE_METATYPE(omatick::QuoteSnapshot)
Q_DECLARE_METATYPE(omatick::StaticSecurityInfo)
Q_DECLARE_METATYPE(omatick::CandleBar)
Q_DECLARE_METATYPE(omatick::IntradayPoint)
Q_DECLARE_METATYPE(omatick::SymbolCandidate)
