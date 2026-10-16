// Owner: shaping-aat. Apple Advanced Typography shaping (morx, kerx, kern, trak).
// Created by w0-lower-modules as the dispatch point declared in WORKPLAN §2.1.
#pragma once

#include "base/string.h"
#include "fonts/shaper.h"

namespace web::fonts {

// Shapes text[start,end) with the font's AAT tables when the plan selection
// rules in shaper.h choose them (`morx` applies unless GSUB has the script;
// `kerx` only when GPOS was not applied; `trak` only when requested). Returns
// false when AAT does not apply, leaving `result` untouched, so the caller
// continues with the OpenType path. Wave-0 stub: always false.
bool shapeWithAAT(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options, ShapeResult& result);

}  // namespace web::fonts
