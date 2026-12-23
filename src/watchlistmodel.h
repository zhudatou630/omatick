#pragma once

#include <QAbstractListModel>
#include <QHash>

#include "markettypes.h"

// Longbridge pushes quotes for at most this many symbols at once.
constexpr int kMaxWatchlistSize = 500;

// The watchlist's rows, each the latest quote known for one symbol.
class WatchlistModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role {
        SymbolRole = Qt::UserRole + 1,
        NameRole,
        LastPriceRole,
        PrevCloseRole,
        ChangeRole,
        ChangePercentRole,
        SessionRole,
        SessionLabelRole,
        HasExtendedRole,
        ExtendedPriceRole,
        ExtendedChangePercentRole,
        HasValidQuoteRole,
        IsIndexRole,
        MarketRole,
        PriceDecimalsRole,
        HasChangeRole,  // Whether the previous close, and so the change, is known.
        SubscribedRole, // Whether quotes are pushed, rather than an old snapshot.
    };
    Q_ENUM(Role)

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QStringList symbols() const;
    Q_INVOKABLE int indexOf(const QString &symbol) const;
    // The row's quote, or an empty one for a symbol that isn't listed.
    omatick::QuoteSnapshot quote(const QString &symbol) const;
    QVariant value(const QString &symbol, Role role) const;

    // False when it is listed already or the list is full.
    bool append(const QString &symbol);
    bool remove(const QString &symbol);
    // Moves a row up (-1) or down (1). False at the end of the list.
    bool move(const QString &symbol, int offset);
    void applyInfo(const omatick::StaticSecurityInfo &info);
    void applySnapshot(const omatick::QuoteSnapshot &snapshot);
    void applyPush(const omatick::QuoteSnapshot &push);
    void setSubscribed(const QStringList &symbols, bool subscribed);
    // The session labels, again after a language switch.
    void retranslate();
    // Paused, while nobody sees the rows, they keep changing but dataChanged
    // waits; resuming emits it once for each row that has changed since.
    void setNotificationsPaused(bool paused);

private:
    struct Row {
        omatick::QuoteSnapshot quote;
        bool isIndex = false;
        bool subscribed = false;
        bool operator==(const Row &) const = default;
    };
    static QVariant roleData(const Row &row, int role);
    void update(int row, const Row &next);
    // Brings the index up to date for the rows from first to last.
    void reindex(int first, int last);

    QVector<Row> m_rows;
    QVector<quint32> m_dirtyRoles; // For each row, what changed while paused, a bit per role.
    QHash<QString, int> m_rowBySymbol;
    bool m_notificationsPaused = false;
};
