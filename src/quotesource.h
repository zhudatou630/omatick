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
//   "subscribe:<symbols, comma separated>", "unsubscribe:<the same>", "intraday:<symbol>", or what
//   candlesContext() and historyContext() make. "staticInfo" ends in
//   ":<request>", the number given to fetchStaticInfo, which its reply carries
//   too.
class QuoteSource : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    static QString candlesContext(const QString &symbol, omatick::ChartPeriod period, int count, omatick::AdjustType adjust) {
        return QString("candles:%1:%2:%3:%4").arg(symbol).arg(int(period)).arg(int(adjust)).arg(count);
    }
    static QString historyContext(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust) {
        return QString("history:%1:%2:%3").arg(symbol).arg(int(period)).arg(int(adjust));
    }

    virtual void connectSource() = 0;
    virtual void disconnectSource() = 0;
    virtual void subscribeQuotes(const QStringList &symbols) = 0;
    virtual void unsubscribeQuotes(const QStringList &symbols) = 0;
    virtual void fetchQuotes(const QStringList &symbols) = 0;
    virtual void fetchStaticInfo(const QStringList &symbols, quint64 request = 0) = 0;
    // The newest bars.
    virtual void fetchCandles(const QString &symbol, omatick::ChartPeriod period, int count,
                              omatick::AdjustType adjust = omatick::AdjustType::Forward) = 0;
    // The bars up to and including the one that starts at `oldest`.
    virtual void fetchHistoryCandlesBefore(const QString &symbol, omatick::ChartPeriod period, qint64 oldest,
                                           int count = 1000, omatick::AdjustType adjust = omatick::AdjustType::Forward) = 0;
    virtual void fetchIntraday(const QString &symbol) = 0;
    // Writes every security there is to a SecurityCatalog file, away from this
    // thread, and answers with securityCatalogReady. A failure leaves the file as
    // it was. One at a time: asked again meanwhile, it does nothing.
    virtual void fetchSecurityCatalog(const QString &cachePath) = 0;

signals:
    void connectionStateChanged(omatick::ConnectionState state, const QString &message);
    // What each quote package the account has now covers.
    void quotePackagesReceived(const QStringList &packages);
    // Only from here on are these symbols pushed.
    void quotesSubscribed(const QStringList &symbols);
    void quotesUnsubscribed(const QStringList &symbols);
    void quotesReceived(const QVector<omatick::QuoteSnapshot> &quotes);
    void quotePushed(const omatick::QuoteSnapshot &quote);
    void staticInfoReceived(const QVector<omatick::StaticSecurityInfo> &infos, quint64 request);
    // With the adjustment and the count that were asked for.
    void candlesReceived(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, int count,
                         const QVector<omatick::CandleBar> &bars);
    void historyCandlesReceived(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, qint64 oldest,
                                const QVector<omatick::CandleBar> &bars);
    void intradayReceived(const QString &symbol, const QVector<omatick::IntradayPoint> &points);
    void securityCatalogReady(bool ok, int entryCount, const QString &message);
    void requestFailed(const QString &context, const QString &message);
};
