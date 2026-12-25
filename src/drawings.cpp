#include "drawings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

using omatick::ChartDrawing;
using omatick::ChartPeriod;
using omatick::DrawingStyle;
using omatick::FibLevel;
using Kind = ChartDrawing::Kind;

namespace drawings {

namespace {
constexpr std::array<const char *, 6> kindNames{"trend", "rect", "vline", "channel", "fib", "ratio"}; // By Kind.

const QVector<FibLevel> usualLevels{{0}, {0.236}, {0.382}, {0.5}, {0.618}, {0.786}, {1}, {1.272, false}, {1.618, false}, {2.618, false}};

// As QML and the files have it: a number, or a color's code.
QVariant colorOut(int color) {
    return color < DrawingStyle::CustomColor ? QVariant(color) : QVariant(QColor(QRgb(color)).name());
}

int colorIn(const QVariant &value) {
    if (const QColor custom = omatick::hexColor(value.toString()); custom.isValid())
        return DrawingStyle::CustomColor + int(custom.rgb() & 0xffffff);
    bool number = false;
    const int index = value.toInt(&number);
    return number ? index : -1;
}

void fit(DrawingStyle &style, const QString &kind) {
    const bool area = kind == "rect" || kind == "channel";
    const auto color = [](int index) { return (index >= 0 && index < 7) || (index >= DrawingStyle::CustomColor && index < 2 * DrawingStyle::CustomColor) ? index : -1; };
    style.color = color(style.color);
    style.color2 = kind == "ratio" ? color(style.color2) : -1;
    style.width = std::clamp(style.width, 1, 3);
    style.border = style.border || !area || !style.fill;
    style.fill = style.fill || !area;
    const bool usable = style.levels.size() == usualLevels.size()
        && std::all_of(style.levels.cbegin(), style.levels.cend(), [](const FibLevel &level) { return std::abs(level.ratio) <= 20; });
    if (kind != "fib") {
        style.levels.clear();
        style.ratios = style.prices = style.joined = true;
        style.percents = false;
        return;
    }
    if (!usable)
        style.levels = usualLevels;
    // Something of it is always there to see and to hold.
    style.joined = style.joined || std::none_of(style.levels.cbegin(), style.levels.cend(), [](const FibLevel &level) { return level.shown; });
}
}

QString kindName(const ChartDrawing &drawing) {
    return QString::fromLatin1(drawing.isHorizontal() ? "hline" : kindNames[size_t(drawing.kind)]);
}

std::optional<Kind> kindOf(const QString &name) {
    const auto found = std::find(kindNames.begin(), kindNames.end(), name);
    return found == kindNames.end() ? std::nullopt : std::optional(Kind(found - kindNames.begin()));
}

bool extends(const ChartDrawing &drawing) {
    return !drawing.isHorizontal() && drawing.kind != Kind::Rect && drawing.kind != Kind::Vertical && drawing.kind != Kind::Ratio;
}

bool settle(ChartDrawing &drawing) {
    if (!std::isfinite(drawing.price1) || drawing.period < 0 || drawing.period > int(ChartPeriod::Month))
        return false;
    fit(drawing.style, kindName(drawing));
    if (drawing.isHorizontal()) {
        drawing = {.price1 = drawing.price1, .id = drawing.id, .style = drawing.style};
        return true;
    }
    if (drawing.kind == Kind::Vertical) {
        drawing = {drawing.period, drawing.price1, drawing.time1, drawing.price1, drawing.time1, Kind::Vertical, false, 0, drawing.id, drawing.style};
        return true;
    }
    if (!extends(drawing))
        drawing.extendRight = false;
    if (drawing.kind != Kind::Channel && drawing.kind != Kind::Ratio)
        drawing.offset = 0;
    if (!std::isfinite(drawing.price2) || !std::isfinite(drawing.offset) || drawing.time1 == drawing.time2
        || ((drawing.kind == Kind::Rect || drawing.kind == Kind::Fib) && drawing.price1 == drawing.price2)
        || (drawing.kind == Kind::Channel && drawing.offset == 0)
        // The stop and the target are on either side of the entry.
        || (drawing.kind == Kind::Ratio && !((drawing.price2 - drawing.price1) * drawing.offset < 0)))
        return false;
    if (drawing.time1 > drawing.time2) {
        std::swap(drawing.time1, drawing.time2);
        if (drawing.kind != Kind::Ratio)
            std::swap(drawing.price1, drawing.price2);
    }
    return true;
}

QStringList kinds() {
    QStringList all{"hline"};
    for (const char *name : kindNames)
        all << QString::fromLatin1(name);
    return all;
}

Defaults defaultsOf(const QString &kind) {
    Defaults defaults{{}, kind == "fib"};
    fit(defaults.style, kind);
    return defaults;
}

bool remembersExtending(const QString &kind) {
    return kind == "channel" || kind == "fib";
}

QVariantMap toMap(const DrawingStyle &style) {
    QVariantList levels;
    for (const FibLevel &level : style.levels)
        levels << QVariantMap{{"ratio", level.ratio}, {"shown", level.shown}};
    return {{"color", colorOut(style.color)}, {"color2", colorOut(style.color2)}, {"width", style.width}, {"dashed", style.dashed},
            {"border", style.border}, {"fill", style.fill}, {"ratios", style.ratios},
            {"percents", style.percents}, {"prices", style.prices}, {"joined", style.joined}, {"levels", levels}};
}

void change(DrawingStyle &style, const QVariantMap &changes, const QString &kind) {
    style.color = colorIn(changes.value("color", style.color));
    style.color2 = colorIn(changes.value("color2", style.color2));
    style.width = changes.value("width", style.width).toInt();
    style.dashed = changes.value("dashed", style.dashed).toBool();
    style.border = changes.value("border", style.border).toBool();
    style.fill = changes.value("fill", style.fill).toBool();
    style.ratios = changes.value("ratios", style.ratios).toBool();
    style.percents = changes.value("percents", style.percents).toBool();
    style.prices = changes.value("prices", style.prices).toBool();
    style.joined = changes.value("joined", style.joined).toBool();
    if (changes.contains("levels")) {
        style.levels.clear();
        for (const QVariantList levels = changes["levels"].toList(); const QVariant &each : levels) {
            const QVariantMap level = each.toMap();
            bool number = false;
            const double ratio = level["ratio"].toDouble(&number);
            style.levels << FibLevel{number ? ratio : std::numeric_limits<double>::quiet_NaN(), level["shown"].toBool()};
        }
    }
    fit(style, kind);
}

} // namespace drawings
