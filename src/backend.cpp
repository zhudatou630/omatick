#include "backend.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

#include "symbolresolver.h"

using namespace omatick;

namespace {

constexpr int activeRefreshMs = 200;
constexpr int inactiveRefreshMs = 500;
// A daily chart the exchange hasn't started a new bar for is asked for again
// at most this often.
constexpr qint64 dailyRefetchMs = 60000;
// A chart request unanswered for this long is taken for lost.
constexpr qint64 lostRequestMs = 15000;

} // namespace

Backend::Backend(QuoteSource *source, const QString &dataDirectory, const QString &legacyWatchlist, QObject *parent)
    : QObject(parent), m_source(source), m_dataDirectory(dataDirectory) {
    m_clock.start();
    for (QTimer *timer : {&m_refreshCloses, &m_resubscribe, &m_chartFetch, &m_chartRefresh, &m_idle, &m_probeTimeout, &m_lookUp})
        timer->setSingleShot(true);
    setDebounceInterval(300);
    setProbeIntervals(30000, 5000);
    connect(&m_chartFetch, &QTimer::timeout, this, &Backend::requestChart);
    connect(&m_chartRefresh, &QTimer::timeout, this, &Backend::showChart);
    connect(&m_idle, &QTimer::timeout, this, &Backend::probe);
    connect(&m_probeTimeout, &QTimer::timeout, this, [this] { setState(ConnectionState::Degraded); });
    connect(&m_lookUp, &QTimer::timeout, this, &Backend::lookUp);
    connect(&m_resubscribe, &QTimer::timeout, this, &Backend::subscribeMissing);
    connect(&m_refreshCloses, &QTimer::timeout, this, [this] {
        if (online() && !m_staleClose.isEmpty())
            m_source->fetchQuotes(m_staleClose.values());
    });
    connect(&m_watchlist, &WatchlistModel::dataChanged, this, [this](const QModelIndex &first, const QModelIndex &last) {
        const int row = m_watchlist.indexOf(m_selected);
        if (row >= first.row() && row <= last.row())
            emit selectedQuoteChanged();
    });

    if (m_source) {
        connect(m_source, &QuoteSource::connectionStateChanged, this, &Backend::onSourceState);
        connect(m_source, &QuoteSource::quotePackagesReceived, this, [this](const QStringList &names) {
            m_quotePackages = names;
            emit quotePackagesChanged();
        });
        connect(m_source, &QuoteSource::quotesSubscribed, this, &Backend::onSubscribed);
        connect(m_source, &QuoteSource::quotesReceived, this, &Backend::onQuotes);
        connect(m_source, &QuoteSource::quotePushed, this, &Backend::onPush);
        connect(m_source, &QuoteSource::staticInfoReceived, this, &Backend::onStaticInfo);
        connect(m_source, &QuoteSource::dailyCandlesReceived, this, &Backend::onDailyCandles);
        connect(m_source, &QuoteSource::intradayReceived, this, &Backend::onIntraday);
        connect(m_source, &QuoteSource::requestFailed, this, &Backend::onRequestFailed);
    }
    loadWatchlist(legacyWatchlist.isEmpty() ? m_dataDirectory + "/watchlist.json" : legacyWatchlist);
    m_selected = m_watchlist.symbols().value(0);
}

void Backend::setDebounceInterval(int ms) {
    m_chartFetch.setInterval(ms);
    m_lookUp.setInterval(ms);
}

void Backend::setProbeIntervals(int idleMs, int timeoutMs) {
    m_idleMs = idleMs;
    m_probeTimeout.setInterval(timeoutMs);
}

// ---- Connection ----

bool Backend::online() const {
    return m_source && (m_state == ConnectionState::Connected || m_state == ConnectionState::Degraded);
}

void Backend::start() {
    if (m_source)
        m_source->connectSource();
}

