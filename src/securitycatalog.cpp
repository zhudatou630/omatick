#include "securitycatalog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <cstring>
#include <malloc.h>
#include <string_view>
#include <vector>

#include "pinyin_initials_table.h"
#include "symbolresolver.h"

using omatick::Market;
using omatick::SymbolCandidate;

namespace {

constexpr char kHeader[] = "# version=1 updated=";

struct Phrase {
    QStringView text;
    QLatin1StringView initials;
};

// Words that read a character differently than initialOf() does. Words it already
// gets right (银行, 长城, 厦门, 西藏, 重工, 重汽, 重药, 藏格, 宝藏) need no line.
constexpr Phrase kPhrases[] = {
    {u"重庆", QLatin1StringView("cq")}, {u"重慶", QLatin1StringView("cq")},
    {u"重百", QLatin1StringView("cb")}, {u"重组", QLatin1StringView("cz")},
    {u"重塑", QLatin1StringView("cs")}, {u"成长", QLatin1StringView("cz")},
    {u"增长", QLatin1StringView("zz")}, {u"音乐", QLatin1StringView("yy")},
    {u"音樂", QLatin1StringView("yy")}, {u"行动", QLatin1StringView("xd")},
    {u"行云", QLatin1StringView("xy")}, {u"行星", QLatin1StringView("xx")},
    {u"出行", QLatin1StringView("cx")}, {u"旅行", QLatin1StringView("lx")},
    {u"飞行", QLatin1StringView("fx")}, {u"并行", QLatin1StringView("bx")},
    {u"知行", QLatin1StringView("zx")}, {u"智行", QLatin1StringView("zx")},
    {u"永安行", QLatin1StringView("yax")}, {u"三人行", QLatin1StringView("srx")},
    {u"任子行", QLatin1StringView("rzx")}, {u"亚厦", QLatin1StringView("ys")},
    {u"广厦", QLatin1StringView("gs")}, {u"商厦", QLatin1StringView("ss")},
    {u"大厦", QLatin1StringView("ds")}, {u"夏厦", QLatin1StringView("xs")},
    {u"大参林", QLatin1StringView("dsl")}, {u"东阿", QLatin1StringView("de")},
    {u"阿胶", QLatin1StringView("ej")}, {u"会稽", QLatin1StringView("kj")},
    {u"盛屯", QLatin1StringView("ct")},
};

// 0 when the character has no initial.
char initialOf(char16_t c) {
    switch (c) {
    // The reading finance names use, where the table has another.
    case u'行': return 'h';
    case u'长': case u'長': return 'c';
    case u'厦': case u'廈': return 'x';
    case u'藏': return 'z';
    case u'重': return 'z';
    case u'乐': case u'樂': return 'l';
    case u'调': case u'調': return 't';
    case u'晟': return 's';
    case u'埔': return 'p';
    case u'泊': return 'b';
    case u'呷': return 'g';
    case u'鹄': return 'h';
    default: break;
    }
    if (c >= 0x4E00 && c <= 0x9FFF)
        return kCjkPinyinInitials[c - 0x4E00];
    if (c >= 'A' && c <= 'Z')
        return char(c - 'A' + 'a');
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? char(c) : 0;
}

// Full-width letters as ASCII ones, and no spaces: 万 科Ａ is 万科A.
QString normalized(const QString &text) {
    QString out = text.normalized(QString::NormalizationForm_KC);
    out.removeIf([](QChar c) { return c.isSpace(); });
    return out;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }

// Where needle starts in text, or -1. Ignores ASCII case and the text's spaces;
// needle must be lower case and without any.
qsizetype find(std::string_view text, std::string_view needle) {
    for (std::size_t start = 0; start + needle.size() <= text.size(); ++start) {
        if (lower(text[start]) != needle[0])
            continue;
        std::size_t matched = 1;
        for (std::size_t i = start + 1; i < text.size() && matched < needle.size(); ++i) {
            if (text[i] == ' ')
                continue;
            if (lower(text[i]) != needle[matched])
                break;
            ++matched;
        }
        if (matched == needle.size())
            return qsizetype(start);
    }
    return -1;
}

// The text up to the next tab, taken off the front of line.
std::string_view takeColumn(std::string_view &line) {
    const std::size_t tab = line.find('\t');
    const std::string_view column = line.substr(0, tab);
    line.remove_prefix(tab == std::string_view::npos ? line.size() : tab + 1);
    return column;
}

enum Rank { ExactCode, CodePrefix, TextPrefix, Contains, RankCount, NoMatch = RankCount };

Rank rankOf(std::string_view symbol, std::string_view name, std::string_view initials, std::string_view query,
            std::string_view hkQuery) {
    const std::string_view codeQuery = symbol.ends_with(".HK") ? hkQuery : query;
    // .DJI.US is found as dji too.
    if (symbol.starts_with('.') && !codeQuery.starts_with('.'))
        symbol.remove_prefix(1);
    const std::string_view code = symbol.substr(0, symbol.rfind('.'));
    if (find(symbol, codeQuery) == 0)
        return codeQuery.size() == code.size() || codeQuery.size() == symbol.size() ? ExactCode : CodePrefix;
    const qsizetype inName = find(name, query);
    const qsizetype inInitials = find(initials, query);
    if (inName == 0 || inInitials == 0)
        return TextPrefix;
    return inName > 0 || inInitials > 0 || find(code, query) > 0 ? Contains : NoMatch;
}

} // namespace

