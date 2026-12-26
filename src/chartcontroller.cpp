#include "chartcontroller.h"

#include <algorithm>
#include <utility>

#include "backend.h"
#include "drawings.h"

using namespace omatick;
using Kind = ChartDrawing::Kind;

namespace {
constexpr qsizetype undoLimit = 50;
}

// ---- SymbolGroup ----

SymbolGroup::SymbolGroup(Backend *backend, QObject *parent) : QObject(parent), m_backend(backend) {
    backend->m_groups << this;
}

SymbolGroup::~SymbolGroup() {
    if (m_backend) {
        m_backend->m_groups.removeOne(this);
        if (this != &m_backend->m_defaultGroup && !m_symbol.isEmpty())
            m_backend->onGroupSymbolChanged(this, m_symbol, {});
    }
}

void SymbolGroup::select(const QString &symbol) {
    if (symbol == m_symbol || !m_backend || (!symbol.isEmpty() && !m_backend->isTracked(symbol)))
        return;
    const QString previous = m_symbol;
    m_symbol = symbol;
    emit symbolChanged();
    if (m_backend)
        m_backend->onGroupSymbolChanged(this, previous, symbol);
}

// ---- ChartController ----

ChartController::ChartController(Backend *backend, SymbolGroup *group, ChartPeriod period, QObject *parent)
    : QObject(parent), m_backend(backend), m_group(group), m_period(period) {
    if (showsCandles())
        m_lastCandles = m_period;
    m_adjust = AdjustType(backend->defaultAdjustType()); // For the primary chart its own.
    m_fetchTimer.setSingleShot(true);
    backend->m_charts << this;
    connect(group, &SymbolGroup::symbolChanged, this, &ChartController::onSymbolChanged);
    // Without either there is no symbol any more.
    connect(group, &QObject::destroyed, this, &ChartController::onSymbolChanged);
    connect(backend, &QObject::destroyed, this, &ChartController::onSymbolChanged);
    connect(&m_fetchTimer, &QTimer::timeout, backend, [this] { m_backend->requestChart(this); });
    backend->updateCandleTail(symbol(), m_period, m_adjust); // Loaded for another chart, maybe long ago.
    backend->requestChart(this);
}

ChartController::~ChartController() {
    if (m_backend)
        m_backend->m_charts.removeOne(this);
}

QString ChartController::name() const {
    return m_backend ? m_backend->security(symbol(), WatchlistModel::NameRole).toString() : QString();
}

double ChartController::prevClose() const {
    return m_backend ? m_backend->security(symbol(), WatchlistModel::PrevCloseRole).toDouble() : 0.0;
}

int ChartController::priceDecimals() const {
    return m_backend ? m_backend->security(symbol(), WatchlistModel::PriceDecimalsRole).toInt() : 0;
}

bool ChartController::isIndex() const {
    return m_backend && m_backend->security(symbol(), WatchlistModel::IsIndexRole).toBool();
}

QVector<CandleBar> ChartController::candles() const {
    return m_backend ? m_backend->m_candles.value(seriesKey()).bars : QVector<CandleBar>();
}

QVector<IntradayPoint> ChartController::intraday() const {
    return m_backend ? m_backend->m_intraday.value(symbol()) : QVector<IntradayPoint>();
}

IndicatorEngine *ChartController::indicators() const {
    return m_backend ? m_backend->indicators() : nullptr;
}

QString ChartController::seriesKey() const {
    return Backend::seriesKey(symbol(), m_period, m_adjust);
}

void ChartController::onSymbolChanged() {
    m_undo.clear();
    emit symbolChanged();
    emit securityChanged();
    emit drawingsChanged();
    if (!m_backend) {
        ++m_revision;
        emit chartDataChanged();
        return;
    }
    show();
    m_fetchTimer.start(m_backend->debounceInterval());
}

void ChartController::show() {
    m_backend->updateCandleTail(symbol(), m_period, m_adjust);
    m_backend->showChart(this);
}

