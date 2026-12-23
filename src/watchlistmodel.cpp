#include "watchlistmodel.h"

#include "symbolresolver.h"

using omatick::QuoteSnapshot;
using omatick::TradeSession;

namespace {

bool sameDay(const QString &symbol, std::int64_t a, std::int64_t b) {
    return SymbolResolver::exchangeDate(symbol, a) == SymbolResolver::exchangeDate(symbol, b);
}

} // namespace

int WatchlistModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant WatchlistModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &row = m_rows[index.row()];
    const QuoteSnapshot &q = row.quote;
    const auto percent = [](double price, double base) { return base > 0 ? (price - base) / base * 100 : 0.0; };
    const bool comparable = q.hasValidQuote && q.prevClose > 0;
    switch (role) {
    case SymbolRole: return q.symbol;
    case NameRole: return q.name.isEmpty() ? q.symbol : q.name;
    case LastPriceRole: return q.lastPrice;
    case PrevCloseRole: return q.prevClose;
    case ChangeRole: return comparable ? q.lastPrice - q.prevClose : 0.0;
    case ChangePercentRole: return comparable ? percent(q.lastPrice, q.prevClose) : 0.0;
    case SessionRole: return int(q.session);
    case SessionLabelRole:
        switch (q.session) {
        case TradeSession::Regular: return QString();
        case TradeSession::PreMarket: return tr("Pre-market");
        case TradeSession::PostMarket: return tr("After hours");
        case TradeSession::Overnight: return tr("Overnight");
        }
        return {};
    case HasExtendedRole: return q.hasExtendedQuote && q.extendedPrevClose > 0;
    case ExtendedPriceRole: return q.extendedPrice;
    case ExtendedChangePercentRole:
        return q.hasExtendedQuote ? percent(q.extendedPrice, q.extendedPrevClose) : 0.0;
    case HasValidQuoteRole: return q.hasValidQuote;
    case IsIndexRole: return row.isIndex;
    case MarketRole: return int(SymbolResolver::market(q.symbol));
    case HasChangeRole: return comparable;
    case SubscribedRole: return row.subscribed;
    case PriceDecimalsRole: return SymbolResolver::priceDecimals(q.symbol, q.lastPrice);
    }
    return {};
}

QHash<int, QByteArray> WatchlistModel::roleNames() const {
    return {{SymbolRole, "symbol"},
            {NameRole, "name"},
            {LastPriceRole, "lastPrice"},
            {PrevCloseRole, "prevClose"},
            {ChangeRole, "change"},
            {ChangePercentRole, "changePercent"},
            {SessionRole, "session"},
            {SessionLabelRole, "sessionLabel"},
            {HasExtendedRole, "hasExtended"},
            {ExtendedPriceRole, "extendedPrice"},
            {ExtendedChangePercentRole, "extendedChangePercent"},
            {HasValidQuoteRole, "hasValidQuote"},
            {IsIndexRole, "isIndex"},
            {MarketRole, "market"},
            {PriceDecimalsRole, "priceDecimals"},
            {HasChangeRole, "hasChange"},
            {SubscribedRole, "subscribed"}};
}

QStringList WatchlistModel::symbols() const {
    QStringList all;
    for (const Row &row : m_rows)
        all << row.quote.symbol;
    return all;
}

int WatchlistModel::indexOf(const QString &symbol) const {
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].quote.symbol == symbol)
            return i;
    return -1;
}

QuoteSnapshot WatchlistModel::quote(const QString &symbol) const {
    const int row = indexOf(symbol);
    return row < 0 ? QuoteSnapshot() : m_rows[row].quote;
}

QVariant WatchlistModel::value(const QString &symbol, Role role) const {
    return data(index(indexOf(symbol)), role);
}

bool WatchlistModel::append(const QString &symbol) {
    if (symbol.isEmpty() || indexOf(symbol) >= 0 || m_rows.size() >= kMaxWatchlistSize)
        return false;
    beginInsertRows({}, int(m_rows.size()), int(m_rows.size()));
    Row row;
    row.quote.symbol = symbol;
    m_rows << row;
    endInsertRows();
    return true;
}

bool WatchlistModel::remove(const QString &symbol) {
    const int row = indexOf(symbol);
    if (row < 0)
        return false;
    beginRemoveRows({}, row, row);
    m_rows.removeAt(row);
    endRemoveRows();
    return true;
}

