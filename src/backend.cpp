#include "backend.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>
#include <limits>
#include <tuple>
#include <utility>

#include "candleseries.h"
#include "drawings.h"
#include "jsonfile.h"
#include "symbolresolver.h"

using namespace omatick;

namespace {

constexpr int activeRefreshMs = 200;
constexpr int inactiveRefreshMs = 500;
constexpr int fullCount = 1000;
// The last closed bar, to see that ours still join up, and the current one.
constexpr int compareCount = 2;
// A chart request unanswered for this long is taken for lost.
constexpr qint64 lostRequestMs = 15000;

// To go through while signals are emitted, whose slots may delete some of them.
template <typename T>
QVector<QPointer<T>> alive(const QVector<T *> &objects) {
    return {objects.begin(), objects.end()};
}

// Rather than have the next save overwrite what can't be read. If even that
// fails, nothing may be saved there.
bool setAside(QFile &file) {
    return file.rename(file.fileName() + ".broken-" + QString::number(QDateTime::currentSecsSinceEpoch()));
}

using Kind = ChartDrawing::Kind;

} // namespace

Backend::Backend(QuoteSource *source, const QString &dataDirectory, const QString &legacyWatchlist,
                 const QString &indicatorsDirectory, QObject *parent)
    : QObject(parent), m_source(source), m_dataDirectory(dataDirectory),
      m_indicators(dataDirectory.isEmpty() ? QString() : dataDirectory + "/indicators.json", indicatorsDirectory) {
    m_clock.start();
    for (QTimer *timer : {&m_refreshCloses, &m_resubscribe, &m_unsubscribeAgain, &m_chartRefresh, &m_compare, &m_idle, &m_probeTimeout, &m_lookUp})
        timer->setSingleShot(true);
    setDebounceInterval(300);
    setProbeIntervals(30000, 5000);
    setCandleIntervals(5000, 5000);
    connect(&m_compare, &QTimer::timeout, this, &Backend::compareCandles);
    connect(&m_chartRefresh, &QTimer::timeout, this, &Backend::refreshCharts);
    connect(&m_idle, &QTimer::timeout, this, &Backend::probe);
    connect(&m_probeTimeout, &QTimer::timeout, this, [this] { setState(ConnectionState::Degraded); });
    connect(&m_lookUp, &QTimer::timeout, this, &Backend::lookUp);
    connect(&m_resubscribe, &QTimer::timeout, this, &Backend::subscribeMissing);
    connect(&m_unsubscribeAgain, &QTimer::timeout, this, &Backend::unsubscribeLingering);
    connect(&m_refreshCloses, &QTimer::timeout, this, [this] {
        if (online() && !m_staleClose.isEmpty())
            m_source->fetchQuotes(m_staleClose.values());
    });
    connect(&m_quotes, &QuoteStore::symbolChanged, this, [this](const QString &symbol) {
        for (const auto &chart : alive(m_charts))
            if (chart && chart->symbol() == symbol)
                emit chart->securityChanged();
    });
    connect(&m_primaryChart, &ChartController::symbolChanged, this, &Backend::selectedSymbolChanged);
    connect(&m_primaryChart, &ChartController::securityChanged, this, &Backend::selectedQuoteChanged);
    connect(&m_primaryChart, &ChartController::periodChanged, this, &Backend::chartPeriodChanged);
    connect(&m_primaryChart, &ChartController::adjustTypeChanged, this, &Backend::adjustTypeChanged);
    connect(&m_primaryChart, &ChartController::chartDataChanged, this, &Backend::chartDataChanged);
    connect(&m_primaryChart, &ChartController::drawingsChanged, this, &Backend::drawingsChanged);

    if (m_source) {
        connect(m_source, &QuoteSource::connectionStateChanged, this, &Backend::onSourceState);
        connect(m_source, &QuoteSource::quotePackagesReceived, this, [this](const QStringList &names) {
            m_quotePackages = names;
            emit quotePackagesChanged();
        });
        connect(m_source, &QuoteSource::quotesSubscribed, this, &Backend::onSubscribed);
        connect(m_source, &QuoteSource::quotesUnsubscribed, this, [this](const QStringList &symbols) {
            m_lingering.subtract({symbols.begin(), symbols.end()});
            if (m_lingering.isEmpty())
                m_unsubscribeTries = 0;
        });
        connect(m_source, &QuoteSource::quotesReceived, this, &Backend::onQuotes);
        connect(m_source, &QuoteSource::quotePushed, this, &Backend::onPush);
        connect(m_source, &QuoteSource::staticInfoReceived, this, &Backend::onStaticInfo);
        connect(m_source, &QuoteSource::candlesReceived, this, &Backend::onCandles);
        connect(m_source, &QuoteSource::historyCandlesReceived, this, &Backend::onHistoryCandles);
        connect(m_source, &QuoteSource::intradayReceived, this, &Backend::onIntraday);
        connect(m_source, &QuoteSource::securityCatalogReady, this, &Backend::onCatalogReady);
        connect(m_source, &QuoteSource::requestFailed, this, &Backend::onRequestFailed);
    }
    if (!m_dataDirectory.isEmpty()) {
        m_catalogPath = m_dataDirectory + "/catalog.tsv";
        m_preferencesPath = m_dataDirectory + "/prefs.json";
        m_drawingsPath = m_dataDirectory + "/drawings.json";
        const QJsonObject preferences = readPreferences();
        const int saved = preferences["appearanceMode"].toInt();
        m_appearance = saved == 1 || saved == 2 ? saved : 0;
        m_showOhlc = preferences["showOhlc"].toBool(true);
        m_showVolume = preferences["showVolume"].toBool(true);
        m_logScale = preferences["logScale"].toBool(true);
        m_showCrosshair = preferences["showCrosshair"].toBool(true);
        m_showWatermark = preferences["showWatermark"].toBool(false);
        for (const QJsonValue &code : preferences["ownColors"].toArray())
            keepOwnColor(code.toString());
        m_rightMargin = std::clamp(preferences["rightMargin"].toInt(m_rightMargin), 0, omatick::MaximumRightMargin);
        m_verticalMargin = std::clamp(preferences["verticalMargin"].toInt(m_verticalMargin), 0, omatick::MaximumVerticalMargin);
        m_showLastPriceLine = preferences["showLastPriceLine"].toBool(true);
        m_showDrawingTools = preferences["showDrawingTools"].toBool(true);
        m_drawingMagnet = preferences["drawingMagnet"].toBool(false);
        m_keepDrawingTool = preferences["keepDrawingTool"].toBool(false);
        const QJsonObject drawn = preferences["drawingDefaults"].toObject();
        for (const QString &kind : drawings::kinds()) {
            const QVariantMap saved = drawn[kind].toObject().toVariantMap();
            drawings::Defaults defaults = drawings::defaultsOf(kind);
            drawings::change(defaults.style, saved, kind);
            if (drawings::remembersExtending(kind))
                defaults.extendRight = saved.value("extendRight", defaults.extendRight).toBool();
            if (defaults != drawings::defaultsOf(kind))
                m_drawingDefaults[kind] = defaults;
        }
        m_primaryChart.m_adjust = preferences["adjustType"] == "none" ? AdjustType::None : AdjustType::Forward;
    }
    m_watchlistStore.load(m_dataDirectory, legacyWatchlist.isEmpty() ? m_dataDirectory + "/watchlist.json" : legacyWatchlist);
    if (!m_watchlistStore.storageError().isEmpty())
        setStorageError("watchlist", m_watchlistStore.storageError());
    connect(&m_watchlistStore, &WatchlistStore::storageErrorChanged, this, &Backend::setStorageError);
    connect(&m_watchlistStore, &WatchlistStore::trackedSymbolsChanged, this, [this] {
        if (m_watchlistStore.remainingCapacity() > 0)
            clearError("watchlistLimit");
        reconcileTrackedSymbols();
        emit selectedMembershipChanged();
    });
    connect(&m_watchlistStore, &WatchlistStore::groupsChanged, this, [this] {
        const QStringList undoable = m_groupUndo.keys();
        if (!std::all_of(undoable.begin(), undoable.end(), [this](const QString &id) { return m_watchlistStore.hasGroup(id); }))
            forgetGroupUndo();
        if (!m_importNewGroup && !m_importTargetGroupId.isEmpty()
            && (!m_importPreview.isEmpty() || m_importLoading)
            && !m_watchlistStore.hasGroup(m_importTargetGroupId)) {
            ++m_nextRequest;
            m_importRequest = 0;
            m_importLoading = false;
            m_importRows.clear();
            m_importPreview.clear();
            m_importReadyCount = 0;
            m_importSummary = tr("The selected group no longer exists");
            emit importStateChanged();
        }
        refreshSearchMembership();
        emit selectedMembershipChanged();
    });
    connect(&m_watchlistStore, &WatchlistStore::activeGroupChanged, this, [this] {
        refreshSearchMembership();
        emit selectedMembershipChanged();
        emit groupUndoChanged();
    });
    connect(&m_watchlistStore, &WatchlistStore::groupSymbolsInserted, this, &Backend::forgetGroupUndo);
    connect(&m_watchlistStore, &WatchlistStore::groupSymbolsRemoved, this, &Backend::forgetGroupUndo);
    connect(&m_watchlistStore, &WatchlistStore::groupSymbolMoved, this, &Backend::forgetGroupUndo);
    connect(&m_watchlistStore, &WatchlistStore::groupSymbolsReset, this, &Backend::forgetGroupUndo);
    for (const QString &symbol : m_watchlistStore.allSymbols())
        m_quotes.ensure(symbol);
    loadDrawings();
    setStorageError("indicators", m_indicators.storageError());
    connect(&m_indicators, &IndicatorEngine::storageErrorChanged, this, &Backend::setStorageError);
    m_defaultGroup.m_symbol = m_watchlistStore.activeSymbols().value(0);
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

// The one that matters most.
QString Backend::storageError() const {
    for (const char *source : {"watchlist", "drawings", "indicators", "indicatorScript", "prefs"})
        if (const QString error = m_storageErrors.value(source); !error.isEmpty())
            return error;
    return {};
}

void Backend::setStorageError(const QString &source, const QString &error) {
    const QString before = errorMessage();
    if (error.isEmpty())
        m_storageErrors.remove(source);
    else
        m_storageErrors[source] = error;
    if (errorMessage() != before)
        emit errorMessageChanged();
}

void Backend::onSourceState(ConnectionState state, const QString &message) {
    // Whatever was asked of the previous connection won't be answered.
    m_subscribed.clear();
    m_subscribing.clear();
    m_subscribeTries = 0;
    m_resubscribe.stop();
    m_lingering.clear();
    m_unsubscribeTries = 0;
    m_unsubscribeAgain.stop();
    m_quotes.setSubscribed(m_quotes.symbols(), false);
    m_pending.clear();
    m_refreshingCatalog = false;
    m_compare.stop();
    m_toCompare.clear();
    m_probeTimeout.stop();
    m_idle.stop();
    if (m_importLoading) {
        m_importRequest = ++m_nextRequest;
        m_importLoading = false;
        m_importRows.clear();
        m_importPreview.clear();
        m_importReadyCount = 0;
        m_importSummary = tr("Import verification failed, try again");
        emit importStateChanged();
    }
    setState(state);
    if (state != ConnectionState::Connecting)
        setError(message);
    if (state != ConnectionState::Connected)
        return;

    if (const QStringList symbols = trackedSymbols(); !symbols.isEmpty()) {
        m_source->fetchStaticInfo(symbols);
        m_source->fetchQuotes(symbols);
        reconcileSubscriptions();
    }
    m_lastHeard = m_clock.elapsed();
    scheduleProbe();
    reloadCharts();
    if (!m_lookingUp.isEmpty())
        lookUp();
    if (m_searchOpen)
        refreshCatalog();
}

QStringList Backend::trackedSymbols() const {
    QStringList result = m_watchlistStore.allSymbols();
    QSet<QString> seen(result.cbegin(), result.cend());
    for (const SymbolGroup *group : m_groups) {
        const QString sym = group ? group->symbol() : QString();
        if (!sym.isEmpty() && !seen.contains(sym)) {
            seen.insert(sym);
            result << sym;
        }
    }
    return result;
}

QStringList Backend::wantedSubscriptions() const {
    return trackedSymbols().mid(0, kMaxWatchlistSize);
}

void Backend::reconcileTrackedSymbols() {
    const QStringList desired = trackedSymbols();
    const QSet<QString> desiredSet(desired.cbegin(), desired.cend());

    QStringList newlyAdded;
    for (const QString &symbol : desired) {
        if (m_quotes.ensure(symbol))
            newlyAdded << symbol;
    }
    if (!newlyAdded.isEmpty() && online()) {
        m_source->fetchStaticInfo(newlyAdded);
        m_source->fetchQuotes(newlyAdded);
    }

    const QStringList existing = m_quotes.symbols();
    for (const QString &symbol : existing) {
        if (desiredSet.contains(symbol))
            continue;
        m_quotes.remove(symbol);
        // Drawings stay, for when the symbol is viewed or added again.
        m_candles.removeIf([&](const auto &series) { return series.key().startsWith("history:" + symbol + ":"); });
        m_intraday.remove(symbol);
        m_intradayMinute.remove(symbol);
        m_staleClose.remove(symbol);
        m_quoteVersions.remove(symbol);
    }

    reconcileSubscriptions();
}

void Backend::reconcileSubscriptions() {
    const QStringList wantedList = wantedSubscriptions();
    const QSet<QString> wanted(wantedList.cbegin(), wantedList.cend());

    QStringList unwanted;
    for (auto it = m_subscribed.begin(); it != m_subscribed.end();) {
        if (!wanted.contains(*it)) {
            unwanted << *it;
            it = m_subscribed.erase(it);
        } else {
            ++it;
        }
    }
    if (!unwanted.isEmpty()) {
        if (online())
            m_source->unsubscribeQuotes(unwanted);
        m_quotes.setSubscribed(unwanted, false);
    }

    subscribeMissing();
    settleSubscriptions();
}

void Backend::onGroupSymbolChanged(SymbolGroup *group, const QString &previous, const QString &current) {
    Q_UNUSED(previous);
    Q_UNUSED(current);
    reconcileTrackedSymbols();
    if (group == &m_defaultGroup)
        emit selectedMembershipChanged();
}

void Backend::subscribe(const QStringList &symbols) {
    m_subscribing.unite({symbols.begin(), symbols.end()});
    m_source->subscribeQuotes(symbols);
}

void Backend::subscribeMissing() {
    if (!online())
        return;
    QStringList missing;
    for (const QString &symbol : wantedSubscriptions())
        if (!m_subscribed.contains(symbol) && !m_subscribing.contains(symbol))
            missing << symbol;
    if (missing.isEmpty())
        return;
    // One symbol the server refuses fails all those asked for with it, so
    // further tries split them, into few enough requests for the rate limit.
    const qsizetype size = m_subscribeTries == 0 ? missing.size() : (missing.size() + 9) / 10;
    for (qsizetype i = 0; i < missing.size(); i += size)
        subscribe(missing.mid(i, size));
}

void Backend::onSubscribed(const QStringList &symbols) {
    const QStringList wantedList = wantedSubscriptions();
    const QSet<QString> wanted(wantedList.cbegin(), wantedList.cend());
    QStringList accepted;
    QStringList unwanted;
    for (const QString &symbol : symbols) {
        m_subscribing.remove(symbol);
        if (wanted.contains(symbol)) {
            m_subscribed << symbol;
            accepted << symbol;
        } else {
            unwanted << symbol; // Removed or pushed out of quota meanwhile.
        }
    }
    if (!unwanted.isEmpty()) {
        if (online())
            m_source->unsubscribeQuotes(unwanted);
        m_quotes.setSubscribed(unwanted, false);
    }
    if (!accepted.isEmpty())
        m_quotes.setSubscribed(accepted, true);
    settleSubscriptions();
}

// Once every wanted symbol is pushed there is nothing left to try again.
void Backend::settleSubscriptions() {
    const QStringList wantedList = wantedSubscriptions();
    const QSet<QString> wanted(wantedList.cbegin(), wantedList.cend());
    if (m_subscribed.size() != wanted.size())
        return;
    for (const QString &symbol : wanted)
        if (!m_subscribed.contains(symbol))
            return;
    m_subscribeTries = 0;
    m_resubscribe.stop();
    clearError("subscribe");
}

// Those wanted again meanwhile have been subscribed as any other.
void Backend::unsubscribeLingering() {
    const QStringList wanted = wantedSubscriptions();
    m_lingering.subtract({wanted.begin(), wanted.end()});
    if (const QSet<QString> symbols = std::exchange(m_lingering, {}); symbols.isEmpty())
        m_unsubscribeTries = 0;
    else if (online())
        m_source->unsubscribeQuotes(symbols.values());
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
    const QStringList symbols = trackedSymbols();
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
    m_pending.clear();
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
        // A lookup's or import's failure belongs in its own UI, and an old one's nowhere.
        if (const quint64 request = detail.toULongLong(); request != 0) {
            if (request == m_importRequest) {
                m_importLoading = false;
                m_importRows.clear();
                m_importPreview.clear();
                m_importReadyCount = 0;
                m_importSummary = tr("Import verification failed, try again");
                emit importStateChanged();
            } else if (request == m_searchRequest) {
                m_adding.clear();
                m_opening.clear();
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
    } else if (context.startsWith("unsubscribe:")) {
        const QStringList symbols = detail.split(',');
        m_lingering.unite({symbols.begin(), symbols.end()});
        if (!m_unsubscribeAgain.isActive())
            m_unsubscribeAgain.start(retryDelay(m_unsubscribeTries++));
        return;
    } else if (context.startsWith("history:")) {
        m_pending.remove(context);
        m_olderCooling.insert(context); // The same as its seriesKey().
        QTimer::singleShot(m_historyRetryMs, this, [this, context] {
            m_olderCooling.remove(context);
            // They ask again if they still show the oldest candles.
            for (const auto &chart : showing(context))
                if (chart)
                    showChart(chart);
        });
        return;
    } else {
        m_pending.remove(context);
        // Comparing goes on with the next push, so one miss isn't worth a word.
        // Nor is a chart that isn't shown: it is asked for again when it is.
        if (context.startsWith("candles:") && !isMissed(context))
            return;
    }
    setError(message, context);
}

// ---- Quotes ----

void Backend::onQuotes(const QVector<QuoteSnapshot> &quotes) {
    heardFromSource();
    clearError("quotes");
    for (const QuoteSnapshot &quote : quotes) {
        const QuoteSnapshot before = m_quotes.quote(quote.symbol);
        m_quotes.applySnapshot(quote);
        countQuote(before);
        // Still unknown when the snapshot was from the day before.
        if (m_quotes.quote(quote.symbol).prevClose > 0)
            m_staleClose.remove(quote.symbol);
    }
    for (const ChartController *chart : std::as_const(m_charts))
        updateCandleTail(chart->symbol(), chart->m_period, chart->m_adjust);
    refreshStaleCloses();
}

// Counts what the row has now if its regular session moved on. Times are whole
// seconds, so within one it is the content that tells.
void Backend::countQuote(const QuoteSnapshot &before) {
    const QuoteSnapshot now = m_quotes.quote(before.symbol);
    const auto content = [](const QuoteSnapshot &q) {
        return std::tuple(q.lastPrice, q.openPrice, q.highPrice, q.lowPrice, q.volume, q.turnover);
    };
    if (now.hasValidQuote
        && (now.timestamp > before.timestamp || (now.timestamp == before.timestamp && content(now) != content(before))))
        ++m_quoteVersions[now.symbol];
}

void Backend::refreshStaleCloses() {
    if (m_staleClose.isEmpty())
        m_closeTries = 0;
    else if (!m_refreshCloses.isActive())
        m_refreshCloses.start(retryDelay(m_closeTries++));
}

void Backend::onPush(const QuoteSnapshot &push) {
    heardFromSource();
    const QuoteSnapshot before = m_quotes.quote(push.symbol);
    if (before.symbol.isEmpty())
        return;
    m_quotes.applyPush(push);
    if (push.session != TradeSession::Regular || push.timestamp < before.timestamp)
        return;
    countQuote(before);

    // Unknown on a new day, or since the first snapshot failed. Every symbol
    // opens at once, so they are gathered into one request; one that is waiting
    // already doesn't bring the next try forward.
    if (m_quotes.quote(push.symbol).prevClose <= 0 && !m_staleClose.contains(push.symbol)) {
        m_staleClose << push.symbol;
        if (!m_refreshCloses.isActive() || m_refreshCloses.remainingTime() > 200)
            m_refreshCloses.start(200);
    }
    for (const ChartController *chart : std::as_const(m_charts)) {
        if (chart->symbol() != push.symbol || !chart->showsCandles())
            continue;
        updateCandleTail(push.symbol, chart->m_period, chart->m_adjust);
        m_toCompare.insert(chart->seriesKey());
    }
    if (!m_toCompare.isEmpty() && m_windowVisible && !m_compare.isActive())
        m_compare.start(int(std::clamp<qint64>(m_compared + m_compareMs - m_clock.elapsed(), 0, m_compareMs)));
    updateIntradayTail(push.symbol, push.timestamp);
}

void Backend::onStaticInfo(const QVector<StaticSecurityInfo> &infos, quint64 request) {
    if (request != 0 && request == m_importRequest) {
        handleImportStaticInfo(infos);
        return;
    }
    QVariantList found;
    SymbolCandidate adding;
    SymbolCandidate opening;
    for (const StaticSecurityInfo &info : infos) {
        m_quotes.applyInfo(info);
        found << QVariantMap{{"symbol", info.symbol}, {"name", info.name}, {"board", info.board}, {"isIndex", info.isIndex},
                             {"listed", m_watchlistStore.contains(info.symbol)},
                             {"inActiveGroup", m_watchlistStore.containsInGroup(info.symbol)}};
        if (info.symbol == m_adding)
            adding = {info.symbol, info.name, info.board, info.isIndex};
        if (info.symbol == m_opening)
            opening = {info.symbol, info.name, info.board, info.isIndex};
    }
    if (request == 0)
        clearError("staticInfo:0");
    if (request == 0 || request != m_searchRequest)
        return;
    if (!adding.symbol.isEmpty())
        addSymbol(adding);
    else if (!opening.symbol.isEmpty())
        openSymbol(opening);
    else if (!found.isEmpty())
        showSearch(found, {});
    else {
        m_adding.clear();
        m_opening.clear();
        showSearch({}, m_matches.isEmpty() ? tr("No security found for %1").arg(m_lookingUp.join(" / ")) : QString());
    }
}

// ---- Preferences ----

void Backend::toggleAppearance(bool systemIsLight) {
    const bool light = m_appearance == 0 ? systemIsLight : m_appearance == 1;
    setAppearance(light ? 2 : 1);
}

void Backend::setAppearance(int mode) {
    if (mode == m_appearance)
        return;
    m_appearance = mode;
    emit appearanceModeChanged();
    savePreferences();
}

void Backend::toggleShowOhlc() {
    m_showOhlc = !m_showOhlc;
    emit showOhlcChanged();
    savePreferences();
}

void Backend::setLogScale(bool log) {
    if (log == m_logScale)
        return;
    m_logScale = log;
    emit logScaleChanged();
    savePreferences();
}

void Backend::toggleShowVolume() {
    m_showVolume = !m_showVolume;
    emit showVolumeChanged();
    savePreferences();
}

void Backend::toggleShowCrosshair() {
    m_showCrosshair = !m_showCrosshair;
    emit showCrosshairChanged();
    savePreferences();
}

// Whether it is a color, a new one, and there is room for it.
bool Backend::keepOwnColor(const QString &code) {
    const QColor color = omatick::hexColor(code);
    const QString name = color.name().toUpper();
    if (!color.isValid() || m_ownColors.size() >= MaximumOwnColors || m_ownColors.contains(name))
        return false;
    m_ownColors << name;
    return true;
}

void Backend::addOwnColor(const QString &code) {
    if (!keepOwnColor(code))
        return;
    emit ownColorsChanged();
    savePreferences();
}

void Backend::removeOwnColor(int index) {
    if (index < 0 || index >= m_ownColors.size())
        return;
    m_ownColors.removeAt(index);
    emit ownColorsChanged();
    savePreferences();
}

void Backend::setRightMargin(int percent) {
    percent = std::clamp(percent, 0, omatick::MaximumRightMargin);
    if (percent == m_rightMargin)
        return;
    m_rightMargin = percent;
    emit rightMarginChanged();
    savePreferences();
}

void Backend::setVerticalMargin(int percent) {
    percent = std::clamp(percent, 0, omatick::MaximumVerticalMargin);
    if (percent == m_verticalMargin)
        return;
    m_verticalMargin = percent;
    emit verticalMarginChanged();
    savePreferences();
}

void Backend::toggleShowWatermark() {
    m_showWatermark = !m_showWatermark;
    emit showWatermarkChanged();
    savePreferences();
}

void Backend::toggleShowLastPriceLine() {
    m_showLastPriceLine = !m_showLastPriceLine;
    emit showLastPriceLineChanged();
    savePreferences();
}

void Backend::toggleShowDrawingTools() {
    m_showDrawingTools = !m_showDrawingTools;
    emit showDrawingToolsChanged();
    savePreferences();
}

void Backend::toggleDrawingMagnet() {
    m_drawingMagnet = !m_drawingMagnet;
    emit drawingMagnetChanged();
    savePreferences();
}

void Backend::toggleKeepDrawingTool() {
    m_keepDrawingTool = !m_keepDrawingTool;
    emit keepDrawingToolChanged();
    savePreferences();
}

void Backend::rememberDrawingDefaults(const QString &kind, drawings::Defaults defaults) {
    const drawings::Defaults usual = drawings::defaultsOf(kind);
    if (!drawings::remembersExtending(kind))
        defaults.extendRight = usual.extendRight;
    if (defaults == drawingDefaults(kind))
        return;
    if (defaults == usual)
        m_drawingDefaults.remove(kind);
    else
        m_drawingDefaults[kind] = defaults;
    savePreferences();
    for (const auto &chart : alive(m_charts))
        if (chart)
            emit chart->drawingDefaultsChanged();
}

QJsonObject Backend::readPreferences() {
    QFile file(m_preferencesPath);
    if (!QFileInfo(file).isFile())
        return {};
    const bool opened = file.open(QIODevice::ReadOnly);
    const QJsonDocument saved = QJsonDocument::fromJson(opened ? file.readAll() : QByteArray());
    file.close();
    if (!saved.isObject()) {
        if (!setAside(file))
            m_preferencesPath.clear();
        setStorageError("prefs", tr("The saved settings can't be read"));
    }
    return saved.object();
}

// Keeps any unknown keys in the file.
void Backend::savePreferences() {
    if (m_preferencesPath.isEmpty())
        return;
    QJsonObject preferences = readPreferences();
    if (m_preferencesPath.isEmpty())
        return;
    preferences["appearanceMode"] = m_appearance;
    preferences["showOhlc"] = m_showOhlc;
    preferences["showVolume"] = m_showVolume;
    preferences["logScale"] = m_logScale;
    preferences["showCrosshair"] = m_showCrosshair;
    preferences["showWatermark"] = m_showWatermark;
    preferences["ownColors"] = QJsonArray::fromStringList(m_ownColors);
    preferences["rightMargin"] = m_rightMargin;
    preferences["verticalMargin"] = m_verticalMargin;
    preferences["showLastPriceLine"] = m_showLastPriceLine;
    preferences["showDrawingTools"] = m_showDrawingTools;
    preferences["drawingMagnet"] = m_drawingMagnet;
    preferences["keepDrawingTool"] = m_keepDrawingTool;
    QJsonObject drawn;
    for (auto of = m_drawingDefaults.cbegin(); of != m_drawingDefaults.cend(); ++of) {
        QVariantMap defaults = drawings::toMap(of->style);
        if (drawings::remembersExtending(of.key()))
            defaults["extendRight"] = of->extendRight;
        drawn[of.key()] = QJsonObject::fromVariantMap(defaults);
    }
    if (drawn.isEmpty())
        preferences.remove("drawingDefaults");
    else
        preferences["drawingDefaults"] = drawn;
    preferences["adjustType"] = adjustType() == int(AdjustType::None) ? "none" : "forward";
    QSaveFile file(m_preferencesPath);
    setStorageError("prefs", saveJson(file, preferences) ? QString() : tr("The settings can't be saved: %1").arg(file.errorString()));
}

// ---- Drawings ----

void Backend::loadDrawings() {
    QFile file(m_drawingsPath);
    if (m_drawingsPath.isEmpty() || !file.exists())
        return;
    const bool opened = file.open(QIODevice::ReadOnly);
    const QJsonDocument saved = QJsonDocument::fromJson(opened ? file.readAll() : QByteArray());
    file.close();
    if (!saved.isObject()) {
        if (!setAside(file))
            m_drawingsPath.clear();
        setStorageError("drawings", tr("The saved drawings can't be read"));
        return;
    }
    const QJsonObject symbols = saved.object();
    constexpr double none = std::numeric_limits<double>::quiet_NaN();
    for (auto symbol = symbols.begin(); symbol != symbols.end(); ++symbol)
        for (const QJsonValue &entry : symbol.value().toArray()) {
            const auto kind = entry["rect"].toBool() ? Kind::Rect : drawings::kindOf(entry["kind"].toString("trend"));
            if (!kind)
                continue;
            // Trendlines from before there was a choice all went on to the right.
            ChartDrawing drawing{entry["period"].toInt(-1), entry["p1"].toDouble(none), entry["t1"].toInteger(),
                                 entry["p2"].toDouble(none), entry["t2"].toInteger(),
                                 *kind, entry["extendRight"].toBool(true), entry["offset"].toDouble()};
            drawings::change(drawing.style, entry["style"].toObject().toVariantMap(), drawings::kindName(drawing));
            if (!drawings::settle(drawing))
                continue;
            drawing.id = m_nextDrawingId[symbol.key()]++;
            m_drawings[symbol.key()] << drawing;
        }
}

void Backend::saveDrawings() {
    if (m_drawingsPath.isEmpty())
        return;
    QJsonObject symbols;
    for (auto of = m_drawings.cbegin(); of != m_drawings.cend(); ++of) {
        QJsonArray entries;
        for (const ChartDrawing &drawing : of.value()) {
            QJsonObject entry{{"period", drawing.period}, {"p1", drawing.price1}};
            if (!drawing.isHorizontal()) {
                entry["t1"] = qint64(drawing.time1);
                entry["t2"] = qint64(drawing.time2);
                entry["p2"] = drawing.price2;
                // Those that there have always been are saved as they always were.
                if (drawing.kind == Kind::Rect)
                    entry["rect"] = true;
                else if (drawing.kind != Kind::Line)
                    entry["kind"] = drawings::kindName(drawing);
                if (drawings::extends(drawing))
                    entry["extendRight"] = drawing.extendRight;
                if (drawing.kind == Kind::Channel || drawing.kind == Kind::Ratio)
                    entry["offset"] = drawing.offset;
            }
            if (drawing.style != drawings::defaultsOf(drawings::kindName(drawing)).style)
                entry["style"] = QJsonObject::fromVariantMap(drawings::toMap(drawing.style));
            entries << entry;
        }
        if (!entries.isEmpty())
            symbols[of.key()] = entries;
    }
    QSaveFile file(m_drawingsPath);
    setStorageError("drawings", saveJson(file, symbols) ? QString() : tr("The drawings can't be saved: %1").arg(file.errorString()));
}

void Backend::changeDrawings(const QString &symbol, const QVector<DrawingChange> &changes, const ChartController *actor) {
    if (symbol.isEmpty())
        return;
    QVector<ChartDrawing> all = m_drawings.value(symbol);
    QSet<quint64> changed;
    for (const DrawingChange &change : changes) {
        const auto at = std::lower_bound(all.begin(), all.end(), change.id, [](const ChartDrawing &drawing, quint64 id) { return drawing.id < id; });
        const auto now = at != all.end() && at->id == change.id ? std::optional(*at) : std::nullopt;
        if (now != change.before)
            return;
        if (!change.after)
            all.erase(at);
        else if (now)
            *at = *change.after;
        else
            all.insert(at, *change.after);
        changed << change.id;
    }
    m_drawings[symbol] = all;
    saveDrawings();
    for (ChartController *chart : std::as_const(m_charts)) // All of them before the first is told.
        if (chart != actor && chart->symbol() == symbol)
            chart->dropUndoFor(changed);
    for (const auto &chart : alive(m_charts))
        if (chart && chart->symbol() == symbol)
            emit chart->drawingsChanged();
}

// ---- Selection & Watchlist Actions ----

void Backend::selectSymbol(const QString &symbol) {
    if (symbol == m_defaultGroup.symbol())
        return;
    const bool newlyAdded = !symbol.isEmpty() && m_quotes.ensure(symbol);
    m_defaultGroup.select(symbol);
    reconcileTrackedSymbols();
    if (newlyAdded && online()) {
        m_source->fetchStaticInfo({symbol});
        m_source->fetchQuotes({symbol});
    }
}

void Backend::moveSelected(int offset) {
    const QString sym = selectedSymbol();
    const QStringList symbols = m_watchlistStore.activeSymbols();
    const int idx = symbols.indexOf(sym);
    if (idx < 0)
        return;
    m_watchlistStore.moveSymbol(sym, idx + offset);
}

void Backend::selectOffset(int offset) {
    const QStringList symbols = m_watchlistStore.activeSymbols();
    if (symbols.isEmpty() || offset == 0)
        return;
    const int idx = symbols.indexOf(selectedSymbol());
    if (idx >= 0)
        selectSymbol(symbols.at(std::clamp(idx + offset, 0, int(symbols.size()) - 1)));
    else
        selectSymbol(offset > 0 ? symbols.first() : symbols.last());
}

void Backend::removeSymbol(const QString &symbol, const QString &groupId) {
    if (m_watchlistStore.removeSymbol(symbol, groupId))
        refreshSearchMembership();
}

void Backend::removeSelectedFromActiveGroup() {
    const QString sym = selectedSymbol();
    const QStringList symbols = m_watchlistStore.activeSymbols();
    const int row = symbols.indexOf(sym);
    if (row < 0)
        return;
    if (!m_watchlistStore.removeSymbol(sym))
        return;
    refreshSearchMembership();
    const QStringList remaining = m_watchlistStore.activeSymbols();
    if (!remaining.isEmpty())
        selectSymbol(remaining.at(std::min(row, int(remaining.size()) - 1)));
}

void Backend::toggleSymbolInActiveGroup(const QString &symbol, const QString &name, const QString &board, bool isIndex) {
    if (symbol.isEmpty())
        return;
    if (m_watchlistStore.containsInGroup(symbol)) {
        m_watchlistStore.removeSymbol(symbol);
        refreshSearchMembership();
        return;
    }
    if (!m_watchlistStore.addSymbol(symbol)) {
        if (!m_watchlistStore.contains(symbol) && m_watchlistStore.uniqueSymbolCount() >= kMaxWatchlistSize) {
            const QString msg = tr("The list is full: Longbridge allows %1 symbols. Remove one first").arg(kMaxWatchlistSize);
            if (m_searchOpen)
                setSearch(m_candidates, msg);
            else
                setError(msg, "watchlistLimit");
        }
        return;
    }
    if (!name.isEmpty() && m_quotes.quote(symbol).name.isEmpty())
        m_quotes.applyInfo({symbol, name, {}, {}, board, isIndex});
    refreshSearchMembership();
}

void Backend::toggleSelectedInActiveGroup() {
    if (!selectedSymbol().isEmpty())
        toggleSymbolInActiveGroup(selectedSymbol());
}

void Backend::toggleSymbolInGroup(const QString &symbol, const QString &groupId) {
    if (symbol.isEmpty())
        return;
    if (m_watchlistStore.containsInGroup(symbol, groupId)) {
        m_watchlistStore.removeSymbol(symbol, groupId);
        refreshSearchMembership();
        return;
    }
    if (!m_watchlistStore.addSymbol(symbol, groupId)) {
        if (!m_watchlistStore.contains(symbol) && m_watchlistStore.uniqueSymbolCount() >= kMaxWatchlistSize) {
            setError(tr("The list is full: Longbridge allows %1 symbols. Remove one first").arg(kMaxWatchlistSize),
                     "watchlistLimit");
        }
        return;
    }
    refreshSearchMembership();
}

void Backend::openSymbol(const SymbolCandidate &found) {
    m_searchRequest = ++m_nextRequest;
    m_matches.clear();
    m_lookingUp.clear();
    m_adding.clear();
    m_opening.clear();
    m_lookUp.stop();
    setSearch({}, {});

    const bool newlyAdded = m_quotes.ensure(found.symbol);
    if (!found.name.isEmpty() && (newlyAdded || m_quotes.quote(found.symbol).name.isEmpty() || !found.board.isEmpty()))
        m_quotes.applyInfo({found.symbol, found.name, {}, {}, found.board, found.isIndex});
    m_defaultGroup.select(found.symbol);
    reconcileTrackedSymbols();
    if (newlyAdded && online()) {
        m_source->fetchQuotes({found.symbol});
        if (found.board.isEmpty())
            m_source->fetchStaticInfo({found.symbol});
    }
    emit symbolOpened(found.symbol);
}

void Backend::addSymbol(const SymbolCandidate &found) {
    m_searchRequest = ++m_nextRequest; // Whatever is still being looked up is no longer wanted.
    m_matches.clear();
    m_lookingUp.clear();
    m_adding.clear();
    m_opening.clear();
    m_lookUp.stop();
    if (!m_watchlistStore.contains(found.symbol) && m_watchlistStore.uniqueSymbolCount() >= kMaxWatchlistSize) {
        setSearch({}, tr("The list is full: Longbridge allows %1 symbols. Remove one first").arg(kMaxWatchlistSize));
        return;
    }
    setSearch({}, {});
    const bool wasInQuotes = m_quotes.contains(found.symbol);
    m_watchlistStore.addSymbol(found.symbol);
    const bool ensuredByStore = !wasInQuotes && m_quotes.contains(found.symbol);
    const bool ensuredNow = m_quotes.ensure(found.symbol);
    if (!found.name.isEmpty() && (ensuredByStore || ensuredNow || m_quotes.quote(found.symbol).name.isEmpty() || !found.board.isEmpty()))
        m_quotes.applyInfo({found.symbol, found.name, {}, {}, found.board, found.isIndex});
    m_defaultGroup.select(found.symbol);
    reconcileTrackedSymbols();
    if (ensuredNow && online()) {
        m_source->fetchQuotes({found.symbol});
        if (found.board.isEmpty())
            m_source->fetchStaticInfo({found.symbol});
    }
    emit symbolAdded(found.symbol);
    emit symbolOpened(found.symbol);
}

// ---- Several symbols at once ----

bool Backend::editGroups(const QHash<QString, QStringList> &next) {
    QHash<QString, QStringList> before;
    for (auto it = next.cbegin(); it != next.cend(); ++it)
        before[it.key()] = m_watchlistStore.symbolsInGroup(it.key());
    m_editingGroups = true;
    const bool changed = m_watchlistStore.setGroupSymbols(next);
    m_editingGroups = false;
    if (changed) {
        m_groupUndo = before;
        emit groupUndoChanged();
    }
    return changed;
}

void Backend::forgetGroupUndo() {
    if (m_editingGroups || m_groupUndo.isEmpty())
        return;
    m_groupUndo.clear();
    emit groupUndoChanged();
}

void Backend::undoGroupEdit() {
    if (!canUndoGroupEdit())
        return;
    const QHash<QString, QStringList> before = std::exchange(m_groupUndo, {});
    m_watchlistStore.setGroupSymbols(before);
    emit groupUndoChanged();
}

std::pair<QStringList, QStringList> Backend::splitActiveGroup(const QStringList &symbols) const {
    const QSet<QString> wanted(symbols.begin(), symbols.end());
    std::pair<QStringList, QStringList> split;
    for (const QString &symbol : m_watchlistStore.activeSymbols())
        (wanted.contains(symbol) ? split.first : split.second) << symbol;
    return split;
}

int Backend::removeFromActiveGroup(const QStringList &symbols) {
    const auto [these, others] = splitActiveGroup(symbols);
    return editGroups({{m_watchlistStore.activeGroupId(), others}}) ? int(these.size()) : 0;
}

int Backend::moveToTop(const QStringList &symbols) {
    const auto [these, others] = splitActiveGroup(symbols);
    return editGroups({{m_watchlistStore.activeGroupId(), these + others}}) ? int(these.size()) : 0;
}

int Backend::moveToGroup(const QStringList &symbols, const QString &groupId) {
    const QString from = m_watchlistStore.activeGroupId();
    if (groupId == from)
        return 0;
    const auto [these, others] = splitActiveGroup(symbols);
    QStringList target = m_watchlistStore.symbolsInGroup(groupId) + these;
    target.removeDuplicates(); // Keeps those that were there where they are.
    return editGroups({{from, others}, {groupId, target}}) ? int(these.size()) : 0;
}

int Backend::copyToGroup(const QStringList &symbols, const QString &groupId) {
    const QString from = m_watchlistStore.activeGroupId();
    if (groupId == from)
        return 0;
    const QStringList before = m_watchlistStore.symbolsInGroup(groupId);
    QStringList target = before + splitActiveGroup(symbols).first;
    target.removeDuplicates();
    // The active group stays as it is, but is where this is taken back.
    return editGroups({{from, m_watchlistStore.activeSymbols()}, {groupId, target}}) ? int(target.size() - before.size()) : 0;
}

void Backend::sortActiveGroup(const QString &criterion, bool ascending) {
    const QString groupId = m_watchlistStore.activeGroupId();
    const QStringList before = m_watchlistStore.activeSymbols();
    if (before.size() < 2)
        return;

    QStringList sorted = before;
    if (criterion == "symbol") {
        const auto codeOf = [](const QString &sym) {
            const qsizetype dot = sym.lastIndexOf('.');
            return dot > 0 ? sym.left(dot) : sym;
        };
        std::stable_sort(sorted.begin(), sorted.end(), [&](const QString &a, const QString &b) {
            const int cmp = codeOf(a).compare(codeOf(b), Qt::CaseInsensitive);
            if (cmp != 0)
                return ascending ? cmp < 0 : cmp > 0;
            const int fullCmp = a.compare(b, Qt::CaseInsensitive);
            return ascending ? fullCmp < 0 : fullCmp > 0;
        });
    } else if (criterion == "changePercent") {
        std::stable_sort(sorted.begin(), sorted.end(), [&](const QString &a, const QString &b) {
            const bool ha = m_quotes.value(a, QuoteStore::HasChangeRole).toBool();
            const bool hb = m_quotes.value(b, QuoteStore::HasChangeRole).toBool();
            if (ha != hb)
                return ha;
            if (!ha)
                return false;
            const double ca = m_quotes.value(a, QuoteStore::ChangePercentRole).toDouble();
            const double cb = m_quotes.value(b, QuoteStore::ChangePercentRole).toDouble();
            if (ca == cb)
                return false;
            return ascending ? ca < cb : ca > cb;
        });
    } else {
        return;
    }

    editGroups({{groupId, sorted}});
}

// ---- Batch Import ----

void Backend::previewImportText(const QString &text, const QString &targetGroupId, bool newGroup) {
    if (text.trimmed().isEmpty()) {
        clearImportPreview();
        return;
    }
    m_importRequest = ++m_nextRequest;
    m_importTargetGroupId = newGroup
        ? QString()
        : (targetGroupId.isEmpty() ? m_watchlistStore.activeGroupId() : targetGroupId);
    m_importNewGroup = newGroup;
    m_importRows.clear();
    m_importPreview.clear();
    m_importReadyCount = 0;

    if (!online()) {
        m_importParsed = {};
        m_importLoading = false;
        m_importSummary = tr("Connect to verify symbols before importing");
        emit importStateChanged();
        return;
    }

    m_importParsed = SymbolResolver::parseImportText(text);
    QStringList uniqueCandidates;
    QSet<QString> seen;
    for (const SymbolResolver::ImportCandidate &cand : std::as_const(m_importParsed.candidates)) {
        for (const QString &sym : cand.symbols) {
            if (!seen.contains(sym)) {
                seen.insert(sym);
                uniqueCandidates << sym;
            }
        }
    }

    if (uniqueCandidates.isEmpty()) {
        m_importLoading = false;
        for (const QString &raw : std::as_const(m_importParsed.unsupported)) {
            ImportRow row;
            row.raw = raw;
            row.unsupported = true;
            m_importRows.push_back(std::move(row));
        }
        rebuildImportPreview();
        emit importStateChanged();
        return;
    }

    m_importLoading = true;
    m_importSummary = tr("Verifying symbols…");
    emit importStateChanged();
    m_source->fetchStaticInfo(uniqueCandidates, m_importRequest);
}

void Backend::handleImportStaticInfo(const QVector<StaticSecurityInfo> &infos) {
    m_importLoading = false;
    QHash<QString, StaticSecurityInfo> infoBySymbol;
    infoBySymbol.reserve(infos.size());
    for (const StaticSecurityInfo &info : infos)
        infoBySymbol.insert(info.symbol, info);

    m_importRows.clear();
    for (const SymbolResolver::ImportCandidate &cand : std::as_const(m_importParsed.candidates)) {
        ImportRow row;
        row.raw = cand.raw;
        if (cand.symbols.size() == 1) {
            if (const auto it = infoBySymbol.constFind(cand.symbols.first()); it != infoBySymbol.cend()) {
                row.alternatives << *it;
                row.selectedIndex = 0;
            }
        } else {
            QVector<StaticSecurityInfo> hits;
            for (const QString &sym : cand.symbols) {
                if (const auto it = infoBySymbol.constFind(sym); it != infoBySymbol.cend())
                    hits << *it;
            }
            if (hits.size() == 1) {
                row.alternatives = std::move(hits);
                row.selectedIndex = 0;
            } else if (hits.size() >= 2) {
                std::stable_sort(hits.begin(), hits.end(), [](const StaticSecurityInfo &a, const StaticSecurityInfo &b) {
                    const bool aSz = a.symbol.endsWith(QStringLiteral(".SZ"));
                    const bool bSz = b.symbol.endsWith(QStringLiteral(".SZ"));
                    return aSz && !bSz;
                });
                row.alternatives = std::move(hits);
                row.ambiguous = true;
                row.selectedIndex = 0;
            }
        }
        m_importRows.push_back(std::move(row));
    }
    for (const QString &raw : std::as_const(m_importParsed.unsupported)) {
        ImportRow row;
        row.raw = raw;
        row.unsupported = true;
        m_importRows.push_back(std::move(row));
    }

    rebuildImportPreview();
    emit importStateChanged();
}

void Backend::rebuildImportPreview() {
    m_importPreview.clear();
    m_importReadyCount = 0;

    const QString effectiveTarget = m_importNewGroup
        ? QString()
        : (m_importTargetGroupId.isEmpty() ? m_watchlistStore.activeGroupId() : m_importTargetGroupId);
    QSet<QString> targetExisting;
    if (!m_importNewGroup) {
        const QStringList existingList = m_watchlistStore.symbolsInGroup(effectiveTarget);
        targetExisting = QSet<QString>(existingList.cbegin(), existingList.cend());
    }

    const int capacity = m_watchlistStore.remainingCapacity();
    int newUniqueUsed = 0;
    QSet<QString> seenInBatch;
    bool hasDuplicate = false;

    for (const ImportRow &row : std::as_const(m_importRows)) {
        QString status;
        StaticSecurityInfo chosen;
        if (row.unsupported) {
            status = QStringLiteral("unsupported");
        } else if (row.selectedIndex < 0 || row.selectedIndex >= row.alternatives.size()) {
            status = QStringLiteral("notFound");
        } else {
            chosen = row.alternatives[row.selectedIndex];
            if (targetExisting.contains(chosen.symbol) || seenInBatch.contains(chosen.symbol)) {
                status = QStringLiteral("duplicate");
                hasDuplicate = true;
            } else {
                const bool alreadyInStore = m_watchlistStore.contains(chosen.symbol);
                if (!alreadyInStore && newUniqueUsed >= capacity) {
                    status = QStringLiteral("overLimit");
                } else {
                    status = QStringLiteral("ready");
                    seenInBatch.insert(chosen.symbol);
                    if (!alreadyInStore)
                        ++newUniqueUsed;
                    ++m_importReadyCount;
                }
            }
        }

        QVariantList alts;
        if (row.ambiguous) {
            alts.reserve(row.alternatives.size());
            for (const StaticSecurityInfo &alt : row.alternatives) {
                alts << QVariantMap{{"symbol", alt.symbol}, {"name", alt.name},
                                    {"board", alt.board}, {"isIndex", alt.isIndex}};
            }
        }

        m_importPreview << QVariantMap{
            {"raw", row.raw},
            {"symbol", chosen.symbol},
            {"name", chosen.name},
            {"board", chosen.board},
            {"isIndex", chosen.isIndex},
            {"status", status},
            {"ambiguous", row.ambiguous},
            {"alternatives", alts},
        };
    }

    if (m_importReadyCount > 0)
        m_importSummary = tr("%n symbols ready to import", "", m_importReadyCount);
    else if (hasDuplicate)
        m_importSummary = tr("All matched symbols are already in this group");
    else
        m_importSummary = tr("No valid symbols found");
}

void Backend::chooseImportAlternative(int rowIndex, const QString &symbol) {
    if (rowIndex < 0 || rowIndex >= m_importRows.size())
        return;
    ImportRow &row = m_importRows[rowIndex];
    for (int i = 0; i < row.alternatives.size(); ++i) {
        if (row.alternatives[i].symbol == symbol) {
            if (row.selectedIndex == i)
                return;
            row.selectedIndex = i;
            rebuildImportPreview();
            emit importStateChanged();
            return;
        }
    }
}

int Backend::commitImport(const QString &targetGroupId, const QString &newGroupName) {
    const bool wantsNew = !newGroupName.trimmed().isEmpty();
    if (m_importLoading || m_importReadyCount <= 0)
        return 0;
    if (wantsNew != m_importNewGroup)
        return 0;

    QString effectiveGroupId;
    if (!wantsNew) {
        effectiveGroupId = targetGroupId.isEmpty() ? m_watchlistStore.activeGroupId() : targetGroupId;
        if (effectiveGroupId != m_importTargetGroupId || !m_watchlistStore.hasGroup(effectiveGroupId)) {
            ++m_nextRequest;
            m_importRequest = 0;
            m_importLoading = false;
            m_importRows.clear();
            m_importPreview.clear();
            m_importReadyCount = 0;
            m_importSummary = tr("The selected group no longer exists");
            emit importStateChanged();
            return 0;
        }
    }

    QStringList symbols;
    QVector<StaticSecurityInfo> infos;
    const qsizetype count = std::min(m_importRows.size(), m_importPreview.size());
    for (qsizetype i = 0; i < count; ++i) {
        if (m_importPreview[i].toMap().value(QStringLiteral("status")).toString() != QStringLiteral("ready"))
            continue;
        const ImportRow &row = m_importRows[i];
        if (row.selectedIndex < 0 || row.selectedIndex >= row.alternatives.size())
            continue;
        const StaticSecurityInfo &info = row.alternatives[row.selectedIndex];
        symbols << info.symbol;
        infos << info;
    }
    if (symbols.isEmpty())
        return 0;

    if (wantsNew) {
        effectiveGroupId = m_watchlistStore.createGroup(newGroupName, true);
        if (effectiveGroupId.isEmpty())
            return 0;
    }

    const int added = m_watchlistStore.addSymbols(symbols, effectiveGroupId);
    if (added <= 0)
        return 0;
    for (const StaticSecurityInfo &info : std::as_const(infos))
        m_quotes.applyInfo(info);
    reconcileTrackedSymbols();
    clearImportPreview();
    return added;
}

void Backend::clearImportPreview() {
    m_importRequest = ++m_nextRequest;
    const bool hadState = m_importLoading || !m_importPreview.isEmpty() || m_importReadyCount != 0 || !m_importSummary.isEmpty();
    m_importParsed = {};
    m_importRows.clear();
    m_importTargetGroupId.clear();
    m_importNewGroup = false;
    m_importLoading = false;
    m_importPreview.clear();
    m_importReadyCount = 0;
    m_importSummary.clear();
    if (hadState)
        emit importStateChanged();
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

void Backend::refreshSearchMembership() {
    const auto updateList = [this](QVariantList &list) {
        bool changed = false;
        for (QVariant &item : list) {
            QVariantMap map = item.toMap();
            const QString sym = map.value(QStringLiteral("symbol")).toString();
            if (sym.isEmpty())
                continue;
            const bool listed = m_watchlistStore.contains(sym);
            const bool inActive = m_watchlistStore.containsInGroup(sym);
            if (map.value(QStringLiteral("listed")).toBool() != listed
                || map.value(QStringLiteral("inActiveGroup")).toBool() != inActive) {
                map[QStringLiteral("listed")] = listed;
                map[QStringLiteral("inActiveGroup")] = inActive;
                item = map;
                changed = true;
            }
        }
        return changed;
    };
    const bool matchesChanged = updateList(m_matches);
    const bool candidatesChanged = updateList(m_candidates);
    if (matchesChanged || candidatesChanged)
        emit searchChanged();
}

void Backend::openSearch() {
    m_searchOpen = true;
    m_chartRefresh.stop(); // Behind the search the charts rest; closing it catches up.
    if (!m_catalogPath.isEmpty())
        m_catalog.loadFromFile(m_catalogPath);
    refreshCatalog();
}

void Backend::closeSearch() {
    m_searchOpen = false;
    querySymbolInput({});
    m_catalog.unload();
    scheduleRefresh();
}

void Backend::refreshCatalog() {
    if (!online() || m_refreshingCatalog || m_catalogPath.isEmpty()
        || (m_catalog.isLoaded() && !m_catalog.needsRefresh(QDateTime::currentSecsSinceEpoch(), 7 * 86400)))
        return;
    m_refreshingCatalog = true;
    m_source->fetchSecurityCatalog(m_catalogPath);
}

void Backend::onCatalogReady(bool ok) {
    m_refreshingCatalog = false;
    if (!m_searchOpen)
        return;
    if (ok)
        m_catalog.loadFromFile(m_catalogPath);
    // A symbol that is being added or opened already needs no other answer.
    if (!m_lastSearchQuery.isEmpty() && m_adding.isEmpty() && m_opening.isEmpty())
        querySymbolInput(m_lastSearchQuery);
}

void Backend::querySymbolInput(const QString &input) {
    const SymbolResolver::Result result = SymbolResolver::resolve(input);
    m_searchRequest = ++m_nextRequest;
    m_adding.clear();
    m_opening.clear();
    m_lookingUp = result.symbols;
    m_matches.clear();
    m_lastSearchQuery = input;
    const QString text = input.trimmed();
    const QStringList listed = m_watchlistStore.allSymbols();
    const QSet<QString> listedSet(listed.cbegin(), listed.cend());
    QSet<QString> matched;
    for (const SymbolCandidate &found : m_catalog.search(text, listedSet, 25)) {
        matched << found.symbol;
        m_matches << QVariantMap{{"symbol", found.symbol}, {"name", found.name}, {"board", found.board},
                                 {"isIndex", m_quotes.value(found.symbol, QuoteStore::IsIndexRole).toBool()},
                                 {"listed", listedSet.contains(found.symbol)},
                                 {"inActiveGroup", m_watchlistStore.containsInGroup(found.symbol)}};
    }
    // Letters are as likely initials as a ticker, so once they found something
    // that is the answer. A code that isn't there may still exist: a warrant,
    // which the catalog leaves out, or a listing newer than it.
    const bool isCode = std::any_of(text.begin(), text.end(), [](QChar c) { return c.isDigit() || c == '.'; });
    if (!matched.isEmpty())
        m_lookingUp.removeIf([&](const QString &symbol) { return !isCode || matched.contains(symbol); });
    for (const QString &symbol : listed) {
        const QString name = m_quotes.value(symbol, QuoteStore::NameRole).toString();
        if (!text.isEmpty() && !matched.contains(symbol)
            && (symbol.contains(text, Qt::CaseInsensitive) || name.contains(text, Qt::CaseInsensitive)))
            m_matches << QVariantMap{{"symbol", symbol}, {"name", name}, {"board", QString()},
                                     {"isIndex", m_quotes.value(symbol, QuoteStore::IsIndexRole).toBool()},
                                     {"listed", true},
                                     {"inActiveGroup", m_watchlistStore.containsInGroup(symbol)}};
    }
    if (m_lookingUp.isEmpty()) {
        m_lookUp.stop();
        QString hint = result.error;
        if (!result.beijing && !text.isEmpty()) {
            if (!m_matches.isEmpty())
                hint.clear();
            else if (m_catalog.isLoaded())
                hint = tr("No security found for %1").arg(text);
            else if (m_refreshingCatalog)
                hint = tr("The list of securities is still loading…");
        }
        showSearch({}, hint);
        return;
    }
    showSearch({}, online() ? tr("Looking up %1…").arg(m_lookingUp.join(" / ")) : statusMessage());
    m_lookUp.start();
}

void Backend::lookUp() {
    if (online() && !m_lookingUp.isEmpty())
        m_source->fetchStaticInfo(m_lookingUp, m_searchRequest);
}

void Backend::openSymbolInput(const QString &input) {
    for (const QVariant &candidate : std::as_const(m_candidates)) {
        const QVariantMap found = candidate.toMap();
        if (found["symbol"] == input) {
            openSymbol({input, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
            return;
        }
    }
    const QStringList symbols = SymbolResolver::resolve(input).symbols;
    if (symbols.size() == 1) {
        const QString symbol = symbols.first();
        if (isTracked(symbol)) {
            openSymbol({symbol, {}, {}, false});
            return;
        }
        for (const QVariant &candidate : std::as_const(m_candidates)) {
            const QVariantMap found = candidate.toMap();
            if (found["symbol"] == symbol) {
                openSymbol({symbol, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
                return;
            }
        }
    }
    querySymbolInput(input);
    if (symbols.size() == 1) {
        const QString symbol = symbols.first();
        for (const QVariant &candidate : std::as_const(m_candidates)) {
            const QVariantMap found = candidate.toMap();
            if (found["symbol"] == symbol) {
                openSymbol({symbol, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
                return;
            }
        }
        m_opening = symbol;
    }
    m_lookUp.stop();
    lookUp();
}

void Backend::addAndSelectSymbol(const QString &input) {
    // A candidate is a symbol as it is, even one nobody could type.
    for (const QVariant &candidate : std::as_const(m_candidates)) {
        const QVariantMap found = candidate.toMap();
        if (found["symbol"] == input) {
            addSymbol({input, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
            return;
        }
    }
    const QStringList symbols = SymbolResolver::resolve(input).symbols;
    if (symbols.size() == 1) {
        const QString symbol = symbols.first();
        if (isTracked(symbol)) {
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
    if (symbols.size() == 1) {
        const QString symbol = symbols.first();
        for (const QVariant &candidate : std::as_const(m_candidates)) {
            const QVariantMap found = candidate.toMap();
            if (found["symbol"] == symbol) {
                addSymbol({symbol, found["name"].toString(), found["board"].toString(), found["isIndex"].toBool()});
                return;
            }
        }
        m_adding = symbol;
    }
    m_lookUp.stop();
    lookUp();
}

// ---- Charts ----

QVector<QPointer<ChartController>> Backend::showing(const QString &seriesKey) const {
    QVector<QPointer<ChartController>> charts = alive(m_charts);
    charts.removeIf([&](const QPointer<ChartController> &chart) { return chart->seriesKey() != seriesKey; });
    return charts;
}

bool Backend::isMissed(const QString &candlesContext) const {
    return std::any_of(m_charts.begin(), m_charts.end(), [&](const ChartController *chart) {
        return candlesContext == QuoteSource::candlesContext(chart->symbol(), chart->m_period, fullCount, chart->m_adjust);
    });
}

void Backend::onAdjustTypeChanged(ChartController *chart) {
    if (m_errorContext.startsWith("candles:") && !isMissed(m_errorContext)) // Of the chart that was shown until now.
        setError({});
    if (chart == &m_primaryChart)
        savePreferences();
}

void Backend::requestChart(ChartController *chart) {
    // Until its symbol settles; then it is back here.
    if (!online() || chart->symbol().isEmpty() || chart->m_fetchTimer.isActive())
        return;
    if (!chart->showsCandles())
        fetchIntraday(chart->symbol());
    else if (m_windowVisible)
        fetchNewestCandles(chart); // What is loaded may have waited unseen for hours.
    else {
        m_toCompare.insert(chart->seriesKey());
        m_compare.stop(); // They are due as soon as the window is seen.
    }
}

// After a gap in the connection the shown charts may lack more than their end.
// They stay until the reply is joined to them; the others are compared when shown.
void Backend::reloadCharts() {
    for (ChartController *chart : std::as_const(m_charts)) {
        chart->m_fetchTimer.stop(); // This is what it was waiting to do.
        if (chart->showsCandles() && !chart->symbol().isEmpty())
            fetchCandles(chart->symbol(), chart->m_period, chart->m_adjust, fullCount);
        else
            requestChart(chart);
    }
}

bool Backend::claim(const QString &context) {
    const qint64 now = m_clock.elapsed();
    const auto asked = m_pending.constFind(context);
    if (asked != m_pending.constEnd() && now - *asked < lostRequestMs)
        return false;
    m_pending[context] = now;
    return true;
}

bool Backend::fetchCandles(const QString &symbol, ChartPeriod period, AdjustType adjust, int count) {
    const QString context = QuoteSource::candlesContext(symbol, period, count, adjust);
    if (!claim(context))
        return false;
    m_requestVersions[context] = m_quoteVersions.value(symbol);
    if (!showing(seriesKey(symbol, period, adjust)).isEmpty())
        m_compared = m_clock.elapsed();
    m_source->fetchCandles(symbol, period, count, adjust);
    return true;
}

void Backend::fetchNewestCandles(const ChartController *chart) {
    fetchCandles(chart->symbol(), chart->m_period, chart->m_adjust, chart->candles().isEmpty() ? fullCount : compareCount);
}

bool Backend::fetchIntraday(const QString &symbol) {
    if (!claim("intraday:" + symbol))
        return false;
    m_source->fetchIntraday(symbol);
    return true;
}

// Quotes give the current bar its prices, but not its volume or what a
// skipped push would have said, and never start a new bar.
void Backend::compareCandles() {
    if (!m_windowVisible)
        return;
    if (online())
        for (const ChartController *chart : std::as_const(m_charts))
            if (!chart->m_fetchTimer.isActive() && m_toCompare.remove(chart->seriesKey()))
                fetchNewestCandles(chart);
    m_toCompare.clear(); // The rest isn't shown any more, or about to be asked for.
}

void Backend::onCandles(const QString &symbol, ChartPeriod period, AdjustType adjust, int count, const QVector<CandleBar> &bars) {
    const QString context = QuoteSource::candlesContext(symbol, period, count, adjust);
    m_pending.remove(context);
    clearError(context);
    const quint64 requested = m_requestVersions.take(context);
    if (!isTracked(symbol))
        return;
    Series &series = m_candles[seriesKey(symbol, period, adjust)];
    const QVector<CandleBar> before = series.bars;
    if (!candles::splice(series.bars, bars)) {
        if (count == compareCount) {
            fetchCandles(symbol, period, adjust, fullCount);
            return;
        }
        // Even the whole reply doesn't join: a gap, or prices were adjusted,
        // which makes the older bars wrong. They are loaded again when shown.
        series = {bars, false};
    }
    series.quote = requested;
    const auto charts = showing(seriesKey(symbol, period, adjust));
    if (charts.isEmpty())
        return;
    updateCandleTail(symbol, period, adjust); // For pushes that came in while the request was under way.
    const bool changed = series.bars != before;
    for (const auto &chart : charts) {
        if (!chart)
            continue;
        if (count != compareCount)
            showChart(chart);
        else if (changed)
            chartChanged(chart);
    }
}

void Backend::fetchOlderCandles(const QString &symbol, ChartPeriod period, AdjustType adjust) {
    const QString key = seriesKey(symbol, period, adjust);
    const auto series = m_candles.constFind(key);
    if (!online() || series == m_candles.constEnd() || series->bars.isEmpty() || series->complete
        || m_olderCooling.contains(key) || !claim(key))
        return;
    m_source->fetchHistoryCandlesBefore(symbol, period, series->bars.first().timestamp, fullCount, adjust);
}

void Backend::onHistoryCandles(const QString &symbol, ChartPeriod period, AdjustType adjust, qint64 oldest, const QVector<CandleBar> &bars) {
    m_pending.remove(QuoteSource::historyContext(symbol, period, adjust));
    const auto series = m_candles.find(seriesKey(symbol, period, adjust));
    if (series == m_candles.end() || series->bars.isEmpty() || series->bars.first().timestamp != oldest)
        return;
    const qsizetype before = series->bars.size();
    if (!candles::prepend(series->bars, bars)) {
        fetchCandles(symbol, period, adjust, fullCount); // Adjusted since; start over.
        return;
    }
    series->complete = series->bars.size() == before;
    if (!series->complete)
        for (const auto &chart : showing(seriesKey(symbol, period, adjust)))
            if (chart)
                showChart(chart);
}

// Moves the last of some candles to their symbol's quote.
void Backend::updateCandleTail(const QString &symbol, ChartPeriod period, AdjustType adjust) {
    const QString key = seriesKey(symbol, period, adjust);
    const auto series = m_candles.find(key);
    const quint64 version = m_quoteVersions.value(symbol);
    // A quote the bars already reflect may be older than what the server sent.
    if (series == m_candles.end() || !m_subscribed.contains(symbol) || version <= series->quote)
        return;
    series->quote = version;
    if (candles::applyQuote(series->bars, symbol, period, m_quotes.quote(symbol)))
        for (const auto &chart : showing(key))
            chartChanged(chart);
}

void Backend::onIntraday(const QString &symbol, const QVector<IntradayPoint> &points) {
    m_pending.remove("intraday:" + symbol);
    clearError("intraday:" + symbol);
    if (!isTracked(symbol))
        return;
    // A reply that was overtaken by a newer one has nothing to add.
    const QVector<IntradayPoint> known = m_intraday.value(symbol);
    if (!known.isEmpty() && (points.isEmpty() || points.last().timestamp < known.last().timestamp))
        return;
    m_intraday[symbol] = points;
    for (const auto &chart : alive(m_charts))
        if (chart && chart->symbol() == symbol && !chart->showsCandles())
            showChart(chart);
}

// A new minute has its own point, which the server makes. A chart that failed
// to load, or came back empty, is asked for again the same way.
void Backend::updateIntradayTail(const QString &symbol, std::int64_t timestamp) {
    const std::int64_t minute = timestamp / 60;
    const QVector<IntradayPoint> points = m_intraday.value(symbol);
    const bool shown = std::any_of(m_charts.cbegin(), m_charts.cend(), [&](const ChartController *chart) {
        return chart->symbol() == symbol && !chart->showsCandles() && !chart->m_fetchTimer.isActive();
    });
    if (!shown || !online() || minute <= m_intradayMinute.value(symbol)
        || (!points.isEmpty() && minute <= points.last().timestamp / 60))
        return;
    if (fetchIntraday(symbol))
        m_intradayMinute[symbol] = minute;
}

void Backend::setWindowState(bool visible, bool active) {
    const bool shown = visible && !m_windowVisible;
    m_windowVisible = visible;
    m_windowActive = active;
    m_quotes.setNotificationsPaused(!visible);
    if (!visible)
        m_chartRefresh.stop();
    else if (shown) {
        refreshCharts();
        if (!m_compare.isActive()) // Else they aren't due yet.
            compareCandles();
    }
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
void Backend::chartChanged(ChartController *chart) {
    chart->m_dirty = true;
    scheduleRefresh();
}

void Backend::scheduleRefresh() {
    if (!m_windowVisible || m_searchOpen || m_chartRefresh.isActive())
        return;
    const int interval = m_windowActive ? activeRefreshMs : inactiveRefreshMs;
    m_chartRefresh.start(int(std::clamp<qint64>(m_chartShown + interval - m_clock.elapsed(), 0, interval)));
}

void Backend::refreshCharts() {
    for (const auto &chart : alive(m_charts))
        if (chart && chart->m_dirty)
            showChart(chart);
}

// The timer goes on, as other charts may be waiting for it.
void Backend::showChart(ChartController *chart) {
    chart->m_dirty = !m_windowVisible;
    if (chart->m_dirty)
        return;
    m_chartShown = m_clock.elapsed();
    ++chart->m_revision;
    emit chart->chartDataChanged();
}

void Backend::retranslate() {
    m_quotes.retranslate();
    m_watchlistStore.retranslate();
    emit connectionStateChanged();
    if (!m_importRows.isEmpty() && !m_importLoading) {
        rebuildImportPreview();
        emit importStateChanged();
    }
}
