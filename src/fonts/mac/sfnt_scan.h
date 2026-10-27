// Lightweight sfnt reader for font discovery (FontDatabase::ensureScanned).
//
// Reads only the table directory, `name`, `head`, `OS/2`, `post`, `fvar` and the `cmap` segment lists of one face of a
// memory-mapped font file: enough to build a FaceRecord without constructing a FontData (which would parse more and,
// for Apple Color Emoji, touch 180 MB). Everything is bounds-checked; truncated or corrupt tables yield partial
// results, never a crash (fonts are untrusted input, ARCHITECTURE.md section 11 "Font discovery").
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"

namespace web::fonts::mac {

// One localized name-table string.
struct NameEntry {
  uint16_t platform = 0, language = 0;
  String text;
};

struct ScannedAxis {
  uint32_t tag = 0;
  float minValue = 0, defaultValue = 0, maxValue = 0;
  uint16_t nameId = 0;
};

struct ScannedInstance {
  uint16_t subfamilyNameId = 0;
  uint16_t postScriptNameId = 0;  // 0xFFFF when absent
  std::vector<float> coordinates;  // one per axis, in axis order
};

// A cmap subtable: absolute file offset, format, and what the code points mean.
struct CmapRef {
  enum Kind : uint8_t { Unicode, Symbol, MacRoman };
  uint32_t offset = 0;
  uint16_t format = 0;  // 0 = absent
  Kind kind = Unicode;
};

struct ScannedFace {
  // name IDs 1, 2, 4, 6, 16, 17 in every language the file carries (Windows-Unicode, Unicode and Mac Roman records).
  std::vector<NameEntry> family, subfamily, fullName, postScriptName, typographicFamily, typographicSubfamily;
  std::vector<std::pair<uint16_t, NameEntry>> idNames;  // name IDs >= 256 (axis and named-instance names)
  int unitsPerEm = 1000;
  int weightClass = 0;  // OS/2 usWeightClass, 0 when OS/2 is absent
  int widthClass = 0;
  int familyClass = 0;  // OS/2 sFamilyClass high byte (IBM class: 1-5, 7 serifs, 8 sans serif, 10 scripts, 12 symbolic)
  int panoseFamilyType = 0, panoseSerifStyle = 0, panoseProportion = 0;  // OS/2 panose bytes 0 and 1
  uint16_t fsSelection = 0;
  uint16_t macStyle = 0;  // head.macStyle
  bool hasOs2 = false;
  float italicAngle = 0;
  bool isFixedPitch = false;
  bool hasOutlines = false;  // glyf, CFF or CFF2 (or colour bitmaps)
  bool hasHvgl = false;      // Apple's 'hvgl' variable glyph format (PingFang): cmap/hmtx readable, outlines not
  bool hasColorTables = false;  // COLR, sbix, CBDT or SVG
  bool hasFvar = false;
  std::vector<ScannedAxis> axes;
  std::vector<ScannedInstance> instances;
  // Coverage summary: one bit per 256-code-point page (see coveragePage()).
  std::vector<uint64_t> coverage;
  // The cmap subtables exact lookups consult without a FontData: the best Unicode one, the (3,0) symbol one and the
  // (1,0) Mac Roman one (any may be absent: format 0).
  CmapRef cmaps[3];
};

// Number of faces in the file (1 for a bare sfnt, N for 'ttcf', 0 when unrecognised).
int faceCount(ByteSpan file);
// Scans face `index`; returns false for a file that is not an sfnt with the tables a face needs (head, name, cmap).
bool scanFace(ByteSpan file, int index, ScannedFace* out);

// The coverage bitmap has one bit per 256-code-point page of planes 0-3 (0x0000-0x3FFFF, bits 0..1023) and two
// bits for the tags/variation-selector pages 0xE0000-0xE01FF (bits 1024..1025). Returns -1 outside those ranges.
constexpr int kCoverageWords = 17;
inline int coveragePage(uint32_t cp) {
  if (cp < 0x40000) return static_cast<int>(cp >> 8);
  if (cp >= 0xE0000 && cp < 0xE0200) return 1024 + static_cast<int>((cp - 0xE0000) >> 8);
  return -1;
}
inline bool coverageHas(const std::vector<uint64_t>& coverage, uint32_t cp) {
  int p = coveragePage(cp);
  return p >= 0 && static_cast<size_t>(p >> 6) < coverage.size() && ((coverage[p >> 6] >> (p & 63)) & 1);
}

// Glyph id for `cp` in a cmap subtable (formats 0, 4, 6, 12, 13); 0 when absent or the data is malformed. Symbol
// subtables (Wingdings, Webdings) also answer code points below 0x100 from U+F000-F0FF; Mac Roman ones map the code
// point to its Mac Roman byte first.
uint32_t cmapLookup(ByteSpan file, const CmapRef& ref, uint32_t cp);

// Mac Roman (name-table platform 1, encoding 0) to UTF-16.
String macRomanToString(ByteSpan bytes);

}  // namespace web::fonts::mac
