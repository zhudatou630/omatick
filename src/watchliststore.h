#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>
#include <algorithm>

// Longbridge pushes quotes for at most this many symbols at once.
constexpr int kMaxWatchlistSize = 500;

// The watchlist's groups, symbol membership, ordering, and persistence.
// Always holds at least one group, with activeGroupId pointing to an existing one.
class WatchlistStore : public QObject {
    Q_OBJECT
    // [{id, name, count, active}]
    Q_PROPERTY(QVariantList groups READ groups NOTIFY groupsChanged)
    Q_PROPERTY(QString activeGroupId READ activeGroupId NOTIFY activeGroupChanged)
    Q_PROPERTY(QString activeGroupName READ activeGroupName NOTIFY activeGroupChanged)
    Q_PROPERTY(int groupCount READ groupCount NOTIFY groupsChanged)
    Q_PROPERTY(int uniqueSymbolCount READ uniqueSymbolCount NOTIFY trackedSymbolsChanged)
    Q_PROPERTY(int maxSymbolCount READ maxSymbolCount CONSTANT)

public:
    struct Group {
        QString id;
        QString name; // Empty for an unnamed default group, shown as tr("Watchlist").
        QStringList symbols;
    };

    explicit WatchlistStore(QObject *parent = nullptr);

    void load(const QString &dataDirectory, const QString &legacyPath = {});
    bool save();
    QString storageError() const { return m_storageError; }
    // Re-emits group metadata so an unnamed default group follows a language switch.
    void retranslate();

    QVariantList groups() const;
    int groupCount() const { return int(m_groups.size()); }
    QString activeGroupId() const { return m_activeGroupId; }
    QString activeGroupName() const;
    int activeGroupIndex() const;
    Q_INVOKABLE QStringList symbolsInGroup(const QString &groupId) const;
    QStringList activeSymbols() const;
    QStringList allSymbols() const;
    int uniqueSymbolCount() const { return int(m_uniqueSymbols.size()); }
    int maxSymbolCount() const { return kMaxWatchlistSize; }
    Q_INVOKABLE bool hasGroup(const QString &groupId) const;
    Q_INVOKABLE bool contains(const QString &symbol) const { return m_uniqueSymbols.contains(symbol); }
    Q_INVOKABLE bool containsInGroup(const QString &symbol, const QString &groupId = {}) const;
    Q_INVOKABLE QStringList groupsForSymbol(const QString &symbol) const;
    bool canAddUniqueCount(int newUniqueCount) const { return newUniqueCount >= 0 && newUniqueCount <= remainingCapacity(); }
    int remainingCapacity() const { return std::max(0, kMaxWatchlistSize - uniqueSymbolCount()); }

    Q_INVOKABLE QString createGroup(const QString &name, bool activate = true);
    Q_INVOKABLE bool renameGroup(const QString &groupId, const QString &name);
    Q_INVOKABLE bool deleteGroup(const QString &groupId);
    Q_INVOKABLE bool moveGroup(const QString &groupId, int toIndex);
    Q_INVOKABLE bool setActiveGroup(const QString &groupId);
    Q_INVOKABLE bool selectGroupOffset(int offset);

    Q_INVOKABLE bool addSymbol(const QString &symbol, const QString &groupId = {});
    int addSymbols(const QStringList &symbols, const QString &groupId = {});
    Q_INVOKABLE bool removeSymbol(const QString &symbol, const QString &groupId = {});
    Q_INVOKABLE bool moveSymbol(const QString &symbol, int toIndex, const QString &groupId = {});
    // Replaces what is in some groups, by their ids, and saves once. Does nothing
    // when a group is gone or would have a symbol twice, there would be too many,
    // or all is so already.
    bool setGroupSymbols(const QHash<QString, QStringList> &next);
    Q_INVOKABLE bool setSymbolGroups(const QString &symbol, const QStringList &groupIds);

signals:
    void groupsChanged();
    void activeGroupChanged();
    void groupSymbolsInserted(const QString &groupId, int first, const QStringList &symbols);
    void groupSymbolsRemoved(const QString &groupId, int first, int count);
    void groupSymbolMoved(const QString &groupId, int from, int to);
    void groupSymbolsReset(const QString &groupId, const QStringList &symbols);
    void trackedSymbolsChanged();
    void storageErrorChanged(const QString &source, const QString &error);

private:
    QString displayName(const Group &group) const;
    QString resolveGroupId(const QString &groupId) const;
    int indexOfGroup(const QString &groupId) const;
    Group *findGroup(const QString &groupId);
    const Group *findGroup(const QString &groupId) const;
    QString nextGroupId(const QSet<QString> &reserved = {});
    void rebuildUniqueSymbols();
    void setStorageError(const QString &error);
    void setOverflowError();
    void loadDefaults();
    bool loadFlatSymbols(const QStringList &symbols);
    bool loadV2(const QJsonObject &root);

    QVector<Group> m_groups;
    QString m_activeGroupId;
    QSet<QString> m_uniqueSymbols;
    QString m_savePath;
    QString m_storageError;
    int m_nextGroupSeq = 1;
};