void ChartController::setPeriod(int period) {
    if (!m_backend || period == int(m_period) || period < int(ChartPeriod::Intraday) || period > int(ChartPeriod::Month))
        return;
    m_period = ChartPeriod(period);
    m_undo.clear();
    if (showsCandles())
        m_lastCandles = m_period;
    emit periodChanged();
    emit drawingsChanged();
    show();
    m_backend->requestChart(this);
}

void ChartController::toggleIntraday() {
    setPeriod(int(showsCandles() ? ChartPeriod::Intraday : m_lastCandles));
}

void ChartController::setAdjustType(int adjust) {
    if (!m_backend || adjust == int(m_adjust) || (adjust != int(AdjustType::Forward) && adjust != int(AdjustType::None)))
        return;
    m_adjust = AdjustType(adjust);
    m_backend->onAdjustTypeChanged(this);
    emit adjustTypeChanged();
    show();
    m_backend->requestChart(this);
}

void ChartController::loadOlderCandles() {
    if (m_backend && showsCandles())
        m_backend->fetchOlderCandles(symbol(), m_period, m_adjust);
}

// ---- Drawings ----

QVariantList ChartController::drawings() const {
    QVariantList shown;
    if (!m_backend || !showsCandles())
        return shown;
    for (const QVector<ChartDrawing> all = m_backend->m_drawings.value(symbol()); const ChartDrawing &drawing : all)
        if (drawing.isHorizontal() || drawing.period == int(m_period))
            shown << QVariantMap{{"index", int(drawing.id)}, {"kind", drawings::kindName(drawing)}, {"period", drawing.period},
                                 {"price1", drawing.price1}, {"time1", qint64(drawing.time1)},
                                 {"price2", drawing.price2}, {"time2", qint64(drawing.time2)},
                                 {"offset", drawing.offset}, {"extendRight", drawing.extendRight},
                                 {"style", drawings::toMap(drawing.style)}};
    return shown;
}

QVariantMap ChartController::drawingDefaults() const {
    QVariantMap all;
    for (const QString &kind : drawings::kinds()) {
        const drawings::Defaults defaults = m_backend ? m_backend->drawingDefaults(kind) : drawings::defaultsOf(kind);
        all[kind] = QVariantMap{{"style", drawings::toMap(defaults.style)}, {"extendRight", defaults.extendRight}};
    }
    return all;
}

std::optional<ChartDrawing> ChartController::drawing(int index) const {
    if (index < 0)
        return std::nullopt;
    if (m_backend)
        for (const QVector<ChartDrawing> all = m_backend->m_drawings.value(symbol()); const ChartDrawing &drawing : all)
            if (drawing.id == quint64(index))
                return drawing;
    return std::nullopt;
}

// All changes to drawings but undoing them.
void ChartController::changeDrawings(const QVector<DrawingChange> &changes) {
    if (changes.isEmpty())
        return;
    m_undo << changes;
    if (m_undo.size() > undoLimit)
        m_undo.removeFirst();
    m_backend->changeDrawings(symbol(), changes, this);
}

void ChartController::undoDrawing() {
    if (!m_backend || m_undo.isEmpty())
        return;
    QVector<DrawingChange> changes = m_undo.takeLast();
    for (DrawingChange &change : changes)
        std::swap(change.before, change.after);
    m_backend->changeDrawings(symbol(), changes, this);
}

void ChartController::dropUndoFor(QSet<quint64> ids) {
    for (qsizetype i = m_undo.size() - 1; i >= 0; --i) {
        if (std::none_of(m_undo[i].cbegin(), m_undo[i].cend(), [&](const DrawingChange &change) { return ids.contains(change.id); }))
            continue;
        // Without this step, what came before it for its other drawings doesn't fit either.
        for (const DrawingChange &change : m_undo.takeAt(i))
            ids << change.id;
    }
}