void Backend::retryConnection() {
    if (!m_source)
        return;
    setError({});
    setStorageError({});
    m_source->disconnectSource();
    m_source->connectSource();
}

QString Backend::statusMessage() const {
    switch (m_state) {
    case ConnectionState::Disconnected: return tr("Not connected");
    case ConnectionState::Connecting: return tr("Connecting…");
    case ConnectionState::Connected: return tr("Connected");
    case ConnectionState::Degraded: return tr("Connection lost, prices may be old");
    case ConnectionState::MissingCredentials:
        return tr("Add your Longbridge keys to %1").arg("~/.config/omatick/longbridge.env");
    case ConnectionState::AuthError: return tr("Longbridge refused the keys, they may have expired");
    }
    return {};
}

void Backend::setState(ConnectionState state) {
    if (m_state == state)
        return;
    m_state = state;
    emit connectionStateChanged();
}

void Backend::setError(const QString &error, const QString &context) {
    const QString before = errorMessage();
    m_error = error;
    m_errorContext = context;
    if (errorMessage() != before)
        emit errorMessageChanged();
}

void Backend::clearError(const QString &context) {
    if (m_errorContext == context)
        setError({});
}

void Backend::setStorageError(const QString &error) {
    const QString before = errorMessage();
    m_storageError = error;
    if (errorMessage() != before)
        emit errorMessageChanged();
}

void Backend::onSourceState(ConnectionState state, const QString &message) {
    // Whatever was asked of the previous connection won't be answered.
    m_subscribed.clear();
    m_subscribing.clear();
    m_subscribeTries = 0;
    m_resubscribe.stop();
    m_watchlist.setSubscribed(m_watchlist.symbols(), false);
    m_dailyPending.clear();
    m_intradayPending.clear();
    m_probeTimeout.stop();
    m_idle.stop();
    setState(state);
    if (state != ConnectionState::Connecting)
        setError(message);
    if (state != ConnectionState::Connected)
        return;

    if (const QStringList symbols = m_watchlist.symbols(); !symbols.isEmpty()) {
        m_source->fetchStaticInfo(symbols);
        m_source->fetchQuotes(symbols);
        subscribeMissing();
    }
    m_lastHeard = m_clock.elapsed();
    scheduleProbe();
    reloadCharts();
    if (!m_lookingUp.isEmpty())
        lookUp();
}

void Backend::subscribe(const QStringList &symbols) {
    m_subscribing.unite({symbols.begin(), symbols.end()});
    m_source->subscribeQuotes(symbols);
}

void Backend::subscribeMissing() {
    QStringList missing;
    for (const QString &symbol : m_watchlist.symbols())
        if (!m_subscribed.contains(symbol) && !m_subscribing.contains(symbol))
            missing << symbol;
    if (missing.isEmpty() || !online())
        return;
    // One symbol the server refuses fails all those asked for with it, so
    // further tries split them, into few enough requests for the rate limit.
    const qsizetype size = m_subscribeTries == 0 ? missing.size() : (missing.size() + 9) / 10;
    for (qsizetype i = 0; i < missing.size(); i += size)
        subscribe(missing.mid(i, size));
}

void Backend::onSubscribed(const QStringList &symbols) {
    QStringList unwanted;
    for (const QString &symbol : symbols) {
        m_subscribing.remove(symbol);
        if (m_watchlist.indexOf(symbol) >= 0)
            m_subscribed << symbol;
        else
            unwanted << symbol; // Removed from the list meanwhile.
    }
    if (!unwanted.isEmpty())
        m_source->unsubscribeQuotes(unwanted);
    m_watchlist.setSubscribed(symbols, true);
    settleSubscriptions();
}

// Once every listed symbol is pushed there is nothing left to try again.
void Backend::settleSubscriptions() {
    if (m_subscribed.size() != m_watchlist.rowCount())
        return;
    m_subscribeTries = 0;
    m_resubscribe.stop();
    clearError("subscribe");
}

