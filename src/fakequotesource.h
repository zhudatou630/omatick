#pragma once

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
    void fetchDailyCandles(const QString &symbol, int count = 1000) override;
    void fetchIntraday(const QString &symbol) override;

    // Takes effect at the next connect.
    void setScenario(Scenario scenario) { m_scenario = scenario; }
    // Offline, requests go unanswered, as when the network drops.
    void setOffline(bool offline) { m_offline = offline; }
    void setFailNextFetch(bool fail) { m_failNextFetch = fail; }
    void emitPush(const omatick::QuoteSnapshot &quote) { emit quotePushed(quote); }
    // What fetchQuotes answers for a symbol.
    omatick::QuoteSnapshot snapshot(const QString &symbol) const;

    // A subscription that names one of these fails as a whole.
    QStringList refused;
    // Held back, static info is answered only by releaseStaticInfo().
    void setHoldStaticInfo(bool hold) { m_holdStaticInfo = hold; }
    void releaseStaticInfo(qsizetype index) { m_held.takeAt(index)(); }

    // Every request so far, for tests to check.
    QList<QStringList> quoteRequests;
    QStringList dailyRequests;
    QStringList intradayRequests;
    QStringList subscribed;

private:
    // Answers from the event loop, as a real source does.
    void answer(const QString &context, const std::function<void()> &reply);

    Scenario m_scenario;
    bool m_offline = false;
    bool m_failNextFetch = false;
    bool m_holdStaticInfo = false;
    QList<std::function<void()>> m_held;
};
