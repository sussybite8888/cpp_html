// @font-face descriptor model: parsing of the normalized descriptor text css::normalizeDescriptor produces (CSS Fonts 4
// §4 @font-face descriptors, CSS Fonts 5 §2 metric overrides) into numbers, and CSS Fonts 4 §5.2 font style matching.
// Owned by style-fontfaceset. Everything here is pure: no document, no loading.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "base/string.h"

namespace web::style {

// One entry of the `src` descriptor (Fonts 4 §4.3): local(<name>) or url(<url>) [format(<f>)] [tech(<t>#)].
struct FontFaceSourceEntry {
  enum class Kind : uint8_t { Local, Url };
  Kind kind = Kind::Url;
  String value;                 // the local font name, or the URL as written (resolved when loading)
  String format;                // lowercase format hint, empty when absent
  std::vector<String> techs;    // lowercase tech keywords
  // Fonts 4 §4.3.1/§4.3.2: whether this build can use the source (format and tech hints it supports).
  bool supported() const;
};

// `src` text as css::normalizeDescriptor serializes it ("url(\"a\") format(\"woff2\"), local(\"B\")"). Malformed text
// yields an empty list.
std::vector<FontFaceSourceEntry> parseSourceList(const String& normalized);

struct UnicodeRange {
  uint32_t first = 0, last = 0x10FFFF;
  bool contains(uint32_t cp) const { return cp >= first && cp <= last; }
};
// "U+41-5A, U+61" (the normalized form). Empty on malformed text.
std::vector<UnicodeRange> parseUnicodeRanges(const String& normalized);
bool rangesIntersect(const std::vector<UnicodeRange>& ranges, const std::vector<uint32_t>& codePoints);
bool rangesContainAny(const std::vector<UnicodeRange>& ranges, uint32_t first, uint32_t last);

enum class FontDisplay : uint8_t { Auto, Block, Swap, Fallback, Optional };
FontDisplay parseFontDisplay(const String& normalized);

// The style-matching view of a face (or of the request): ranges for weight (1-1000), width (percent) and, for
// oblique, the angle in degrees.
struct FontStyleCaps {
  enum class Kind : uint8_t { Normal, Italic, Oblique };
  float weightMin = 400, weightMax = 400;
  float widthMin = 100, widthMax = 100;
  Kind kind = Kind::Normal;
  float obliqueMin = 14, obliqueMax = 14;
  bool operator==(const FontStyleCaps&) const = default;
};
// Descriptor text -> range. Unparsable text leaves `out` untouched and returns false.
bool parseWeightRange(const String& normalized, float& min, float& max);
bool parseWidthRange(const String& normalized, float& min, float& max);
bool parseStyleCaps(const String& normalized, FontStyleCaps& out);
// `size-adjust` / `*-override`: "normal" -> nullopt, "90%" -> 0.9.
std::optional<float> parsePercentFraction(const String& normalized);

// A style request: the FontDescription values that matter for matching.
struct FontStyleRequest {
  float weight = 400, width = 100;
  FontStyleCaps::Kind kind = FontStyleCaps::Kind::Normal;
  float oblique = 14;
};

// CSS Fonts 4 §5.2 "Font style matching" over candidate faces: narrows by font-width, then font-style, then
// font-weight, and returns the indices (into `faces`) of every face that stays: faces with the same winning values
// (unicode-range splits of one family) all remain. Empty input gives empty output.
std::vector<size_t> matchFontStyle(const std::vector<FontStyleCaps>& faces, const FontStyleRequest& request);

// Descriptor IDL name -> @font-face descriptor name ("unicodeRange" -> "unicode-range"); empty when unknown.
std::string_view descriptorNameFor(std::string_view idlName);
// Parses `text` as the value of the @font-face descriptor `idlName` ("weight", "src", ...) with the CSS parser and
// returns its normalized serialization; nullopt when the text is invalid for that descriptor.
std::optional<String> normalizeFaceDescriptor(std::string_view idlName, const String& text);

// Unescapes one CSS string token body (CSS Syntax 3 §4.3.7 escapes); `s` excludes the quotes.
String unescapeCSSString(StringView s);
// The `family` attribute of a script-made FontFace: Chrome takes the constructor argument as the literal family name
// (it is not parsed as CSS) and serializes it as an unquoted <custom-ident> when it is a single plain identifier that is
// no generic family or CSS-wide keyword, else as a quoted string ("Foo Bar", "serif", "\"quoted\"").
String serializeFaceFamilyName(const String& name);
// Splits a comma list at top-level commas (outside strings and parentheses), trimming each item.
std::vector<String> splitTopLevelList(const String& text);
// "Foo Bar" or Foo Bar or 'Foo' -> Foo Bar: the family name a font-family descriptor text denotes.
String familyNameFromDescriptor(const String& normalized);

}  // namespace web::style
