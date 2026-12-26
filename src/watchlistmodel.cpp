#include "watchlistmodel.h"

#include <algorithm>

#include "symbolresolver.h"

static_assert(int(WatchlistModel::SymbolRole) == int(QuoteStore::SymbolRole));
static_assert(int(WatchlistModel::NameRole) == int(QuoteStore::NameRole));
static_assert(int(WatchlistModel::LastPriceRole) == int(QuoteStore::LastPriceRole));
static_assert(int(WatchlistModel::PrevCloseRole) == int(QuoteStore::PrevCloseRole));
static_assert(int(WatchlistModel::ChangeRole) == int(QuoteStore::ChangeRole));
static_assert(int(WatchlistModel::ChangePercentRole) == int(QuoteStore::ChangePercentRole));
static_assert(int(WatchlistModel::SessionRole) == int(QuoteStore::SessionRole));
static_assert(int(WatchlistModel::SessionLabelRole) == int(QuoteStore::SessionLabelRole));
static_assert(int(WatchlistModel::HasExtendedRole) == int(QuoteStore::HasExtendedRole));
static_assert(int(WatchlistModel::ExtendedPriceRole) == int(QuoteStore::ExtendedPriceRole));
static_assert(int(WatchlistModel::ExtendedChangePercentRole) == int(QuoteStore::ExtendedChangePercentRole));
static_assert(int(WatchlistModel::HasValidQuoteRole) == int(QuoteStore::HasValidQuoteRole));
static_assert(int(WatchlistModel::IsIndexRole) == int(QuoteStore::IsIndexRole));
static_assert(int(WatchlistModel::MarketRole) == int(QuoteStore::MarketRole));
static_assert(int(WatchlistModel::PriceDecimalsRole) == int(QuoteStore::PriceDecimalsRole));
static_assert(int(WatchlistModel::HasChangeRole) == int(QuoteStore::HasChangeRole));
static_assert(int(WatchlistModel::SubscribedRole) == int(QuoteStore::SubscribedRole));

WatchlistModel::WatchlistModel(WatchlistStore *store, QuoteStore *quotes, QObject *parent)
    : QAbstractListModel(parent), m_store(store), m_quotes(quotes) {
    if (m_store) {
        m_symbols = currentStoreSymbols();
        rebuildIndex();
        connect(m_store, &WatchlistStore::activeGroupChanged, this, &WatchlistModel::onActiveGroupChanged);
        connect(m_store, &WatchlistStore::groupsChanged, this, &WatchlistModel::onGroupsChanged);
        connect(m_store, &WatchlistStore::groupSymbolsInserted, this, &WatchlistModel::onGroupSymbolsInserted);
        connect(m_store, &WatchlistStore::groupSymbolsRemoved, this, &WatchlistModel::onGroupSymbolsRemoved);
        connect(m_store, &WatchlistStore::groupSymbolMoved, this, &WatchlistModel::onGroupSymbolMoved);
        connect(m_store, &WatchlistStore::groupSymbolsReset, this, &WatchlistModel::onGroupSymbolsReset);
    }
    if (m_quotes)
        connect(m_quotes, &QuoteStore::symbolChanged, this, &WatchlistModel::onSymbolChanged);
}

void WatchlistModel::setGroupId(const QString &groupId) {
    if (m_groupId == groupId)
        return;
    m_groupId = groupId;
    resetSymbols(currentStoreSymbols());
}

int WatchlistModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_symbols.size());
}

QVariant WatchlistModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_symbols.size())
        return {};
    const QString &symbol = m_symbols[index.row()];
    if (m_quotes) {
        if (const QVariant val = m_quotes->value(symbol, role); val.isValid())
            return val;
    }
    switch (role) {
    case SymbolRole:
    case NameRole: return symbol;
    case LastPriceRole:
    case PrevCloseRole:
    case ChangeRole:
    case ChangePercentRole:
    case ExtendedPriceRole:
    case ExtendedChangePercentRole: return 0.0;
    case SessionRole: return int(omatick::TradeSession::Regular);
    case SessionLabelRole: return QString();
    case HasExtendedRole:
    case HasValidQuoteRole:
    case IsIndexRole:
    case HasChangeRole:
    case SubscribedRole: return false;
    case MarketRole: return int(SymbolResolver::market(symbol));
    case PriceDecimalsRole: return SymbolResolver::priceDecimals(symbol, 0.0);
    }
    return {};
}

