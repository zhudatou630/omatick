#include "symbolresolver.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>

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

} // namespace

SymbolResolver::Result SymbolResolver::resolve(const QString &input) {
    const QString text = input.trimmed().toUpper();
    if (text.isEmpty())
        return {};
    const Result beijing{{}, tr("Beijing Stock Exchange symbols aren't supported yet"), true};
    const Result unknown{{}, tr("Can't read %1 as a symbol. Try 700, 600519 or AAPL").arg(text)};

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
