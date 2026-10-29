// Font file parsing (sfnt container and tables).
//
// FontData wraps one face from a font file: TrueType (glyf/loca), CFF/CFF2
// (OpenType 'OTTO'), a face inside a TrueType Collection (ttcf), a WOFF 1.0
// (zlib) or WOFF 2.0 (brotli + transformed glyf/loca/hmtx) file (unwrapped by
// the decoders installed with setContainerDecoders). The table parsers live in
// fonts/opentype/*.h (sfnt, cmap, metrics, glyf, cff, cff2, variations). Variable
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
namespace web::fonts::opentype {
class ColorGlyphs;
class BitmapGlyphs;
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
  // Raw OS/2 values for the database's metric rules (Chrome/macOS ignores them when hhea is present):
  int typoAscent = 0, typoDescent = 0, typoLineGap = 0;  // sTypoAscender/Descender (descender is negative)
  int winAscent = 0, winDescent = 0;                      // usWinAscent/usWinDescent (both positive)
  bool useTypoMetrics = false;                            // OS/2 fsSelection bit 7 (version >= 4)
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
  bool hidden = false;  // fvar HIDDEN_AXIS flag
};

// fvar named instance: a name and a full set of axis values.
struct NamedInstance {
  String name;
  String postScriptName;  // empty when the record has none
  std::vector<std::pair<uint32_t, float>> coordinates;
};

// One 'name' table record for a name ID (any platform and language), decoded to UTF-16.
struct LocalizedName {
  uint16_t platformId = 0, languageId = 0;  // Windows language IDs are LCIDs (0x409 = en-US); Mac IDs are Mac codes
  String value;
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
  // Plain sfnt/ttcf files are memory-mapped read-only (like Blink/Skia), so only the pages a face touches count
  // against the process: system CJK and emoji fonts are 20-190 MB each. WOFF/WOFF2 files, and platforms
  // without mmap, read the file into memory.
  static RefPtr<FontData> loadFromFile(const std::string& path, int faceIndex = 0);
  // Number of faces in a collection file (1 for a plain font), 0 if invalid.
  static int faceCount(ByteSpan bytes);
  // Is this bytes blob a font we can parse (sfnt/ttcf/WOFF/WOFF2)?
  static bool sniff(ByteSpan bytes);

  // WOFF 1.0 / WOFF 2.0 files are unwrapped to sfnt bytes (or a TrueType Collection) by decoders. The ones in
  // fonts/opentype/woff*.cpp are installed on first use unless this was called first; a decoder returns false on
  // malformed input.
  using ContainerDecoder = bool (*)(ByteSpan input, Bytes& sfntOut);
  static void setContainerDecoders(ContainerDecoder woff1, ContainerDecoder woff2);

  ~FontData() override;

  const FontMetrics& metrics() const { return metrics_; }
  const FontStyleInfo& styleInfo() const { return style_; }
  int glyphCount() const { return glyphCount_; }
  bool hasTable(uint32_t tag) const;
  ByteSpan table(uint32_t tag) const;  // empty span if absent
  const std::string& sourcePath() const { return path_; }

  int unitsPerEm() const { return metrics_.unitsPerEm; }
  // True for PostScript-flavoured outlines ('CFF ' or CFF2), false for glyf or no outlines.
  bool isCff() const;
  // 'name' table records for a name ID in every language (family lookup by localized name).
  std::vector<LocalizedName> localizedNames(uint16_t nameId) const;

  // cmap lookup (formats 0, 2, 4, 6, 10, 12, 13; format 14 for variation selectors).
  GlyphId glyphForCodePoint(uint32_t cp) const;
  // The variant glyph when (cp, selector) is a non-default Unicode Variation Sequence of the font, else the
  // nominal glyph for cp.
  GlyphId glyphForCodePointWithVariation(uint32_t cp, uint32_t variationSelector) const;
  bool hasGlyphFor(uint32_t cp) const { return glyphForCodePoint(cp) != kMissingGlyph; }
  enum class VariationSequence : uint8_t { NotListed, DefaultGlyph, VariantGlyph };
  // Format 14 lookup for the shaper: `glyph` is set for VariantGlyph.
  VariationSequence variationSequence(uint32_t cp, uint32_t variationSelector, GlyphId& glyph) const;
  // Covered code points as sorted inclusive ranges (database coverage summaries).
  std::vector<std::pair<uint32_t, uint32_t>> codePointRanges() const;
  // Vertical glyph substitutions (vert/vrt2 features) handled by the shaper.

  // Horizontal advance in font units (hmtx + HVAR for variable instances).
  int advance(GlyphId g) const;
  int verticalAdvance(GlyphId g) const;  // vmtx (+VVAR) or ascent+descent fallback
  // Vertical origin Y (font units, y up): VORG, else glyph top + vmtx top side bearing, else the ascent.
  int verticalOriginY(GlyphId g) const;
  int leftSideBearing(GlyphId g) const;  // hmtx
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
  // The color sources behind the four calls above, built on first use from this face's tables (COLR/CPAL; sbix or
  // CBDT/CBLC); nullptr when the face has none. font-palette overrides call ColorGlyphs::paint with ColorPaintOptions
  // through colorGlyphs() (paintColorGlyph always paints palette 0).
  const opentype::ColorGlyphs* colorGlyphs() const;
  const opentype::BitmapGlyphs* bitmapGlyphs() const;

  // Variable fonts.
  const std::vector<VariationAxis>& variationAxes() const { return axes_; }
  // Returns a new FontData with the given axis values applied (gvar/HVAR
  // deltas baked into outlines and advances). Unknown axes are ignored; axes
  // not mentioned take their default (the coordinates are not merged with the
  // receiver's). Returns the receiver itself when the result would be the
  // receiver (a non-variable font, or the default master asked for the default).
  RefPtr<FontData> instance(const std::vector<std::pair<uint32_t, float>>& coordinates) const;
  const std::vector<std::pair<uint32_t, float>>& coordinates() const { return coordinates_; }
  // fvar named instances (empty for non-variable fonts).
  const std::vector<NamedInstance>& namedInstances() const { return namedInstances_; }
  // Normalized (-1..1, F2Dot14-quantized) coordinates of this instance, one per fvar axis in axis order; empty
  // for the default master. GDEF/GPOS variation indices (shaping) evaluate their ItemVariationStore with these.
  const std::vector<float>& normalizedCoordinates() const;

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
  static RefPtr<FontData> loadSpan(ByteSpan data, std::shared_ptr<const void> storage, int faceIndex);
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::shared_ptr<const void> storage_;  // keeps the font bytes alive: a SharedBuffer, or a read-only file mapping
  std::string path_;
  int faceIndex_ = 0;
  int glyphCount_ = 0;
  FontMetrics metrics_;
  FontStyleInfo style_;
  std::vector<VariationAxis> axes_;
  std::vector<std::pair<uint32_t, float>> coordinates_;
  std::vector<NamedInstance> namedInstances_;
  uint64_t uniqueId_ = 0;
};

constexpr uint32_t makeTag(char a, char b, char c, char d) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint8_t>(b) << 16) | (static_cast<uint8_t>(c) << 8) |
         static_cast<uint8_t>(d);
}

}  // namespace web::fonts
