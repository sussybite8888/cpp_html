// The `filter` attribute of the 2D context (Filter Effects 1 §5 <filter-value-list> on a canvas, HTML §4.12.5.1.6).
#pragma once

#include <optional>

#include "base/string.h"
#include "gfx/canvas_ext.h"
#include "gfx/color.h"

namespace web::canvas2d {

struct ParsedCanvasFilter {
  String serialized;         // what the getter returns ("none" or the serialized function list)
  gfx::FilterChain chain;    // the filters in px; `url(#id)` references are kept in `serialized` only
};

// Parses `text` as `none` or a <filter-value-list>. Lengths resolve against `fontSizePx` (the context's font) and
// drop-shadow() colours against `currentColor`. Returns nullopt for anything else (the assignment is then ignored).
std::optional<ParsedCanvasFilter> parseCanvasFilter(const String& text, float fontSizePx, gfx::Color currentColor);

}  // namespace web::canvas2d
