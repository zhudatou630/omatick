#include "fakequotesource.h"

#include <QDateTime>
#include <QTimeZone>
#include <algorithm>
#include <cmath>
#include <iterator>

#include "symbolresolver.h"

using namespace omatick;

namespace {

struct Security {
    const char *symbol;
    const char *name;
    const char *exchange;
    const char *currency;
    const char *board;
    double price;
    double prevClose;
    std::int64_t volume;
    bool isIndex;
};

const Security securities[] = {
    {"700.HK", "腾讯控股", "SEHK", "HKD", "HKEquity", 612.5, 604.0, 14820300, false},
    {"9988.HK", "阿里巴巴-W", "SEHK", "HKD", "HKEquity", 148.2, 149.9, 52310000, false},
    {"AAPL.US", "苹果", "NASD", "USD", "USMain", 273.81, 270.97, 38450112, false},
    {"NVDA.US", "英伟达", "NASD", "USD", "USMain", 189.21, 183.69, 161022481, false},
    {"600519.SH", "贵州茅台", "SSE", "CNY", "SHMainConnect", 1408.36, 1410.0, 18204, false},
    {"300750.SZ", "宁德时代", "SZSE", "CNY", "SZGEMConnect", 378.5, 371.02, 201455, false},
    {"000001.SH", "上证指数", "SSE", "CNY", "CNIX", 3588.13, 3603.06, 244192031, true},
    {"000001.SZ", "平安银行", "SZSE", "CNY", "SZMainConnect", 12.03, 11.92, 821571, false},
};

const Security *find(const QString &symbol) {
    for (const Security &security : securities)
        if (symbol == security.symbol)
            return &security;
    return nullptr;
}

// The last trading day at the symbol's exchange: Wednesday 2026-12-23 in Asia,
// when it is still Tuesday's close in New York.
QDate lastDay(const QString &symbol) {
    return SymbolResolver::market(symbol) == Market::US ? QDate(2026, 12, 22) : QDate(2026, 12, 23);
}

std::int64_t at(const QString &symbol, const QDate &day, const QTime &time) {
    const bool us = SymbolResolver::market(symbol) == Market::US;
    return QDateTime(day, time, QTimeZone(us ? "America/New_York" : "Asia/Shanghai")).toSecsSinceEpoch();
}

constexpr int intradayPoints = 180;

// Asia pauses for lunch: Shanghai at 11:30, Hong Kong at 12:00.
QTime minuteOfDay(const QString &symbol, int i) {
    const Market market = SymbolResolver::market(symbol);
    const int morning = market == Market::US ? intradayPoints : market == Market::HK ? 150 : 120;
    return i < morning ? QTime(9, 30).addSecs(i * 60) : QTime(13, 0).addSecs((i - morning) * 60);
}

// A wavy path, the same on every run and different for each symbol, that is 1
// at its end and strays from it by about the given amount.
double wave(const QString &symbol, int stepsFromEnd, double amount) {
    double phase = 0;
    for (const QChar c : symbol)
        phase += c.unicode();
    const auto at = [&](double x) {
        return std::sin(x / 17 + phase) + 0.5 * std::sin(x / 5.3 + phase * 2) + 0.25 * std::sin(x * 1.7 + phase * 3);
    };
    return 1 + amount * (at(stepsFromEnd) - at(0));
}

} // namespace

void FakeQuoteSource::connectSource() {
    m_offline = false;
    emit connectionStateChanged(ConnectionState::Connecting, {});
    QMetaObject::invokeMethod(this, [this] {
        emit connectionStateChanged(m_scenario == Scenario::MissingCredentials ? ConnectionState::MissingCredentials
                                                                             : ConnectionState::Connected, {});
        if (m_scenario != Scenario::MissingCredentials)
            emit quotePackagesReceived({"Simulated quotes for Hong Kong, the US and mainland China"});
    }, Qt::QueuedConnection);
}

void FakeQuoteSource::disconnectSource() {
    subscribed.clear();
    emit connectionStateChanged(ConnectionState::Disconnected, {});
}

void FakeQuoteSource::subscribeQuotes(const QStringList &symbols) {
    if (m_offline)
        return;
    QMetaObject::invokeMethod(this, [this, symbols] {
        for (const QString &symbol : symbols) {
            if (refused.contains(symbol)) {
                emit requestFailed("subscribe:" + symbols.join(','), "Simulated refusal");
                return;
            }
        }
        subscribed += symbols;
        emit quotesSubscribed(symbols);
    }, Qt::QueuedConnection);
}

void FakeQuoteSource::unsubscribeQuotes(const QStringList &symbols) {
    subscribed.removeIf([&](const QString &symbol) { return symbols.contains(symbol); });
}

void FakeQuoteSource::answer(const QString &context, const std::function<void()> &reply) {
    if (m_offline)
        return;
    const bool fail = std::exchange(m_failNextFetch, false);
    QMetaObject::invokeMethod(this, [this, context, reply, fail] {
        if (fail)
            emit requestFailed(context, "Simulated failure");
        else
            reply();
    }, Qt::QueuedConnection);
}

