#pragma once

#include <QString>
#include <QVariantMap>
#include <optional>

#include "markettypes.h"

// What each kind of drawing on the candles has, and is called.
namespace drawings {

// "hline" for a horizontal line, else the kind's own.
QString kindName(const omatick::ChartDrawing &drawing);
// Not for "hline", which is no kind but a period.
std::optional<omatick::ChartDrawing::Kind> kindOf(const QString &name);

// Whether it can go on past its later end.
bool extends(const omatick::ChartDrawing &drawing);

// Whether it can be drawn. Puts the earlier end first, and clears what its kind
// doesn't have.
bool settle(omatick::ChartDrawing &drawing);

// What a new one of its kind starts with, until the user has changed one.
struct Defaults {
    omatick::DrawingStyle style;
    bool extendRight = false;
    bool operator==(const Defaults &) const = default;
};
// By the kind's name.
QStringList kinds();
Defaults defaultsOf(const QString &kind);
// Whether the kind remembers if it goes on. A trendline doesn't, as one that
// does is a ray, which is a tool of its own.
bool remembersExtending(const QString &kind);

// For QML and the files: {color, color2, width, dashed, border, fill, ratios,
// percents, prices, joined, levels: [{ratio, shown}]}, the colors by number or
// as "#rrggbb". Only what is in the map is changed, and then made to fit
// the kind.
QVariantMap toMap(const omatick::DrawingStyle &style);
void change(omatick::DrawingStyle &style, const QVariantMap &changes, const QString &kind);

} // namespace drawings
