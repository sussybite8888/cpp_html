// Embedded bitmap color glyphs: Apple 'sbix' (PNG/JPEG strikes, 'dupe' redirects) and Google 'CBDT'/'CBLC' (index
// subtable formats 1-5, image formats 17/18/19, PNG data). https://learn.microsoft.com/typography/opentype/spec/sbix and
// .../cblc, .../cbdt.
//
// FontData::colorBitmap(g, pixelSize, scaleOut, offsetOut) maps onto BitmapGlyphs::glyph():
//   *scaleOut  = glyph.scale (device pixels per bitmap pixel at `pixelSize`)
//   *offsetOut = glyph.offset (the bitmap's top-left corner relative to the glyph origin on the baseline, in bitmap
//                pixels, x right and y DOWN, so the draw rect is origin + offset * scale of size bitmap * scale).
// Decoded bitmaps are not cached here (FontData/Font cache them per glyph and size).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/bytes.h"
#include "fonts/font_data.h"
#include "gfx/bitmap.h"

namespace web::fonts::opentype {

class BitmapGlyphs {
 public:
  struct Glyph {
    RefPtr<gfx::Bitmap> bitmap;  // straight-alpha RGBA
    float scale = 1;             // pixelSize / strike ppem
    gfx::Point offset;           // top-left relative to the baseline origin, bitmap pixels, y down
    int strikePpem = 0;
    float advance = 0;           // CBDT metrics advance in bitmap pixels (0 for sbix: use hmtx)
  };

  // `sbix` needs the glyph count from maxp; any of the three table spans may be empty. nullptr when no strike exists.
  static std::unique_ptr<BitmapGlyphs> create(ByteSpan sbix, int glyphCount, ByteSpan cblc, ByteSpan cbdt);
  ~BitmapGlyphs();

  bool hasGlyph(GlyphId g) const;
  // Strike choice follows FreeType (what Chrome's Skia uses on Linux/Android) and CoreText for sbix: the smallest strike
  // whose ppem is >= pixelSize that contains the glyph, else the largest one that does. nullopt when no strike has the
  // glyph or its image fails to decode.
  std::optional<Glyph> glyph(GlyphId g, float pixelSize) const;
  std::vector<int> strikePpems() const;

 private:
  struct Impl;
  explicit BitmapGlyphs(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::fonts::opentype