void ChartController::addDrawing(ChartDrawing drawing) {
    if (!showsCandles() || symbol().isEmpty() || !drawings::settle(drawing))
        return;
    drawing.id = m_backend->m_nextDrawingId[symbol()]++;
    changeDrawings({{drawing.id, std::nullopt, drawing}});
}

void ChartController::updateDrawing(int index, ChartDrawing next) {
    const auto before = drawing(index);
    if (!before || before->isHorizontal() != next.isHorizontal() || before->kind != next.kind)
        return;
    next.period = before->period;
    next.extendRight = before->extendRight;
    next.id = before->id;
    next.style = before->style;
    if (drawings::settle(next) && next != *before)
        changeDrawings({{next.id, before, next}});
}

void ChartController::addNew(ChartDrawing drawing) {
    if (m_backend)
        drawing.style = m_backend->drawingDefaults(drawings::kindName(drawing)).style;
    addDrawing(drawing);
}

void ChartController::addHorizontalLine(double price) {
    addNew({0, price});
}

void ChartController::addTrendLine(qint64 time1, double price1, qint64 time2, double price2, bool extendRight) {
    addNew({int(m_period), price1, time1, price2, time2, Kind::Line, extendRight});
}

void ChartController::addShape(const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset, bool extendRight) {
    if (const auto known = drawings::kindOf(kind))
        addNew({int(m_period), price1, time1, price2, time2, *known, extendRight, offset});
}

void ChartController::updateHorizontalLine(int index, double price) {
    updateDrawing(index, {0, price});
}

// Any candle period will do in these two: the drawing keeps its own.
void ChartController::updateTrendLine(int index, qint64 time1, double price1, qint64 time2, double price2) {
    updateDrawing(index, {int(ChartPeriod::Day), price1, time1, price2, time2});
}

void ChartController::updateShape(int index, const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset) {
    if (const auto known = drawings::kindOf(kind))
        updateDrawing(index, {int(ChartPeriod::Day), price1, time1, price2, time2, *known, false, offset});
}

void ChartController::copyDrawing(int index, qint64 time1, double price1, qint64 time2, double price2, double offset) {
    auto copy = drawing(index);
    if (!copy)
        return;
    copy->time1 = time1;
    copy->price1 = price1;
    copy->time2 = time2;
    copy->price2 = price2;
    copy->offset = offset;
    addDrawing(*copy);
}

void ChartController::restyleDrawing(int index, ChartDrawing next) {
    const auto before = drawing(index);
    if (!before || !drawings::settle(next))
        return;
    m_backend->rememberDrawingDefaults(drawings::kindName(next), {next.style, next.extendRight});
    if (next != *before)
        changeDrawings({{next.id, before, next}});
}

void ChartController::styleDrawing(int index, const QVariantMap &changes) {
    auto next = drawing(index);
    if (!next)
        return;
    drawings::change(next->style, changes, drawings::kindName(*next));
    next->extendRight = changes.value("extendRight", next->extendRight).toBool();
    restyleDrawing(index, *next);
}

void ChartController::resetDrawingStyle(int index) {
    auto next = drawing(index);
    if (!next)
        return;
    const QString kind = drawings::kindName(*next);
    const drawings::Defaults defaults = drawings::defaultsOf(kind);
    next->style = defaults.style;
    if (drawings::remembersExtending(kind))
        next->extendRight = defaults.extendRight;
    restyleDrawing(index, *next);
}

void ChartController::removeDrawing(int index) {
    if (const auto before = drawing(index))
        changeDrawings({{before->id, before, std::nullopt}});
}

void ChartController::clearDrawings() {
    QVector<DrawingChange> changes;
    for (const QVariantList shown = drawings(); const QVariant &each : shown)
        if (const auto before = drawing(each.toMap()["index"].toInt()))
            changes << DrawingChange{before->id, before, std::nullopt};
    changeDrawings(changes);
}
