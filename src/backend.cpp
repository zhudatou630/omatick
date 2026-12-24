#include "backend.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>

#include "candleseries.h"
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
constexpr qsizetype undoLimit = 50;

QJsonObject readPreferences(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

using Kind = ChartDrawing::Kind;
constexpr std::array<const char *, 5> kindNames{"trend", "rect", "vline", "channel", "fib"}; // By Kind.

QString kindName(const ChartDrawing &drawing) {
    return QString::fromLatin1(drawing.isHorizontal() ? "hline" : kindNames[size_t(drawing.kind)]);
}

std::optional<Kind> kindOf(const QString &name) {
    const auto found = std::find(kindNames.begin(), kindNames.end(), name);
    return found == kindNames.end() ? std::nullopt : std::optional(Kind(found - kindNames.begin()));
}

bool extends(const ChartDrawing &drawing) {
    return !drawing.isHorizontal() && drawing.kind != Kind::Rect && drawing.kind != Kind::Vertical;
}

// Whether it can be drawn. Puts the earlier end first, and clears what its kind
// doesn't have.
bool settle(ChartDrawing &drawing) {
    if (!std::isfinite(drawing.price1) || drawing.period < 0 || drawing.period > int(ChartPeriod::Month))
        return false;
    if (drawing.isHorizontal()) {
        drawing = {0, drawing.price1};
        return true;
    }
    if (drawing.kind == Kind::Vertical) {
        drawing = {drawing.period, drawing.price1, drawing.time1, drawing.price1, drawing.time1, Kind::Vertical};
        return true;
    }
    if (!extends(drawing))
        drawing.extendRight = false;
    if (drawing.kind != Kind::Channel)
        drawing.offset = 0;
    if (!std::isfinite(drawing.price2) || !std::isfinite(drawing.offset) || drawing.time1 == drawing.time2
        || ((drawing.kind == Kind::Rect || drawing.kind == Kind::Fib) && drawing.price1 == drawing.price2)
        || (drawing.kind == Kind::Channel && drawing.offset == 0))
        return false;
    if (drawing.time1 > drawing.time2) {
        std::swap(drawing.time1, drawing.time2);
        std::swap(drawing.price1, drawing.price2);
    }
    return true;
}

} // namespace

Backend::Backend(QuoteSource *source, const QString &dataDirectory, const QString &legacyWatchlist,
                 const QString &indicatorsDirectory, QObject *parent)
    : QObject(parent), m_source(source), m_dataDirectory(dataDirectory),
      m_indicators(dataDirectory.isEmpty() ? QString() : dataDirectory + "/indicators.json", indicatorsDirectory) {
    m_clock.start();
    for (QTimer *timer : {&m_refreshCloses, &m_resubscribe, &m_chartFetch, &m_chartRefresh, &m_compare, &m_olderRetry, &m_idle, &m_probeTimeout, &m_lookUp})
        timer->setSingleShot(true);
    setDebounceInterval(300);
    setProbeIntervals(30000, 5000);
    setCandleIntervals(5000, 5000);
    connect(&m_compare, &QTimer::timeout, this, &Backend::compareCandles);
    // The chart asks again if it still shows the oldest candles.
    connect(&m_olderRetry, &QTimer::timeout, this, &Backend::showChart);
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
        const QJsonObject preferences = readPreferences(m_preferencesPath);
        const int saved = preferences["appearanceMode"].toInt();
        m_appearance = saved == 1 || saved == 2 ? saved : 0;
        m_showOhlc = preferences["showOhlc"].toBool(true);
        m_showVolume = preferences["showVolume"].toBool(true);
        m_showCrosshair = preferences["showCrosshair"].toBool(true);
        m_showWatermark = preferences["showWatermark"].toBool(false);
        m_showLastPriceLine = preferences["showLastPriceLine"].toBool(true);
        m_showDrawingTools = preferences["showDrawingTools"].toBool(true);
        m_drawingMagnet = preferences["drawingMagnet"].toBool(false);
        m_adjust = preferences["adjustType"] == "none" ? AdjustType::None : AdjustType::Forward;
    }
    loadWatchlist(legacyWatchlist.isEmpty() ? m_dataDirectory + "/watchlist.json" : legacyWatchlist);
    loadDrawings();
    setStorageError("indicators", m_indicators.storageError());
    connect(&m_indicators, &IndicatorEngine::storageErrorChanged, this, &Backend::setStorageError);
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
    m_watchlist.setSubscribed(m_watchlist.symbols(), false);
    m_pending.clear();
    m_refreshingCatalog = false;
    m_compare.stop();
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
    reloadChart();
    if (!m_lookingUp.isEmpty())
        lookUp();
    if (m_searchOpen)
        refreshCatalog();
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
    m_pending.clear();
    reloadChart();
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
    } else if (context.startsWith("history:")) {
        m_pending.remove(context);
        m_olderRetry.start();
        return;
    } else {
        m_pending.remove(context);
        // Comparing goes on with the next push, so one miss isn't worth a word.
        // Nor is a chart that isn't shown: it is asked for again when it is.
        if (context.startsWith("candles:") && context != QuoteSource::candlesContext(m_selected, m_period, fullCount, m_adjust))
            return;
    }
    setError(message, context);
}

