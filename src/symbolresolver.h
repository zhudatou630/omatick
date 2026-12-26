#pragma once

#include <QCoreApplication>
#include <QDateTime>
#include <QStringList>
#include <QVector>

#include "markettypes.h"

// Turns what the user types into Longbridge symbols, such as 700.HK.
class SymbolResolver {
    Q_DECLARE_TR_FUNCTIONS(SymbolResolver)

public:
    struct Result {
        QStringList symbols; // Two when the code exists in both Shanghai and Shenzhen.
        QString error;       // Set when the input can't be a supported symbol.
        bool beijing = false; // It is one, of an exchange Longbridge doesn't have.
    };
    struct ImportCandidate {
        QString raw;          // Original token
        QStringList symbols;  // Resolved candidates (1, or 2 for ambiguous 000xxx)
    };
    struct ImportParseResult {
        QVector<ImportCandidate> candidates; // Deduplicated by resolved symbols, preserving order
        QStringList unsupported;             // Explicitly unsupported symbols (e.g. Beijing)
        int skippedTokens = 0;               // Ignored non-symbol tokens (headers, names, prices)
    };

    static Result resolve(const QString &input);
    static ImportParseResult parseImportText(const QString &text);

    // The old omatick's sh600519 as 600519.SH, or empty when it isn't one.
    static QString convertLegacyWatchlistCode(const QString &legacy);

    static omatick::Market market(const QString &symbol);
    static QByteArray timeZoneId(const QString &symbol);
    // How many decimals the exchange quotes a price with.
    static int priceDecimals(const QString &symbol, double price);
    // A Unix time on the clock at the symbol's exchange, and the day it falls on.
    static QDateTime exchangeTime(const QString &symbol, std::int64_t timestamp);
    static QDate exchangeDate(const QString &symbol, std::int64_t timestamp);
};