bool WatchlistModel::move(const QString &symbol, int offset) {
    const int from = indexOf(symbol);
    const int to = from + offset;
    if (from < 0 || to < 0 || to >= m_rows.size() || offset == 0)
        return false;
    // Qt counts the destination before the row is taken out.
    beginMoveRows({}, from, from, {}, offset > 0 ? to + 1 : to);
    m_rows.move(from, to);
    endMoveRows();
    return true;
}

void WatchlistModel::applyInfo(const omatick::StaticSecurityInfo &info) {
    const int row = indexOf(info.symbol);
    if (row < 0)
        return;
    Row next = m_rows[row];
    next.quote.name = info.name;
    next.isIndex = info.isIndex;
    update(row, next);
}

void WatchlistModel::applySnapshot(const QuoteSnapshot &snapshot) {
    const int row = indexOf(snapshot.symbol);
    if (row < 0)
        return;
    Row next = m_rows[row];
    QuoteSnapshot &q = next.quote;
    const QuoteSnapshot before = q;
    // A push can overtake the reply to an earlier request; only the previous
    // close, which pushes lack, is then news, and only within the same day.
    if (snapshot.timestamp >= before.timestamp)
        q = snapshot;
    else if (sameDay(q.symbol, snapshot.timestamp, before.timestamp))
        q.prevClose = snapshot.prevClose;
    else
        return;
    if (q.name.isEmpty())
        q.name = before.name;
    if (before.hasExtendedQuote && before.extendedTimestamp > snapshot.extendedTimestamp
        && before.extendedTimestamp > q.timestamp) {
        q.session = before.session;
        q.hasExtendedQuote = true;
        q.extendedPrice = before.extendedPrice;
        q.extendedPrevClose = before.extendedPrevClose;
        q.extendedTimestamp = before.extendedTimestamp;
        q.extendedSession = before.extendedSession;
    }
    update(row, next);
}

void WatchlistModel::applyPush(const QuoteSnapshot &push) {
    const int row = indexOf(push.symbol);
    if (row < 0)
        return;
    Row next = m_rows[row];
    QuoteSnapshot &q = next.quote;
    if (push.session == TradeSession::Regular) {
        if (push.timestamp < q.timestamp)
            return;
        // On a new day the previous close is yesterday's price, which a push
        // doesn't say: unknown until the next snapshot.
        if (q.timestamp > 0 && !sameDay(q.symbol, push.timestamp, q.timestamp))
            q.prevClose = 0;
        q.lastPrice = push.lastPrice;
        q.openPrice = push.openPrice;
        q.highPrice = push.highPrice;
        q.lowPrice = push.lowPrice;
        q.turnover = push.turnover;
        q.volume = push.volume;
        q.timestamp = push.timestamp;
        q.hasValidQuote = push.lastPrice > 0;
        // The regular session trades again, so the extended price is history.
        if (push.timestamp >= q.extendedTimestamp) {
            q.session = TradeSession::Regular;
            q.hasExtendedQuote = false;
        }
    } else {
        // Late, when the regular session has traded since.
        if (push.extendedTimestamp < q.extendedTimestamp || push.extendedTimestamp <= q.timestamp)
            return;
        // A push doesn't say what it is compared with: within a session that
        // stays, and a new session starts from the regular price.
        if (!q.hasExtendedQuote || q.extendedSession != push.session)
            q.extendedPrevClose = q.lastPrice;
        q.session = push.session;
        q.hasExtendedQuote = true;
        q.extendedPrice = push.extendedPrice;
        q.extendedTimestamp = push.extendedTimestamp;
        q.extendedSession = push.session;
    }
    update(row, next);
}

void WatchlistModel::setSubscribed(const QStringList &symbols, bool subscribed) {
    for (const QString &symbol : symbols) {
        if (const int row = indexOf(symbol); row >= 0) {
            Row next = m_rows[row];
            next.subscribed = subscribed;
            update(row, next);
        }
    }
}

void WatchlistModel::retranslate() {
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(int(m_rows.size()) - 1), {SessionLabelRole});
}

void WatchlistModel::update(int row, const Row &next) {
    if (m_rows[row] == next)
        return;
    m_rows[row] = next;
    emit dataChanged(index(row), index(row));
}
