// Owner: fonts-outlines. 'CFF2' table: variable CFF outlines (OpenType 1.9 §CFF2, Adobe CFF2 charstring spec).
//
// Header (majorVersion 2, minorVersion, headerSize, topDictLength), a Top DICT stored directly (not in an INDEX),
// the Global Subr INDEX (u32 counts), CharStrings INDEX, FDArray of Font DICTs (each with a Private DICT holding
// Subrs and vsindex), FDSelect (formats 0, 3, 4) and the ItemVariationStore ('vstore', preceded by a u16 length).
// Charstrings run through the shared Type 2 interpreter (cff.h) with `cff2 = true`: no width argument, no endchar,
// `vsindex` and `blend` operators. Blend deltas scale by the ItemVariationStore region scalars at the font
// instance's normalized coordinates (all-zero coordinates yield the default master).
#pragma once

#include <memory>
#include <vector>

#include "fonts/opentype/cff.h"

namespace web::fonts::opentype {

class Cff2Font {
 public:
  static std::unique_ptr<Cff2Font> parse(ByteSpan table);
  uint32_t glyphCount() const { return charStrings_.count; }
  bool outline(GlyphId g, const NormalizedCoords& coords, gfx::Path& out) const;
  const ItemVariationStore& variationStore() const { return vstore_; }

 private:
  struct FontDict {
    CffIndex lsubrs;
    bool haveLsubrs = false;
    int vsindex = 0;
    CffMatrix matrix;
  };
  ByteSpan table_;
  CffIndex charStrings_, gsubrs_;
  std::vector<FontDict> fds_;
  FdSelect fdSelect_;
  bool haveFdSelect_ = false;
  bool hasTransform_ = false;
  ItemVariationStore vstore_;
};

}  // namespace web::fonts::opentype
