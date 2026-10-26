// Owner: fonts-outlines. 'cmap' table: character to glyph mapping.
//
// OpenType 1.9 §cmap: encoding records (platformID, encodingID, subtableOffset) point at subtables of format 0, 2,
// 4, 6, 10, 12, 13 or 14. The best Unicode subtable is chosen the way HarfBuzz does (hb-ot-cmap-table.hh): full
// repertoire first ((3,10), (0,6), (0,4)), then BMP ((3,1), (0,3), (0,2), (0,1), (0,0)), then Microsoft Symbol
// (3,0, also probed at U+F000 + c for c < 0x100), then Macintosh Roman (1,0). Format 14 (Unicode Variation
// Sequences, platform 0 encoding 5) is kept separately. Every access is bounds-checked; lookups never fail hard.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"

namespace web::fonts::opentype {

class Cmap {
 public:
  // nullopt when the table has no usable character subtable (a format-14-only table is still usable for
  // variation lookups but maps nothing, so it is rejected too).
  static std::optional<Cmap> parse(ByteSpan cmapTable);

  // Glyph for a code point, 0 (kMissingGlyph) when unmapped.
  GlyphId lookup(uint32_t codePoint) const;

  enum class VariationResult : uint8_t {
    NotInSequence,  // (cp, selector) is not listed in the format 14 subtable
    UseDefault,     // listed in the "default UVS" table: use lookup(cp)
    NonDefault,     // listed in the "non-default UVS" table: `glyph` is the variant
  };
  VariationResult lookupVariation(uint32_t codePoint, uint32_t selector, GlyphId& glyph) const;
  bool hasVariationSubtable() const { return uvsOffset_ != 0; }

  // Covered code points as sorted, non-overlapping inclusive ranges (code points that map to a non-zero glyph).
  std::vector<std::pair<uint32_t, uint32_t>> ranges() const;

 private:
  struct Subtable {
    uint32_t offset = 0;
    uint16_t format = 0;
    uint16_t platform = 0, encoding = 0;
  };
  GlyphId lookupIn(const Subtable& st, uint32_t cp) const;
  ByteSpan data_;
  Subtable main_;
  uint32_t uvsOffset_ = 0;
};

}  // namespace web::fonts::opentype
