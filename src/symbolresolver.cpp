#include "symbolresolver.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <algorithm>

using omatick::Market;

namespace {

bool matches(const char *pattern, const QString &text) {
    return QRegularExpression(QRegularExpression::anchoredPattern(QLatin1String(pattern))).match(text).hasMatch();
}

QString withoutLeadingZeros(const QString &digits) {
    qsizetype i = 0;
    while (i < digits.size() - 1 && digits[i] == '0')
        ++i;
    return digits.mid(i);
}

bool hasStandardSuffix(const QString &text) {
    return text.endsWith(".SH") || text.endsWith(".SZ") || text.endsWith(".HK")
        || text.endsWith(".US") || text.endsWith(".BJ");
}

// Rewrites common broker/Yahoo/TradingView prefixes and suffixes into Longbridge form.
QString normalizeExternal(const QString &text) {
    if (const qsizetype colon = text.indexOf(':'); colon > 0) {
        const QString prefix = text.left(colon);
        const QString body = text.mid(colon + 1);
        if (body.isEmpty() || body.contains(':'))
            return text;
        if ((prefix == "SH" || prefix == "SSE" || prefix == "SS") && matches("[0-9]{6}", body))
            return body + ".SH";
        if ((prefix == "SZ" || prefix == "SZSE") && matches("[0-9]{6}", body))
            return body + ".SZ";
        if ((prefix == "BJ" || prefix == "BSE") && matches("[0-9]{6}", body))
            return body + ".BJ";
        if ((prefix == "HK" || prefix == "HKEX" || prefix == "SEHK")
            && (matches("[0-9]+", body) || matches("[A-Z][A-Z0-9]*", body)))
            return body + ".HK";
        if (prefix == "US" || prefix == "NASDAQ" || prefix == "NYSE" || prefix == "AMEX"
            || prefix == "ARCA" || prefix == "BATS")
            return body.endsWith(".US") ? body : body + ".US";
        return text;
    }

    if (hasStandardSuffix(text))
        return text;

    if (text.endsWith(".SS"))
        return text.chopped(3) + ".SH";

    if (const qsizetype dot = text.indexOf('.'); dot > 0) {
        const QString prefix = text.left(dot);
        const QString body = text.mid(dot + 1);
        if (!body.isEmpty()) {
            if ((prefix == "SH" || prefix == "SSE" || prefix == "SS") && matches("[0-9]{6}", body))
                return body + ".SH";
            if ((prefix == "SZ" || prefix == "SZSE") && matches("[0-9]{6}", body))
                return body + ".SZ";
            if ((prefix == "BJ" || prefix == "BSE") && matches("[0-9]{6}", body))
                return body + ".BJ";
            if ((prefix == "HK" || prefix == "HKEX" || prefix == "SEHK") && matches("[0-9]+", body))
                return body + ".HK";
            if (prefix == "US" || prefix == "NASDAQ" || prefix == "NYSE" || prefix == "AMEX"
                || prefix == "ARCA" || prefix == "BATS")
                return body + ".US";
        }
    }

    if (matches("(SH|SZ|BJ)[0-9]{6}", text))
        return text.mid(2) + "." + text.left(2);
    if (matches("HK[0-9]{1,5}", text))
        return text.mid(2) + ".HK";

    return text;
}

bool isWrapperChar(QChar ch) {
    switch (ch.unicode()) {
    case '"': case '\'': case '`':
    case '(': case ')': case '[': case ']': case '{': case '}':
    case 0xFF08: case 0xFF09: // （ ）
    case 0x3010: case 0x3011: // 【 】
    case 0x300A: case 0x300B: // 《 》
    case 0x300C: case 0x300D: // 「 」
    case 0x201C: case 0x201D: // “ ”
    case 0x2018: case 0x2019: // ‘ ’
        return true;
    default:
        return false;
    }
}

QString stripWrappers(const QString &token) {
    qsizetype begin = 0;
    qsizetype end = token.size();
    while (begin < end && isWrapperChar(token[begin]))
        ++begin;
    while (end > begin && isWrapperChar(token[end - 1]))
        --end;
    return token.mid(begin, end - begin).trimmed();
}

bool hasNonAscii(const QString &token) {
    for (QChar ch : token)
        if (ch.unicode() > 127)
            return true;
    return false;
}

bool isClearlyNonSymbol(const QString &token) {
    if (token.isEmpty() || hasNonAscii(token))
        return true;
    if (token.contains('%') || token.startsWith('+') || token.startsWith('-'))
        return true;
    const QString upper = token.toUpper();
    // Decimal prices, dates/times, 7+ digit volumes, or numbers with K/M/B/W/T units.
    if (matches("[0-9]+\\.[0-9]+", upper)
        || matches("[0-9]{2,4}[-/][0-9]{1,2}([-/][0-9]{1,2})?", upper)
        || matches("[0-9]{1,2}:[0-9]{2}(:[0-9]{2})?", upper)
        || matches("[0-9]{7,}", upper)
        || matches("[0-9]+(\\.[0-9]+)?[KMBWT]", upper))
        return true;
    return false;
}

bool isStrongHeaderWord(const QString &upper) {
    static const QSet<QString> words{
        QStringLiteral("SYMBOL"), QStringLiteral("SYMBOLS"), QStringLiteral("CODE"), QStringLiteral("CODES"),
        QStringLiteral("TICKER"), QStringLiteral("TICKERS"), QStringLiteral("NAME"), QStringLiteral("STOCK"),
        QStringLiteral("STOCKNAME"), QStringLiteral("PRICE"), QStringLiteral("LASTPRICE"),
        QStringLiteral("PREVCLOSE"), QStringLiteral("CLOSE"), QStringLiteral("CHANGE"),
        QStringLiteral("CHANGEPCT"), QStringLiteral("CHG"), QStringLiteral("PERCENT"),
        QStringLiteral("VOLUME"), QStringLiteral("TURNOVER"), QStringLiteral("AMOUNT"),
        QStringLiteral("MARKET"), QStringLiteral("EXCHANGE"), QStringLiteral("CURRENCY"),
        QStringLiteral("DATE"), QStringLiteral("TIME"), QStringLiteral("DATETIME"),
        QStringLiteral("GROUP"), QStringLiteral("SECTOR"), QStringLiteral("INDUSTRY"),
        QStringLiteral("REMARK"), QStringLiteral("NOTES"), QStringLiteral("SHARES"),
        QStringLiteral("QUANTITY"), QStringLiteral("MARKETCAP"), QStringLiteral("STATUS"),
    };
    return words.contains(upper);
}

bool isHeaderWord(const QString &upper) {
    if (isStrongHeaderWord(upper))
        return true;
    static const QSet<QString> weak{
        QStringLiteral("OPEN"), QStringLiteral("HIGH"), QStringLiteral("LOW"), QStringLiteral("LAST"),
        QStringLiteral("COST"), QStringLiteral("QTY"), QStringLiteral("VOL"), QStringLiteral("PCT"),
        QStringLiteral("PE"), QStringLiteral("PB"), QStringLiteral("AVG"), QStringLiteral("TYPE"),
        QStringLiteral("VALUE"), QStringLiteral("CAP"), QStringLiteral("PNL"), QStringLiteral("PROFIT"),
    };
    return weak.contains(upper);
}

QString cleanHeaderToken(const QString &token) {
    qsizetype begin = 0;
    qsizetype end = token.size();
    while (begin < end && (token[begin].isSpace() || token[begin].isPunct()))
        ++begin;
    while (end > begin && (token[end - 1].isSpace() || token[end - 1].isPunct()))
        --end;
    return token.mid(begin, end - begin).toLower();
}

bool isSymbolHeaderToken(const QString &token) {
    static const QSet<QString> names{
        QStringLiteral("code"), QStringLiteral("codes"),
        QStringLiteral("symbol"), QStringLiteral("symbols"),
        QStringLiteral("ticker"), QStringLiteral("tickers"),
        QStringLiteral("stock"), QStringLiteral("security"),
        QStringLiteral("代码"), QStringLiteral("股票代码"), QStringLiteral("证券代码"),
        QStringLiteral("基金代码"),
    };
    return names.contains(cleanHeaderToken(token));
}

bool isNameHeaderToken(const QString &token) {
    static const QSet<QString> names{
        QStringLiteral("name"), QStringLiteral("stockname"), QStringLiteral("securityname"),
        QStringLiteral("名称"), QStringLiteral("简称"), QStringLiteral("股票名称"), QStringLiteral("证券名称"),
    };
    return names.contains(cleanHeaderToken(token));
}

bool isMarketFieldHeaderToken(const QString &token) {
    static const QSet<QString> fields{
        QStringLiteral("price"), QStringLiteral("lastprice"), QStringLiteral("prevclose"),
        QStringLiteral("close"), QStringLiteral("open"), QStringLiteral("high"),
        QStringLiteral("low"), QStringLiteral("last"), QStringLiteral("change"),
        QStringLiteral("changepct"), QStringLiteral("chg"), QStringLiteral("percent"),
        QStringLiteral("pct"), QStringLiteral("volume"), QStringLiteral("vol"),
        QStringLiteral("turnover"), QStringLiteral("amount"), QStringLiteral("shares"),
        QStringLiteral("quantity"), QStringLiteral("qty"), QStringLiteral("marketcap"),
        QStringLiteral("cap"), QStringLiteral("value"), QStringLiteral("cost"),
        QStringLiteral("pe"), QStringLiteral("pb"), QStringLiteral("pnl"), QStringLiteral("profit"),
        QStringLiteral("价格"), QStringLiteral("现价"), QStringLiteral("最新价"),
        QStringLiteral("收盘价"), QStringLiteral("昨收"), QStringLiteral("开盘"),
        QStringLiteral("最高"), QStringLiteral("最低"), QStringLiteral("成交量"),
        QStringLiteral("成交额"), QStringLiteral("涨跌"), QStringLiteral("涨跌幅"),
        QStringLiteral("涨幅"), QStringLiteral("市值"), QStringLiteral("数量"),
        QStringLiteral("持仓"),
    };
    return fields.contains(cleanHeaderToken(token));
}

bool isHeaderRow(const QStringList &tokens) {
    if (tokens.size() < 2)
        return false;
    bool hasStrong = false;
    for (const QString &token : tokens) {
        if (isSymbolHeaderToken(token)) {
            hasStrong = true;
            continue;
        }
        if (hasNonAscii(token)) {
            if (isMarketFieldHeaderToken(token))
                hasStrong = true;
            continue;
        }
        const QString upper = cleanHeaderToken(token).toUpper();
        if (isStrongHeaderWord(upper))
            hasStrong = true;
        else if (!isHeaderWord(upper))
            return false;
    }
    return hasStrong;
}

// "Stock Code" is a code and "Stock Name" a name.
QString lastWord(const QString &title) {
    return title.section(' ', -1);
}

int detectHeaderSymbolCol(const QStringList &titles) {
    int stock = -1;
    for (int i = 0; i < int(titles.size()); ++i) {
        const QString first = cleanHeaderToken(titles[i].section(' ', 0, 0));
        const QString last = cleanHeaderToken(lastWord(titles[i]));
        // A market has a code as well.
        if (!isSymbolHeaderToken(last) || first == QLatin1String("market") || first == QLatin1String("exchange"))
            continue;
        if (last != QLatin1String("stock") && last != QLatin1String("security"))
            return i;
        if (stock < 0)
            stock = i; // Its name, if there is a code too.
    }
    return stock;
}

struct ImportCollector {
    SymbolResolver::ImportParseResult result;
    QSet<QString> seenCandidates;
    QSet<QString> seenUnsupported;