// Silence is normal when the markets are closed, and also what a dead
// connection sounds like, so after a while of it a request tells them apart.
void Backend::scheduleProbe() {
    if (online() && m_windowVisible)
        m_idle.start(int(std::max<qint64>(0, m_idleMs - (m_clock.elapsed() - m_lastHeard))));
    else
        m_idle.stop();
}

void Backend::probe() {
    if (m_clock.elapsed() - m_lastHeard < m_idleMs) {
        scheduleProbe(); // A push came in since the timer was set.
        return;
    }
    const QStringList symbols = m_watchlist.symbols();
    if (!symbols.isEmpty() && !m_probeTimeout.isActive()) {
        m_probeTimeout.start();
        m_source->fetchQuotes(symbols);
    }
    m_idle.start(m_idleMs);
}

void Backend::heardFromSource() {
    m_lastHeard = m_clock.elapsed();
    m_probeTimeout.stop();
    if (m_state != ConnectionState::Degraded)
        return;
    setState(ConnectionState::Connected);
    setError({});
    m_dailyPending.clear();
    m_intradayPending.clear();
    reloadCharts();
}

void Backend::onRequestFailed(const QString &context, const QString &message) {
    const QString detail = context.section(':', 1);
    if (context == "quotes") {
        if (m_probeTimeout.isActive()) {
            m_probeTimeout.stop();
            setState(ConnectionState::Degraded);
        }
        refreshStaleCloses();
    } else if (context.startsWith("staticInfo:")) {
        // A lookup's failure belongs in the search, and an old one's nowhere.
        if (const quint64 request = detail.toULongLong(); request != 0) {
            if (request == m_query) {
                m_adding.clear();
                showSearch({}, tr("The lookup failed, try again"));
            }
            return;
        }
    } else if (context.startsWith("subscribe:")) {
        QStringList symbols = detail.split(',');
        for (const QString &symbol : std::as_const(symbols))
            m_subscribing.remove(symbol);
        if (!m_resubscribe.isActive())
            m_resubscribe.start(retryDelay(m_subscribeTries++));
        if (symbols.size() > 3)
            symbols = symbols.mid(0, 3) << "…";
        setError(tr("No live prices for %1: %2").arg(symbols.join(", "), message), "subscribe");
        return;
    } else if (context.startsWith("dailyCandles:")) {
        m_dailyPending.remove(detail);
    } else if (context.startsWith("intraday:")) {
        m_intradayPending.remove(detail);
    }
    setError(message, context);
}

// ---- Quotes ----

void Backend::onQuotes(const QVector<QuoteSnapshot> &quotes) {
    heardFromSource();
    clearError("quotes");
    for (const QuoteSnapshot &quote : quotes) {
        m_watchlist.applySnapshot(quote);
        // Still unknown when the snapshot was from the day before.
        if (m_watchlist.quote(quote.symbol).prevClose > 0)
            m_staleClose.remove(quote.symbol);
        updateDailyTail(quote.symbol);
    }
    refreshStaleCloses();
}

void Backend::refreshStaleCloses() {
    if (m_staleClose.isEmpty())
        m_closeTries = 0;
    else if (!m_refreshCloses.isActive())
        m_refreshCloses.start(retryDelay(m_closeTries++));
}

void Backend::onPush(const QuoteSnapshot &push) {
    heardFromSource();
    const QuoteSnapshot before = m_watchlist.quote(push.symbol);
    if (before.symbol.isEmpty())
        return;
    m_watchlist.applyPush(push);
    if (push.session != TradeSession::Regular || push.timestamp < before.timestamp)
        return;

    if (before.prevClose > 0 && m_watchlist.quote(push.symbol).prevClose <= 0) {
        // Every symbol opens at once, so gather them into one request.
        m_staleClose << push.symbol;
        if (!m_refreshCloses.isActive())
            m_refreshCloses.start(200);
    }
    updateDailyTail(push.symbol);
    if (push.symbol == m_selected)
        updateIntradayTail(push.timestamp);
}