QHash<int, QByteArray> WatchlistModel::roleNames() const {
    return QuoteStore::roleNames();
}

int WatchlistModel::indexOf(const QString &symbol) const {
    return m_rowBySymbol.value(symbol, -1);
}

omatick::QuoteSnapshot WatchlistModel::quote(const QString &symbol) const {
    return m_quotes ? m_quotes->quote(symbol) : omatick::QuoteSnapshot();
}

QVariant WatchlistModel::value(const QString &symbol, int role) const {
    return m_quotes ? m_quotes->value(symbol, role) : QVariant();
}

QString WatchlistModel::effectiveGroupId() const {
    if (!m_groupId.isEmpty())
        return m_groupId;
    return m_store ? m_store->activeGroupId() : QString();
}

QStringList WatchlistModel::currentStoreSymbols() const {
    if (!m_store)
        return {};
    return m_groupId.isEmpty() ? m_store->activeSymbols() : m_store->symbolsInGroup(m_groupId);
}

void WatchlistModel::resetSymbols(const QStringList &symbols) {
    if (m_symbols == symbols)
        return;
    beginResetModel();
    m_symbols = symbols;
    rebuildIndex();
    endResetModel();
}

void WatchlistModel::rebuildIndex() {
    m_rowBySymbol.clear();
    m_rowBySymbol.reserve(m_symbols.size());
    for (int i = 0; i < m_symbols.size(); ++i)
        m_rowBySymbol[m_symbols[i]] = i;
}

void WatchlistModel::reindex(int first, int last) {
    for (int i = first; i <= last; ++i)
        m_rowBySymbol[m_symbols[i]] = i;
}

void WatchlistModel::onActiveGroupChanged() {
    if (!m_groupId.isEmpty())
        return;
    resetSymbols(currentStoreSymbols());
}

void WatchlistModel::onGroupsChanged() {
    if (m_groupId.isEmpty())
        return;
    resetSymbols(currentStoreSymbols());
}

void WatchlistModel::onGroupSymbolsInserted(const QString &groupId, int first, const QStringList &symbols) {
    if (groupId != effectiveGroupId() || symbols.isEmpty())
        return;
    if (first < 0 || first > m_symbols.size()) {
        resetSymbols(currentStoreSymbols());
        return;
    }
    const int last = first + int(symbols.size()) - 1;
    beginInsertRows({}, first, last);
    if (first == m_symbols.size()) {
        m_symbols.append(symbols);
    } else {
        for (int i = 0; i < symbols.size(); ++i)
            m_symbols.insert(first + i, symbols[i]);
    }
    reindex(first, int(m_symbols.size()) - 1);
    endInsertRows();
}

void WatchlistModel::onGroupSymbolsRemoved(const QString &groupId, int first, int count) {
    if (groupId != effectiveGroupId() || count <= 0)
        return;
    if (first < 0 || first + count > m_symbols.size()) {
        resetSymbols(currentStoreSymbols());
        return;
    }
    const int last = first + count - 1;
    beginRemoveRows({}, first, last);
    for (int i = first; i <= last; ++i)
        m_rowBySymbol.remove(m_symbols[i]);
    m_symbols.remove(first, count);
    reindex(first, int(m_symbols.size()) - 1);
    endRemoveRows();
}

void WatchlistModel::onGroupSymbolMoved(const QString &groupId, int from, int to) {
    if (groupId != effectiveGroupId() || from == to)
        return;
    if (from < 0 || from >= m_symbols.size() || to < 0 || to >= m_symbols.size()) {
        resetSymbols(currentStoreSymbols());
        return;
    }
    // Qt counts the destination before the row is taken out.
    beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
    m_symbols.move(from, to);
    reindex(std::min(from, to), std::max(from, to));
    endMoveRows();
}

void WatchlistModel::onGroupSymbolsReset(const QString &groupId, const QStringList &symbols) {
    if (groupId != effectiveGroupId())
        return;
    resetSymbols(symbols);
}

void WatchlistModel::onSymbolChanged(const QString &symbol, const QList<int> &roles) {
    const int row = indexOf(symbol);
    if (row < 0)
        return;
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx, roles);
}
