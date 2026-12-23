#pragma once

#include <QString>
#include <QVector>

#include "markettypes.h"

// Keeping a loaded run of candles, oldest first, in step with the server.
namespace candles {

// Whether a time falls in the bar that starts at barStart, by the symbol's
// exchange's calendar.
bool sameBar(const QString &symbol, omatick::ChartPeriod period, std::int64_t barStart, std::int64_t time);

// Moves the last bar to a regular session quote that falls in it. True when
// that changed the bar.
bool applyQuote(QVector<omatick::CandleBar> &bars, const QString &symbol, omatick::ChartPeriod period,
                const omatick::QuoteSnapshot &quote);

// Puts the server's newest bars over the end of the loaded ones, keeping what
// is older. False, changing nothing, when the two don't meet in an identical
// bar: something is missing between them, or prices were adjusted since.
bool splice(QVector<omatick::CandleBar> &bars, const QVector<omatick::CandleBar> &newest);

// Puts older bars in front. The server repeats the bar they were asked from,
// and false, changing nothing, means it isn't the same any more.
bool prepend(QVector<omatick::CandleBar> &bars, QVector<omatick::CandleBar> older);

// For showing only: Longbridge gives the closing auction of the mainland (15:00)
// and Hong Kong (16:00) a minute bar of its own, which here joins the bar before
// it, as other software shows it. What is loaded has to stay as the server sent
// it, for splice() and prepend() to match.
QVector<omatick::CandleBar> mergeClosingAuction(const QVector<omatick::CandleBar> &raw, omatick::Market market,
                                                omatick::ChartPeriod period);

} // namespace candles
