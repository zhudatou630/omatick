#pragma once

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QVector>
#include <cstdint>
#include <vector>

#include "markettypes.h"

struct CatalogEntry {
    QString symbol;
    QString name;
};

// Every security of the markets we follow, searchable by code, name or pinyin
// initials. The file stays one block of bytes in memory, with an index of its
// lines, and only while loaded.
class SecurityCatalog {
public:
    // False when the file is missing or isn't a catalog; what was loaded stays.
    bool loadFromFile(const QString &path);
    // Gives the memory back to the system. updatedAt() is still known after.
    void unload();
    bool isLoaded() const { return !m_data.isEmpty(); }
    qint64 updatedAt() const { return m_updatedAt; } // Unix seconds, 0 before the first load.
    bool needsRefresh(qint64 nowSec, qint64 maxAgeSec = 7 * 86400) const;

    // Best matches first: exact code, start of the code, start of the name or
    // initials, shorter names first, and anywhere in them. The watchlist's own lead, but never push an
    // exact code down.
    QVector<omatick::SymbolCandidate> search(const QString &query, const QSet<QString> &watchlistSymbols,
                                             int limit = 25) const;

    // Replaces the file in one step. Writes every entry it can, so drop the
    // isFilteredHkDerivative ones first. An empty list fails and keeps the old file.
    static bool writeCatalogFile(const QString &path, const QVector<CatalogEntry> &entries, qint64 nowSec);
    // Hong Kong's warrants, inline warrants and bull/bear contracts.
    static bool isFilteredHkDerivative(const QString &symbol, const QString &name);
    // 贵州茅台 as gzmt, in lower case, with ASCII letters and digits kept.
    static QString computePinyinInitials(const QString &name);

private:
    // Where a line's columns are in m_data. Each ends a tab before the next.
    struct Row {
        std::uint32_t start, nameStart, initialsStart, initialsEnd;
    };

    QByteArray m_data;
    std::vector<Row> m_rows;
    qint64 m_updatedAt = 0;
};
