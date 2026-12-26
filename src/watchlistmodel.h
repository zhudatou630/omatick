#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QStringList>

#include "markettypes.h"
#include "quotestore.h"
#include "watchliststore.h"

// A list-model projection of one WatchlistStore group (or its active group)
// backed by QuoteStore for row data.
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

    explicit WatchlistModel(WatchlistStore *store, QuoteStore *quotes, QObject *parent = nullptr);

    // Empty follows store->activeGroupId(); non-empty pins the model to that group.
    QString groupId() const { return m_groupId; }
    void setGroupId(const QString &groupId);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QStringList symbols() const { return m_symbols; }
    Q_INVOKABLE int indexOf(const QString &symbol) const;
    // The symbol's latest quote from QuoteStore, or an empty one if unknown.
    omatick::QuoteSnapshot quote(const QString &symbol) const;
    QVariant value(const QString &symbol, int role) const;

private:
    QString effectiveGroupId() const;
    QStringList currentStoreSymbols() const;
    void resetSymbols(const QStringList &symbols);
    void rebuildIndex();
    void reindex(int first, int last);

    void onActiveGroupChanged();
    void onGroupsChanged();
    void onGroupSymbolsInserted(const QString &groupId, int first, const QStringList &symbols);
    void onGroupSymbolsRemoved(const QString &groupId, int first, int count);
    void onGroupSymbolMoved(const QString &groupId, int from, int to);
    void onGroupSymbolsReset(const QString &groupId, const QStringList &symbols);
    void onSymbolChanged(const QString &symbol, const QList<int> &roles);

    WatchlistStore *m_store = nullptr;
    QuoteStore *m_quotes = nullptr;
    QString m_groupId;
    QStringList m_symbols;
    QHash<QString, int> m_rowBySymbol;
};