bool SecurityCatalog::loadFromFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QByteArray data = file.readAll();
    const qsizetype end = data.indexOf('\n');
    if (file.error() != QFileDevice::NoError || end < 0 || !data.startsWith(kHeader))
        return false;
    bool ok = false;
    const qsizetype start = qsizetype(std::strlen(kHeader));
    const qint64 updatedAt = data.mid(start, end - start).toLongLong(&ok);
    if (!ok)
        return false;
    m_data = std::move(data);
    m_updatedAt = updatedAt;
    return true;
}

void SecurityCatalog::unload() {
    m_data.clear();
    m_data.squeeze();
    malloc_trim(0);
}

bool SecurityCatalog::needsRefresh(qint64 nowSec, qint64 maxAgeSec) const {
    // A time in the future means the clock was wrong once; don't trust it.
    return m_updatedAt <= 0 || m_updatedAt > nowSec || nowSec - m_updatedAt >= maxAgeSec;
}

QVector<SymbolCandidate> SecurityCatalog::search(const QString &query, const QSet<QString> &watchlistSymbols,
                                                 int limit) const {
    const QByteArray needle = normalized(query).toUtf8().toLower();
    if (needle.isEmpty() || limit <= 0)
        return {};
    const std::string_view text(needle.constData(), std::size_t(needle.size()));

    // Longbridge writes 00700 as 700.HK. Six digits are a mainland code instead.
    std::string_view hkText = text;
    const std::size_t digits = std::min(text.find_first_not_of("0123456789"), text.size());
    if (digits <= 5 && (digits == text.size() || text[digits] == '.')) {
        while (hkText.size() > 1 && hkText[0] == '0' && hkText[1] != '.')
            hkText.remove_prefix(1);
    }

    QSet<QByteArray> watched;
    for (const QString &symbol : watchlistSymbols)
        watched.insert(symbol.toUtf8());

    // The first `limit` lines of each rank: exact codes, the watchlist's before the
    // others, and then the other ranks the same way.
    std::array<std::vector<std::string_view>, 2 * RankCount> found;
    // Those that start with the text are all kept, for the best to be picked:
    // 腾讯 means 腾讯控股, not 腾讯控股-R or an index named after it.
    std::array<std::vector<std::pair<std::size_t, std::string_view>>, 2> prefixed;
    std::string_view rest(m_data.constData(), std::size_t(m_data.size()));
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        const std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));

        std::string_view columns = line;
        const std::string_view symbol = takeColumn(columns);
        const std::string_view name = takeColumn(columns);
        const std::string_view initials = takeColumn(columns);
        if (columns.empty()) // The header, or a damaged line.
            continue;
        const Rank rank = rankOf(symbol, name, initials, text, hkText);
        if (rank == NoMatch)
            continue;
        const bool isWatched = watched.contains(QByteArray::fromRawData(symbol.data(), qsizetype(symbol.size())));
        const std::size_t place = rank == ExactCode ? (isWatched ? 0 : 1) : std::size_t(isWatched ? 1 + rank : RankCount + rank);
        if (rank == TextPrefix) {
            const bool isIndex = (symbol.starts_with("000") && symbol.ends_with(".SH"))
                              || (symbol.starts_with("399") && symbol.ends_with(".SZ"));
            prefixed[isWatched ? 0 : 1].emplace_back(name.size() + (isIndex && name.size() > text.size() ? 1000 : 0), line);
            continue;
        }
        auto &lines = found[place];
        if (lines.size() < std::size_t(limit))
            lines.push_back(line);
    }

    for (std::size_t i = 0; i < prefixed.size(); ++i) {
        // Equals stay in the file's order, which is the order of the lines.
        const auto better = [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : a.second.data() < b.second.data();
        };
        auto &all = prefixed[i];
        const std::size_t kept = std::min(all.size(), std::size_t(limit));
        std::partial_sort(all.begin(), all.begin() + std::ptrdiff_t(kept), all.end(), better);
        for (std::size_t k = 0; k < kept; ++k)
            found[i == 0 ? 1 + TextPrefix : RankCount + TextPrefix].push_back(all[k].second);
    }

    QVector<SymbolCandidate> result;
    for (const auto &lines : found) {
        for (std::string_view line : lines) {
            if (result.size() == limit)
                return result;
            SymbolCandidate candidate;
            candidate.symbol = QString::fromUtf8(takeColumn(line));
            candidate.name = QString::fromUtf8(takeColumn(line));
            result.append(candidate);
        }
    }
    return result;
}

