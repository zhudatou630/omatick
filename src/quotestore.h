#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariant>

#include "markettypes.h"

// Live quote state for every tracked symbol, whether watchlisted or only viewed.
class QuoteStore : public QObject {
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
        HasChangeRole,
        SubscribedRole,
    };
    Q_ENUM(Role)

    using QObject::QObject;

    bool contains(const QString &symbol) const;
    QStringList symbols() const;
    omatick::QuoteSnapshot quote(const QString &symbol) const;
    QVariant value(const QString &symbol, int role) const;
    static QHash<int, QByteArray> roleNames();

    // Adds an empty entry if not present. Returns true if newly created.
    bool ensure(const QString &symbol);
    bool remove(const QString &symbol);
    void prune(const QSet<QString> &keep);

    void applyInfo(const omatick::StaticSecurityInfo &info);
    void applySnapshot(const omatick::QuoteSnapshot &snapshot);
    void applyPush(const omatick::QuoteSnapshot &push);
    void setSubscribed(const QStringList &symbols, bool subscribed);
    void retranslate();
    void setNotificationsPaused(bool paused);

signals:
    void symbolChanged(const QString &symbol, const QList<int> &roles);

private:
    struct Entry {
        omatick::QuoteSnapshot quote;
        bool isIndex = false;
        bool subscribed = false;
        bool operator==(const Entry &) const = default;
    };
    static QVariant roleData(const Entry &entry, int role);
    void update(const QString &symbol, const Entry &next);

    QHash<QString, Entry> m_entries;
    QHash<QString, quint32> m_dirtyRoles;
    bool m_notificationsPaused = false;
};