    void recordResolved(const QString &raw, const SymbolResolver::Result &resolved) {
        if (!resolved.symbols.isEmpty()) {
            const QString key = resolved.symbols.join('|');
            if (!seenCandidates.contains(key)) {
                seenCandidates.insert(key);
                result.candidates.push_back({raw, resolved.symbols});
            }
            return;
        }
        if (resolved.beijing) {
            const QString key = raw.trimmed().toUpper();
            if (!seenUnsupported.contains(key)) {
                seenUnsupported.insert(key);
                result.unsupported << raw;
            }
            return;
        }
        ++result.skippedTokens;
    }

    void addJsonItem(const QJsonValue &item) {
        QString raw;
        if (item.isString()) {
            raw = item.toString().trimmed();
        } else if (item.isObject()) {
            const QJsonObject obj = item.toObject();
            for (const char *field : {"code", "symbol", "ticker", "stockCode", "stock_code"}) {
                const QJsonValue val = obj.value(QLatin1String(field));
                if (val.isString() && !val.toString().trimmed().isEmpty()) {
                    raw = val.toString().trimmed();
                    break;
                }
            }
        }
        if (raw.isEmpty() || isClearlyNonSymbol(raw)) {
            ++result.skippedTokens;
            return;
        }
        recordResolved(raw, SymbolResolver::resolve(raw));
    }
};

bool tryParseJson(const QString &trimmed, ImportCollector &collector) {
    if (!trimmed.startsWith('[') && !trimmed.startsWith('{'))
        return false;
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError)
        return false;