// ---- Quotes ----

void Backend::onQuotes(const QVector<QuoteSnapshot> &quotes) {
    heardFromSource();
    clearError("quotes");
    for (const QuoteSnapshot &quote : quotes) {
        const QuoteSnapshot before = m_watchlist.quote(quote.symbol);
        m_watchlist.applySnapshot(quote);
        countQuote(before);
        // Still unknown when the snapshot was from the day before.
        if (m_watchlist.quote(quote.symbol).prevClose > 0)
            m_staleClose.remove(quote.symbol);
    }
    if (updateCandleTail())
        chartChanged();
    refreshStaleCloses();
}

// Counts what the row has now if its regular session moved on. Times are whole
// seconds, so within one it is the content that tells.
void Backend::countQuote(const QuoteSnapshot &before) {
    const QuoteSnapshot now = m_watchlist.quote(before.symbol);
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
    const QuoteSnapshot before = m_watchlist.quote(push.symbol);
    if (before.symbol.isEmpty())
        return;
    m_watchlist.applyPush(push);
    if (push.session != TradeSession::Regular || push.timestamp < before.timestamp)
        return;
    countQuote(before);

    // Unknown on a new day, or since the first snapshot failed. Every symbol
    // opens at once, so they are gathered into one request; one that is waiting
    // already doesn't bring the next try forward.
    if (m_watchlist.quote(push.symbol).prevClose <= 0 && !m_staleClose.contains(push.symbol)) {
        m_staleClose << push.symbol;
        if (!m_refreshCloses.isActive() || m_refreshCloses.remainingTime() > 200)
            m_refreshCloses.start(200);
    }
    if (push.symbol != m_selected)
        return;
    if (updateCandleTail())
        chartChanged();
    if (candles() && !m_compare.isActive())
        m_compare.start(int(std::clamp<qint64>(m_compared + m_compareMs - m_clock.elapsed(), 0, m_compareMs)));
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
            setStorageError("watchlist", tr("The saved watchlist has more than %1 symbols. Only the first are shown, and changes aren't saved until it is shorter")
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
        setStorageError("watchlist", tr("The saved watchlist can't be read"));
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
        setStorageError("watchlist", tr("The watchlist can't be saved: %1").arg(file.errorString()));
    else
        setStorageError("watchlist", {});
}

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

// Keeps any unknown keys in the file.
void Backend::savePreferences() {
    if (m_preferencesPath.isEmpty())
        return;
    QJsonObject preferences = readPreferences(m_preferencesPath);
    preferences["appearanceMode"] = m_appearance;
    preferences["showOhlc"] = m_showOhlc;
    preferences["showVolume"] = m_showVolume;
    preferences["showCrosshair"] = m_showCrosshair;
    preferences["showWatermark"] = m_showWatermark;
    preferences["showLastPriceLine"] = m_showLastPriceLine;
    preferences["showDrawingTools"] = m_showDrawingTools;
    preferences["drawingMagnet"] = m_drawingMagnet;
    preferences["adjustType"] = m_adjust == AdjustType::None ? "none" : "forward";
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
        // Set aside like a broken watchlist.
        if (!file.rename(m_drawingsPath + ".broken-" + QString::number(QDateTime::currentSecsSinceEpoch())))
            m_drawingsPath.clear();
        setStorageError("drawings", tr("The saved drawings can't be read"));
        return;
    }
    const QJsonObject symbols = saved.object();
    constexpr double none = std::numeric_limits<double>::quiet_NaN();
    for (auto symbol = symbols.begin(); symbol != symbols.end(); ++symbol)
        for (const QJsonValue &entry : symbol.value().toArray()) {
            const auto kind = entry["rect"].toBool() ? Kind::Rect : kindOf(entry["kind"].toString("trend"));
            if (!kind)
                continue;
            // Trendlines from before there was a choice all went on to the right.
            ChartDrawing drawing{entry["period"].toInt(-1), entry["p1"].toDouble(none), entry["t1"].toInteger(),
                                 entry["p2"].toDouble(none), entry["t2"].toInteger(),
                                 *kind, entry["extendRight"].toBool(true), entry["offset"].toDouble()};
            if (settle(drawing))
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
                    entry["kind"] = kindName(drawing);
                if (extends(drawing))
                    entry["extendRight"] = drawing.extendRight;
                if (drawing.kind == Kind::Channel)
                    entry["offset"] = drawing.offset;
            }
            entries << entry;
        }
        if (!entries.isEmpty())
            symbols[of.key()] = entries;
    }
    QSaveFile file(m_drawingsPath);
    setStorageError("drawings", saveJson(file, symbols) ? QString() : tr("The drawings can't be saved: %1").arg(file.errorString()));
}

