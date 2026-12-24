#pragma once

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QVector>
#include <optional>

#include "indicatorengine.h"
#include "markettypes.h"

class Backend;

// The symbol that some charts show together. It is always on the watchlist, or
// empty: when its symbol is removed, the backend moves the group to the next one.
class SymbolGroup : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString symbol READ symbol NOTIFY symbolChanged)

public:
    explicit SymbolGroup(Backend *backend, QObject *parent = nullptr);
    ~SymbolGroup() override;

    QString symbol() const { return m_symbol; }
    // Ignores a symbol that isn't listed.
    Q_INVOKABLE void select(const QString &symbol);

signals:
    void symbolChanged();

private:
    friend class Backend;

    QPointer<Backend> m_backend;
    QString m_symbol;
};

// What one drawing was before a change and is after it; nothing where it isn't there.
struct DrawingChange {
    quint64 id;
    std::optional<omatick::ChartDrawing> before;
    std::optional<omatick::ChartDrawing> after;
};

// One chart of its group's symbol: its period, its adjustment, and what it can
// undo. The candles, the quotes and the drawings are the backend's, shared by all
// charts. Without its backend or its group it is a chart of nothing.
class ChartController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString symbol READ symbol NOTIFY symbolChanged)
    Q_PROPERTY(QString name READ name NOTIFY securityChanged)
    Q_PROPERTY(double prevClose READ prevClose NOTIFY securityChanged)
    Q_PROPERTY(int priceDecimals READ priceDecimals NOTIFY securityChanged)
    Q_PROPERTY(bool isIndex READ isIndex NOTIFY securityChanged)
    // An omatick::ChartPeriod.
    Q_PROPERTY(int period READ period WRITE setPeriod NOTIFY periodChanged)
    // An omatick::AdjustType. The primary chart's is the one that is remembered,
    // and that a new chart starts with.
    Q_PROPERTY(int adjustType READ adjustType WRITE setAdjustType NOTIFY adjustTypeChanged)
    Q_PROPERTY(quint64 chartRevision READ chartRevision NOTIFY chartDataChanged)
    Q_PROPERTY(IndicatorEngine *indicators READ indicators CONSTANT)
    // The symbol's drawings that belong on this period, each with the index the
    // functions below know it by, which it keeps for as long as the app runs.
    Q_PROPERTY(QVariantList drawings READ drawings NOTIFY drawingsChanged)
    Q_PROPERTY(bool canUndoDrawing READ canUndoDrawing NOTIFY drawingsChanged)
    // What a new drawing of each kind starts with, {style, extendRight} by the
    // kind's name. All charts share them.
    Q_PROPERTY(QVariantMap drawingDefaults READ drawingDefaults NOTIFY drawingDefaultsChanged)

public:
    ChartController(Backend *backend, SymbolGroup *group, omatick::ChartPeriod period = omatick::ChartPeriod::Intraday,
                    QObject *parent = nullptr);
    ~ChartController() override;

    QString symbol() const { return m_backend && m_group ? m_group->symbol() : QString(); }
    QString name() const;
    double prevClose() const;
    int priceDecimals() const;
    bool isIndex() const;
    int period() const { return int(m_period); }
    int adjustType() const { return int(m_adjust); }
    QVector<omatick::CandleBar> candles() const;
    QVector<omatick::IntradayPoint> intraday() const;
    quint64 chartRevision() const { return m_revision; }
    IndicatorEngine *indicators() const;
    QVariantList drawings() const;
    bool canUndoDrawing() const { return !m_undo.isEmpty(); }
    QVariantMap drawingDefaults() const;

    Q_INVOKABLE void setPeriod(int period);
    // Between intraday and the candles shown last.
    Q_INVOKABLE void toggleIntraday();
    Q_INVOKABLE void setAdjustType(int adjust);
    // Asks for the candles before the oldest loaded one, unless there are none
    // or they are on their way.
    void loadOlderCandles();

    // Drawings go on the symbol's candles. Their ends may come in either
    // order; one that is all in one moment, a rectangle, retracement or channel
    // without height, or a price that isn't a number, is ignored. None turns into
    // another kind. A shape is a "rect", "vline", "channel", "fib" or "ratio"; a
    // vertical line only has the first end, and only a channel and a ratio the
    // offset. A ratio goes from the entry to the stop, with the target as far
    // from the entry as the offset, on the other side.
    Q_INVOKABLE void addHorizontalLine(double price);
    Q_INVOKABLE void addTrendLine(qint64 time1, double price1, qint64 time2, double price2, bool extendRight = false);
    Q_INVOKABLE void addShape(const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0, bool extendRight = false);
    Q_INVOKABLE void updateHorizontalLine(int index, double price);
    Q_INVOKABLE void updateTrendLine(int index, qint64 time1, double price1, qint64 time2, double price2);
    Q_INVOKABLE void updateShape(int index, const QString &kind, qint64 time1, double price1, qint64 time2, double price2, double offset = 0);
    // One like it in another place.
    Q_INVOKABLE void copyDrawing(int index, qint64 time1, double price1, qint64 time2, double price2, double offset = 0);
    // Some of a drawing's style, as drawings::change() takes it, or its
    // extendRight. The next of its kind starts with the same.
    Q_INVOKABLE void styleDrawing(int index, const QVariantMap &changes);
    Q_INVOKABLE void resetDrawingStyle(int index);
    Q_INVOKABLE void removeDrawing(int index);
    Q_INVOKABLE void clearDrawings(); // All of `drawings`.
    // Takes back this chart's last change since its symbol and period were picked.
    // What it did to a drawing that another chart has changed since stays.
    Q_INVOKABLE void undoDrawing();

signals:
    void symbolChanged();
    void securityChanged();
    void periodChanged();
    void adjustTypeChanged();
    void chartDataChanged();
    void drawingsChanged();
    void drawingDefaultsChanged();

private:
    friend class Backend;

    bool showsCandles() const { return m_period != omatick::ChartPeriod::Intraday; }
    QString seriesKey() const;
    void onSymbolChanged();
    // Redraws at once, with the latest quote.
    void show();
    std::optional<omatick::ChartDrawing> drawing(int index) const;
    void addDrawing(omatick::ChartDrawing drawing);
    void addNew(omatick::ChartDrawing drawing); // In the style of its kind.
    void updateDrawing(int index, omatick::ChartDrawing drawing);
    void changeDrawings(const QVector<DrawingChange> &changes);
    // Also what the next of its kind starts with.
    void restyleDrawing(int index, omatick::ChartDrawing next);
    // Forgets the steps with these drawings, which another chart has changed.
    void dropUndoFor(QSet<quint64> ids);

    QPointer<Backend> m_backend;
    QPointer<SymbolGroup> m_group;
    omatick::ChartPeriod m_period;
    omatick::ChartPeriod m_lastCandles = omatick::ChartPeriod::Day;
    omatick::AdjustType m_adjust = omatick::AdjustType::Forward;
    QVector<QVector<DrawingChange>> m_undo;
    quint64 m_revision = 0;
    bool m_dirty = false; // Changed since it was last drawn.
    QTimer m_fetchTimer;  // Waits until the selection settles.
};
