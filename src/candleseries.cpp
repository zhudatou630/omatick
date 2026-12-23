#include "candleseries.h"

#include <algorithm>

#include "symbolresolver.h"

using namespace omatick;

namespace {

bool samePrices(const CandleBar &a, const CandleBar &b) {
    return a.open == b.open && a.high == b.high && a.low == b.low && a.close == b.close;
}

bool earlier(const CandleBar &a, const CandleBar &b) { return a.timestamp < b.timestamp; }

} // namespace

bool candles::sameBar(const QString &symbol, ChartPeriod period, std::int64_t barStart, std::int64_t time) {
    if (time < barStart)
        return false;
    const auto within = [&](int minutes) { return time < barStart + minutes * 60; };
    const QDate start = SymbolResolver::exchangeTime(symbol, barStart).date();
    const QDate day = SymbolResolver::exchangeTime(symbol, time).date();
    switch (period) {
    case ChartPeriod::Intraday: return within(1);
    case ChartPeriod::Min5: return within(5);
    case ChartPeriod::Min15: return within(15);
    case ChartPeriod::Min60: return within(60);
    case ChartPeriod::Day: return day == start;
    case ChartPeriod::Week: return day < start.addDays(7);
    case ChartPeriod::Month: return day.year() == start.year() && day.month() == start.month();
    }
    return false;
}

bool candles::applyQuote(QVector<CandleBar> &bars, const QString &symbol, ChartPeriod period, const QuoteSnapshot &quote) {
    if (bars.isEmpty() || !quote.hasValidQuote || !sameBar(symbol, period, bars.last().timestamp, quote.timestamp))
        return false;
    CandleBar next = bars.last();
    if (period == ChartPeriod::Day) {
        // The quote is the day's bar. Before the open it comes without an open price.
        if (quote.openPrice <= 0 || quote.highPrice <= 0 || quote.lowPrice <= 0)
            return false;
        next = {next.timestamp, quote.openPrice, quote.highPrice, quote.lowPrice,
                quote.lastPrice, quote.volume, quote.turnover};
    } else {
        next.close = quote.lastPrice;
        next.high = std::max(next.high, quote.lastPrice);
        next.low = std::min(next.low, quote.lastPrice);
    }
    if (next == bars.last())
        return false;
    bars.last() = next;
    return true;
}

bool candles::splice(QVector<CandleBar> &bars, const QVector<CandleBar> &newest) {
    if (newest.isEmpty())
        return true;
    if (!bars.isEmpty() && newest.last().timestamp < bars.last().timestamp)
        return true; // Overtaken by a newer reply.
    if (bars.isEmpty() || newest.first().timestamp <= bars.first().timestamp) {
        bars = newest;
        return true;
    }
    const auto joint = std::lower_bound(bars.cbegin(), bars.cend(), newest.first(), earlier);
    if (joint == bars.cend() || joint->timestamp != newest.first().timestamp || !samePrices(*joint, newest.first()))
        return false;
    bars.resize(joint - bars.cbegin());
    bars += newest;
    return true;
}

bool candles::prepend(QVector<CandleBar> &bars, QVector<CandleBar> older) {
    if (bars.isEmpty())
        return true;
    std::sort(older.begin(), older.end(), earlier);
    const auto end = std::lower_bound(older.cbegin(), older.cend(), bars.first(), earlier);
    if (end != older.cend() && end->timestamp == bars.first().timestamp && !samePrices(*end, bars.first()))
        return false;
    older.resize(end - older.cbegin());
    older.erase(std::unique(older.begin(), older.end(),
                            [](const CandleBar &a, const CandleBar &b) { return a.timestamp == b.timestamp; }),
                older.end());
    bars = older + bars;
    return true;
}

QVector<CandleBar> candles::mergeClosingAuction(const QVector<CandleBar> &raw, Market market, ChartPeriod period) {
    const bool minutes = period == ChartPeriod::Min5 || period == ChartPeriod::Min15 || period == ChartPeriod::Min60;
    const int hour = market == Market::SH || market == Market::SZ ? 15 : market == Market::HK ? 16 : 0;
    if (!minutes || hour == 0)
        return raw;
    // Both exchanges are at UTC+8 all year, which spares a time zone lookup for
    // each of thousands of bars on every redraw.
    constexpr std::int64_t offset = 8 * 3600, day = 86400;
    QVector<CandleBar> out;
    out.reserve(raw.size());
    for (const CandleBar &bar : raw) {
        const std::int64_t local = bar.timestamp + offset;
        const bool auction = local % day / 60 == hour * 60;
        if (!auction || out.isEmpty() || out.last().timestamp >= bar.timestamp
            || (out.last().timestamp + offset) / day != local / day) {
            out << bar;
            continue;
        }
        CandleBar &last = out.last();
        last.high = std::max(last.high, bar.high);
        last.low = std::min(last.low, bar.low);
        last.close = bar.close;
        last.volume += bar.volume;
        last.turnover += bar.turnover;
    }
    return out;
}
