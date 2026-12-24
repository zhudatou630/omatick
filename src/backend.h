#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonValue>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVector>
#include <QWindow>
#include <algorithm>

#include "indicatorengine.h"
#include "markettypes.h"
#include "quotesource.h"
#include "securitycatalog.h"
#include "watchlistmodel.h"

// The app's state: the watchlist, the selected symbol with its charts, and the
// connection to the quote source.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(WatchlistModel *watchlist READ watchlist CONSTANT)

    Q_PROPERTY(QString selectedSymbol READ selectedSymbol NOTIFY selectedSymbolChanged)
    Q_PROPERTY(QString selectedName READ selectedName NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedPrice READ selectedPrice NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedPrevClose READ selectedPrevClose NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedChange READ selectedChange NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedChangePercent READ selectedChangePercent NOTIFY selectedQuoteChanged)
    Q_PROPERTY(QString selectedSessionLabel READ selectedSessionLabel NOTIFY selectedQuoteChanged)
    Q_PROPERTY(bool selectedHasExtended READ selectedHasExtended NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedExtendedPrice READ selectedExtendedPrice NOTIFY selectedQuoteChanged)
    Q_PROPERTY(double selectedExtendedChangePercent READ selectedExtendedChangePercent NOTIFY selectedQuoteChanged)
    Q_PROPERTY(int selectedPriceDecimals READ selectedPriceDecimals NOTIFY selectedQuoteChanged)
    Q_PROPERTY(bool selectedIsIndex READ selectedIsIndex NOTIFY selectedQuoteChanged)
    // Without a known previous close the change is 0 and means nothing.
    Q_PROPERTY(bool selectedHasChange READ selectedHasChange NOTIFY selectedQuoteChanged)
    // Whether quotes are pushed; a connection alone doesn't promise that.
    Q_PROPERTY(bool selectedSubscribed READ selectedSubscribed NOTIFY selectedQuoteChanged)
    Q_PROPERTY(bool selectedHasQuote READ selectedHasQuote NOTIFY selectedQuoteChanged)

    // An omatick::ChartPeriod.
    Q_PROPERTY(int chartPeriod READ chartPeriod WRITE setChartPeriod NOTIFY chartPeriodChanged)
    Q_PROPERTY(QVector<omatick::CandleBar> currentCandles READ currentCandles NOTIFY chartDataChanged)
    Q_PROPERTY(QVector<omatick::IntradayPoint> currentIntraday READ currentIntraday NOTIFY chartDataChanged)
    Q_PROPERTY(quint64 chartRevision READ chartRevision NOTIFY chartDataChanged)

    // 0 follows the system, 1 is light and 2 is dark.
    Q_PROPERTY(int appearanceMode READ appearanceMode NOTIFY appearanceModeChanged)
    // Whether the chart says what the candle under the pointer opened and closed at.
    Q_PROPERTY(bool showOhlc READ showOhlc NOTIFY showOhlcChanged)
    Q_PROPERTY(bool showVolume READ showVolume NOTIFY showVolumeChanged)
    Q_PROPERTY(bool showCrosshair READ showCrosshair NOTIFY showCrosshairChanged)
    Q_PROPERTY(bool showLastPriceLine READ showLastPriceLine NOTIFY showLastPriceLineChanged)
    // The tools beside the chart, and whether drawing snaps to the candles' prices.
    Q_PROPERTY(bool showDrawingTools READ showDrawingTools NOTIFY showDrawingToolsChanged)
    Q_PROPERTY(bool drawingMagnet READ drawingMagnet NOTIFY drawingMagnetChanged)
    Q_PROPERTY(bool showWatermark READ showWatermark NOTIFY showWatermarkChanged)
    // An omatick::AdjustType, for all candles.
    Q_PROPERTY(int adjustType READ adjustType NOTIFY adjustTypeChanged)
    Q_PROPERTY(IndicatorEngine *indicators READ indicators CONSTANT)
    // The selected symbol's drawings that belong on the current period, each with
    // the index the functions below know it by.
    Q_PROPERTY(QVariantList currentDrawings READ currentDrawings NOTIFY drawingsChanged)
    Q_PROPERTY(bool canUndoDrawing READ canUndoDrawing NOTIFY drawingsChanged)

    Q_PROPERTY(int connectionState READ connectionState NOTIFY connectionStateChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY connectionStateChanged)
    // The markets the account gets realtime quotes for, in Longbridge's words.
    Q_PROPERTY(QStringList quotePackages READ quotePackages NOTIFY quotePackagesChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

    Q_PROPERTY(QVariantList searchCandidates READ searchCandidates NOTIFY searchChanged)
    Q_PROPERTY(QString searchHint READ searchHint NOTIFY searchChanged)

public:
    // The source must outlive the backend. Without a data directory the
    // watchlist lives in memory only. The old omatick's watchlist is only ever
    // read, from the data directory's watchlist.json unless told otherwise.
    // Without an indicators directory there are only the built-in indicators.
    explicit Backend(QuoteSource *source = nullptr, const QString &dataDirectory = {},
                     const QString &legacyWatchlist = {}, const QString &indicatorsDirectory = {}, QObject *parent = nullptr);

    WatchlistModel *watchlist() { return &m_watchlist; }
    IndicatorEngine *indicators() { return &m_indicators; }

    QString selectedSymbol() const { return m_selected; }
    QString selectedName() const { return selected(WatchlistModel::NameRole).toString(); }
    double selectedPrice() const { return selected(WatchlistModel::LastPriceRole).toDouble(); }
    double selectedPrevClose() const { return selected(WatchlistModel::PrevCloseRole).toDouble(); }
    double selectedChange() const { return selected(WatchlistModel::ChangeRole).toDouble(); }
    double selectedChangePercent() const { return selected(WatchlistModel::ChangePercentRole).toDouble(); }
    QString selectedSessionLabel() const { return selected(WatchlistModel::SessionLabelRole).toString(); }
    bool selectedHasExtended() const { return selected(WatchlistModel::HasExtendedRole).toBool(); }
    double selectedExtendedPrice() const { return selected(WatchlistModel::ExtendedPriceRole).toDouble(); }
    double selectedExtendedChangePercent() const { return selected(WatchlistModel::ExtendedChangePercentRole).toDouble(); }
    int selectedPriceDecimals() const { return selected(WatchlistModel::PriceDecimalsRole).toInt(); }
    bool selectedIsIndex() const { return selected(WatchlistModel::IsIndexRole).toBool(); }
    bool selectedHasChange() const { return selected(WatchlistModel::HasChangeRole).toBool(); }
    bool selectedSubscribed() const { return selected(WatchlistModel::SubscribedRole).toBool(); }
    bool selectedHasQuote() const { return selected(WatchlistModel::HasValidQuoteRole).toBool(); }

    int chartPeriod() const { return int(m_period); }
    QVector<omatick::CandleBar> currentCandles() const { return m_candles.value(seriesKey()).bars; }
    QVector<omatick::IntradayPoint> currentIntraday() const { return m_intraday.value(m_selected); }
    quint64 chartRevision() const { return m_chartRevision; }

    int appearanceMode() const { return m_appearance; }
    bool showOhlc() const { return m_showOhlc; }
    bool showVolume() const { return m_showVolume; }
    bool showCrosshair() const { return m_showCrosshair; }
    bool showWatermark() const { return m_showWatermark; }
    bool showLastPriceLine() const { return m_showLastPriceLine; }
    bool showDrawingTools() const { return m_showDrawingTools; }
    bool drawingMagnet() const { return m_drawingMagnet; }
    int adjustType() const { return int(m_adjust); }
    QVariantList currentDrawings() const;
    bool canUndoDrawing() const { return !m_drawingUndo.isEmpty(); }
    int connectionState() const { return int(m_state); }
    QString statusMessage() const;
    QStringList quotePackages() const { return m_quotePackages; }
    QString errorMessage() const { return storageError().isEmpty() ? m_error : storageError(); }

    QVariantList searchCandidates() const { return m_candidates; }
    QString searchHint() const { return m_hint; }

    Q_INVOKABLE void start();
    Q_INVOKABLE void selectSymbol(const QString &symbol);
    Q_INVOKABLE void selectNext() { selectOffset(1); }
    Q_INVOKABLE void selectPrevious() { selectOffset(-1); }
    // Moves the selected symbol up (-1) or down (1) in the watchlist.
    Q_INVOKABLE void moveSelected(int offset);
    Q_INVOKABLE void setChartPeriod(int period);
    // Between intraday and the candles shown last.
    Q_INVOKABLE void toggleIntraday();
    // Asks for the candles before the oldest loaded one, unless there are none
    // or they are on their way.
    void loadOlderCandles();
    // The catalog of all securities is in memory only between these two.
    Q_INVOKABLE void openSearch();
    Q_INVOKABLE void closeSearch();
    bool isCatalogLoaded() const { return m_catalog.isLoaded(); }
    // To the opposite of what is shown now, which while following the system is
    // the system's.
    Q_INVOKABLE void toggleAppearance(bool systemIsLight);
    Q_INVOKABLE void resetAppearanceToAuto() { setAppearance(0); }
    Q_INVOKABLE void toggleShowOhlc();
    Q_INVOKABLE void toggleShowVolume();
    Q_INVOKABLE void toggleShowCrosshair();
    Q_INVOKABLE void toggleShowWatermark();
    Q_INVOKABLE void toggleShowLastPriceLine();
    Q_INVOKABLE void toggleShowDrawingTools();
    Q_INVOKABLE void toggleDrawingMagnet();
    Q_INVOKABLE void setAdjustType(int adjust);
    // Drawings go on the selected symbol's candles. Their ends may come in either
    // order; one that is all in one moment, a rectangle, retracement or channel
    // without height, or a price that isn't a number, is ignored. None turns into
    // another kind. A shape is a "rect", "vline", "channel" or "fib"; a vertical
    // line only has the first end, and only a channel the offset.
    Q_INVOKABLE void addHorizontalLine(double price);
    Q_INVOKABLE void addTrendLine(qint64 time1, double price1, qint64 time2, double price2, bool extendRight = false);
    Q_INVOKABLE void addShape(const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0, bool extendRight = false);
    Q_INVOKABLE void updateHorizontalLine(int index, double price);
    Q_INVOKABLE void updateTrendLine(int index, qint64 time1, double price1, qint64 time2, double price2);
    Q_INVOKABLE void updateShape(int index, const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0);
    Q_INVOKABLE void toggleDrawingExtend(int index); // For trendlines, channels and retracements.
    Q_INVOKABLE void removeDrawing(int index);
    Q_INVOKABLE void clearDrawings(); // All of currentDrawings.
    // Takes back the last change since this symbol and period were picked.
    Q_INVOKABLE void undoDrawing();
    // Finds the input in the catalog by code, name or pinyin initials. Without a
    // catalog, or when it lacks the code, the watchlist is searched and the input
    // looked up as a symbol. Looked-up candidates come first; searchHint is empty once the
    // candidates are the answer.
    Q_INVOKABLE void querySymbolInput(const QString &input);
    // Adds a symbol once the source confirms it exists, and selects it. Input
    // that fits two symbols is looked up instead, for the user to choose.
    Q_INVOKABLE void addAndSelectSymbol(const QString &input);
    Q_INVOKABLE void removeSymbol(const QString &symbol);
    Q_INVOKABLE void retryConnection();
    Q_INVOKABLE void setWindowState(bool visible, bool active);
    // Keeps the window state current. QML can't do this itself: on a hidden
    // workspace a window stays visible, and only stops being exposed.
    Q_INVOKABLE void followWindow(QWindow *window);
    bool eventFilter(QObject *watched, QEvent *event) override;
    // Texts made in C++, again after a language switch.
    void retranslate();

    void setDebounceInterval(int ms);
    void setProbeIntervals(int idleMs, int timeoutMs);
    // How long to wait before each further try; the last one repeats.
    void setRetryDelays(const QList<int> &ms) { m_retryDelays = ms; }
    // How often at most the newest candles are compared with the server's, and
    // how long a failed request for older ones rests.
    void setCandleIntervals(int compareMs, int historyRetryMs) {
        m_compareMs = compareMs;
        m_olderRetry.setInterval(historyRetryMs);
    }

signals:
    void selectedSymbolChanged();
    void selectedQuoteChanged();
    void chartPeriodChanged();
    void chartDataChanged();
    void connectionStateChanged();
    void appearanceModeChanged();
    void showOhlcChanged();
    void showVolumeChanged();
    void showCrosshairChanged();
    void showWatermarkChanged();
    void showLastPriceLineChanged();
    void showDrawingToolsChanged();
    void drawingMagnetChanged();
    void adjustTypeChanged();
    void drawingsChanged();
    void errorMessageChanged();
    void quotePackagesChanged();
    void searchChanged();
    void symbolAdded(const QString &symbol);

private:
    QVariant selected(WatchlistModel::Role role) const { return m_watchlist.value(m_selected, role); }
    bool online() const;
    void setState(omatick::ConnectionState state);
    // The context is what failed, so the same thing succeeding clears it.
    void setError(const QString &error, const QString &context = {});
    void clearError(const QString &context);
    // The source is the file: "watchlist", "drawings", "indicators", "prefs", or
    // "indicatorScript" for any script. Only the same one working again clears it.
    void setStorageError(const QString &source, const QString &error);
    QString storageError() const;
    int retryDelay(int tries) const { return m_retryDelays.at(std::min<qsizetype>(tries, m_retryDelays.size() - 1)); }
    void showSearch(const QVariantList &found, const QString &hint);
    void setSearch(const QVariantList &candidates, const QString &hint);

    void loadWatchlist(const QString &legacyPath);
    void saveWatchlist();
    void setAppearance(int mode);
    void savePreferences();
    void loadDrawings();
    void saveDrawings();
    // All changes to the selected symbol's drawings but undoing them.
    void changeDrawings(const QVector<omatick::ChartDrawing> &drawings);
    void addDrawing(omatick::ChartDrawing drawing);
    void updateDrawing(int index, omatick::ChartDrawing drawing);
    void selectOffset(int offset);
    void addSymbol(const omatick::SymbolCandidate &found);
    void lookUp();
    void refreshCatalog();
    void onCatalogReady(bool ok);

    void onSourceState(omatick::ConnectionState state, const QString &message);
    void onQuotes(const QVector<omatick::QuoteSnapshot> &quotes);
    void onPush(const omatick::QuoteSnapshot &push);
    void onStaticInfo(const QVector<omatick::StaticSecurityInfo> &infos, quint64 request);
    void onCandles(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, int count,
                   const QVector<omatick::CandleBar> &bars);
    void onHistoryCandles(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, qint64 oldest,
                          const QVector<omatick::CandleBar> &bars);
    void onIntraday(const QString &symbol, const QVector<omatick::IntradayPoint> &points);
    void onRequestFailed(const QString &context, const QString &message);

    void subscribe(const QStringList &symbols);
    void subscribeMissing();
    void settleSubscriptions();
    void onSubscribed(const QStringList &symbols);
    void refreshStaleCloses();
    void countQuote(const omatick::QuoteSnapshot &before);
    void heardFromSource();
    void scheduleProbe();
    void probe();

    bool candles() const { return m_period != omatick::ChartPeriod::Intraday; }
    static QString seriesKey(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust) { return QuoteSource::historyContext(symbol, period, adjust); }
    QString seriesKey() const { return seriesKey(m_selected, m_period, m_adjust); }
    void requestChart();
    void reloadChart();
    // Notes a request as under way, or returns false when it already is.
    bool claim(const QString &context);
    bool fetchCandles(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, int count);
    bool fetchIntraday(const QString &symbol);
    void compareCandles();
    bool updateCandleTail();
    void updateIntradayTail(std::int64_t timestamp);
    void chartChanged();
    void showChart();

    QPointer<QuoteSource> m_source;
    QString m_dataDirectory;
    QString m_preferencesPath; // Empty to keep them in memory only.
    int m_appearance = 0;
    bool m_showOhlc = true;
    bool m_showVolume = true;
    bool m_showCrosshair = true;
    bool m_showWatermark = false;
    bool m_showLastPriceLine = true;
    bool m_showDrawingTools = true;
    bool m_drawingMagnet = false;
    omatick::AdjustType m_adjust = omatick::AdjustType::Forward;
    QString m_drawingsPath; // Empty to keep them in memory only.
    QHash<QString, QVector<omatick::ChartDrawing>> m_drawings; // By symbol, listed or not.
    QVector<QVector<omatick::ChartDrawing>> m_drawingUndo;     // What the selected symbol had before each change.
    IndicatorEngine m_indicators;
    WatchlistModel m_watchlist;
    QString m_selected;
    omatick::ConnectionState m_state = omatick::ConnectionState::Disconnected;
    QString m_error;
    QString m_errorContext;
    QHash<QString, QString> m_storageErrors; // By source; no reply clears them.
    QStringList m_quotePackages;
    QList<int> m_retryDelays{2000, 5000, 15000, 30000};

    // Kept here because the SDK's own list still names symbols it has dropped.
    QSet<QString> m_subscribed;
    QSet<QString> m_subscribing; // Asked for and not answered yet.
    QTimer m_resubscribe;
    int m_subscribeTries = 0;
    // Traded on a new day, and their previous close isn't known yet.
    QSet<QString> m_staleClose;
    QTimer m_refreshCloses;
    int m_closeTries = 0;

    omatick::ChartPeriod m_period = omatick::ChartPeriod::Intraday;
    omatick::ChartPeriod m_lastCandles = omatick::ChartPeriod::Day;
    struct Series {
        QVector<omatick::CandleBar> bars;
        bool complete = false; // Nothing older exists.
        quint64 quote = 0;     // The m_quoteVersions the last bar already reflects.
    };
    QHash<QString, Series> m_candles; // By seriesKey().
    // Counts each symbol's regular session quotes. A reply is newer than those
    // that came before its request, so only later ones may change it.
    QHash<QString, quint64> m_quoteVersions;
    QHash<QString, quint64> m_requestVersions; // At the request, by its context.
    QHash<QString, QVector<omatick::IntradayPoint>> m_intraday;
    QHash<QString, qint64> m_pending; // Chart requests by context: when, on m_clock.
    QTimer m_compare;                 // Until the newest candles are compared.
    int m_compareMs = 5000;
    qint64 m_compared = 0;
    bool m_compareMissed = false; // Put off because the window was hidden.
    QTimer m_olderRetry;
    std::int64_t m_intradayMinute = 0;       // The last minute asked for.
    quint64 m_chartRevision = 0;
    bool m_chartDirty = false;
    QTimer m_chartFetch;   // Waits until the selection settles.
    QTimer m_chartRefresh; // Limits how often pushes redraw the chart.
    qint64 m_chartShown = 0;
    QElapsedTimer m_clock;

    QPointer<QWindow> m_window;
    bool m_windowVisible = true;
    bool m_windowActive = true;
    QTimer m_idle;
    QTimer m_probeTimeout;
    int m_idleMs = 30000;
    qint64 m_lastHeard = 0;

    QVariantList m_candidates;
    QString m_hint;
    SecurityCatalog m_catalog;
    QString m_catalogPath;
    bool m_searchOpen = false;
    bool m_refreshingCatalog = false;
    QString m_lastSearchQuery;
    QVariantList m_matches; // Known without asking the source.
    QStringList m_lookingUp;
    QString m_adding; // The symbol to add once a lookup confirms it.
    QTimer m_lookUp;
    quint64 m_query = 0; // Tells the current lookup's reply from an older one's.
};
