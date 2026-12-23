#include "longbridgequotesource.h"

#include <QDateTime>
#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <array>
#include <mutex>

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

namespace {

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
    // A failure only leaves pushes nobody listens to.
    if (m_context)
        m_context->unsubscribe(list(symbols), lq::SubFlags::QUOTE(), [](lb::AsyncResult<lq::QuoteContext, void>) {});
}

void LongbridgeQuoteSource::fetchQuotes(const QStringList &symbols) {
    if (!m_context)
        return;
    using Quotes = std::vector<lq::SecurityQuote>;
    m_context->quote(list(symbols), reply<Quotes>("quotes", [this](const Quotes &quotes) {
        return [this, all = convert<QuoteSnapshot>(quotes, snapshot)] { emit quotesReceived(all); };
    }));
}

void LongbridgeQuoteSource::fetchStaticInfo(const QStringList &symbols, quint64 request) {
    if (!m_context)
        return;
    using Infos = std::vector<lq::SecurityStaticInfo>;
    m_context->static_info(list(symbols), reply<Infos>("staticInfo:" + QString::number(request), [this, request](const Infos &infos) {
        return [this, request, all = convert<StaticSecurityInfo>(infos, info)] { emit staticInfoReceived(all, request); };
    }));
}

void LongbridgeQuoteSource::fetchDailyCandles(const QString &symbol, int count) {
    if (!m_context)
        return;
    using Bars = std::vector<lq::Candlestick>;
    m_context->candlesticks(symbol.toStdString(), lq::Period::Day, uintptr_t(count), lq::AdjustType::ForwardAdjust,
                            lq::TradeSessions::Intraday, reply<Bars>("dailyCandles:" + symbol, [this, symbol](const Bars &bars) {
        const auto bar = [](const lq::Candlestick &c) {
            return CandleBar{c.timestamp, c.open.to_double(), c.high.to_double(), c.low.to_double(),
                             c.close.to_double(), c.volume, c.turnover.to_double()};
        };
        return [this, symbol, all = convert<CandleBar>(bars, bar)] { emit dailyCandlesReceived(symbol, all); };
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
