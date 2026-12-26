#include "longbridgequotesource.h"

#include <QDateTime>
#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <array>
#include <malloc.h>
#include <mutex>

#include "securitycatalog.h"
#include "symbolresolver.h"

namespace lb = longbridge;
namespace lq = longbridge::quote;
using namespace omatick;

struct LongbridgeQuoteSource::DispatchGuard {
    std::mutex mu;
    LongbridgeQuoteSource *target;
};

struct LongbridgeQuoteSource::Failure {
    QString message;
    bool auth = false;
};

// Handed from one market's callback to the next, so never used by two threads.
struct LongbridgeQuoteSource::CatalogFetch {
    QString path;
    QVector<CatalogEntry> entries;
    std::size_t market = 0;
};

namespace {

constexpr qsizetype kMaxBatchSize = 500;

QString text(const std::string &s) { return QString::fromStdString(s); }

std::vector<std::string> list(const QStringList &symbols) {
    std::vector<std::string> all;
    for (const QString &symbol : symbols)
        all.push_back(symbol.toStdString());
    return all;
}

// The API's codes start with the HTTP status they stand for: 401003 is an
// expired token, 403203 an unknown app key.
bool isAuthError(const lb::Status &status) {
    const auto code = status.code().value_or(0);
    const auto http = code >= 100000 ? code / 1000 : code;
    return status.kind() == lb::ErrorKind::OAuth || http == 401 || http == 403;
}

TradeSession session(lq::TradeSession s) {
    switch (s) {
    case lq::TradeSession::Intraday: return TradeSession::Regular;
    case lq::TradeSession::Pre: return TradeSession::PreMarket;
    case lq::TradeSession::Post: return TradeSession::PostMarket;
    case lq::TradeSession::Overnight: return TradeSession::Overnight;
    }
    return TradeSession::Regular;
}

QuoteSnapshot snapshot(const lq::SecurityQuote &q) {
    QuoteSnapshot s;
    s.symbol = text(q.symbol);
    s.lastPrice = q.last_done.to_double();
    s.prevClose = q.prev_close.to_double();
    s.openPrice = q.open.to_double();
    s.highPrice = q.high.to_double();
    s.lowPrice = q.low.to_double();
    s.turnover = q.turnover.to_double();
    s.volume = q.volume;
    s.timestamp = q.timestamp;
    s.hasValidQuote = s.lastPrice > 0;
    // The newest extended session counts, and only while the regular one hasn't
    // traded since.
    const auto extend = [&s](const std::optional<lq::PrePostQuote> &x, TradeSession which) {
        if (!x || x->timestamp <= std::max(s.timestamp, s.extendedTimestamp) || x->last_done.is_zero())
            return;
        s.session = s.extendedSession = which;
        s.hasExtendedQuote = true;
        s.extendedPrice = x->last_done.to_double();
        s.extendedPrevClose = x->prev_close.to_double();
        s.extendedTimestamp = x->timestamp;
    };
    extend(q.pre_market_quote, TradeSession::PreMarket);
    extend(q.post_market_quote, TradeSession::PostMarket);
    extend(q.overnight_quote, TradeSession::Overnight);
    return s;
}

QuoteSnapshot pushed(const lq::PushQuote &q) {
    QuoteSnapshot s;
    s.symbol = text(q.symbol);
    s.session = session(q.trade_session);
    if (s.session == TradeSession::Regular) {
        s.lastPrice = q.last_done.to_double();
        s.openPrice = q.open.to_double();
        s.highPrice = q.high.to_double();
        s.lowPrice = q.low.to_double();
        s.turnover = q.turnover.to_double();
        s.volume = q.volume;
        s.timestamp = q.timestamp;
        s.hasValidQuote = s.lastPrice > 0;
    } else {
        s.hasExtendedQuote = true;
        s.extendedSession = s.session;
        s.extendedPrice = q.last_done.to_double();
        s.extendedTimestamp = q.timestamp;
    }
    return s;
}

StaticSecurityInfo info(const lq::SecurityStaticInfo &i) {
    // In the order of lq::SecurityBoard.
    static constexpr std::array names{
        "Unknown", "USMain", "USPink", "USDJI", "USNSDQ", "USSector", "USOption", "USOptionS", "HKEquity",
        "HKPreIPO", "HKWarrant", "HKHS", "HKSector", "SHMainConnect", "SHMainNonConnect", "SHSTAR", "CNIX",
        "CNSector", "SZMainConnect", "SZMainNonConnect", "SZGEMConnect", "SZGEMNonConnect", "SGMain", "STI",
        "SGSector", "SPXIndex", "VIXIndex"};
    static_assert(names.size() == size_t(lq::SecurityBoard::VIXIndex) + 1);
    using B = lq::SecurityBoard;
    static constexpr std::array indexes{B::USDJI, B::USNSDQ, B::HKHS, B::CNIX, B::STI, B::SPXIndex, B::VIXIndex};
    const auto board = size_t(i.board);
    return {text(i.symbol), text(i.name_cn.empty() ? i.name_en : i.name_cn), text(i.exchange), text(i.currency),
            board < names.size() ? names[board] : names[0],
            i.lot_size == 0 || std::find(indexes.begin(), indexes.end(), i.board) != indexes.end()};
}

lq::Period sdkPeriod(ChartPeriod period) {
    switch (period) {
    case ChartPeriod::Intraday: return lq::Period::Min1;
    case ChartPeriod::Min5: return lq::Period::Min5;
    case ChartPeriod::Min15: return lq::Period::Min15;
    case ChartPeriod::Min60: return lq::Period::Min60;
    case ChartPeriod::Day: return lq::Period::Day;
    case ChartPeriod::Week: return lq::Period::Week;
    case ChartPeriod::Month: return lq::Period::Month;
    }
    return lq::Period::Day;
}

lq::AdjustType sdkAdjust(AdjustType adjust) {
    return adjust == AdjustType::None ? lq::AdjustType::NoAdjust : lq::AdjustType::ForwardAdjust;
}

CandleBar bar(const lq::Candlestick &c) {
    return {c.timestamp, c.open.to_double(), c.high.to_double(), c.low.to_double(),
            c.close.to_double(), c.volume, c.turnover.to_double()};
}

template <typename Out, typename In, typename F> QVector<Out> convert(const std::vector<In> &from, F each) {
    QVector<Out> to;
    to.reserve(qsizetype(from.size()));
    for (const In &item : from)
        to << each(item);
    return to;
}

} // namespace