QVariantList Backend::currentDrawings() const {
    QVariantList shown;
    if (!candles())
        return shown;
    const QVector<ChartDrawing> all = m_drawings.value(m_selected);
    for (qsizetype i = 0; i < all.size(); ++i)
        if (const ChartDrawing &drawing = all[i]; drawing.isHorizontal() || drawing.period == int(m_period))
            shown << QVariantMap{{"index", int(i)}, {"kind", kindName(drawing)}, {"period", drawing.period},
                                 {"price1", drawing.price1}, {"time1", qint64(drawing.time1)},
                                 {"price2", drawing.price2}, {"time2", qint64(drawing.time2)},
                                 {"offset", drawing.offset}, {"extendRight", drawing.extendRight}};
    return shown;
}

void Backend::changeDrawings(const QVector<ChartDrawing> &drawings) {
    QVector<ChartDrawing> &current = m_drawings[m_selected];
    if (drawings == current)
        return;
    m_drawingUndo << current;
    if (m_drawingUndo.size() > undoLimit)
        m_drawingUndo.removeFirst();
    current = drawings;
    saveDrawings();
    emit drawingsChanged();
}

void Backend::undoDrawing() {
    if (m_drawingUndo.isEmpty())
        return;
    m_drawings[m_selected] = m_drawingUndo.takeLast();
    saveDrawings();
    emit drawingsChanged();
}

void Backend::addDrawing(ChartDrawing drawing) {
    if (candles() && !m_selected.isEmpty() && settle(drawing))
        changeDrawings(m_drawings.value(m_selected) + QVector{drawing});
}

void Backend::updateDrawing(int index, ChartDrawing drawing) {
    QVector<ChartDrawing> all = m_drawings.value(m_selected);
    if (index < 0 || index >= all.size() || all[index].isHorizontal() != drawing.isHorizontal() || all[index].kind != drawing.kind)
        return;
    drawing.period = all[index].period;
    drawing.extendRight = all[index].extendRight;
    if (!settle(drawing))
        return;
    all[index] = drawing;
    changeDrawings(all);
}

void Backend::addHorizontalLine(double price) {
    addDrawing({0, price});
}

void Backend::addTrendLine(qint64 time1, double price1, qint64 time2, double price2, bool extendRight) {
    addDrawing({int(m_period), price1, time1, price2, time2, Kind::Line, extendRight});
}

void Backend::addShape(const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset, bool extendRight) {
    if (const auto known = kindOf(kind))
        addDrawing({int(m_period), price1, time1, price2, time2, *known, extendRight, offset});
}

void Backend::updateHorizontalLine(int index, double price) {
    updateDrawing(index, {0, price});
}

// Any candle period will do in these two: the drawing keeps its own.
void Backend::updateTrendLine(int index, qint64 time1, double price1, qint64 time2, double price2) {
    updateDrawing(index, {int(ChartPeriod::Day), price1, time1, price2, time2});
}

void Backend::updateShape(int index, const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset) {
    if (const auto known = kindOf(kind))
        updateDrawing(index, {int(ChartPeriod::Day), price1, time1, price2, time2, *known, false, offset});
}

void Backend::toggleDrawingExtend(int index) {
    QVector<ChartDrawing> all = m_drawings.value(m_selected);
    if (index < 0 || index >= all.size() || !extends(all[index]))
        return;
    all[index].extendRight = !all[index].extendRight;
    changeDrawings(all);
}

void Backend::removeDrawing(int index) {
    QVector<ChartDrawing> all = m_drawings.value(m_selected);
    if (index < 0 || index >= all.size())
        return;
    all.removeAt(index);
    changeDrawings(all);
}