void Backend::onStaticInfo(const QVector<StaticSecurityInfo> &infos, quint64 request) {
    QVariantList found;
    SymbolCandidate adding;
    for (const StaticSecurityInfo &info : infos) {
        m_watchlist.applyInfo(info);
        found << QVariantMap{{"symbol", info.symbol}, {"name", info.name}, {"board", info.board}, {"isIndex", info.isIndex},
                             {"listed", m_watchlist.indexOf(info.symbol) >= 0}};
        if (info.symbol == m_adding)
            adding = {info.symbol, info.name, info.board, info.isIndex};
    }
    if (request == 0)
        clearError("staticInfo:0");
    if (request == 0 || request != m_query)
        return;
    if (!adding.symbol.isEmpty())
        addSymbol(adding);
    else if (!found.isEmpty())
        showSearch(found, {});
    else {
        m_adding.clear();
        showSearch({}, m_matches.isEmpty() ? tr("No security found for %1").arg(m_lookingUp.join(" / ")) : QString());
    }
}

// ---- Watchlist ----

void Backend::loadWatchlist(const QString &legacyPath) {
    const QStringList defaults{"700.HK", "AAPL.US", "600519.SH"};
    const auto fill = [this](const QStringList &symbols) {
        for (const QString &symbol : symbols) {
            if (m_watchlist.append(symbol) || symbol.isEmpty() || m_watchlist.indexOf(symbol) >= 0)
                continue;
            // Saving now would drop the rest from the user's file.
            m_dataDirectory.clear();
            setStorageError(tr("The saved watchlist has more than %1 symbols. Only the first are shown, and changes aren't saved until it is shorter")
                                .arg(kMaxWatchlistSize));
            return;
        }
    };
    if (m_dataDirectory.isEmpty()) {
        fill(defaults);
        return;
    }

    QFile file(m_dataDirectory + "/symbols.json");
    if (file.exists()) {
        const bool opened = file.open(QIODevice::ReadOnly);
        const QJsonDocument saved = QJsonDocument::fromJson(opened ? file.readAll() : QByteArray());
        file.close();
        if (saved.isArray()) {
            QStringList symbols;
            for (const QJsonValue &symbol : saved.array())
                symbols << symbol.toString();
            fill(symbols);
            return;
        }
        // Set aside rather than overwritten by the next save; if even that
        // fails, nothing is saved.
        const QString aside = file.fileName() + ".broken-" + QString::number(QDateTime::currentSecsSinceEpoch());
        if (!file.rename(aside))
            m_dataDirectory.clear();
        setStorageError(tr("The saved watchlist can't be read"));
        fill(defaults);
        return;
    }

    QFile legacy(legacyPath);
    if (legacy.open(QIODevice::ReadOnly)) {
        QStringList symbols;
        for (const QJsonValue &entry : QJsonDocument::fromJson(legacy.readAll()).array())
            symbols << SymbolResolver::convertLegacyWatchlistCode(entry["code"].toString());
        fill(symbols);
        if (m_watchlist.rowCount() > 0) {
            saveWatchlist();
            return;
        }
    }
    fill(defaults);
}

void Backend::saveWatchlist() {
    if (m_dataDirectory.isEmpty())
        return;
    QDir().mkpath(m_dataDirectory);
    QSaveFile file(m_dataDirectory + "/symbols.json");
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(QJsonArray::fromStringList(m_watchlist.symbols())).toJson()) < 0 || !file.commit())
        setStorageError(tr("The watchlist can't be saved: %1").arg(file.errorString()));
    else
        setStorageError({});
}

