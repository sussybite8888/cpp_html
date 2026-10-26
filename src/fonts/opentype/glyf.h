// Owner: fonts-outlines. TrueType outlines: 'loca' + 'glyf' (simple and composite glyphs).
//
// OpenType 1.9 §loca, §glyf and the TrueType Reference Manual "glyf" (composite flags, phantom points). Quadratic
// contours are decoded exactly as FreeType's outline decomposition does (implied on-curve midpoints, off-curve
// start points). Component placement follows the spec: XY offsets (optionally transformed when
// SCALED_COMPONENT_OFFSET is set without UNSCALED_COMPONENT_OFFSET, the HarfBuzz/FreeType rule; Microsoft's
// default is unscaled) or point matching (parent point arg1 against transformed child point arg2), and the 2x2
// matrix x' = xx*x + xy*y, y' = yx*x + yy*y with the file order xx, yx, xy, yy (WE_HAVE_A_TWO_BY_TWO) as FreeType
// reads it. ROUND_XY_TO_GRID and hinting instructions are ignored (no hinting, Chrome does not hint on macOS).
// Left side bearing: a simple glyph is moved left by its phantom point 1 (x = xMin - lsb + gvar delta, the
// TrueType rasterizer rule that fontTools and FreeType apply: Times' Apple logo has xMin 0, lsb 105 and is centred
// by it). A composite is never moved: Apple's fonts carry stale hmtx lsb values in composites (Times:
// Acircumflexgrave has lsb 194 for xMin -208) and fontTools leaves composites in place too (its component
// outlines already sit at their varied positions).
// A component flagged USE_MY_METRICS supplies the composite's phantom points (so the left-side-bearing shift and any
// phantom-derived advance come from it), as FreeType and HarfBuzz do.
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"
#include "fonts/opentype/metrics.h"
#include "gfx/geometry.h"
#include "gfx/path.h"

namespace web::fonts::opentype {

// Supplies gvar point deltas. `points` = the glyph's points followed by the 4 phantom points (for composites:
// one point per component offset then the phantoms); `contourEnds` empty for composites. Must fill `deltas` with
// points.size() entries.
class GlyfVariator {
 public:
  virtual ~GlyfVariator() = default;
  virtual void pointDeltas(GlyphId g, const std::vector<gfx::Point>& points, const std::vector<uint16_t>& contourEnds,
                           std::vector<gfx::Point>& deltas) const = 0;
};

struct GlyfContext {
  const LongMetrics* hmtx = nullptr;
  const LongMetrics* vmtx = nullptr;
  int ascent = 0, descent = 0;  // vertical phantom points fall back to ascent / ascent + descent without vmtx
  const GlyfVariator* variator = nullptr;
};

struct GlyphOutline {
  std::vector<gfx::Point> points;  // flattened composites included, font units, y up, hori-shifted by -pp1.x
  std::vector<uint8_t> onCurve;
  std::vector<uint16_t> ends;      // inclusive end index of each contour
  gfx::Point phantom[4];           // left, right, top, bottom side bearing points after variation deltas
  float leftShift = 0;             // the outline moves by -leftShift (see the note above)
  bool hasBounds = false;
  int xMin = 0, yMin = 0, xMax = 0, yMax = 0;  // from the glyph header
};

class GlyfTable {
 public:
  bool init(ByteSpan glyf, ByteSpan loca, int locaFormat, int numGlyphs);
  bool valid() const { return numGlyphs_ != 0; }
  // Loads (and resolves) glyph `g`; false when the data is malformed. A blank glyph succeeds with no points.
  bool load(GlyphId g, const GlyfContext& ctx, GlyphOutline& out) const;
  // Converts decoded contours to a quadratic path.
  static void toPath(const GlyphOutline& outline, gfx::Path& path);

 private:
  ByteSpan glyphBytes(GlyphId g) const;
  bool loadRec(GlyphId g, const GlyfContext& ctx, GlyphOutline& out, int depth, int& budget) const;
  bool loadSimple(GlyphId g, ByteSpan data, const GlyfContext& ctx, GlyphOutline& out) const;
  bool loadComposite(GlyphId g, ByteSpan data, const GlyfContext& ctx, GlyphOutline& out, int depth, int& budget) const;
  void setPhantoms(GlyphId g, const GlyfContext& ctx, const GlyphOutline& o, gfx::Point pp[4]) const;
  ByteSpan glyf_, loca_;
  int locaFormat_ = 0;
  int numGlyphs_ = 0;
};

}  // namespace web::fonts::opentype