QString LongbridgeQuoteSource::defaultCredentialsPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omatick/longbridge.env";
}

LongbridgeQuoteSource::Credentials LongbridgeQuoteSource::readCredentials(const QString &path) {
    const Credentials environment{qEnvironmentVariable("LONGBRIDGE_APP_KEY"),
                                  qEnvironmentVariable("LONGBRIDGE_APP_SECRET"),
                                  qEnvironmentVariable("LONGBRIDGE_ACCESS_TOKEN")};
    if (environment.complete())
        return environment;

    Credentials found;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return found;
    for (const QByteArray &raw : file.readAll().split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        const qsizetype equals = line.indexOf('=');
        if (line.startsWith('#') || equals < 0)
            continue;
        const QString key = line.left(equals).trimmed();
        QString value = line.mid(equals + 1).trimmed();
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.mid(1, value.size() - 2);
        if (key == "LONGBRIDGE_APP_KEY")
            found.appKey = value;
        else if (key == "LONGBRIDGE_APP_SECRET")
            found.appSecret = value;
        else if (key == "LONGBRIDGE_ACCESS_TOKEN")
            found.accessToken = value;
    }
    return found;
}

LongbridgeQuoteSource::LongbridgeQuoteSource(const QString &credentialsPath, QObject *parent)
    : QuoteSource(parent), m_credentialsPath(credentialsPath) {
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &LongbridgeQuoteSource::open);
}

LongbridgeQuoteSource::~LongbridgeQuoteSource() { close(); }

// Runs call on the target's thread, unless its connection has closed by then.
template <typename F>
void LongbridgeQuoteSource::post(const std::shared_ptr<DispatchGuard> &guard, F call) {
    const std::lock_guard lock(guard->mu);
    if (LongbridgeQuoteSource *target = guard->target)
        QMetaObject::invokeMethod(target, [target, guard, call = std::move(call)] {
            if (target->m_guard == guard)
                call();
        }, Qt::QueuedConnection);
}

// An SDK callback: deliver gets the data on the SDK's thread and returns what
// to run on ours, and an error becomes requestFailed(context).
template <typename T, typename F> auto LongbridgeQuoteSource::reply(const QString &context, F deliver) {
    return [this, guard = m_guard, context, deliver](lb::AsyncResult<lq::QuoteContext, T> result) {
        if (result.is_ok())
            post(guard, deliver(*result));
        else
            post(guard, [this, context, message = QString::fromUtf8(result.status().message().value_or(""))] {
                fail(context, message);
            });
    };
}