    if (doc.isArray()) {
        for (const QJsonValue &item : doc.array())
            collector.addJsonItem(item);
        return true;
    }
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (const QJsonValue groups = obj.value(QStringLiteral("groups")); groups.isArray()) {
            for (const QJsonValue &groupVal : groups.toArray()) {
                if (!groupVal.isObject())
                    continue;
                const QJsonValue symbols = groupVal.toObject().value(QStringLiteral("symbols"));
                if (symbols.isArray()) {
                    for (const QJsonValue &sym : symbols.toArray())
                        collector.addJsonItem(sym);
                }
            }
            return true;
        }
        if (const QJsonValue symbols = obj.value(QStringLiteral("symbols")); symbols.isArray()) {
            for (const QJsonValue &sym : symbols.toArray())
                collector.addJsonItem(sym);
            return true;
        }
        return true;
    }
    return false;
}

} // namespace

SymbolResolver::Result SymbolResolver::resolve(const QString &input) {
    const QString raw = input.trimmed().toUpper();
    if (raw.isEmpty())
        return {};
    const Result beijing{{}, tr("Beijing Stock Exchange symbols aren't supported yet"), true};
    const Result unknown{{}, tr("Can't read %1 as a symbol. Try 700, 600519 or AAPL").arg(raw)};

    const QString text = normalizeExternal(raw);
    const qsizetype dot = text.lastIndexOf('.');
    const QString code = text.left(dot);
    const QString suffix = dot < 0 ? QString() : text.mid(dot);
    if (suffix == ".BJ")
        return beijing;
    if (suffix == ".HK") {
        if (matches("[0-9]+", code))
            return {{withoutLeadingZeros(code) + suffix}, {}};
        return matches("[A-Z][A-Z0-9]*", code) ? Result{{text}, {}} : unknown;
    }
    if (suffix == ".SH" || suffix == ".SZ")
        return matches("[0-9]{6}", code) ? Result{{text}, {}} : unknown;

    if (matches("[0-9]{1,5}", text))
        return {{withoutLeadingZeros(text) + ".HK"}, {}};
    if (matches("[0-9]{6}", text)) {
        // 000001 is both the Shanghai index and a Shenzhen bank.
        if (text.startsWith("000"))
            return {{text + ".SH", text + ".SZ"}, {}};
        if (text.startsWith('5') || text.startsWith('6'))
            return {{text + ".SH"}, {}};
        if (text.startsWith('0') || text.startsWith('1') || text.startsWith('3'))
            return {{text + ".SZ"}, {}};
        if (text.startsWith('4') || text.startsWith('8') || text.startsWith("92"))
            return beijing;
        return unknown;
    }
    // Longbridge writes US indexes with a leading dot, .DJI.US.
    const QString us = suffix == ".US" ? code : text;
    return matches("\\.?[A-Z][A-Z0-9.-]*", us) ? Result{{us + ".US"}, {}} : unknown;
}