void Backend::clearDrawings() {
    if (!candles())
        return;
    QVector<ChartDrawing> all = m_drawings.value(m_selected);
    all.removeIf([this](const ChartDrawing &drawing) { return drawing.isHorizontal() || drawing.period == int(m_period); });
    changeDrawings(all);
}

// ---- Selection ----

void Backend::selectSymbol(const QString &symbol) {
    if (symbol == m_selected || (!symbol.isEmpty() && m_watchlist.indexOf(symbol) < 0))
        return;
    m_selected = symbol;
    m_drawingUndo.clear();
    m_intradayMinute = 0;
    emit selectedSymbolChanged();
    emit selectedQuoteChanged();
    emit drawingsChanged();
    updateCandleTail();
    showChart();
    m_chartFetch.start();
}

void Backend::moveSelected(int offset) {
    if (m_watchlist.move(m_selected, offset))
        saveWatchlist();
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
    // Its drawings stay, for when it is added again.
    m_candles.removeIf([&](const auto &series) { return series.key().startsWith("history:" + symbol + ":"); });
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
            if (found.board.isEmpty()) // From the catalog, which has only names.
                m_source->fetchStaticInfo({found.symbol});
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

void Backend::openSearch() {
    m_searchOpen = true;
    m_chartRefresh.stop(); // Behind the search the chart rests; closing it catches up.
    if (!m_catalogPath.isEmpty())
        m_catalog.loadFromFile(m_catalogPath);
    refreshCatalog();
}

void Backend::closeSearch() {
    m_searchOpen = false;
    querySymbolInput({});
    m_catalog.unload();
    if (m_chartDirty)
        chartChanged();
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
    // A symbol that is being added already needs no other answer.
    if (!m_lastSearchQuery.isEmpty() && m_adding.isEmpty())
        querySymbolInput(m_lastSearchQuery);
}

void Backend::querySymbolInput(const QString &input) {
    const SymbolResolver::Result result = SymbolResolver::resolve(input);
    ++m_query;
    m_adding.clear();
    m_lookingUp = result.symbols;
    m_matches.clear();
    m_lastSearchQuery = input;
    const QString text = input.trimmed();
    const QStringList listed = m_watchlist.symbols();
    QSet<QString> matched;
    for (const SymbolCandidate &found : m_catalog.search(text, {listed.begin(), listed.end()}, 25)) {
        matched << found.symbol;
        m_matches << QVariantMap{{"symbol", found.symbol}, {"name", found.name}, {"board", found.board},
                                 {"isIndex", m_watchlist.value(found.symbol, WatchlistModel::IsIndexRole).toBool()},
                                 {"listed", m_watchlist.indexOf(found.symbol) >= 0}};
    }
    // Letters are as likely initials as a ticker, so once they found something
    // that is the answer. A code that isn't there may still exist: a warrant,
    // which the catalog leaves out, or a listing newer than it.
    const bool isCode = std::any_of(text.begin(), text.end(), [](QChar c) { return c.isDigit() || c == '.'; });
    if (!matched.isEmpty())
        m_lookingUp.removeIf([&](const QString &symbol) { return !isCode || matched.contains(symbol); });
    for (const QString &symbol : listed) {
        const QString name = m_watchlist.value(symbol, WatchlistModel::NameRole).toString();
        if (!text.isEmpty() && !matched.contains(symbol) && (symbol.contains(text, Qt::CaseInsensitive) || name.contains(text, Qt::CaseInsensitive)))
            m_matches << QVariantMap{{"symbol", symbol}, {"name", name}, {"board", QString()},
                                     {"isIndex", m_watchlist.value(symbol, WatchlistModel::IsIndexRole)}, {"listed", true}};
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
        m_source->fetchStaticInfo(m_lookingUp, m_query);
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

void Backend::setChartPeriod(int period) {
    if (period == int(m_period) || period < int(ChartPeriod::Intraday) || period > int(ChartPeriod::Month))
        return;
    m_period = ChartPeriod(period);
    m_drawingUndo.clear();
    if (candles())
        m_lastCandles = m_period;
    emit chartPeriodChanged();
    emit drawingsChanged();
    updateCandleTail();
    showChart();
    if (!m_chartFetch.isActive())
        requestChart();
}

void Backend::setAdjustType(int adjust) {
    if (adjust == int(m_adjust) || (adjust != int(AdjustType::Forward) && adjust != int(AdjustType::None)))
        return;
    m_adjust = AdjustType(adjust);
    if (m_errorContext.startsWith("candles:")) // Of the chart that was shown until now.
        setError({});
    savePreferences();
    emit adjustTypeChanged();
    updateCandleTail();
    showChart();
    requestChart();
}

void Backend::toggleIntraday() {
    setChartPeriod(int(candles() ? ChartPeriod::Intraday : m_lastCandles));
}

void Backend::requestChart() {
    if (!online() || m_selected.isEmpty())
        return;
    if (candles())
        compareCandles(); // What is loaded may have waited unseen for hours.
    else
        fetchIntraday(m_selected);
}

// After a gap in the connection the shown chart may lack more than its end. It
// stays until the reply is joined to it; the others are compared when shown.
void Backend::reloadChart() {
    if (candles() && !m_selected.isEmpty())
        fetchCandles(m_selected, m_period, m_adjust, fullCount);
    else
        requestChart();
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
    if (seriesKey(symbol, period, adjust) == seriesKey())
        m_compared = m_clock.elapsed();
    m_source->fetchCandles(symbol, period, count, adjust);
    return true;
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
    m_compareMissed = !m_windowVisible;
    if (!online() || !candles() || m_selected.isEmpty() || !m_windowVisible || m_chartFetch.isActive())
        return;
    fetchCandles(m_selected, m_period, m_adjust, currentCandles().isEmpty() ? fullCount : compareCount);
}

void Backend::onCandles(const QString &symbol, ChartPeriod period, AdjustType adjust, int count, const QVector<CandleBar> &bars) {
    const QString context = QuoteSource::candlesContext(symbol, period, count, adjust);
    m_pending.remove(context);
    clearError(context);
    const quint64 requested = m_requestVersions.take(context);
    if (m_watchlist.indexOf(symbol) < 0)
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
    if (seriesKey(symbol, period, adjust) != seriesKey())
        return;
    updateCandleTail(); // For pushes that came in while the request was under way.
    if (count != compareCount)
        showChart();
    else if (series.bars != before)
        chartChanged();
}

void Backend::loadOlderCandles() {
    const auto series = m_candles.constFind(seriesKey());
    if (!online() || !candles() || series == m_candles.constEnd() || series->bars.isEmpty() || series->complete
        || m_olderRetry.isActive() || !claim(QuoteSource::historyContext(m_selected, m_period, m_adjust)))
        return;
    m_source->fetchHistoryCandlesBefore(m_selected, m_period, series->bars.first().timestamp, fullCount, m_adjust);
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
    if (!series->complete && seriesKey(symbol, period, adjust) == seriesKey())
        showChart();
}

// Moves the shown chart's last candle to the selected symbol's quote.
bool Backend::updateCandleTail() {
    const auto series = m_candles.find(seriesKey());
    const quint64 version = m_quoteVersions.value(m_selected);
    // A quote the bars already reflect may be older than what the server sent.
    if (!candles() || series == m_candles.end() || !m_subscribed.contains(m_selected) || version <= series->quote)
        return false;
    series->quote = version;
    return candles::applyQuote(series->bars, m_selected, m_period, m_watchlist.quote(m_selected));
}

void Backend::onIntraday(const QString &symbol, const QVector<IntradayPoint> &points) {
    m_pending.remove("intraday:" + symbol);
    clearError("intraday:" + symbol);
    if (m_watchlist.indexOf(symbol) < 0)
        return;
    // A reply that was overtaken by a newer one has nothing to add.
    const QVector<IntradayPoint> known = m_intraday.value(symbol);
    if (!known.isEmpty() && (points.isEmpty() || points.last().timestamp < known.last().timestamp))
        return;
    m_intraday[symbol] = points;
    if (symbol == m_selected && !candles())
        showChart();
}

// A new minute has its own point, which the server makes. A chart that failed
// to load, or came back empty, is asked for again the same way.
void Backend::updateIntradayTail(std::int64_t timestamp) {
    const std::int64_t minute = timestamp / 60;
    const QVector<IntradayPoint> points = currentIntraday();
    if (candles() || !online() || m_chartFetch.isActive() || minute <= m_intradayMinute
        || (!points.isEmpty() && minute <= points.last().timestamp / 60))
        return;
    if (fetchIntraday(m_selected))
        m_intradayMinute = minute;
}

void Backend::setWindowState(bool visible, bool active) {
    const bool shown = visible && !m_windowVisible;
    m_windowVisible = visible;
    m_windowActive = active;
    m_watchlist.setNotificationsPaused(!visible);
    if (!visible)
        m_chartRefresh.stop();
    else if (shown && m_chartDirty)
        showChart();
    if (shown && m_compareMissed)
        compareCandles();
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
    if (!m_windowVisible || m_searchOpen || m_chartRefresh.isActive())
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
