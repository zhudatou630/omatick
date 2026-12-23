#pragma once

#include <QAbstractListModel>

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

private:
    struct Row {
        omatick::QuoteSnapshot quote;
        bool isIndex = false;
        bool subscribed = false;
        bool operator==(const Row &) const = default;
    };
    void update(int row, const Row &next);

    QVector<Row> m_rows;
};