bool SecurityCatalog::writeCatalogFile(const QString &path, const QVector<CatalogEntry> &entries, qint64 nowSec) {
    QByteArray data = kHeader + QByteArray::number(nowSec) + '\n';
    const qsizetype headerSize = data.size();
    for (const CatalogEntry &entry : entries) {
        // simplified() also takes out the tabs and newlines that would break a line.
        const QString symbol = entry.symbol.simplified();
        if (SymbolResolver::market(symbol) == Market::Unknown)
            continue;
        const QString name = entry.name.normalized(QString::NormalizationForm_KC).simplified();
        data += symbol.toUtf8() + '\t' + name.toUtf8() + '\t' + computePinyinInitials(name).toLatin1() + '\t'
              + symbol.mid(symbol.lastIndexOf('.') + 1).toLatin1() + '\n';
    }
    if (data.size() == headerSize || !QDir().mkpath(QFileInfo(path).path()))
        return false;
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

bool SecurityCatalog::isFilteredHkDerivative(const QString &symbol, const QString &) {
    // HKEX Stock Code Allocation Plan, 12 March 2026. The code alone decides: names
    // are free text, and a share may well have 牛 or 购 in its own. Everything else
    // stays, such as shares and ETFs (1-9999), USD ETFs (41500-41599) and the
    // renminbi counters (80000-89999, but for the warrants among them).
    // https://www.hkex.com.hk/-/media/HKEX-Market/Products/Securities/Stock-Code-Allocation-Plan/scap.pdf
    if (!symbol.endsWith(".HK"))
        return false;
    const int code = QStringView(symbol).chopped(3).toInt(); // 0 for an index such as HSI.HK.
    return (code >= 10000 && code <= 29999)  // Derivative warrants (窝轮)
        || (code >= 47000 && code <= 48999)  // Inline warrants (界内证)
        || (code >= 49500 && code <= 69999)  // Callable bull/bear contracts (牛熊证)
        || (code >= 89200 && code <= 89599); // Derivative warrants traded in renminbi
}

QString SecurityCatalog::computePinyinInitials(const QString &name) {
    const QString text = normalized(name);
    QString out;
    for (qsizetype i = 0; i < text.size();) {
        const QStringView rest = QStringView(text).mid(i);
        const auto *phrase = std::find_if(std::begin(kPhrases), std::end(kPhrases),
                                          [&](const Phrase &p) { return rest.startsWith(p.text); });
        if (phrase != std::end(kPhrases)) {
            out += phrase->initials;
            i += phrase->text.size();
            continue;
        }
        if (const char initial = initialOf(text[i].unicode()))
            out += QLatin1Char(initial);
        ++i;
    }
    return out;
}