void Backend::selectSymbol(const QString &symbol) {
    if (symbol == m_selected || (!symbol.isEmpty() && m_watchlist.indexOf(symbol) < 0))
        return;
    m_selected = symbol;
    m_intradayMinute = 0;
    emit selectedSymbolChanged();
    emit selectedQuoteChanged();
    showChart();
    m_chartFetch.start();
}

void Backend::selectOffset(int offset) {
    const int rows = m_watchlist.rowCount();
    if (rows > 0)
        selectSymbol(m_watchlist.symbols().at(std::clamp(m_watchlist.indexOf(m_selected) + offset, 0, rows - 1)));
}

void Backend::removeSymbol(const QString &symbol) {
    const int row = m_watchlist.indexOf(symbol);
    if (row < 0)
        return;
    m_watchlist.remove(symbol);
    saveWatchlist();
    m_daily.remove(symbol);
    m_intraday.remove(symbol);
    m_staleClose.remove(symbol);
    if (m_subscribed.remove(symbol) && online())
        m_source->unsubscribeQuotes({symbol});
    settleSubscriptions();
    if (symbol == m_selected) {
        const QStringList left = m_watchlist.symbols();
        selectSymbol(left.value(std::min<qsizetype>(row, left.size() - 1)));
    }
}

void Backend::addSymbol(const SymbolCandidate &found) {
    ++m_query; // Whatever is still being looked up is no longer wanted.
    m_matches.clear();
    m_lookingUp.clear();
    m_adding.clear();
    if (m_watchlist.indexOf(found.symbol) < 0 && m_watchlist.rowCount() >= kMaxWatchlistSize) {
        setSearch({}, tr("The list is full: Longbridge allows %1 symbols. Remove one first").arg(kMaxWatchlistSize));
        return;
    }
    setSearch({}, {});
    if (m_watchlist.append(found.symbol)) {
        m_watchlist.applyInfo({found.symbol, found.name, {}, {}, found.board, found.isIndex});
        saveWatchlist();
        if (online()) {
            m_source->fetchQuotes({found.symbol});
            if (!m_subscribing.contains(found.symbol))
                subscribe({found.symbol});
        }
    }
    selectSymbol(found.symbol);
    emit symbolAdded(found.symbol);
}

// ---- Search ----

void Backend::setSearch(const QVariantList &candidates, const QString &hint) {
    if (m_candidates == candidates && m_hint == hint)
        return;
    m_candidates = candidates;
    m_hint = hint;
    emit searchChanged();
}

void Backend::showSearch(const QVariantList &found, const QString &hint) {
    QVariantList all = found;
    for (const QVariant &match : std::as_const(m_matches))
        if (std::none_of(found.begin(), found.end(), [&](const QVariant &other) {
                return other.toMap()["symbol"] == match.toMap()["symbol"];
            }))
            all << match;
    setSearch(all, hint);
}

void Backend::querySymbolInput(const QString &input) {
    const SymbolResolver::Result result = SymbolResolver::resolve(input);
    ++m_query;
    m_adding.clear();
    m_lookingUp = result.symbols;
    m_matches.clear();
    const QString text = input.trimmed();
    for (const QString &symbol : m_watchlist.symbols()) {
        const QString name = m_watchlist.value(symbol, WatchlistModel::NameRole).toString();
        if (!text.isEmpty() && (symbol.contains(text, Qt::CaseInsensitive) || name.contains(text, Qt::CaseInsensitive)))
            m_matches << QVariantMap{{"symbol", symbol}, {"name", name}, {"board", QString()},
                                     {"isIndex", m_watchlist.value(symbol, WatchlistModel::IsIndexRole)}, {"listed", true}};
    }
    if (m_lookingUp.isEmpty()) {
        m_lookUp.stop();
        showSearch({}, m_matches.isEmpty() ? result.error : QString());
        return;
    }
    showSearch({}, online() ? tr("Looking up %1…").arg(m_lookingUp.join(" / ")) : statusMessage());
    m_lookUp.start();
}