QuoteSnapshot FakeQuoteSource::snapshot(const QString &symbol) const {
    QuoteSnapshot quote;
    quote.symbol = symbol;
    const Security *security = find(symbol);
    if (!security)
        return quote;
    quote.name = security->name;
    quote.lastPrice = security->price;
    quote.prevClose = security->prevClose;
    quote.openPrice = security->prevClose * 1.002;
    quote.highPrice = std::max(quote.openPrice, quote.lastPrice) * 1.006;
    quote.lowPrice = std::min(quote.openPrice, quote.lastPrice) * 0.995;
    quote.volume = security->volume;
    quote.turnover = double(security->volume) * security->price;
    quote.timestamp = at(symbol, lastDay(symbol), minuteOfDay(symbol, intradayPoints - 1));
    quote.hasValidQuote = true;
    if (m_scenario == Scenario::UsOvernight && SymbolResolver::market(symbol) == Market::US) {
        quote.session = quote.extendedSession = TradeSession::Overnight;
        quote.hasExtendedQuote = true;
        quote.extendedPrice = security->price * 1.0042;
        quote.extendedPrevClose = security->price;
        quote.extendedTimestamp = at(symbol, lastDay(symbol), QTime(23, 30));
    }
    return quote;
}

void FakeQuoteSource::fetchQuotes(const QStringList &symbols) {
    quoteRequests << symbols;
    answer("quotes", [this, symbols] {
        QVector<QuoteSnapshot> quotes;
        for (const QString &symbol : symbols)
            if (find(symbol))
                quotes << snapshot(symbol);
        if (m_scenario == Scenario::DisconnectAndRecover && quoteRequests.size() == 1)
            m_offline = true;
        emit quotesReceived(quotes);
    });
}

void FakeQuoteSource::fetchStaticInfo(const QStringList &symbols, quint64 request) {
    const auto reply = [this, symbols, request] {
        QVector<StaticSecurityInfo> infos;
        for (const QString &symbol : symbols)
            if (const Security *s = find(symbol))
                infos << StaticSecurityInfo{symbol, s->name, s->exchange, s->currency, s->board, s->isIndex};
        emit staticInfoReceived(infos, request);
    };
    if (m_holdStaticInfo)
        m_held << reply;
    else
        answer("staticInfo:" + QString::number(request), reply);
}

void FakeQuoteSource::fetchDailyCandles(const QString &symbol, int count) {
    dailyRequests << symbol;
    answer("dailyCandles:" + symbol, [this, symbol, count] {
        QVector<CandleBar> bars;
        const QuoteSnapshot today = snapshot(symbol);
        if (today.hasValidQuote) {
            QDate day = lastDay(symbol);
            bars << CandleBar{at(symbol, day, QTime(0, 0)), today.openPrice, today.highPrice, today.lowPrice,
                              today.lastPrice, today.volume, today.turnover};
            // Backwards from yesterday, each day opening near the close before it.
            const int wanted = std::min(count, 120);
            for (int i = 0; bars.size() < wanted; ++i) {
                do
                    day = day.addDays(-1);
                while (day.dayOfWeek() > 5);
                const double close = today.prevClose * wave(symbol, i, 0.06);
                const double open = today.prevClose * wave(symbol, i + 1, 0.06) * (i % 3 ? 1.002 : 0.997);
                const auto volume = std::int64_t(double(today.volume) * (0.7 + 0.5 * std::abs(std::sin(i * 1.3))));
                bars << CandleBar{at(symbol, day, QTime(0, 0)), open, std::max(open, close) * 1.007,
                                  std::min(open, close) * 0.993, close, volume, double(volume) * close};
            }
            std::reverse(bars.begin(), bars.end());
        }
        emit dailyCandlesReceived(symbol, bars);
    });
}

void FakeQuoteSource::fetchIntraday(const QString &symbol) {
    intradayRequests << symbol;
    answer("intraday:" + symbol, [this, symbol] {
        QVector<IntradayPoint> points;
        const QuoteSnapshot today = snapshot(symbol);
        double turnover = 0;
        std::int64_t volume = 0;
        for (int i = 0; today.hasValidQuote && i < intradayPoints; ++i) {
            IntradayPoint point;
            point.timestamp = at(symbol, lastDay(symbol), minuteOfDay(symbol, i));
            point.price = today.lastPrice * wave(symbol, intradayPoints - 1 - i, 0.003);
            point.volume = std::max<std::int64_t>(1, std::int64_t(double(today.volume) / intradayPoints * (0.6 + std::abs(std::sin(i * 0.9)))));
            point.turnover = double(point.volume) * point.price;
            volume += point.volume;
            turnover += point.turnover;
            point.avgPrice = turnover / double(volume);
            points << point;
        }
        emit intradayReceived(symbol, points);
    });
}
