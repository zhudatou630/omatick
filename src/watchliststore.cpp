#include "watchliststore.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QVariantMap>
#include <utility>

#include "jsonfile.h"
#include "symbolresolver.h"

namespace {

const QString kDefaultGroupId = QStringLiteral("default");
const QStringList kDefaultSymbols{QStringLiteral("700.HK"), QStringLiteral("AAPL.US"), QStringLiteral("600519.SH")};

// Rather than have the next save overwrite what can't be read. If even that
// fails, nothing may be saved there.
bool setAside(QFile &file) {
    return file.rename(file.fileName() + QStringLiteral(".broken-") + QString::number(QDateTime::currentSecsSinceEpoch()));
}

} // namespace

WatchlistStore::WatchlistStore(QObject *parent)
    : QObject(parent),
      m_groups{Group{kDefaultGroupId, {}, {}}},
      m_activeGroupId(kDefaultGroupId) {}

QString WatchlistStore::displayName(const Group &group) const {
    return group.name.isEmpty() ? tr("Watchlist") : group.name;
}

QString WatchlistStore::resolveGroupId(const QString &groupId) const {
    return groupId.isEmpty() ? m_activeGroupId : groupId;
}

int WatchlistStore::indexOfGroup(const QString &groupId) const {
    for (int i = 0; i < m_groups.size(); ++i)
        if (m_groups[i].id == groupId)
            return i;
    return -1;
}

WatchlistStore::Group *WatchlistStore::findGroup(const QString &groupId) {
    const int idx = indexOfGroup(groupId);
    return idx >= 0 ? &m_groups[idx] : nullptr;
}

const WatchlistStore::Group *WatchlistStore::findGroup(const QString &groupId) const {
    const int idx = indexOfGroup(groupId);
    return idx >= 0 ? &m_groups[idx] : nullptr;
}

QString WatchlistStore::nextGroupId(const QSet<QString> &reserved) {
    for (;;) {
        const QString candidate = QStringLiteral("g") + QString::number(m_nextGroupSeq++);
        if (!reserved.contains(candidate) && indexOfGroup(candidate) < 0)
            return candidate;
    }
}

void WatchlistStore::rebuildUniqueSymbols() {
    m_uniqueSymbols.clear();
    for (const Group &group : std::as_const(m_groups))
        for (const QString &symbol : group.symbols)
            m_uniqueSymbols.insert(symbol);
}

void WatchlistStore::setStorageError(const QString &error) {
    if (m_storageError == error)
        return;
    m_storageError = error;
    emit storageErrorChanged(QStringLiteral("watchlist"), m_storageError);
}

void WatchlistStore::setOverflowError() {
    // Saving now would drop the rest from the user's file.
    m_savePath.clear();
    setStorageError(tr("The saved watchlist has more than %1 symbols. Only the first are shown, and changes aren't saved until it is shorter")
                        .arg(kMaxWatchlistSize));
}

void WatchlistStore::loadDefaults() {
    m_groups = {Group{kDefaultGroupId, {}, kDefaultSymbols}};
    m_activeGroupId = kDefaultGroupId;
    rebuildUniqueSymbols();
}

bool WatchlistStore::loadFlatSymbols(const QStringList &symbols) {
    Group group{kDefaultGroupId, {}, {}};
    QSet<QString> unique;
    bool overflowed = false;
    for (const QString &symbol : symbols) {
        if (symbol.isEmpty() || unique.contains(symbol))
            continue;
        if (unique.size() >= kMaxWatchlistSize) {
            overflowed = true;
            continue;
        }
        unique.insert(symbol);
        group.symbols << symbol;
    }
    m_groups = {std::move(group)};
    m_activeGroupId = kDefaultGroupId;
    m_uniqueSymbols = std::move(unique);
    return overflowed;
}

