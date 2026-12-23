#pragma once

#include <QObject>
#include <QStringList>
#include <QVector>

#include "markettypes.h"

// Where quotes come from. Every call returns at once and answers through a
// signal on the caller's thread.
//
// - Replies leave out symbols the source doesn't know, so match by symbol,
//   never by position.
// - A pushed quote with a session other than Regular carries only the extended
//   fields; its regular price, OHLC and volume are unset. A push never has a
//   previous close.
// - requestFailed names the request: "quotes", "staticInfo",
//   "subscribe:<symbols, comma separated>", "dailyCandles:<symbol>" or
//   "intraday:<symbol>". "staticInfo" ends in ":<request>", the number given to
//   fetchStaticInfo, which its reply carries too.
class QuoteSource : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    virtual void connectSource() = 0;
    virtual void disconnectSource() = 0;
    virtual void subscribeQuotes(const QStringList &symbols) = 0;
    virtual void unsubscribeQuotes(const QStringList &symbols) = 0;
    virtual void fetchQuotes(const QStringList &symbols) = 0;
    virtual void fetchStaticInfo(const QStringList &symbols, quint64 request = 0) = 0;
    virtual void fetchDailyCandles(const QString &symbol, int count = 1000) = 0;
    virtual void fetchIntraday(const QString &symbol) = 0;

signals:
    void connectionStateChanged(omatick::ConnectionState state, const QString &message);
    // What each quote package the account has now covers.
    void quotePackagesReceived(const QStringList &packages);
    // Only from here on are these symbols pushed.
    void quotesSubscribed(const QStringList &symbols);
    void quotesReceived(const QVector<omatick::QuoteSnapshot> &quotes);
    void quotePushed(const omatick::QuoteSnapshot &quote);
    void staticInfoReceived(const QVector<omatick::StaticSecurityInfo> &infos, quint64 request);
    void dailyCandlesReceived(const QString &symbol, const QVector<omatick::CandleBar> &bars);
    void intradayReceived(const QString &symbol, const QVector<omatick::IntradayPoint> &points);
    void requestFailed(const QString &context, const QString &message);
};
