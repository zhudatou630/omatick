#include "quotestore.h"

#include "symbolresolver.h"

using omatick::QuoteSnapshot;
using omatick::TradeSession;

namespace {

bool sameDay(const QString &symbol, std::int64_t a, std::int64_t b) {
    return SymbolResolver::exchangeDate(symbol, a) == SymbolResolver::exchangeDate(symbol, b);
}

static_assert(QuoteStore::SubscribedRole - QuoteStore::SymbolRole < 32);
constexpr quint32 roleBit(int role) {
    return 1u << (role - QuoteStore::SymbolRole);
}

QList<int> rolesFromMask(quint32 mask) {
    QList<int> roles;
    for (int role = QuoteStore::SymbolRole; role <= QuoteStore::SubscribedRole; ++role)
        if (mask & roleBit(role))
            roles << role;
    return roles;
}

} // namespace

bool QuoteStore::contains(const QString &symbol) const {
    return m_entries.contains(symbol);
}

QStringList QuoteStore::symbols() const {
    return m_entries.keys();
}

QuoteSnapshot QuoteStore::quote(const QString &symbol) const {
    const auto it = m_entries.constFind(symbol);
    return it == m_entries.cend() ? QuoteSnapshot() : it->quote;
}

QVariant QuoteStore::value(const QString &symbol, int role) const {
    const auto it = m_entries.constFind(symbol);
    return it == m_entries.cend() ? QVariant() : roleData(*it, role);
}

QVariant QuoteStore::roleData(const Entry &entry, int role) {
    const QuoteSnapshot &q = entry.quote;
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
    case IsIndexRole: return entry.isIndex;
    case MarketRole: return int(SymbolResolver::market(q.symbol));
    case HasChangeRole: return comparable;
    case SubscribedRole: return entry.subscribed;
    case PriceDecimalsRole: return SymbolResolver::priceDecimals(q.symbol, q.lastPrice);
    }
    return {};
}

QHash<int, QByteArray> QuoteStore::roleNames() {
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

bool QuoteStore::ensure(const QString &symbol) {
    if (symbol.isEmpty() || m_entries.contains(symbol))
        return false;
    Entry entry;
    entry.quote.symbol = symbol;
    m_entries.insert(symbol, entry);
    return true;
}

bool QuoteStore::remove(const QString &symbol) {
    m_dirtyRoles.remove(symbol);
    return m_entries.remove(symbol);
}

void QuoteStore::prune(const QSet<QString> &keep) {
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (!keep.contains(it.key())) {
            m_dirtyRoles.remove(it.key());
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
}

void QuoteStore::applyInfo(const omatick::StaticSecurityInfo &info) {
    const auto it = m_entries.constFind(info.symbol);
    if (it == m_entries.cend())
        return;
    Entry next = *it;
    next.quote.name = info.name;
    next.isIndex = info.isIndex;
    update(info.symbol, next);
}

void QuoteStore::applySnapshot(const QuoteSnapshot &snapshot) {
    const auto it = m_entries.constFind(snapshot.symbol);
    if (it == m_entries.cend())
        return;
    Entry next = *it;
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
    update(snapshot.symbol, next);
}

void QuoteStore::applyPush(const QuoteSnapshot &push) {
    const auto it = m_entries.constFind(push.symbol);
    if (it == m_entries.cend())
        return;
    Entry next = *it;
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
    update(push.symbol, next);
}

void QuoteStore::setSubscribed(const QStringList &symbols, bool subscribed) {
    for (const QString &symbol : symbols) {
        if (const auto it = m_entries.constFind(symbol); it != m_entries.cend()) {
            Entry next = *it;
            next.subscribed = subscribed;
            update(symbol, next);
        }
    }
}

void QuoteStore::retranslate() {
    if (m_notificationsPaused) {
        for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
            m_dirtyRoles[it.key()] |= roleBit(SessionLabelRole);
        return;
    }
    const QStringList all = m_entries.keys();
    for (const QString &symbol : all) {
        if (!m_entries.contains(symbol))
            continue;
        if (m_notificationsPaused)
            m_dirtyRoles[symbol] |= roleBit(SessionLabelRole);
        else
            emit symbolChanged(symbol, {SessionLabelRole});
    }
}

void QuoteStore::setNotificationsPaused(bool paused) {
    if (m_notificationsPaused == paused)
        return;
    m_notificationsPaused = paused;
    if (paused)
        return;
    // Re-check each time, as a slot may remove entries or pause again.
    while (!m_notificationsPaused && !m_dirtyRoles.isEmpty()) {
        const auto it = m_dirtyRoles.begin();
        const QString symbol = it.key();
        const quint32 dirty = it.value();
        m_dirtyRoles.erase(it);
        if (dirty != 0 && m_entries.contains(symbol))
            emit symbolChanged(symbol, rolesFromMask(dirty));
    }
}

void QuoteStore::update(const QString &symbol, const Entry &next) {
    auto it = m_entries.find(symbol);
    if (it == m_entries.end() || *it == next)
        return;
    quint32 changed = 0;
    for (int role = SymbolRole; role <= SubscribedRole; ++role)
        if (roleData(*it, role) != roleData(next, role))
            changed |= roleBit(role);
    *it = next;
    if (!changed)
        return;
    if (m_notificationsPaused)
        m_dirtyRoles[symbol] |= changed;
    else
        emit symbolChanged(symbol, rolesFromMask(changed));
}
