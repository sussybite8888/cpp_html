// Color outline glyphs: CPAL palettes (OpenType 'CPAL' v0/v1), COLR version 0 layers and the COLR version 1 paint graph
// (https://learn.microsoft.com/typography/opentype/spec/colr) rendered through gfx::ExtCanvas.
//
// ColorGlyphs works on raw table bytes plus a glyph-outline callback, so it needs nothing from FontData's private state.
// FontData's hooks (owned by another package, see the report) are:
//   hasColorGlyph(g)    -> colorGlyphs->hasGlyph(g) || bitmapGlyphs->hasGlyph(g)
//   colorLayers(g)      -> colorGlyphs->layersV0(g)
//   paletteColor(p, i)  -> colorGlyphs->paletteColor(p, i)
//   paintColorGlyph(...) -> colorGlyphs->paint(g, canvas, pixelSize, foreground)
// The caller owns pen positioning: paint() draws with the glyph origin (baseline, left) at the canvas's current user-space
// origin, in CSS pixels per the canvas transform; it applies pixelSize / unitsPerEm and the y flip itself.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"
#include "gfx/canvas_ext.h"

namespace web::fonts::opentype {

// CPAL (palette entries are stored B, G, R, A).
class Cpal {
 public:
  static std::optional<Cpal> parse(ByteSpan cpal);
  int paletteCount() const { return numPalettes_; }
  int entryCount() const { return numEntries_; }
  // nullopt when palette or index is out of range.
  std::optional<gfx::Color> color(int palette, int index) const;
  // CPAL v1 palette type flags: 1 = usable on light backgrounds, 2 = usable on dark backgrounds, 0 when absent.
  uint32_t paletteType(int palette) const;
  // First palette whose type has `flag` (font-palette: light|dark); nullopt when none does.
  std::optional<int> firstPaletteWithType(uint32_t flag) const;

 private:
  ByteSpan data_;
  int numEntries_ = 0, numPalettes_ = 0, numRecords_ = 0;
  uint32_t recordsOffset_ = 0, typesOffset_ = 0;
  std::vector<uint16_t> firstIndex_;
};

// font-palette-values `override-colors`: palette entry index -> color.
struct ColorPaintOptions {
  int palette = 0;
  std::vector<std::pair<int, gfx::Color>> overrides;
};

class ColorGlyphs {
 public:
  struct Source {
    ByteSpan colr, cpal;
    int glyphCount = 0;
    int unitsPerEm = 1000;
    // Outline of a glyph in font units, y up (FontData::outline).
    std::function<const gfx::Path&(GlyphId)> outline;
    // Normalized (-1..1) coordinates in fvar axis order for variable COLRv1 paints (empty: default instance).
    std::vector<float> normalizedCoords;
  };
  // nullptr when there is no usable COLR table.
  static std::unique_ptr<ColorGlyphs> create(Source source);
  ~ColorGlyphs();

  bool hasGlyph(GlyphId g) const;    // COLRv0 or COLRv1 base glyph
  bool hasPaintGraph(GlyphId g) const;  // COLRv1 base glyph
  int version() const;
  std::vector<ColorGlyphLayer> layersV0(GlyphId g) const;
  gfx::Color paletteColor(int palette, int index) const;  // black when out of range (FontData::paletteColor contract)
  const std::optional<Cpal>& palettes() const;
  // COLRv1 clip box of a base glyph in font units, y up (after variation); nullopt when the glyph has none.
  std::optional<gfx::Rect> clipBox(GlyphId g) const;

  // Draws glyph `g`. Returns false when it is not a color glyph or the paint graph is malformed/too deep.
  bool paint(GlyphId g, gfx::ExtCanvas& canvas, float pixelSize, gfx::Color foreground, const ColorPaintOptions& options = {}) const;

 struct Impl;  // implementation detail, public only so color.cpp's painter can name it

 private:
  explicit ColorGlyphs(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::fonts::opentype
