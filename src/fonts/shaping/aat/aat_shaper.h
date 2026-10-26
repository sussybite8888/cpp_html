// Owner: shaping-aat. Apple Advanced Typography shaping (morx, kerx, kern, trak, ankr).
// Created by w0-lower-modules as the dispatch point declared in WORKPLAN §2.1.
//
// The reference is HarfBuzz's AAT path as Chrome runs it (hb-ot-shape.cc with
// hb-aat-layout*.hh), so widths match Chrome's measureText on macOS. The
// planner decisions it reproduces (hb_ot_shape_planner_t):
//   * morx is applied whenever the font has it, in horizontal text, and in
//     vertical text when the font has no GSUB. (HarfBuzz prefers morx over
//     GSUB; Chrome agrees: Arial Hebrew, Apple SD Gothic Neo and Lucida Grande
//     UI, which ship both, measure as with morx.) Scripts that would need a
//     complex OpenType shaper are shaped with HarfBuzz's "dumber" shaper
//     (no mark zeroing) under morx.
//   * kerx is applied when present unless GSUB (not superseded by morx) and
//     GPOS are both applied; otherwise GPOS. When GPOS has no `kern` feature,
//     kerx or else the legacy `kern` table (only for shapers with fallback
//     positioning, as HarfBuzz 12+) is applied as well.
//   * trak is applied for track 0 at the font size in CSS px whenever the font
//     has both `trak` and `STAT` (HarfBuzz 11+: "modern fonts"). Chrome does
//     this: SF at 11, 13, 17, 20 and 28 px measures tracked.
#pragma once

#include "base/string.h"
#include "fonts/shaper.h"

namespace web::fonts {

// Shapes text[start,end) with the font's AAT tables when the plan selection
// rules above choose them: `morx` applies, or the font has no GSUB and no
// GPOS and AAT positioning (`kerx` or `trak`) applies to a script without a
// complex shaper. Returns false when AAT does not apply, leaving `result`
// untouched, so the caller continues with the OpenType path. With morx and a
// GPOS table that HarfBuzz would apply (no kerx, e.g. Apple Color Emoji), the
// GPOS step is not run here (see the contract request in the shaping-aat
// report); default advances, kern/trak and mark zeroing are.
bool shapeWithAAT(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options, ShapeResult& result);

namespace aat {

// HarfBuzz planner decisions for `data` and a run with `options`.
struct Plan {
  bool applyMorx = false;
  bool applyGpos = false;  // GPOS positions (the OpenType shaper's job)
  bool applyKerx = false;
  bool applyKern = false;  // legacy `kern` table
  bool applyTrak = false;
  bool defaultShaper = true;  // false: a complex OpenType shaper (or "dumber" under morx)
  bool zeroMarks = false;     // zero mark advances late (default shaper only)
  bool adjustMarkOffsets = false;  // shift zeroed marks back over their base (forward runs)
  bool fallbackMarkPositioning = false;  // place marks from glyph extents and combining classes
};
Plan planFor(const FontData& data, const ShapeOptions& options);

}  // namespace aat

// Positioning hook for the OpenType path (fonts::shape when shapeWithAAT
// returned false): applies `kerx` when the plan picks it instead of or in
// addition to GPOS (gsubApplied tells whether GSUB substituted), and `trak`
// tracking for fonts with trak + STAT (SF Pro, New York). `result` holds the
// OpenType output in visual order with absolute clusters into `text`; advances
// and offsets are updated in place and `width` recomputed. Graphemes for
// tracking are approximated by cluster starts.
void applyAATPositioning(const Font& font, StringView text, const ShapeOptions& options, bool gsubApplied,
                         ShapeResult& result);

}  // namespace web::fonts
