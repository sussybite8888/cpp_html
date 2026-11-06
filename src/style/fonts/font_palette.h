// font-palette resolution (CSS Fonts 4 §9.2 `font-palette`, §9.3 @font-palette-values): which CPAL palette and which
// override colors a color font is painted with. Painting calls ColorGlyphs::paint(..., options) with the result
// (FontData::paintColorGlyph always paints palette 0). Owned by style-fontfaceset.
#pragma once

#include "base/string.h"
#include "fonts/font.h"
#include "fonts/opentype/color.h"

namespace web::dom {
class Document;
}

namespace web::style {

// `family` is the family name the font was matched through (the @font-palette-values `font-family` list is compared
// with it). A palette that does not exist in the font gives palette 0 with no overrides (§9.2).
fonts::opentype::ColorPaintOptions resolveFontPalette(const dom::Document&, const fonts::FontDescription&, const String& family,
                                                      const fonts::FontData&);

}  // namespace web::style
