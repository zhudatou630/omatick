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
#include <memory>

#include "chartcontroller.h"
#include "drawings.h"
#include "indicatorengine.h"
#include "markettypes.h"
#include "quotesource.h"
#include "quotestore.h"
#include "securitycatalog.h"
#include "symbolresolver.h"
#include "watchlistmodel.h"
#include "watchliststore.h"

// The app's state: the watchlist, the charts and the groups they show the symbols
// of, and the connection to the quote source. What has to do with the selected
// symbol or its chart is the default group's and the primary chart's.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(WatchlistModel *watchlist READ watchlist CONSTANT)
    Q_PROPERTY(WatchlistStore *watchlists READ watchlists CONSTANT)

    Q_PROPERTY(QString selectedSymbol READ selectedSymbol NOTIFY selectedSymbolChanged)
    Q_PROPERTY(bool selectedInActiveGroup READ selectedInActiveGroup NOTIFY selectedMembershipChanged)
    Q_PROPERTY(bool selectedInWatchlist READ selectedInWatchlist NOTIFY selectedMembershipChanged)
    Q_PROPERTY(QStringList selectedGroups READ selectedGroups NOTIFY selectedMembershipChanged)
    // Whether the last change to several symbols at once can be taken back, and is the active group's.
    Q_PROPERTY(bool canUndoGroupEdit READ canUndoGroupEdit NOTIFY groupUndoChanged)
    Q_PROPERTY(bool importLoading READ importLoading NOTIFY importStateChanged)
    Q_PROPERTY(QVariantList importPreview READ importPreview NOTIFY importStateChanged)
    Q_PROPERTY(int importReadyCount READ importReadyCount NOTIFY importStateChanged)
    Q_PROPERTY(QString importSummary READ importSummary NOTIFY importStateChanged)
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
    Q_PROPERTY(ChartController *primaryChart READ primaryChart CONSTANT)
    Q_PROPERTY(QVector<omatick::CandleBar> currentCandles READ currentCandles NOTIFY chartDataChanged)
    Q_PROPERTY(QVector<omatick::IntradayPoint> currentIntraday READ currentIntraday NOTIFY chartDataChanged)
    Q_PROPERTY(quint64 chartRevision READ chartRevision NOTIFY chartDataChanged)

    // 0 follows the system, 1 is light and 2 is dark.
    Q_PROPERTY(int appearanceMode READ appearanceMode NOTIFY appearanceModeChanged)
    // Whether the chart says what the candle under the pointer opened and closed at.
    Q_PROPERTY(bool showOhlc READ showOhlc NOTIFY showOhlcChanged)
    Q_PROPERTY(bool showVolume READ showVolume NOTIFY showVolumeChanged)
    // Of the main chart's price axis, for the next start.
    Q_PROPERTY(bool logScale READ logScale WRITE setLogScale NOTIFY logScaleChanged)
    Q_PROPERTY(bool showCrosshair READ showCrosshair NOTIFY showCrosshairChanged)
    Q_PROPERTY(bool showLastPriceLine READ showLastPriceLine NOTIFY showLastPriceLineChanged)
    // The tools beside the chart, and whether drawing snaps to the candles' prices.
    Q_PROPERTY(bool showDrawingTools READ showDrawingTools NOTIFY showDrawingToolsChanged)
    Q_PROPERTY(bool drawingMagnet READ drawingMagnet NOTIFY drawingMagnetChanged)
    // Whether a tool stays in hand after it has drawn.
    Q_PROPERTY(bool keepDrawingTool READ keepDrawingTool NOTIFY keepDrawingToolChanged)
    // The user's own colors as "#RRGGBB", to pick from. What has one keeps its code,
    // so it stays as it is when the color is removed here.
    Q_PROPERTY(QStringList ownColors READ ownColors NOTIFY ownColorsChanged)
    Q_PROPERTY(int maximumOwnColors READ maximumOwnColors CONSTANT)
    // In percent, as omatick::DefaultRightMargin.
    Q_PROPERTY(int rightMargin READ rightMargin WRITE setRightMargin NOTIFY rightMarginChanged)
    Q_PROPERTY(int verticalMargin READ verticalMargin WRITE setVerticalMargin NOTIFY verticalMarginChanged)
    Q_PROPERTY(bool showWatermark READ showWatermark NOTIFY showWatermarkChanged)
    // An omatick::AdjustType.
    Q_PROPERTY(int adjustType READ adjustType NOTIFY adjustTypeChanged)
    Q_PROPERTY(IndicatorEngine *indicators READ indicators CONSTANT)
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
    WatchlistStore *watchlists() { return &m_watchlistStore; }
    QuoteStore *quotes() { return &m_quotes; }
    IndicatorEngine *indicators() { return &m_indicators; }

    QString selectedSymbol() const { return m_defaultGroup.symbol(); }
    bool selectedInActiveGroup() const { return !selectedSymbol().isEmpty() && m_watchlistStore.containsInGroup(selectedSymbol()); }
    bool selectedInWatchlist() const { return !selectedSymbol().isEmpty() && m_watchlistStore.contains(selectedSymbol()); }
    QStringList selectedGroups() const { return selectedSymbol().isEmpty() ? QStringList() : m_watchlistStore.groupsForSymbol(selectedSymbol()); }
    bool canUndoGroupEdit() const { return m_groupUndo.contains(m_watchlistStore.activeGroupId()); }
    bool importLoading() const { return m_importLoading; }
    QVariantList importPreview() const { return m_importPreview; }
    int importReadyCount() const { return m_importReadyCount; }
    QString importSummary() const { return m_importSummary; }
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

    SymbolGroup *defaultGroup() { return &m_defaultGroup; }
    ChartController *primaryChart() { return &m_primaryChart; }
    // A group starts without a symbol, and a chart without a group is in the
    // default one. Both may outlive the backend, and then do nothing.
    std::unique_ptr<SymbolGroup> createGroup() { return std::make_unique<SymbolGroup>(this); }
    std::unique_ptr<ChartController> createChart(SymbolGroup *group = nullptr, omatick::ChartPeriod period = omatick::ChartPeriod::Intraday) {
        return std::make_unique<ChartController>(this, group ? group : &m_defaultGroup, period);
    }
    // What the quote store has about a tracked symbol.
    QVariant security(const QString &symbol, WatchlistModel::Role role) const { return m_quotes.value(symbol, role); }
    bool isTracked(const QString &symbol) const { return m_quotes.contains(symbol); }

    int chartPeriod() const { return m_primaryChart.period(); }
    QVector<omatick::CandleBar> currentCandles() const { return m_primaryChart.candles(); }
    QVector<omatick::IntradayPoint> currentIntraday() const { return m_primaryChart.intraday(); }
    quint64 chartRevision() const { return m_primaryChart.chartRevision(); }

    int appearanceMode() const { return m_appearance; }
    bool showOhlc() const { return m_showOhlc; }
    bool showVolume() const { return m_showVolume; }
    bool logScale() const { return m_logScale; }
    void setLogScale(bool log);
    bool showCrosshair() const { return m_showCrosshair; }
    static constexpr int MaximumOwnColors = 8;
    int maximumOwnColors() const { return MaximumOwnColors; }
    QStringList ownColors() const { return m_ownColors; }
    int rightMargin() const { return m_rightMargin; }
    int verticalMargin() const { return m_verticalMargin; }
    bool showWatermark() const { return m_showWatermark; }
    bool showLastPriceLine() const { return m_showLastPriceLine; }
    bool showDrawingTools() const { return m_showDrawingTools; }
    bool drawingMagnet() const { return m_drawingMagnet; }
    bool keepDrawingTool() const { return m_keepDrawingTool; }
    int adjustType() const { return m_primaryChart.adjustType(); }
    int defaultAdjustType() const { return m_primaryChart.adjustType(); }
    QVariantList currentDrawings() const { return m_primaryChart.drawings(); }
    bool canUndoDrawing() const { return m_primaryChart.canUndoDrawing(); }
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
    // Moves the selected symbol up (-1) or down (1) in the active group.
    Q_INVOKABLE void moveSelected(int offset);
    Q_INVOKABLE void setChartPeriod(int period) { m_primaryChart.setPeriod(period); }
    Q_INVOKABLE void toggleIntraday() { m_primaryChart.toggleIntraday(); }
    void loadOlderCandles() { m_primaryChart.loadOlderCandles(); }
    // The catalog of all securities is in memory only between these two.
    Q_INVOKABLE void openSearch();
    Q_INVOKABLE void closeSearch();
    bool isCatalogLoaded() const { return m_catalog.isLoaded(); }
    // To the opposite of what is shown now, which while following the system is
    // the system's.
    Q_INVOKABLE void toggleAppearance(bool systemIsLight);
    Q_INVOKABLE void setAppearance(int mode); // 0 as the system is, 1 light, 2 dark.
    Q_INVOKABLE void resetAppearanceToAuto() { setAppearance(0); }
    Q_INVOKABLE void toggleShowOhlc();
    Q_INVOKABLE void toggleShowVolume();
    Q_INVOKABLE void toggleShowCrosshair();
    Q_INVOKABLE void toggleShowWatermark();
    Q_INVOKABLE void addOwnColor(const QString &code);
    Q_INVOKABLE void removeOwnColor(int index);
    void setRightMargin(int percent);
    void setVerticalMargin(int percent);
    Q_INVOKABLE void toggleShowLastPriceLine();
    Q_INVOKABLE void toggleShowDrawingTools();
    Q_INVOKABLE void toggleDrawingMagnet();
    Q_INVOKABLE void toggleKeepDrawingTool();
    Q_INVOKABLE void setAdjustType(int adjust) { m_primaryChart.setAdjustType(adjust); }
    Q_INVOKABLE void addHorizontalLine(double price) { m_primaryChart.addHorizontalLine(price); }
    Q_INVOKABLE void addTrendLine(qint64 time1, double price1, qint64 time2, double price2, bool extendRight = false) {
        m_primaryChart.addTrendLine(time1, price1, time2, price2, extendRight);
    }
    Q_INVOKABLE void addShape(const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0, bool extendRight = false) {
        m_primaryChart.addShape(kind, time1, price1, time2, price2, offset, extendRight);
    }
    Q_INVOKABLE void updateHorizontalLine(int index, double price) { m_primaryChart.updateHorizontalLine(index, price); }
    Q_INVOKABLE void updateTrendLine(int index, qint64 time1, double price1, qint64 time2, double price2) {
        m_primaryChart.updateTrendLine(index, time1, price1, time2, price2);
    }
    Q_INVOKABLE void updateShape(int index, const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0) {
        m_primaryChart.updateShape(index, kind, time1, price1, time2, price2, offset);
    }
    Q_INVOKABLE void styleDrawing(int index, const QVariantMap &changes) { m_primaryChart.styleDrawing(index, changes); }
    Q_INVOKABLE void removeDrawing(int index) { m_primaryChart.removeDrawing(index); }
    Q_INVOKABLE void clearDrawings() { m_primaryChart.clearDrawings(); }
    Q_INVOKABLE void undoDrawing() { m_primaryChart.undoDrawing(); }
    // Finds the input in the catalog by code, name or pinyin initials. Without a
    // catalog, or when it lacks the code, the watchlist is searched and the input
    // looked up as a symbol. Looked-up candidates come first; searchHint is empty once the
    // candidates are the answer.
    Q_INVOKABLE void querySymbolInput(const QString &input);
    // Opens a symbol to view without adding it to any watchlist group.
    Q_INVOKABLE void openSymbolInput(const QString &input);
    // Adds a symbol once the source confirms it exists, and selects it. Input
    // that fits two symbols is looked up instead, for the user to choose.
    Q_INVOKABLE void addAndSelectSymbol(const QString &input);
    Q_INVOKABLE void toggleSymbolInActiveGroup(const QString &symbol, const QString &name = {}, const QString &board = {}, bool isIndex = false);
    Q_INVOKABLE void toggleSelectedInActiveGroup();
    Q_INVOKABLE void toggleSymbolInGroup(const QString &symbol, const QString &groupId);
    Q_INVOKABLE void removeSymbol(const QString &symbol, const QString &groupId = {});
    Q_INVOKABLE void removeSelectedFromActiveGroup();
    Q_INVOKABLE void sortActiveGroup(const QString &criterion, bool ascending);
    // These take symbols of the active group, whose order they keep, skip any
    // others, and answer how many they did it to. The chart stays where it is.
    Q_INVOKABLE int removeFromActiveGroup(const QStringList &symbols);
    Q_INVOKABLE int moveToTop(const QStringList &symbols);
    Q_INVOKABLE int moveToGroup(const QStringList &symbols, const QString &groupId);
    // Counts only those that weren't there yet.
    Q_INVOKABLE int copyToGroup(const QStringList &symbols, const QString &groupId);
    // One step, until the groups' symbols change in any other way.
    Q_INVOKABLE void undoGroupEdit();
    Q_INVOKABLE void previewImportText(const QString &text, const QString &targetGroupId = {}, bool newGroup = false);
    Q_INVOKABLE void chooseImportAlternative(int rowIndex, const QString &symbol);
    Q_INVOKABLE int commitImport(const QString &targetGroupId = {}, const QString &newGroupName = {});
    Q_INVOKABLE void clearImportPreview();
    Q_INVOKABLE void retryConnection();
    Q_INVOKABLE void setWindowState(bool visible, bool active);
    // Keeps the window state current. QML can't do this itself: on a hidden
    // workspace a window stays visible, and only stops being exposed.
    Q_INVOKABLE void followWindow(QWindow *window);
    bool eventFilter(QObject *watched, QEvent *event) override;
    // Texts made in C++, again after a language switch.
    void retranslate();

    // How long a chart's symbol, or what is typed in the search, has to stay
    // before it is asked for.
    void setDebounceInterval(int ms) { m_lookUp.setInterval(ms); }
    int debounceInterval() const { return m_lookUp.interval(); }
    void setProbeIntervals(int idleMs, int timeoutMs);
    // How long to wait before each further try; the last one repeats.
    void setRetryDelays(const QList<int> &ms) { m_retryDelays = ms; }
    // How often at most the newest candles are compared with the server's, and
    // how long a failed request for older ones rests.
    void setCandleIntervals(int compareMs, int historyRetryMs) {
        m_compareMs = compareMs;
        m_historyRetryMs = historyRetryMs;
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
    void logScaleChanged();
    void showCrosshairChanged();
    void showWatermarkChanged();
    void ownColorsChanged();
    void rightMarginChanged();
    void verticalMarginChanged();
    void showLastPriceLineChanged();
    void showDrawingToolsChanged();
    void drawingMagnetChanged();
    void keepDrawingToolChanged();
    void adjustTypeChanged();
    void drawingsChanged();
    void errorMessageChanged();
    void quotePackagesChanged();
    void searchChanged();
    void symbolAdded(const QString &symbol);
    void symbolOpened(const QString &symbol);
    void selectedMembershipChanged();
    void groupUndoChanged();
    void importStateChanged();

private:
    friend class SymbolGroup;
    friend class ChartController;

    QVariant selected(WatchlistModel::Role role) const { return security(selectedSymbol(), role); }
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

    QJsonObject readPreferences();
    void savePreferences();
    void loadDrawings();
    void saveDrawings();
    // Makes all the changes, or none when one of the drawings isn't what it was
    // before. The other charts can't undo theirs to the same drawings any more.
    void changeDrawings(const QString &symbol, const QVector<DrawingChange> &changes, const ChartController *actor);
    drawings::Defaults drawingDefaults(const QString &kind) const { return m_drawingDefaults.value(kind, drawings::defaultsOf(kind)); }
    void rememberDrawingDefaults(const QString &kind, drawings::Defaults defaults);
    void selectOffset(int offset);
    void openSymbol(const omatick::SymbolCandidate &found);
    void addSymbol(const omatick::SymbolCandidate &found);
    void refreshSearchMembership();
    void lookUp();
    void refreshCatalog();
    void onCatalogReady(bool ok);

    QStringList trackedSymbols() const;
    QStringList wantedSubscriptions() const;
    void reconcileTrackedSymbols();
    void reconcileSubscriptions();
    void onGroupSymbolChanged(SymbolGroup *group, const QString &previous, const QString &current);

    void handleImportStaticInfo(const QVector<omatick::StaticSecurityInfo> &infos);
    void rebuildImportPreview();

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
    void unsubscribeLingering();
    void onSubscribed(const QStringList &symbols);
    void refreshStaleCloses();
    void countQuote(const omatick::QuoteSnapshot &before);
    void heardFromSource();
    void scheduleProbe();
    void probe();

    static QString seriesKey(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust) { return QuoteSource::historyContext(symbol, period, adjust); }
    // The charts that show these candles.
    QVector<QPointer<ChartController>> showing(const QString &seriesKey) const;
    // Whether a failed request with this context leaves a chart without its candles.
    bool isMissed(const QString &candlesContext) const;
    // For a chart that has something else to show, or shows it again.
    void requestChart(ChartController *chart);
    void reloadCharts();
    // Notes a request as under way, or returns false when it already is.
    bool claim(const QString &context);
    bool fetchCandles(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust, int count);
    void fetchNewestCandles(const ChartController *chart);
    void fetchOlderCandles(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust);
    bool fetchIntraday(const QString &symbol);
    void compareCandles();
    void updateCandleTail(const QString &symbol, omatick::ChartPeriod period, omatick::AdjustType adjust);
    void updateIntradayTail(const QString &symbol, std::int64_t timestamp);
    void onAdjustTypeChanged(ChartController *chart);
    void chartChanged(ChartController *chart);
    void scheduleRefresh();
    void refreshCharts();
    void showChart(ChartController *chart);

    QPointer<QuoteSource> m_source;
    QString m_dataDirectory;
    QString m_preferencesPath; // Empty to keep them in memory only.
    int m_appearance = 0;
    bool m_showOhlc = true;
    bool m_showVolume = true;
    bool m_logScale = true;
    bool m_showCrosshair = true;
    bool m_showWatermark = false;
    bool keepOwnColor(const QString &code);
    QStringList m_ownColors;
    int m_rightMargin = omatick::DefaultRightMargin;
    int m_verticalMargin = omatick::DefaultVerticalMargin;
    bool m_showLastPriceLine = true;
    bool m_showDrawingTools = true;
    bool m_drawingMagnet = false;
    bool m_keepDrawingTool = false;
    QMap<QString, drawings::Defaults> m_drawingDefaults; // Of the kinds the user has changed.
    QString m_drawingsPath; // Empty to keep them in memory only.
    QHash<QString, QVector<omatick::ChartDrawing>> m_drawings; // By symbol, listed or not, and in order of their ids.
    QHash<QString, quint64> m_nextDrawingId;
    IndicatorEngine m_indicators;
    QuoteStore m_quotes;
    WatchlistStore m_watchlistStore;
    WatchlistModel m_watchlist{&m_watchlistStore, &m_quotes};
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
    // Still pushed because unsubscribing failed, which takes up the quota.
    QSet<QString> m_lingering;
    QTimer m_unsubscribeAgain;
    int m_unsubscribeTries = 0;
    // Traded on a new day, and their previous close isn't known yet.
    QSet<QString> m_staleClose;
    QTimer m_refreshCloses;
    int m_closeTries = 0;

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
    QSet<QString> m_toCompare;        // Which ones, by seriesKey(). Kept while the window is hidden.
    int m_compareMs = 5000;
    qint64 m_compared = 0;
    int m_historyRetryMs = 5000;
    QSet<QString> m_olderCooling;                 // Whose older candles failed to load just now, by seriesKey().
    QHash<QString, std::int64_t> m_intradayMinute; // The last minute asked for, by symbol.
    QTimer m_chartRefresh; // Limits how often pushes redraw the charts, all at once.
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
    QString m_adding;  // The symbol to add once a lookup confirms it.
    QString m_opening; // The symbol to open once a lookup confirms it.
    QTimer m_lookUp;
    quint64 m_nextRequest = 0;
    quint64 m_searchRequest = 0;
    quint64 m_importRequest = 0;

    QHash<QString, QStringList> m_groupUndo; // What was in the groups that the last edit changed, by their ids.
    bool m_editingGroups = false;
    bool editGroups(const QHash<QString, QStringList> &next);
    // The active group's symbols, those that are among these and the rest.
    std::pair<QStringList, QStringList> splitActiveGroup(const QStringList &symbols) const;
    void forgetGroupUndo();

    struct ImportRow {
        QString raw;
        bool unsupported = false;
        bool ambiguous = false;
        QVector<omatick::StaticSecurityInfo> alternatives;
        int selectedIndex = -1;
    };
    SymbolResolver::ImportParseResult m_importParsed;
    QVector<ImportRow> m_importRows;
    QString m_importTargetGroupId;
    bool m_importNewGroup = false;
    bool m_importLoading = false;
    QVariantList m_importPreview;
    int m_importReadyCount = 0;
    QString m_importSummary;

    QVector<SymbolGroup *> m_groups;
    QVector<ChartController *> m_charts;
    // Last, as they use all of the above from their first moment to their last.
    SymbolGroup m_defaultGroup{this};
    ChartController m_primaryChart{this, &m_defaultGroup, omatick::ChartPeriod::Day};
};