bool WatchlistStore::loadV2(const QJsonObject &root) {
    const QJsonValue groupsValue = root.value(QStringLiteral("groups"));
    if (!groupsValue.isArray())
        return false;
    const QJsonArray groupsArray = groupsValue.toArray();
    if (groupsArray.isEmpty())
        return false;

    // Reserve explicit non-empty ids so auto-generated ids never collide with later entries.
    QSet<QString> reservedIds;
    for (const QJsonValue &entry : groupsArray) {
        if (!entry.isObject())
            continue;
        const QString id = entry.toObject().value(QStringLiteral("id")).toString().trimmed();
        if (!id.isEmpty())
            reservedIds.insert(id);
    }

    QVector<Group> loaded;
    QSet<QString> usedIds;
    QSet<QString> unique;
    bool overflowed = false;

    for (const QJsonValue &entry : groupsArray) {
        if (!entry.isObject())
            continue;
        const QJsonObject obj = entry.toObject();
        QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty() || usedIds.contains(id)) {
            for (int n = 1;; ++n) {
                const QString candidate = QStringLiteral("g") + QString::number(n);
                if (!usedIds.contains(candidate) && !reservedIds.contains(candidate)) {
                    id = candidate;
                    break;
                }
            }
        }
        usedIds.insert(id);

        Group group;
        group.id = id;
        group.name = obj.value(QStringLiteral("name")).toString().trimmed();

        QSet<QString> seenInGroup;
        for (const QJsonValue &val : obj.value(QStringLiteral("symbols")).toArray()) {
            const QString symbol = val.toString();
            if (symbol.isEmpty() || seenInGroup.contains(symbol))
                continue;
            if (!unique.contains(symbol)) {
                if (unique.size() >= kMaxWatchlistSize) {
                    overflowed = true;
                    continue;
                }
                unique.insert(symbol);
            }
            seenInGroup.insert(symbol);
            group.symbols << symbol;
        }
        loaded.append(std::move(group));
    }

    if (loaded.isEmpty())
        return false;

    m_groups = std::move(loaded);
    m_uniqueSymbols = std::move(unique);

    const QString savedActive = root.value(QStringLiteral("activeGroupId")).toString().trimmed();
    m_activeGroupId = indexOfGroup(savedActive) >= 0 ? savedActive : m_groups.first().id;

    if (overflowed)
        setOverflowError();
    return true;
}

void WatchlistStore::load(const QString &dataDirectory, const QString &legacyPath) {
    m_groups.clear();
    m_uniqueSymbols.clear();
    m_activeGroupId.clear();
    m_savePath.clear();
    setStorageError({});

    if (dataDirectory.isEmpty()) {
        loadDefaults();
    } else {
        m_savePath = dataDirectory + QStringLiteral("/symbols.json");
        QFile file(m_savePath);
        if (file.exists()) {
            const bool opened = file.open(QIODevice::ReadOnly);
            const QJsonDocument saved = QJsonDocument::fromJson(opened ? file.readAll() : QByteArray());
            file.close();
            if (saved.isArray()) {
                QStringList symbols;
                for (const QJsonValue &symbol : saved.array())
                    symbols << symbol.toString();
                if (loadFlatSymbols(symbols))
                    setOverflowError();
            } else if (!saved.isObject() || !loadV2(saved.object())) {
                if (!setAside(file))
                    m_savePath.clear();
                setStorageError(tr("The saved watchlist can't be read"));
                loadDefaults();
            }
        } else {
            const QString legacyFile = legacyPath.isEmpty() ? dataDirectory + QStringLiteral("/watchlist.json") : legacyPath;
            QFile legacy(legacyFile);
            bool loadedLegacy = false;
            if (legacy.open(QIODevice::ReadOnly)) {
                QStringList symbols;
                for (const QJsonValue &entry : QJsonDocument::fromJson(legacy.readAll()).array())
                    symbols << SymbolResolver::convertLegacyWatchlistCode(entry[QStringLiteral("code")].toString());
                const bool overflowed = loadFlatSymbols(symbols);
                if (!m_groups.first().symbols.isEmpty()) {
                    loadedLegacy = true;
                    if (overflowed)
                        setOverflowError();
                    else
                        save();
                }
            }
            if (!loadedLegacy)
                loadDefaults();
        }
    }

    m_nextGroupSeq = 1;
    for (const Group &group : std::as_const(m_groups)) {
        if (group.id.startsWith(QLatin1Char('g')) && group.id.size() > 1) {
            bool ok = false;
            const int seq = QStringView(group.id).mid(1).toInt(&ok);
            if (ok && seq >= m_nextGroupSeq)
                m_nextGroupSeq = seq + 1;
        }
    }

    const QVector<Group> snapshot = m_groups;
    emit trackedSymbolsChanged();
    emit groupsChanged();
    emit activeGroupChanged();
    for (const Group &group : snapshot)
        emit groupSymbolsReset(group.id, group.symbols);
}

