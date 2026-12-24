#include "drawings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

using omatick::ChartDrawing;
using omatick::ChartPeriod;
using Kind = ChartDrawing::Kind;

namespace drawings {

namespace {
constexpr std::array<const char *, 5> kindNames{"trend", "rect", "vline", "channel", "fib"}; // By Kind.
}

QString kindName(const ChartDrawing &drawing) {
    return QString::fromLatin1(drawing.isHorizontal() ? "hline" : kindNames[size_t(drawing.kind)]);
}

std::optional<Kind> kindOf(const QString &name) {
    const auto found = std::find(kindNames.begin(), kindNames.end(), name);
    return found == kindNames.end() ? std::nullopt : std::optional(Kind(found - kindNames.begin()));
}

bool extends(const ChartDrawing &drawing) {
    return !drawing.isHorizontal() && drawing.kind != Kind::Rect && drawing.kind != Kind::Vertical;
}

bool settle(ChartDrawing &drawing) {
    if (!std::isfinite(drawing.price1) || drawing.period < 0 || drawing.period > int(ChartPeriod::Month))
        return false;
    if (drawing.isHorizontal()) {
        drawing = {.price1 = drawing.price1, .id = drawing.id};
        return true;
    }
    if (drawing.kind == Kind::Vertical) {
        drawing = {drawing.period, drawing.price1, drawing.time1, drawing.price1, drawing.time1, Kind::Vertical, false, 0, drawing.id};
        return true;
    }
    if (!extends(drawing))
        drawing.extendRight = false;
    if (drawing.kind != Kind::Channel)
        drawing.offset = 0;
    if (!std::isfinite(drawing.price2) || !std::isfinite(drawing.offset) || drawing.time1 == drawing.time2
        || ((drawing.kind == Kind::Rect || drawing.kind == Kind::Fib) && drawing.price1 == drawing.price2)
        || (drawing.kind == Kind::Channel && drawing.offset == 0))
        return false;
    if (drawing.time1 > drawing.time2) {
        std::swap(drawing.time1, drawing.time2);
        std::swap(drawing.price1, drawing.price2);
    }
    return true;
}

} // namespace drawings
