// Font file parsing (sfnt container and tables).
//
// FontData wraps one face from a font file: TrueType (glyf/loca), CFF/CFF2
// (OpenType 'OTTO'), a face inside a TrueType Collection (ttcf), a WOFF 1.0
// (zlib) or WOFF 2.0 (brotli + transformed glyf/loca/hmtx) file. Variable
// fonts (fvar/avar/gvar/HVAR/VVAR/MVAR) are supported through
// FontData::instance(); color fonts through sbix (Apple), COLRv0/v1 + CPAL,
// and SVG-in-OpenType. Parsing is lazy per table and bounds-checked
// everywhere: fonts are untrusted input and a malformed file must never
// crash (loadFromMemory returns nullptr instead).
//
// Glyph outlines come out as gfx::Path in font units with y up (the
// scaled/flipped transform is applied by the caller: text painting and
// canvas). Advances are in font units too; callers scale by size/unitsPerEm.
//
// Ownership: FontData is immutable after load and ref-counted; FontCache
// holds one per (file, faceIndex, variation).
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "gfx/bitmap.h"
#include "gfx/path.h"

namespace web::gfx {
class ExtCanvas;
}

namespace web::fonts {

using GlyphId = uint16_t;
constexpr GlyphId kMissingGlyph = 0;

struct FontMetrics {
  int unitsPerEm = 1000;
  // hhea/OS/2 vertical metrics in font units (Chrome on macOS uses hhea
  // ascender/descender/lineGap unless USE_TYPO_METRICS is set).
  int ascent = 0;    // positive, above baseline
  int descent = 0;   // positive, below baseline
  int lineGap = 0;
  int capHeight = 0;
  int xHeight = 0;
  int underlinePosition = 0, underlineThickness = 0;  // post table
  int strikeoutPosition = 0, strikeoutThickness = 0;  // OS/2
  int avgCharWidth = 0;  // OS/2 xAvgCharWidth (0 when absent)
  int maxCharWidth = 0;  // hhea advanceWidthMax
  // Default ideographic/alphabetic baselines for vertical text and
  // vertical-align; computed from tables or heuristics (CSS Inline 3 §4.1).
  int ideographicBaselineOffset = 0;
  int hangingBaselineOffset = 0;
  bool hasVerticalMetrics = false;  // vhea/vmtx present
  int verticalAscent = 0, verticalDescent = 0;
};

struct FontStyleInfo {
  String family;          // name ID 1 (or 16 typographic family if present)
  String subfamily;       // name ID 2 / 17
  String fullName;        // name ID 4
  String postScriptName;  // name ID 6
  int weight = 400;       // OS/2 usWeightClass
  int width = 5;          // OS/2 usWidthClass (1..9)
  bool italic = false;    // OS/2 fsSelection / head macStyle
  bool oblique = false;
  float slantDegrees = 0;  // post italicAngle
  bool isVariable = false;
  bool isColor = false;    // sbix/COLR/SVG
  bool isMonospace = false;  // post isFixedPitch / OS/2 panose
};

struct VariationAxis {
  uint32_t tag;  // 'wght', 'wdth', 'slnt', 'ital', 'opsz', custom
  float minValue, defaultValue, maxValue;
  String name;
};

struct ColorGlyphLayer {
  GlyphId glyph;
  int paletteIndex;  // 0xFFFF = foreground color
};

class FontData : public RefCounted<FontData> {
 public:
  // Loads face `faceIndex` of a collection (0 for single-face files). Detects
  // sfnt, ttcf, WOFF, WOFF2 by signature. Returns nullptr on failure.
  static RefPtr<FontData> loadFromMemory(RefPtr<SharedBuffer> bytes, int faceIndex = 0);
  static RefPtr<FontData> loadFromFile(const std::string& path, int faceIndex = 0);
  // Number of faces in a collection file (1 for a plain font), 0 if invalid.
  static int faceCount(ByteSpan bytes);
  // Is this bytes blob a font we can parse (sfnt/ttcf/WOFF/WOFF2)?
  static bool sniff(ByteSpan bytes);