void Backend::lookUp() {
    if (online() && !m_lookingUp.isEmpty())
        m_source->fetchStaticInfo(m_lookingUp, m_query);
}

void Backend::addAndSelectSymbol(const QString &input) {
    const QStringList symbols = SymbolResolver::resolve(input).symbols;
    if (symbols.size() == 1) {
        const QString symbol = symbols.first();
        if (m_watchlist.indexOf(symbol) >= 0) {
            addSymbol({symbol, {}, {}, false});
            return;
        }
        for (const QVariant &candidate : std::as_const(m_candidates)) {
            const QVariantMap found = candidate.toMap();
            if (found["symbol"] == symbol) {
                addSymbol({symbol, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
                return;
            }
        }
    }
    querySymbolInput(input);
    if (symbols.size() == 1)
        m_adding = symbols.first();
    m_lookUp.stop();
    lookUp();
}

// ---- Charts ----

void Backend::setChartMode(int mode) {
    const ChartMode next = mode == int(ChartMode::Daily) ? ChartMode::Daily : ChartMode::Intraday;
    if (m_chartMode == next)
        return;
    m_chartMode = next;
    emit chartModeChanged();
    showChart();
    if (!m_chartFetch.isActive())
        requestChart();
}

void Backend::toggleChartMode() {
    setChartMode(int(m_chartMode == ChartMode::Daily ? ChartMode::Intraday : ChartMode::Daily));
}

void Backend::requestChart() {
    if (!online() || m_selected.isEmpty())
        return;
    if (m_chartMode == ChartMode::Intraday)
        fetchIntraday(m_selected);
    else if (!m_daily.contains(m_selected))
        fetchDaily(m_selected);
}

// After a gap in the connection no loaded chart is current. The one on screen
// stays until its replacement arrives.
void Backend::reloadCharts() {
    const QVector<CandleBar> shown = m_daily.value(m_selected);
    m_daily.clear();
    requestChart();
    if (m_chartMode == ChartMode::Daily && !shown.isEmpty())
        m_daily[m_selected] = shown;
}

// Notes a request as under way, or returns false when one already is.
bool Backend::claim(QHash<QString, qint64> &pending, const QString &symbol) {
    const qint64 now = m_clock.elapsed();
    const auto asked = pending.constFind(symbol);
    if (asked != pending.constEnd() && now - *asked < lostRequestMs)
        return false;
    pending[symbol] = now;
    return true;
}

void Backend::fetchDaily(const QString &symbol) {
    if (claim(m_dailyPending, symbol))
        m_source->fetchDailyCandles(symbol);
}

bool Backend::fetchIntraday(const QString &symbol) {
    if (!claim(m_intradayPending, symbol))
        return false;
    m_source->fetchIntraday(symbol);
    return true;
}

void Backend::onDailyCandles(const QString &symbol, const QVector<CandleBar> &bars) {
    m_dailyPending.remove(symbol);
    clearError("dailyCandles:" + symbol);
    if (m_watchlist.indexOf(symbol) < 0)
        return;
    m_daily[symbol] = bars;
    // Pushes may have come in while the request was under way.
    updateDailyTail(symbol);
    if (symbol == m_selected && m_chartMode == ChartMode::Daily)
        showChart();
}

void Backend::onIntraday(const QString &symbol, const QVector<IntradayPoint> &points) {
    m_intradayPending.remove(symbol);
    clearError("intraday:" + symbol);
    if (m_watchlist.indexOf(symbol) < 0)
        return;
    // A reply that was overtaken by a newer one has nothing to add.
    const QVector<IntradayPoint> known = m_intraday.value(symbol);
    if (!known.isEmpty() && (points.isEmpty() || points.last().timestamp < known.last().timestamp))
        return;
    m_intraday[symbol] = points;
    if (symbol == m_selected && m_chartMode == ChartMode::Intraday)
        showChart();
}

// Keeps a loaded daily chart's last bar equal to the regular session's quote,
// and loads the chart again when the quote is from a later day.
void Backend::updateDailyTail(const QString &symbol) {
    const auto daily = m_daily.find(symbol);
    const QuoteSnapshot quote = m_watchlist.quote(symbol);
    // Before the open the exchange already sends quotes, without an open price.
    if (daily == m_daily.end() || daily->isEmpty() || !quote.hasValidQuote || quote.openPrice <= 0
        || quote.highPrice <= 0 || quote.lowPrice <= 0)
        return;

    CandleBar &last = daily->last();
    const QDate barDay = SymbolResolver::exchangeDate(symbol, last.timestamp);
    const QDate quoteDay = SymbolResolver::exchangeDate(symbol, quote.timestamp);
    if (quoteDay == barDay) {
        const CandleBar next{last.timestamp, quote.openPrice, quote.highPrice, quote.lowPrice,
                             quote.lastPrice, quote.volume, quote.turnover};
        if (last == next)
            return;
        last = next;
        if (symbol == m_selected && m_chartMode == ChartMode::Daily)
            chartChanged();
    } else if (quoteDay > barDay) {
        if (symbol != m_selected || m_chartMode != ChartMode::Daily) {
            m_daily.erase(daily); // Loaded again when it is next shown.
            return;
        }
        const qint64 now = m_clock.elapsed();
        const auto asked = m_dailyRefetched.constFind(symbol);
        if (asked != m_dailyRefetched.constEnd() && now - *asked < dailyRefetchMs)
            return;
        m_dailyRefetched[symbol] = now;
        if (online())
            fetchDaily(symbol);
    }
}

// A new minute has its own point, which the server makes. A chart that failed
// to load, or came back empty, is asked for again the same way.
void Backend::updateIntradayTail(std::int64_t timestamp) {
    const std::int64_t minute = timestamp / 60;
    const QVector<IntradayPoint> points = currentIntraday();
    if (m_chartMode != ChartMode::Intraday || !online() || m_chartFetch.isActive() || minute <= m_intradayMinute
        || (!points.isEmpty() && minute <= points.last().timestamp / 60))
        return;
    if (fetchIntraday(m_selected))
        m_intradayMinute = minute;
}

void Backend::setWindowState(bool visible, bool active) {
    const bool shown = visible && !m_windowVisible;
    m_windowVisible = visible;
    m_windowActive = active;
    if (!visible)
        m_chartRefresh.stop();
    else if (shown && m_chartDirty)
        showChart();
    scheduleProbe();
}

void Backend::followWindow(QWindow *window) {
    if (m_window)
        m_window->removeEventFilter(this);
    m_window = window;
    if (!window)
        return;
    window->installEventFilter(this);
    const auto follow = [this, window] { setWindowState(window->isVisible() && window->isExposed(), window->isActive()); };
    connect(window, &QWindow::activeChanged, this, follow);
    connect(window, &QWindow::visibleChanged, this, follow);
}

bool Backend::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Expose)
        setWindowState(m_window->isExposed(), m_window->isActive());
    return QObject::eventFilter(watched, event);
}

// The chart's data changed by itself: redraw it soon, but not on every push.
void Backend::chartChanged() {
    m_chartDirty = true;
    if (!m_windowVisible || m_chartRefresh.isActive())
        return;
    const int interval = m_windowActive ? activeRefreshMs : inactiveRefreshMs;
    m_chartRefresh.start(int(std::clamp<qint64>(m_chartShown + interval - m_clock.elapsed(), 0, interval)));
}

void Backend::showChart() {
    m_chartRefresh.stop();
    m_chartDirty = !m_windowVisible;
    if (m_chartDirty)
        return;
    m_chartShown = m_clock.elapsed();
    ++m_chartRevision;
    emit chartDataChanged();
}

void Backend::retranslate() {
    m_watchlist.retranslate();
    emit connectionStateChanged();
}
