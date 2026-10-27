// Owner: fonts-outlines. 'CFF ' table: Compact Font Format 1.0 outlines (Adobe Technical Notes #5176 and #5177).
//
// Parsing: header, Name/Top DICT/String/Global Subr INDEXes, Top DICT (CharStrings, charset, Private, FDArray,
// FDSelect, ROS, FontMatrix), Private DICTs (local subrs). Outlines come from the Type 2 charstring interpreter
// (#5177): all path operators, flex family, hint operators skipped (hintmask/cntrmask byte counting), subr bias,
// seac-style endchar (standard encoding accent composition), arithmetic and storage operators, width argument
// detection. The same interpreter, with `cff2 = true`, runs CFF2 charstrings (cff2.h): no width, blend/vsindex.
// Every read is bounds-checked; recursion, stack and operation counts are capped so a hostile charstring cannot
// loop or exhaust memory.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"
#include "fonts/opentype/variations.h"
#include "gfx/path.h"

namespace web::fonts::opentype {

// INDEX (#5176 §5; CFF2 uses a u32 count).
struct CffIndex {
  ByteSpan table;        // whole CFF/CFF2 table
  uint32_t count = 0;
  uint8_t offSize = 0;
  size_t offsetsAt = 0;  // first offset
  size_t dataBase = 0;   // offsets are relative to dataBase (= position before the data array)
  size_t endAt = 0;      // first byte after the INDEX
  static bool parse(ByteSpan table, size_t at, bool cff2, CffIndex& out);
  ByteSpan item(uint32_t i) const;  // empty when out of range or malformed
};

// DICT data (#5176 §4): operator followed by its operands; two-byte operators are 0x0C00 | second byte.
struct DictEntry {
  int op = 0;
  std::vector<double> operands;
};
bool parseDict(ByteSpan dict, std::vector<DictEntry>& out);
const DictEntry* findDict(const std::vector<DictEntry>& d, int op);
// Converts a DICT operand to a table offset or size: only finite values 0 <= v < limit pass (casting any other double is UB).
bool dictNumber(double v, size_t limit, size_t& out);
// The first operand of `e` through dictNumber; false when `e` is null or has no operands.
bool dictOffset(const DictEntry* e, size_t limit, size_t& out);

// FDSelect (#5176 §19; format 4 in CFF2).
class FdSelect {
 public:
  bool init(ByteSpan table, size_t at, uint32_t numGlyphs);
  int fdFor(GlyphId g) const;  // 0 when unknown

 private:
  ByteSpan table_;
  size_t at_ = 0;
  int format_ = -1;
  uint32_t numGlyphs_ = 0, nRanges_ = 0;
};

// A 2D affine (FontMatrix) already normalised to font units, or identity.
struct CffMatrix {
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
  bool isIdentity() const;
  CffMatrix operator*(const CffMatrix& o) const;  // apply this, then o
};
// The FontMatrix(es) of a Top DICT and optional Font DICT, divided by their implied em (1/yy) so a uniform scale
// such as 0.001 is the identity.
CffMatrix normalizedFontMatrix(const DictEntry* top, const DictEntry* fd);

struct Type2Env {
  bool cff2 = false;
  const CffIndex* gsubrs = nullptr;
  const CffIndex* lsubrs = nullptr;
  // CFF2 blend
  const ItemVariationStore* vstore = nullptr;
  const NormalizedCoords* coords = nullptr;
  int vsindex = 0;
  // CFF1 `endchar` with four arguments (seac): bchar, achar, adx, ady. Draws both glyphs into the path.
  std::function<bool(int bchar, int achar, float adx, float ady, gfx::Path& path)> seac;
};
// Runs a Type 2 charstring, appending to `path` (font units, y up). False on malformed input; `path` keeps what
// was drawn before the error.
bool runType2(ByteSpan charstring, const Type2Env& env, gfx::Path& path);

class CffFont {
 public:
  static std::unique_ptr<CffFont> parse(ByteSpan table);
  uint32_t glyphCount() const { return charStrings_.count; }
  bool isCid() const { return cid_; }
  bool outline(GlyphId g, gfx::Path& out) const;

 private:
  bool run(GlyphId g, gfx::Path& out, bool allowSeac) const;
  struct FontDict {
    CffIndex lsubrs;
    bool haveLsubrs = false;
    CffMatrix matrix;
  };
  ByteSpan table_;
  CffIndex charStrings_, gsubrs_;
  std::vector<FontDict> fds_;
  FdSelect fdSelect_;
  bool cid_ = false;
  bool hasTransform_ = false;
  std::vector<uint16_t> sidOfGlyph_;  // charset for non-CID fonts (index = glyph id); empty if unreadable
  int charsetKind_ = 0;               // 0 ISOAdobe predefined, 1 other predefined (unsupported), 2 explicit
};

}  // namespace web::fonts::opentype
