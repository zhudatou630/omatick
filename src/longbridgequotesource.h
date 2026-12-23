#pragma once

#include <QTimer>
#include <longbridge.hpp>
#include <memory>
#include <optional>

#include "quotesource.h"

// Quotes from Longbridge OpenAPI. The SDK calls back on its own threads, so
// every reply is copied into our types there and handed to this object's thread.
class LongbridgeQuoteSource : public QuoteSource {
    Q_OBJECT

public:
    struct Credentials {
        QString appKey;
        QString appSecret;
        QString accessToken;
        bool complete() const { return !appKey.isEmpty() && !appSecret.isEmpty() && !accessToken.isEmpty(); }
    };
    static QString defaultCredentialsPath();
    // The environment's LONGBRIDGE_* when all three are set, else the file's.
    static Credentials readCredentials(const QString &path);

    explicit LongbridgeQuoteSource(const QString &credentialsPath = defaultCredentialsPath(),
                                   QObject *parent = nullptr);
    ~LongbridgeQuoteSource() override;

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

private:
    struct DispatchGuard;
    struct Failure;
    struct CatalogFetch;
    template <typename F> static void post(const std::shared_ptr<DispatchGuard> &guard, F call);
    template <typename T, typename F> auto reply(const QString &context, F deliver);

    void open();
    void close();
    void fetchQuotePackages();
    void fetchNextMarket(const std::shared_ptr<CatalogFetch> &fetch);
    void onCatalogDone(bool ok, int entryCount, const QString &message);
    void onOpenFailed(const Failure &failure);
    void fail(const QString &context, const QString &message);
    QString redacted(QString message) const;

    QString m_credentialsPath;
    Credentials m_credentials;
    // One per connection, so nothing a closed connection still had to say arrives.
    std::shared_ptr<DispatchGuard> m_guard;
    std::optional<longbridge::quote::QuoteContext> m_context;
    QTimer m_retry;
    int m_failures = 0;
    bool m_fetchingCatalog = false;
};