SymbolResolver::ImportParseResult SymbolResolver::parseImportText(const QString &text) {
    ImportCollector collector;
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return collector.result;

    if (tryParseJson(trimmed, collector))
        return collector.result;

    static const QRegularExpression lineBreak(QStringLiteral("\\r\\n|\\n|\\r"));
    static const QRegularExpression tokenSplit(QStringLiteral("[,;\\t\\s\\x{FF0C}\\x{3001}\\x{FF1B}]+"));

    // The header's cells, and those of the rows under it: an empty one or a space
    // in a name must not shift the price into the code's place.
    QString delimiter;
    const auto cellsOf = [&](const QString &row, const QStringList &tokens) {
        if (delimiter.isEmpty() || !row.contains(delimiter))
            return tokens;
        const QRegularExpression outsideQuotes(delimiter + QStringLiteral("(?=(?:[^\"]*\"[^\"]*\")*[^\"]*$)"));
        QStringList cells;
        for (const QString &cell : row.split(outsideQuotes))
            cells << stripWrappers(cell.trimmed());
        return cells;
    };

    bool inTable = false;     // Under a header, so only its code column counts.
    int headerSymbolCol = -1; // None in a table without codes.
    QVector<int> headerFallbackCols;
    for (const QString &rawLine : text.split(lineBreak, Qt::SkipEmptyParts)) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty())
            continue;
        QStringList tokens;
        for (const QString &piece : line.split(tokenSplit, Qt::SkipEmptyParts)) {
            const QString cleaned = stripWrappers(piece);
            if (!cleaned.isEmpty())
                tokens << cleaned;
        }
        if (tokens.isEmpty())
            continue;
        if (line.startsWith('#') || line.startsWith("//")) {
            collector.result.skippedTokens += int(tokens.size());
            continue;
        }
        const QString delimiterBefore = delimiter;
        delimiter.clear();
        for (const QChar c : QStringLiteral("\t,;\uFF0C\uFF1B")) {
            if (rawLine.contains(c)) {
                delimiter = c;
                break;
            }
        }
        QStringList titles = cellsOf(rawLine, tokens);
        for (QString &title : titles)
            title = title.simplified();
        const int symbolCol = detectHeaderSymbolCol(titles);
        int marketFields = 0;
        bool sure = false; // LOW and COST are fields, but tickers too.
        for (const QString &title : std::as_const(titles)) {
            const QString last = lastWord(title);
            if (isMarketFieldHeaderToken(last)) {
                ++marketFields;
                sure = sure || hasNonAscii(last) || isStrongHeaderWord(cleanHeaderToken(last).toUpper());
            }
        }
        // Beside these the other columns may be called anything, but aren't numbers.
        const bool known = (symbolCol >= 0 && titles.size() > 1 && (!delimiter.isEmpty() || marketFields > 0))
            || (marketFields > 1 && sure);
        const bool numbered = std::any_of(tokens.cbegin(), tokens.cend(), [](const QString &token) { return matches("[0-9]+", token); });
        if ((known && !numbered) || isHeaderRow(tokens)) {
            headerSymbolCol = symbolCol;
            inTable = symbolCol >= 0 || marketFields > 0;
            headerFallbackCols.clear();
            for (int i = 0; i < int(titles.size()); ++i) {
                if (i != headerSymbolCol && isNameHeaderToken(lastWord(titles[i])))
                    headerFallbackCols.push_back(i);
            }
            collector.result.skippedTokens += int(tokens.size());
            continue;
        }

        delimiter = delimiterBefore; // The header's still.
        const QStringList cells = cellsOf(rawLine, tokens);
        if (inTable && cells.size() > 1) {
            const auto tryCol = [&](int col) {
                // The code may have the name after it in its cell.
                const QString token = stripWrappers(cells.value(col).simplified().section(' ', 0, 0));
                if (isClearlyNonSymbol(token))
                    return false;
                const Result resolved = resolve(token);
                if (resolved.symbols.isEmpty() && !resolved.beijing)
                    return false;
                collector.recordResolved(token, resolved);
                return true;
            };
            bool matched = tryCol(headerSymbolCol);
            // A Chinese name in the code's place means the two are swapped.
            if (!matched && hasNonAscii(cells.value(headerSymbolCol))) {
                for (int col : std::as_const(headerFallbackCols)) {
                    if (tryCol(col)) {
                        matched = true;
                        break;
                    }
                }
            }
            collector.result.skippedTokens += int(tokens.size()) - (matched ? 1 : 0);
            continue;
        }

        struct TokenEval {
            QString raw;
            bool nonSymbol = false;
            Result resolved;
        };
        QVector<TokenEval> evals;
        evals.reserve(tokens.size());
        bool hasTableFeature = false;
        for (const QString &token : tokens) {
            TokenEval eval{token, false, {}};
            if (isClearlyNonSymbol(token)) {
                eval.nonSymbol = true;
                hasTableFeature = true;
            } else {
                eval.resolved = resolve(token);
                if (eval.resolved.symbols.isEmpty() && !eval.resolved.beijing) {
                    eval.nonSymbol = true;
                    hasTableFeature = true;
                }
            }
            evals.push_back(std::move(eval));
        }

        const bool tableRow = evals.size() > 1 && hasTableFeature;
        bool picked = false;
        for (const TokenEval &eval : evals) {
            if (eval.nonSymbol || (tableRow && picked)) {
                ++collector.result.skippedTokens;
                continue;
            }
            collector.recordResolved(eval.raw, eval.resolved);
            picked = true;
        }
    }
    return collector.result;
}

