// Owner: fonts-outlines. head, maxp, hhea, vhea, hmtx, vmtx, VORG, OS/2, post and name tables.
//
// Parsing into FontMetrics / FontStyleInfo (font_data.h) and the glyph metric accessors FontData::advance() and
// verticalAdvance() sit on. Specs: OpenType 1.9 §head, §maxp, §hhea, §hmtx, §vhea, §vmtx, §VORG, §OS/2, §post, §name.
// Chrome on macOS takes ascent/descent/line gap from hhea (USE_TYPO_METRICS is ignored); the typo and win values
// are still recorded in FontMetrics for the database package to apply Blink's fallbacks.
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"
#include "fonts/font_data.h"
#include "fonts/opentype/sfnt.h"

namespace web::fonts::opentype {

// Unicode scalar for a Mac OS Roman byte (name table platform 1 strings, cmap (1,0) subtables).
char16_t macRomanToUnicode(uint8_t code);

struct HeadInfo {
  bool valid = false;
  int unitsPerEm = 1000;
  int indexToLocFormat = 0;  // 0 short (u16 offsets / 2), 1 long
  uint16_t flags = 0;
  uint16_t macStyle = 0;  // bit 0 bold, bit 1 italic
  int16_t xMin = 0, yMin = 0, xMax = 0, yMax = 0;
};
HeadInfo parseHead(ByteSpan head);
// maxp numGlyphs (version 0.5 and 1.0 share it); 0 when the table is too short.
int parseNumGlyphs(ByteSpan maxp);

// hmtx / vmtx: numberOfLongMetrics (advance, bearing) pairs, then one bearing per remaining glyph; the last
// advance repeats for every later glyph (OpenType §hmtx).
class LongMetrics {
 public:
  void init(ByteSpan table, uint32_t numberOfLongMetrics);
  bool valid() const { return count_ != 0; }
  int advance(GlyphId g) const;  // font units
  int bearing(GlyphId g) const;  // left side bearing (hmtx) or top side bearing (vmtx)

 private:
  ByteSpan data_;
  uint32_t count_ = 0;
};

// VORG: vertical origin Y per glyph with a default (OpenType §VORG).
class VerticalOrigins {
 public:
  void init(ByteSpan table);
  bool valid() const { return valid_; }
  int originY(GlyphId g) const;

 private:
  ByteSpan data_;
  int defaultY_ = 0;
  uint32_t count_ = 0;
  bool valid_ = false;
};

struct NameEntry {
  uint16_t platform = 0, encoding = 0, language = 0, nameId = 0;
  String value;
};

class NameTable {
 public:
  explicit NameTable(ByteSpan table);
  // Best string for a name ID, English preferred: Windows en-US, Mac English, Unicode platform, other English, then
  // any other Windows or Mac language.
  String get(uint16_t nameId) const;
  // Every decodable record for the ID (all platforms and languages), in table order.
  std::vector<NameEntry> all(uint16_t nameId) const;
  std::vector<NameEntry> allRecords() const;

 private:
  ByteSpan data_;
  uint32_t count_ = 0;
  uint32_t stringOffset_ = 0;
  bool decode(uint32_t index, NameEntry& out) const;
};

// Everything FontData needs from the small tables, gathered once at load.
struct FaceTables {
  HeadInfo head;
  int numGlyphs = 0;
  uint32_t numHMetrics = 0, numVMetrics = 0;
  LongMetrics hmtx, vmtx;
  VerticalOrigins vorg;
};
// Fills `metrics` and `style` from head/hhea/vhea/OS/2/post/name and `tables` with the accessor state. The
// directory provides the raw tables. `style.isColor` is set here too (table presence); FontData sets isVariable once fvar parses.
void parseFaceTables(const SfntDirectory& dir, FaceTables& tables, FontMetrics& metrics, FontStyleInfo& style);

}  // namespace web::fonts::opentype
