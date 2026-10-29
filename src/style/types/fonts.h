// Font value types of the style module (CSS Fonts 4, docs/design/style.md §8): what the computed style keeps next to
// the fonts::FontDescription so that computed values serialize and relative font sizes resolve exactly as Chrome.
#pragma once

#include <cstdint>
#include <vector>

#include "base/string.h"
#include "fonts/font_database.h"
#include "style/types/font.h"  // initialFontDescription() (wave 0)

namespace web::style {

// CSS Fonts 4 §2.5 keyword sizes and the "absolute" bit of Blink's FontDescription::Size: a font-size given as
// an absolute length (or inherited from one) does not follow the monospace 13px/16px base switch when the
// family changes; a keyword size is recomputed from its keyword (Blink FontBuilder::CheckForGenericFamilyChange).
struct FontSizeInfo {
  uint8_t keyword = 4;        // 0: none, 1..8: xx-small .. xxx-large (4 = medium, the initial value)
  bool isAbsolute = false;
  bool operator==(const FontSizeInfo&) const = default;
};

// One entry of a specified font-family list, kept for serialization and for the generic-family rules of the size
// computation (an unquoted `monospace` is the generic family, the string "monospace" is a family name).
struct FontFamilyEntry {
  enum class Kind : uint8_t { Ident, Quoted, Generic };
  String name;
  Kind kind = Kind::Ident;
  bool operator==(const FontFamilyEntry&) const = default;
};
struct FontFamilyList {
  std::vector<FontFamilyEntry> entries;
  bool operator==(const FontFamilyList&) const = default;
  // Blink FontDescription::IsMonospace: the single generic family `monospace` (not ui-monospace, not a string).
  bool isMonospaceOnly() const;
  std::vector<String> names() const;
};
FontFamilyList initialFontFamilyList();
// CSS Fonts 4 §2.1: the generic family keywords Chrome parses (case-insensitive when unquoted).
bool isGenericFamilyKeyword(const String& lowercaseName);
// CSSOM §2.1 serialize-an-identifier applicable: the name prints bare as one <custom-ident>.
bool isPlainIdentifier(const String& name);

}  // namespace web::style
