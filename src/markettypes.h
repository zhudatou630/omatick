#pragma once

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