QString SymbolResolver::convertLegacyWatchlistCode(const QString &legacy) {
    const QString code = legacy.trimmed().toUpper();
    return matches("(SH|SZ)[0-9]{6}", code) ? code.mid(2) + "." + code.left(2) : QString();
}

Market SymbolResolver::market(const QString &symbol) {
    if (symbol.endsWith(".HK"))
        return Market::HK;
    if (symbol.endsWith(".US"))
        return Market::US;
    if (symbol.endsWith(".SH"))
        return Market::SH;
    if (symbol.endsWith(".SZ"))
        return Market::SZ;
    return Market::Unknown;
}

QByteArray SymbolResolver::timeZoneId(const QString &symbol) {
    switch (market(symbol)) {
    case Market::US: return "America/New_York";
    case Market::HK: return "Asia/Hong_Kong";
    default: return "Asia/Shanghai";
    }
}

int SymbolResolver::priceDecimals(const QString &symbol, double price) {
    const Market where = market(symbol);
    // Mainland funds trade in thousandths, as cheap Hong Kong shares do.
    const bool fund = (where == Market::SH && symbol.startsWith('5'))
                   || (where == Market::SZ && (symbol.startsWith("15") || symbol.startsWith("16") || symbol.startsWith("18")));
    return fund || (where == Market::HK && price > 0 && price < 10) ? 3 : 2;
}

QDateTime SymbolResolver::exchangeTime(const QString &symbol, std::int64_t timestamp) {
    // Making a zone from its name is most of the work, and each push asks twice.
    static const QTimeZone newYork("America/New_York"), hongKong("Asia/Hong_Kong"), shanghai("Asia/Shanghai");
    const Market where = market(symbol);
    return QDateTime::fromSecsSinceEpoch(timestamp, where == Market::US ? newYork : where == Market::HK ? hongKong : shanghai);
}

QDate SymbolResolver::exchangeDate(const QString &symbol, std::int64_t timestamp) {
    return exchangeTime(symbol, timestamp).date();
}