  ~FontData() override;

  const FontMetrics& metrics() const { return metrics_; }
  const FontStyleInfo& styleInfo() const { return style_; }
  int glyphCount() const { return glyphCount_; }
  bool hasTable(uint32_t tag) const;
  ByteSpan table(uint32_t tag) const;  // empty span if absent
  const std::string& sourcePath() const { return path_; }

  // cmap lookup (formats 4, 6, 12, 13; format 14 for variation selectors).
  GlyphId glyphForCodePoint(uint32_t cp) const;
  GlyphId glyphForCodePointWithVariation(uint32_t cp, uint32_t variationSelector) const;
  bool hasGlyphFor(uint32_t cp) const { return glyphForCodePoint(cp) != kMissingGlyph; }
  // Vertical glyph substitutions (vert/vrt2 features) handled by the shaper.

  // Horizontal advance in font units (hmtx + HVAR for variable instances).
  int advance(GlyphId g) const;
  int verticalAdvance(GlyphId g) const;  // vmtx or ascent+descent fallback
  // Outline in font units, y up. Cached. Empty path for blank glyphs.
  const gfx::Path& outline(GlyphId g) const;
  gfx::Rect glyphBounds(GlyphId g) const;  // font units, y up
  // Color glyph support.
  bool hasColorGlyph(GlyphId g) const;
  // sbix/CBDT bitmap strike closest to `pixelSize`; nullptr if none.
  RefPtr<gfx::Bitmap> colorBitmap(GlyphId g, float pixelSize, float* scaleOut, gfx::Point* offsetOut) const;
  // COLRv0 layers (COLRv1 paint graphs are rendered by the fonts-color package
  // into paintColorGlyph).
  std::vector<ColorGlyphLayer> colorLayers(GlyphId g) const;
  gfx::Color paletteColor(int palette, int index) const;
  bool paintColorGlyph(GlyphId g, gfx::ExtCanvas& canvas, float pixelSize, gfx::Color foreground) const;

  // Variable fonts.
  const std::vector<VariationAxis>& variationAxes() const { return axes_; }
  // Returns a new FontData with the given axis values applied (gvar/HVAR
  // deltas baked into outlines and advances). Unknown axes are ignored.
  RefPtr<FontData> instance(const std::vector<std::pair<uint32_t, float>>& coordinates) const;
  const std::vector<std::pair<uint32_t, float>>& coordinates() const { return coordinates_; }

  // Layout tables for the shaper (raw spans; shaping/opentype parses them).
  ByteSpan gsub() const { return table(0x47535542); }
  ByteSpan gpos() const { return table(0x47504F53); }
  ByteSpan gdef() const { return table(0x47444546); }
  ByteSpan morx() const { return table(0x6D6F7278); }
  ByteSpan kerx() const { return table(0x6B657278); }
  ByteSpan kern() const { return table(0x6B65726E); }

  // Stable identity for caches (hash of bytes + face + coordinates).
  uint64_t uniqueId() const { return uniqueId_; }

 private:
  friend class FontParser;
  FontData() = default;
  struct Impl;
  std::unique_ptr<Impl> impl_;
  RefPtr<SharedBuffer> bytes_;
  std::string path_;
  int faceIndex_ = 0;
  int glyphCount_ = 0;
  FontMetrics metrics_;
  FontStyleInfo style_;
  std::vector<VariationAxis> axes_;
  std::vector<std::pair<uint32_t, float>> coordinates_;
  uint64_t uniqueId_ = 0;
};

constexpr uint32_t makeTag(char a, char b, char c, char d) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint8_t>(b) << 16) | (static_cast<uint8_t>(c) << 8) |
         static_cast<uint8_t>(d);
}

}  // namespace web::fonts