void LongbridgeQuoteSource::connectSource() {
    close();
    m_failures = 0;
    open();
}

void LongbridgeQuoteSource::disconnectSource() {
    close();
    emit connectionStateChanged(ConnectionState::Disconnected, {});
}

void LongbridgeQuoteSource::close() {
    m_retry.stop();
    if (m_guard) {
        const std::lock_guard lock(m_guard->mu);
        m_guard->target = nullptr;
    }
    m_guard.reset();
    m_context.reset();
    m_fetchingCatalog = false;
}

void LongbridgeQuoteSource::open() {
    close();
    m_credentials = readCredentials(m_credentialsPath);
    if (!m_credentials.complete()) {
        emit connectionStateChanged(ConnectionState::MissingCredentials, {});
        return;
    }
    emit connectionStateChanged(ConnectionState::Connecting, {});

    m_guard = std::make_shared<DispatchGuard>();
    m_guard->target = this;
    lb::Config config = lb::Config::from_apikey(m_credentials.appKey.toStdString(), m_credentials.appSecret.toStdString(),
                                                m_credentials.accessToken.toStdString());
    config.disable_print_quote_packages().enable_overnight().set_language(lb::Language::ZH_CN);
    // The mainland gateway by name: realtime Hong Kong and A-share quotes need
    // it, and the SDK would otherwise take an address from a stray .env file.
    config.set_http_url("https://openapi.longbridge.cn").set_quote_ws_url("wss://openapi-quote.longbridge.cn/v2");
    m_context.emplace(lq::QuoteContext::create(config));

    m_context->set_on_quote([this, guard = m_guard](lb::PushEvent<lq::QuoteContext, lq::PushQuote> event) {
        post(guard, [this, quote = pushed(*event.operator->())] { emit quotePushed(quote); });
    });
    // The SDK connects on its first request, so this one tells whether it can.
    m_context->quote_level([this, guard = m_guard](lb::AsyncResult<lq::QuoteContext, std::string> result) {
        if (result.is_ok()) {
            post(guard, [this] {
                m_failures = 0;
                emit connectionStateChanged(ConnectionState::Connected, {});
                fetchQuotePackages();
            });
        } else {
            const Failure failure{QString::fromUtf8(result.status().message().value_or("")),
                                  isAuthError(result.status())};
            post(guard, [this, failure] { onOpenFailed(failure); });
        }
    });
}

// Being connected says nothing about which markets are realtime; this does.
void LongbridgeQuoteSource::fetchQuotePackages() {
    using Packages = std::vector<lq::QuotePackageDetail>;
    m_context->quote_package_details(reply<Packages>("quotePackages", [this](const Packages &packages) {
        const auto now = QDateTime::currentSecsSinceEpoch();
        QStringList names;
        for (const lq::QuotePackageDetail &package : packages)
            if (package.end_at == 0 || package.end_at > now)
                names << text(package.description); // The name leaves the market out.
        return [this, names] { emit quotePackagesReceived(names); };
    }));
}

void LongbridgeQuoteSource::onOpenFailed(const Failure &failure) {
    const QString message = redacted(failure.message);
    close();
    if (failure.auth) {
        emit connectionStateChanged(ConnectionState::AuthError, message);
        return;
    }
    static constexpr std::array delays{2000, 5000, 10000, 30000};
    m_retry.start(delays[std::min<size_t>(size_t(m_failures++), delays.size() - 1)]);
    emit connectionStateChanged(ConnectionState::Disconnected, message);
}

void LongbridgeQuoteSource::fail(const QString &context, const QString &message) {
    emit requestFailed(context, redacted(message));
}

QString LongbridgeQuoteSource::redacted(QString message) const {
    for (const QString &secret : {m_credentials.appKey, m_credentials.appSecret, m_credentials.accessToken})
        if (!secret.isEmpty())
            message.replace(secret, "***");
    return message;
}

void LongbridgeQuoteSource::subscribeQuotes(const QStringList &symbols) {
    if (!m_context)
        return;
    m_context->subscribe(list(symbols), lq::SubFlags::QUOTE(),
                         [this, guard = m_guard, symbols, context = "subscribe:" + symbols.join(',')](
                             lb::AsyncResult<lq::QuoteContext, void> result) {
                             if (result.is_ok())
                                 post(guard, [this, symbols] { emit quotesSubscribed(symbols); });
                             else
                                 post(guard, [this, context, message = QString::fromUtf8(result.status().message().value_or(""))] {
                                     fail(context, message);
                                 });
                         });
}

