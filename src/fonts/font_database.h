// System font discovery and CSS font matching.
//
// FontDatabase enumerates installed fonts (macOS: /System/Library/Fonts,
// /System/Library/Fonts/Supplemental, /Library/Fonts, ~/Library/Fonts; TTC
// collections expand to faces) and records family/style metadata from the
// name/OS/2 tables without keeping files open. Installed fonts are matched
// the Blink-on-macOS way (family, then PostScript name, then full name, then
// AppKit traits); web fonts (@font-face, style/FontFaceSet) use CSS Fonts 4
// §5.2 (font-style, font-width, then font-weight with the 400/500 special
// case). The family name is resolved through:
//   1. @font-face families registered for the document (FontFaceSet in style/)
//   2. installed family names (case-insensitive, NFC)
//   3. generic families mapped to Chrome's macOS defaults. ARCHITECTURE.md §15
//      is the single source for this table; this comment repeats it:
//        standard and serif: Times; sans-serif: Helvetica; monospace: Courier;
//        cursive: Apple Chancery; fantasy: Papyrus;
//        system-ui and ui-sans-serif: SF Pro (.AppleSystemUIFont, SFNS.ttf);
//        ui-serif: New York; ui-monospace: SF Mono, then Menlo;
//        ui-rounded: SF Pro Rounded; math: STIX Two Math;
//        emoji: Apple Color Emoji; fangsong: STFangsong.
//      Per-script defaults (Japanese, Chinese, Korean, Arabic, ...) follow
//      Chrome's macOS font preference resources. fonts-database verifies every
//      generic name against CSS.getPlatformFontsForNode output from Chrome.
// Fallback for characters a font lacks: fallbackFor() uses system fallback
// data measured from Chrome (src/fonts/mac/chrome_fallback.json), then a
// coverage scan of all faces, caching results per (script, style).
//
// Thread safety: built once on the main thread at startup (fast: only
// table directories and name/OS/2 are read); read-only afterwards.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "fonts/font_data.h"
#include "generated/unicode/ucd_tables.h"