bool WatchlistStore::save() {
    if (m_savePath.isEmpty())
        return false;

    QJsonArray groupsArray;
    for (const Group &group : std::as_const(m_groups)) {
        QJsonObject obj;
        obj[QStringLiteral("id")] = group.id;
        obj[QStringLiteral("name")] = group.name;
        obj[QStringLiteral("symbols")] = QJsonArray::fromStringList(group.symbols);
        groupsArray.append(obj);
    }

    QJsonObject root;
    root[QStringLiteral("version")] = 2;
    root[QStringLiteral("activeGroupId")] = m_activeGroupId;
    root[QStringLiteral("groups")] = groupsArray;

    QSaveFile file(m_savePath);
    if (!saveJson(file, root)) {
        setStorageError(tr("The watchlist can't be saved: %1").arg(file.errorString()));
        return false;
    }
    setStorageError({});
    return true;
}

void WatchlistStore::retranslate() {
    emit groupsChanged();
    emit activeGroupChanged();
}

QVariantList WatchlistStore::groups() const {
    QVariantList result;
    result.reserve(m_groups.size());
    for (const Group &group : m_groups) {
        result.append(QVariantMap{{QStringLiteral("id"), group.id},
                                  {QStringLiteral("name"), displayName(group)},
                                  {QStringLiteral("count"), int(group.symbols.size())},
                                  {QStringLiteral("active"), group.id == m_activeGroupId}});
    }
    return result;
}

QString WatchlistStore::activeGroupName() const {
    const Group *group = findGroup(m_activeGroupId);
    return group ? displayName(*group) : tr("Watchlist");
}

int WatchlistStore::activeGroupIndex() const {
    return indexOfGroup(m_activeGroupId);
}

QStringList WatchlistStore::symbolsInGroup(const QString &groupId) const {
    const Group *group = findGroup(groupId);
    return group ? group->symbols : QStringList();
}

QStringList WatchlistStore::activeSymbols() const {
    const Group *group = findGroup(m_activeGroupId);
    return group ? group->symbols : QStringList();
}

QStringList WatchlistStore::allSymbols() const {
    QStringList ordered;
    ordered.reserve(m_uniqueSymbols.size());
    QSet<QString> seen;
    seen.reserve(m_uniqueSymbols.size());
    for (const Group &group : m_groups) {
        for (const QString &symbol : group.symbols) {
            if (!seen.contains(symbol)) {
                seen.insert(symbol);
                ordered << symbol;
            }
        }
    }
    return ordered;
}

bool WatchlistStore::hasGroup(const QString &groupId) const {
    return indexOfGroup(groupId) >= 0;
}

bool WatchlistStore::containsInGroup(const QString &symbol, const QString &groupId) const {
    const Group *group = findGroup(resolveGroupId(groupId));
    return group && group->symbols.contains(symbol);
}

QStringList WatchlistStore::groupsForSymbol(const QString &symbol) const {
    QStringList ids;
    for (const Group &group : m_groups)
        if (group.symbols.contains(symbol))
            ids << group.id;
    return ids;
}

QString WatchlistStore::createGroup(const QString &name, bool activate) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return {};
    const QString id = nextGroupId();
    m_groups.append(Group{id, trimmed, {}});
    if (activate)
        m_activeGroupId = id;
    save();
    emit groupsChanged();
    if (activate)
        emit activeGroupChanged();
    return id;
}

bool WatchlistStore::renameGroup(const QString &groupId, const QString &name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return false;
    Group *group = findGroup(groupId);
    if (!group || trimmed == displayName(*group))
        return false;
    group->name = trimmed;
    const bool isActive = (group->id == m_activeGroupId);
    save();
    emit groupsChanged();
    if (isActive)
        emit activeGroupChanged();
    return true;
}

