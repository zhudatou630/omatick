#pragma once

#include <QHash>
#include <functional>

#include "quotesource.h"

// Made-up quotes for the tests and for offscreen screenshots. The times are
// fixed, so a screenshot never depends on when it was taken.
class FakeQuoteSource : public QuoteSource {
    Q_OBJECT

public:
    enum class Scenario {
        NormalThreeMarkets,
        UsOvernight,
        MissingCredentials,
        DisconnectAndRecover, // Goes offline after answering the first quotes.
    };
    Q_ENUM(Scenario)

    explicit FakeQuoteSource(Scenario scenario = Scenario::NormalThreeMarkets, QObject *parent = nullptr)
        : QuoteSource(parent), m_scenario(scenario) {}

    void connectSource() override;
    void disconnectSource() override;
    void subscribeQuotes(const QStringList &symbols) override;
    void unsubscribeQuotes(const QStringList &symbols) override;
    void fetchQuotes(const QStringList &symbols) override;
    void fetchStaticInfo(const QStringList &symbols, quint64 request = 0) override;
    void fetchCandles(const QString &symbol, omatick::ChartPeriod period, int count,
                      omatick::AdjustType adjust = omatick::AdjustType::Forward) override;
    void fetchHistoryCandlesBefore(const QString &symbol, omatick::ChartPeriod period, qint64 oldest,
                                   int count = 1000, omatick::AdjustType adjust = omatick::AdjustType::Forward) override;
    void fetchIntraday(const QString &symbol) override;
    void fetchSecurityCatalog(const QString &cachePath) override;

    // Takes effect at the next connect.
    void setScenario(Scenario scenario) { m_scenario = scenario; }
    // Offline, requests go unanswered, as when the network drops.
    void setOffline(bool offline) { m_offline = offline; }
    void setFailNextFetch(bool fail) { m_failNextFetch = fail; }
    void setFailNextUnsubscribe(bool fail) { m_failNextUnsubscribe = fail; }
    void setFailCatalog(bool fail) { m_failCatalog = fail; }
    void emitPush(const omatick::QuoteSnapshot &quote) { emit quotePushed(quote); }
    // Every bar there is of a symbol, unadjusted ones from before a made-up split
    // 20 bars ago at a quarter more, for tests to change. A request gets at
    // most the newest 120 of those it asks for, or as many as setPageSize() says.
    QVector<omatick::CandleBar> &candles(const QString &symbol, omatick::ChartPeriod period,
                                         omatick::AdjustType adjust = omatick::AdjustType::Forward);
    void setPageSize(qsizetype bars) { m_pageSize = bars; }
    // What fetchQuotes answers for a symbol.
    omatick::QuoteSnapshot snapshot(const QString &symbol) const;

    // A subscription that names one of these fails as a whole.
    QStringList refused;
    // Held back, static info is answered only by releaseStaticInfo().
    void setHoldStaticInfo(bool hold) { m_holdStaticInfo = hold; }
    void releaseStaticInfo(qsizetype index) { m_held.takeAt(index)(); }

    // Every request so far, for tests to check.
    QList<QStringList> quoteRequests;
    QStringList candleRequests; // By their contexts.
    QStringList historyRequests;
    QStringList intradayRequests;
    QStringList subscribed;
    int catalogRequests = 0;

private:
    // Answers from the event loop, as a real source does.
    void answer(const QString &context, const std::function<void()> &reply);

    Scenario m_scenario;
    bool m_offline = false;
    qsizetype m_pageSize = 120;
    bool m_failNextFetch = false;
    bool m_failNextUnsubscribe = false;
    bool m_holdStaticInfo = false;
    bool m_failCatalog = false;
    QList<std::function<void()>> m_held;
    QHash<QString, QVector<omatick::CandleBar>> m_candles;
};