namespace web::fonts {

enum class FontStyle : uint8_t { Normal, Italic, Oblique };

// An OpenType feature setting (tag, value), as in CSS `font-feature-settings`.
struct Feature {
  uint32_t tag;
  uint32_t value;
  bool operator==(const Feature&) const = default;
};

// `font-kerning`.
enum class FontKerning : uint8_t { Auto, Normal, None };
// `font-optical-sizing`.
enum class FontOpticalSizing : uint8_t { Auto, None };
// `text-rendering`.
enum class TextRendering : uint8_t { Auto, OptimizeSpeed, OptimizeLegibility, GeometricPrecision };
// Orientation of the text in the font's coordinate system, derived from
// `writing-mode` and `text-orientation`: horizontal, vertical-mixed (upright
// CJK/sideways Latin), upright (all upright) and sideways (all rotated).
enum class FontOrientation : uint8_t { Horizontal, VerticalMixed, VerticalUpright, VerticalSideways };

// `font-variant-emoji`.
enum class FontVariantEmoji : uint8_t { Normal, Text, Emoji, Unicode };
// `font-variant-caps`.
enum class FontVariantCaps : uint8_t { Normal, SmallCaps, AllSmallCaps, PetiteCaps, AllPetiteCaps, Unicase, TitlingCaps };
// `font-variant-position`.
enum class FontVariantPosition : uint8_t { Normal, Sub, Super };

// `font-variant-ligatures`: each class is unspecified (Normal: the font's
// default), enabled or disabled. `none` disables all four.
struct FontVariantLigatures {
  enum class State : uint8_t { Normal, Enabled, Disabled };
  State common = State::Normal;         // liga, clig
  State discretionary = State::Normal;  // dlig
  State historical = State::Normal;     // hlig
  State contextual = State::Normal;     // calt
  bool operator==(const FontVariantLigatures&) const = default;
};

// `font-variant-numeric`.
struct FontVariantNumeric {
  enum class Figure : uint8_t { Normal, Lining, Oldstyle };
  enum class Spacing : uint8_t { Normal, Proportional, Tabular };
  enum class Fraction : uint8_t { Normal, Diagonal, Stacked };
  Figure figure = Figure::Normal;      // lnum, onum
  Spacing spacing = Spacing::Normal;   // pnum, tnum
  Fraction fraction = Fraction::Normal;  // frac, afrc
  bool ordinal = false;                // ordn
  bool slashedZero = false;            // zero
  bool operator==(const FontVariantNumeric&) const = default;
};

// `font-variant-east-asian`.
struct FontVariantEastAsian {
  enum class Variant : uint8_t { Normal, Jis78, Jis83, Jis90, Jis04, Simplified, Traditional };
  enum class Width : uint8_t { Normal, FullWidth, ProportionalWidth };
  Variant variant = Variant::Normal;  // jp78, jp83, jp90, jp04, smpl, trad
  Width width = Width::Normal;        // fwid, pwid
  bool ruby = false;                  // ruby
  bool operator==(const FontVariantEastAsian&) const = default;
};

// `font-variant-alternates` with the @font-feature-values names already
// resolved to numbers by style (the fonts module never sees names).
struct FontVariantAlternates {
  bool historicalForms = false;               // hist
  std::optional<uint32_t> stylistic;          // salt = n
  std::optional<uint32_t> swash;              // swsh, cswh = n
  std::optional<uint32_t> ornaments;          // ornm = n
  std::optional<uint32_t> annotation;         // nalt = n
  std::vector<uint32_t> styleset;             // ss01..ss20
  std::vector<uint32_t> characterVariant;     // cv01..cv99
  bool operator==(const FontVariantAlternates&) const = default;
};

// A resolved request for one family list. It is the FontCache key and the
// only input to shaping (`shapeOptionsFor`, shaper.h).
struct FontDescription {
  std::vector<String> families;    // in order, including generic keywords
  float specifiedSize = 16;        // px, the author-specified `font-size` (before keyword/zoom/min-size adjustments)
  float computedSize = 16;         // px, the used size every other module renders and measures with
  int weight = 400;                // 1..1000
  float width = 100;               // percentage (font-width/font-stretch)
  FontStyle style = FontStyle::Normal;
  float obliqueAngle = 14;         // degrees for oblique
  String locale;                   // BCP 47 from lang / -webkit-locale (selects `locl` and CJK fallback)
  std::vector<std::pair<uint32_t, float>> variations;  // font-variation-settings
  std::vector<Feature> featureSettings;                // font-feature-settings, in order
  FontVariantLigatures variantLigatures;
  FontVariantCaps variantCaps = FontVariantCaps::Normal;
  FontVariantNumeric variantNumeric;
  FontVariantEastAsian variantEastAsian;
  FontVariantAlternates variantAlternates;
  FontVariantPosition variantPosition = FontVariantPosition::Normal;
  FontVariantEmoji variantEmoji = FontVariantEmoji::Normal;
  FontKerning kerning = FontKerning::Auto;
  FontOpticalSizing opticalSizing = FontOpticalSizing::Auto;
  String paletteName;              // font-palette: empty = normal; "light", "dark" or a custom ident
  float sizeAdjust = 1;            // @font-face `size-adjust` descriptor as a factor (1 = none)
  std::optional<float> fontSizeAdjust;  // `font-size-adjust` property (unset = none)
  bool synthesizeBold = true;      // font-synthesis: weight
  bool synthesizeItalic = true;    // font-synthesis: style
  bool synthesisSmallCaps = true;  // font-synthesis: small-caps
  bool synthesisPosition = true;   // font-synthesis: position
  TextRendering textRendering = TextRendering::Auto;
  FontOrientation orientation = FontOrientation::Horizontal;
  bool operator==(const FontDescription&) const = default;
};

struct FaceRecord {
  std::string path;
  int faceIndex = 0;
  String family;       // typographic family, NFC
  String fullName;
  String postScriptName;
  int weight = 400;
  int width = 5;       // usWidthClass
  FontStyle style = FontStyle::Normal;
  bool isVariable = false;
  bool isColor = false;
  std::vector<VariationAxis> axes;
  // Unicode coverage summary (bitset over blocks) for fast fallback filtering.
  std::vector<uint64_t> coverageBlocks;
};

class FontDatabase {
 public:
  static FontDatabase& instance();
  // Scans the system directories (idempotent). Called lazily by the first
  // lookup; tests may call addFile() instead to use a fixed set.
  void ensureScanned();
  void addFile(const std::string& path);
  void addDirectory(const std::string& path);
  // Registers a web font face (from @font-face) under a document-scoped name;
  // the style module uses its own FontFaceSet and only consults the
  // database for installed fonts, so this is for tests and tools.
  size_t faceCount() const { return faces_.size(); }
  const std::vector<FaceRecord>& faces() const { return faces_; }

  // Family lookup: case-insensitive exact family name match. Generic family
  // keywords are mapped first (see header comment). Returns matching faces.
  std::vector<const FaceRecord*> facesForFamily(const String& family) const;
  bool hasFamily(const String& family) const;
  // CSS Fonts 4 §5.2 matching among `candidates`.
  const FaceRecord* matchStyle(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const;
  // Maps a generic family or Chrome default to a concrete family name.
  static String genericFamilyName(const String& generic, const String& language);
  // Best face for `cp` given a script hint and the requested style; nullptr if
  // no installed font covers it (the last resort is "LastResort").
  const FaceRecord* fallbackFor(uint32_t codePoint, unicode::Script script, const FontDescription& desc) const;
  // Loads (and caches) the FontData for a record, applying desc's variations.
  RefPtr<FontData> load(const FaceRecord& record, const std::vector<std::pair<uint32_t, float>>& variations = {}) const;

 private:
  FontDatabase() = default;
  bool scanned_ = false;
  std::vector<FaceRecord> faces_;
  std::multimap<String, size_t> byFamily_;  // lowercased family -> index
  mutable std::map<std::string, RefPtr<FontData>> loaded_;
};

}  // namespace web::fonts