void LongbridgeQuoteSource::unsubscribeQuotes(const QStringList &symbols) {
    if (!m_context || symbols.isEmpty())
        return;
    m_context->unsubscribe(list(symbols), lq::SubFlags::QUOTE(),
                           [this, guard = m_guard, symbols, context = "unsubscribe:" + symbols.join(',')](
                               lb::AsyncResult<lq::QuoteContext, void> result) {
                               if (result.is_ok())
                                   post(guard, [this, symbols] { emit quotesUnsubscribed(symbols); });
                               else
                                   post(guard, [this, context, message = QString::fromUtf8(result.status().message().value_or(""))] {
                                       fail(context, message);
                                   });
                           });
}

void LongbridgeQuoteSource::fetchQuotes(const QStringList &symbols) {
    if (!m_context || symbols.isEmpty())
        return;
    using Quotes = std::vector<lq::SecurityQuote>;
    for (qsizetype offset = 0; offset < symbols.size(); offset += kMaxBatchSize) {
        const QStringList chunk = symbols.mid(offset, kMaxBatchSize);
        m_context->quote(list(chunk), reply<Quotes>("quotes", [this](const Quotes &quotes) {
            return [this, all = convert<QuoteSnapshot>(quotes, snapshot)] { emit quotesReceived(all); };
        }));
    }
}

void LongbridgeQuoteSource::fetchStaticInfo(const QStringList &symbols, quint64 request) {
    if (!m_context || symbols.isEmpty())
        return;
    using Infos = std::vector<lq::SecurityStaticInfo>;
    const QString context = "staticInfo:" + QString::number(request);
    if (symbols.size() <= kMaxBatchSize) {
        m_context->static_info(list(symbols), reply<Infos>(context, [this, request](const Infos &infos) {
            return [this, request, all = convert<StaticSecurityInfo>(infos, info)] { emit staticInfoReceived(all, request); };
        }));
        return;
    }

    struct StaticInfoBatch {
        qsizetype remaining = 0;
        QVector<StaticSecurityInfo> infos;
        QString firstError;
        bool anyFailed = false;
    };
    const auto batch = std::make_shared<StaticInfoBatch>();
    batch->remaining = (symbols.size() + kMaxBatchSize - 1) / kMaxBatchSize;
    batch->infos.reserve(symbols.size());

    const auto finish = [this, batch, request, context] {
        if (--batch->remaining > 0)
            return;
        if (request != 0) {
            if (batch->anyFailed)
                fail(context, batch->firstError);
            else
                emit staticInfoReceived(batch->infos, request);
            return;
        }
        if (!batch->infos.isEmpty() || !batch->anyFailed)
            emit staticInfoReceived(batch->infos, request);
        if (batch->anyFailed)
            fail(context, batch->firstError);
    };

    for (qsizetype offset = 0; offset < symbols.size(); offset += kMaxBatchSize) {
        const QStringList chunk = symbols.mid(offset, kMaxBatchSize);
        m_context->static_info(list(chunk), [guard = m_guard, batch, finish](lb::AsyncResult<lq::QuoteContext, Infos> result) {
            if (result.is_ok()) {
                post(guard, [batch, finish, items = convert<StaticSecurityInfo>(*result, info)] {
                    batch->infos += items;
                    finish();
                });
            } else {
                const QString message = QString::fromUtf8(result.status().message().value_or(""));
                post(guard, [batch, finish, message] {
                    batch->anyFailed = true;
                    if (batch->firstError.isEmpty())
                        batch->firstError = message.isEmpty() ? QStringLiteral("Request failed") : message;
                    finish();
                });
            }
        });
    }
}

void LongbridgeQuoteSource::fetchCandles(const QString &symbol, ChartPeriod period, int count, AdjustType adjust) {
    if (!m_context)
        return;
    using Bars = std::vector<lq::Candlestick>;
    m_context->candlesticks(symbol.toStdString(), sdkPeriod(period), uintptr_t(count), sdkAdjust(adjust),
                            lq::TradeSessions::Intraday,
                            reply<Bars>(candlesContext(symbol, period, count, adjust), [this, symbol, period, adjust, count](const Bars &bars) {
        return [this, symbol, period, adjust, count, all = convert<CandleBar>(bars, bar)] {
            emit candlesReceived(symbol, period, adjust, count, all);
        };
    }));
}