bool WatchlistStore::deleteGroup(const QString &groupId) {
    if (m_groups.size() <= 1)
        return false;
    const int idx = indexOfGroup(groupId);
    if (idx < 0)
        return false;

    const bool wasActive = (m_groups[idx].id == m_activeGroupId);
    const QSet<QString> prevUnique = m_uniqueSymbols;
    m_groups.removeAt(idx);
    if (wasActive)
        m_activeGroupId = m_groups[std::min(idx, int(m_groups.size()) - 1)].id;
    rebuildUniqueSymbols();
    const bool uniqueChanged = (m_uniqueSymbols != prevUnique);

    save();
    emit groupsChanged();
    if (wasActive)
        emit activeGroupChanged();
    if (uniqueChanged)
        emit trackedSymbolsChanged();
    return true;
}

bool WatchlistStore::moveGroup(const QString &groupId, int toIndex) {
    const int from = indexOfGroup(groupId);
    if (from < 0 || toIndex < 0 || toIndex >= m_groups.size() || from == toIndex)
        return false;
    m_groups.move(from, toIndex);
    save();
    emit groupsChanged();
    return true;
}

bool WatchlistStore::setActiveGroup(const QString &groupId) {
    if (groupId == m_activeGroupId || indexOfGroup(groupId) < 0)
        return false;
    m_activeGroupId = groupId;
    save();
    emit activeGroupChanged();
    emit groupsChanged();
    return true;
}

bool WatchlistStore::selectGroupOffset(int offset) {
    if (offset == 0 || m_groups.size() <= 1)
        return false;
    const int current = activeGroupIndex();
    const int target = std::clamp(current + offset, 0, int(m_groups.size()) - 1);
    if (target == current)
        return false;
    return setActiveGroup(m_groups[target].id);
}

bool WatchlistStore::addSymbol(const QString &symbol, const QString &groupId) {
    if (symbol.isEmpty())
        return false;
    Group *group = findGroup(resolveGroupId(groupId));
    if (!group || group->symbols.contains(symbol))
        return false;

    const bool isNewUnique = !m_uniqueSymbols.contains(symbol);
    if (isNewUnique && uniqueSymbolCount() >= kMaxWatchlistSize)
        return false;

    const int insertAt = int(group->symbols.size());
    group->symbols.append(symbol);
    if (isNewUnique)
        m_uniqueSymbols.insert(symbol);

    const QString targetId = group->id;
    save();
    if (isNewUnique)
        emit trackedSymbolsChanged();
    emit groupSymbolsInserted(targetId, insertAt, {symbol});
    emit groupsChanged();
    return true;
}

int WatchlistStore::addSymbols(const QStringList &symbols, const QString &groupId) {
    Group *group = findGroup(resolveGroupId(groupId));
    if (!group || symbols.isEmpty())
        return 0;

    QSet<QString> inGroup(group->symbols.cbegin(), group->symbols.cend());
    QStringList added;
    bool uniqueChanged = false;
    for (const QString &symbol : symbols) {
        if (symbol.isEmpty() || inGroup.contains(symbol))
            continue;
        if (!m_uniqueSymbols.contains(symbol)) {
            if (uniqueSymbolCount() >= kMaxWatchlistSize)
                continue;
            m_uniqueSymbols.insert(symbol);
            uniqueChanged = true;
        }
        inGroup.insert(symbol);
        added << symbol;
    }
    if (added.isEmpty())
        return 0;

    const int first = int(group->symbols.size());
    group->symbols.append(added);
    const QString targetId = group->id;

    save();
    if (uniqueChanged)
        emit trackedSymbolsChanged();
    emit groupSymbolsInserted(targetId, first, added);
    emit groupsChanged();
    return int(added.size());
}

bool WatchlistStore::removeSymbol(const QString &symbol, const QString &groupId) {
    Group *group = findGroup(resolveGroupId(groupId));
    if (!group)
        return false;
    const int idx = group->symbols.indexOf(symbol);
    if (idx < 0)
        return false;

    group->symbols.removeAt(idx);
    const QString targetId = group->id;

    bool stillPresent = false;
    for (const Group &other : std::as_const(m_groups)) {
        if (other.symbols.contains(symbol)) {
            stillPresent = true;
            break;
        }
    }
    const bool uniqueChanged = !stillPresent && m_uniqueSymbols.remove(symbol);

    save();
    emit groupSymbolsRemoved(targetId, idx, 1);
    emit groupsChanged();
    if (uniqueChanged)
        emit trackedSymbolsChanged();
    return true;
}

