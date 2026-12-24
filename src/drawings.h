#pragma once

#include <QString>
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

} // namespace drawings