void LongbridgeQuoteSource::fetchHistoryCandlesBefore(const QString &symbol, ChartPeriod period, qint64 oldest, int count, AdjustType adjust) {
    if (!m_context)
        return;
    // The API reads the time on the exchange's own clock, not as UTC.
    const QDateTime local = SymbolResolver::exchangeTime(symbol, oldest);
    const QDate date = local.date();
    const QTime time = local.time();
    const lb::DateTime from{{date.year(), uint8_t(date.month()), uint8_t(date.day())},
                            {uint8_t(time.hour()), uint8_t(time.minute()), uint8_t(time.second())}};
    using Bars = std::vector<lq::Candlestick>;
    m_context->history_candlesticks_by_offset(symbol.toStdString(), sdkPeriod(period), sdkAdjust(adjust),
                                              false, from, uintptr_t(count), lq::TradeSessions::Intraday,
                                              reply<Bars>(historyContext(symbol, period, adjust), [this, symbol, period, adjust, oldest](const Bars &bars) {
        return [this, symbol, period, adjust, oldest, all = convert<CandleBar>(bars, bar)] {
            emit historyCandlesReceived(symbol, period, adjust, oldest, all);
        };
    }));
}

void LongbridgeQuoteSource::fetchIntraday(const QString &symbol) {
    if (!m_context)
        return;
    using Lines = std::vector<lq::IntradayLine>;
    m_context->intraday(symbol.toStdString(), lq::TradeSessions::Intraday,
                        reply<Lines>("intraday:" + symbol, [this, symbol](const Lines &lines) {
        const auto point = [](const lq::IntradayLine &l) {
            return IntradayPoint{l.timestamp, l.price.to_double(), l.avg_price.to_double(), l.volume,
                                 l.turnover.to_double()};
        };
        return [this, symbol, all = convert<IntradayPoint>(lines, point)] { emit intradayReceived(symbol, all); };
    }));
}

void LongbridgeQuoteSource::fetchSecurityCatalog(const QString &cachePath) {
    if (!m_context || m_fetchingCatalog)
        return;
    m_fetchingCatalog = true;
    const auto fetch = std::make_shared<CatalogFetch>();
    fetch->path = cachePath;
    fetchNextMarket(fetch);
}

// The markets go one after the other: each reply is tens of thousands of names.
void LongbridgeQuoteSource::fetchNextMarket(const std::shared_ptr<CatalogFetch> &fetch) {
    static constexpr std::array markets{lb::Market::CN, lb::Market::HK, lb::Market::US};
    using Securities = std::vector<lq::Security>;
    m_context->security_list(markets[fetch->market], [this, guard = m_guard, fetch](lb::AsyncResult<lq::QuoteContext, Securities> result) {
        const auto done = [&](bool ok, int count, const QString &message) {
            post(guard, [this, ok, count, message] { onCatalogDone(ok, count, message); });
        };
        if (result.is_err()) {
            done(false, 0, QString::fromUtf8(result.status().message().value_or("")));
            return;
        }
        const qsizetype before = fetch->entries.size();
        for (const lq::Security &security : *result) {
            const std::string &name = !security.name_cn.empty() ? security.name_cn
                : fetch->market < 2 && !security.name_hk.empty() ? security.name_hk : security.name_en;
            CatalogEntry entry{text(security.symbol), text(name)};
            if (!SecurityCatalog::isFilteredHkDerivative(entry.symbol, entry.name))
                fetch->entries << entry;
        }
        // Without one of its markets the list would be worse than an old one.
        if (fetch->entries.size() == before) {
            done(false, 0, "The server sent an empty list");
            return;
        }
        if (++fetch->market < markets.size()) {
            post(guard, [this, fetch] { fetchNextMarket(fetch); });
            return;
        }
        const int count = int(fetch->entries.size());
        const bool written = SecurityCatalog::writeCatalogFile(fetch->path, fetch->entries, QDateTime::currentSecsSinceEpoch());
        fetch->entries = {};
        malloc_trim(0);
        done(written, count, written ? QString() : "The list can't be written");
    });
}

void LongbridgeQuoteSource::onCatalogDone(bool ok, int entryCount, const QString &message) {
    m_fetchingCatalog = false;
    malloc_trim(0); // By now the SDK has let go of its copy too.
    emit securityCatalogReady(ok, entryCount, redacted(message));
}