bool WatchlistStore::moveSymbol(const QString &symbol, int toIndex, const QString &groupId) {
    Group *group = findGroup(resolveGroupId(groupId));
    if (!group)
        return false;
    const int from = group->symbols.indexOf(symbol);
    if (from < 0 || toIndex < 0 || toIndex >= group->symbols.size() || from == toIndex)
        return false;

    group->symbols.move(from, toIndex);
    const QString targetId = group->id;
    save();
    emit groupSymbolMoved(targetId, from, toIndex);
    return true;
}

bool WatchlistStore::setGroupSymbols(const QHash<QString, QStringList> &next) {
    QVector<Group> groups = m_groups;
    QVector<Group> changed;
    bool membersChanged = false;
    for (auto it = next.cbegin(); it != next.cend(); ++it) {
        const int index = indexOfGroup(it.key());
        const QSet<QString> members(it->cbegin(), it->cend());
        if (index < 0 || members.size() != it->size() || members.contains(QString()))
            return false;
        const QStringList before = std::exchange(groups[index].symbols, *it);
        if (before == *it)
            continue;
        membersChanged = membersChanged || members != QSet<QString>(before.cbegin(), before.cend());
        changed << groups[index];
    }
    QSet<QString> unique;
    for (const Group &group : std::as_const(groups))
        unique.unite({group.symbols.cbegin(), group.symbols.cend()});
    if (changed.isEmpty() || unique.size() > kMaxWatchlistSize)
        return false;

    const bool added = !m_uniqueSymbols.contains(unique);
    const bool removed = !unique.contains(m_uniqueSymbols);
    m_groups = groups;
    m_uniqueSymbols = unique;
    save();
    // Quotes are there before the rows that show them, and go after them.
    if (added && !removed)
        emit trackedSymbolsChanged();
    for (const Group &group : std::as_const(changed))
        emit groupSymbolsReset(group.id, group.symbols);
    if (membersChanged)
        emit groupsChanged();
    if (removed)
        emit trackedSymbolsChanged();
    return true;
}

bool WatchlistStore::setSymbolGroups(const QString &symbol, const QStringList &groupIds) {
    if (symbol.isEmpty())
        return false;

    QSet<QString> targetIds;
    for (const QString &id : groupIds)
        if (indexOfGroup(id) >= 0)
            targetIds.insert(id);

    const bool wasPresent = m_uniqueSymbols.contains(symbol);
    const bool willBePresent = !targetIds.isEmpty();
    if (!wasPresent && willBePresent && uniqueSymbolCount() >= kMaxWatchlistSize)
        return false;

    struct Removal {
        QString groupId;
        int index;
    };
    struct Insertion {
        QString groupId;
        int index;
    };
    QVector<Removal> removals;
    QVector<Insertion> insertions;

    for (Group &group : m_groups) {
        const int idx = group.symbols.indexOf(symbol);
        const bool shouldContain = targetIds.contains(group.id);
        if (idx >= 0 && !shouldContain) {
            group.symbols.removeAt(idx);
            removals.push_back({group.id, idx});
        } else if (idx < 0 && shouldContain) {
            const int insertAt = int(group.symbols.size());
            group.symbols.append(symbol);
            insertions.push_back({group.id, insertAt});
        }
    }

    if (removals.isEmpty() && insertions.isEmpty())
        return false;

    if (!wasPresent && willBePresent)
        m_uniqueSymbols.insert(symbol);
    else if (wasPresent && !willBePresent)
        m_uniqueSymbols.remove(symbol);

    save();
    if (!wasPresent && willBePresent)
        emit trackedSymbolsChanged();
    for (const Removal &r : removals)
        emit groupSymbolsRemoved(r.groupId, r.index, 1);
    for (const Insertion &ins : insertions)
        emit groupSymbolsInserted(ins.groupId, ins.index, {symbol});
    emit groupsChanged();
    if (wasPresent && !willBePresent)
        emit trackedSymbolsChanged();
    return true;
}
