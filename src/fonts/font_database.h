// System font discovery and CSS font matching.
//
// FontDatabase enumerates installed fonts (macOS: /System/Library/Fonts,
// /System/Library/Fonts/Supplemental, /Library/Fonts, ~/Library/Fonts and the
// PingFang container in FontServices.framework; TTC collections expand to
// faces, fvar named instances to one face each) and records family/style
// metadata from the name/OS/2/post/fvar/cmap tables without keeping files open
// (src/fonts/mac/sfnt_scan.h). Installed fonts are matched the Blink-on-macOS
// way (font_matcher_mac.mm): family name (case-insensitive, NFC; typographic,
// legacy and localized names), else PostScript name, then AppKit traits and
// AppKit weight distance. Web fonts (@font-face, style/FontFaceSet) use CSS
// Fonts 4 section 5.2; matchStyleCss() is that algorithm. The family name is
// resolved through:
//   1. @font-face families registered for the document (FontFaceSet in style/)
//   2. installed family names
//   3. generic families mapped to Chrome's macOS defaults. Measured with
//      CSS.getPlatformFontsForNode in Chrome 156 (tests/probes/fonts-database/
//      generics.ref.json), which differs from ARCHITECTURE.md section 15 in
//      the entries marked "differs":
//        standard (-webkit-standard) and serif: Times; sans-serif: Helvetica;
//        monospace: Menlo (differs: not Courier); cursive: Apple Chancery;
//        fantasy: Papyrus; math: STIX Two Math;
//        system-ui: SF (".SFNS-Regular", SFNS.ttf; a variable font whose named
//        instances supply the weights);
//        ui-sans-serif, ui-serif, ui-monospace, ui-rounded, emoji, fangsong,
//        -apple-system, BlinkMacSystemFont (differ): not recognised by Chrome
//        on macOS; they behave as an unknown family (the standard font).
//      Script-specific defaults follow the locale of the FontDescription:
//      Japanese, Korean, Simplified/Traditional Chinese and Devanagari replace
//      the standard, serif, sans-serif (and for Chinese cursive) families
//      (genericFamilyName).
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
  int weight = 400;    // OS/2 usWeightClass (variable fonts: the named instance's wght)
  int width = 5;       // usWidthClass
  FontStyle style = FontStyle::Normal;
  bool isVariable = false;
  bool isColor = false;
  std::vector<VariationAxis> axes;
  // Unicode coverage summary for fast fallback filtering: one bit per 256-code-point page
  // (fonts/mac/sfnt_scan.h coveragePage()).
  std::vector<uint64_t> coverageBlocks;

  // --- matching data (Blink font_matcher_mac.mm inputs) ---
  String legacyFamily;                // name ID 1 when it differs from `family`
  String subfamily;                   // name ID 17, else 2
  std::vector<String> familyNames;    // folded keys a CSS family name can match: appKitFamily, family, legacy and localized names
  String appKitFamily;                // the NSFontManager family the face belongs to (== family for fonts AppKit does not list)
  int appKitWeight = 5;               // NSFontManager weight 0-15 (5 = regular, 9 = bold)
  unsigned appKitTraits = 0;          // NSFontTraitMask: 1 italic, 2 bold, 0x10 narrow, 0x20 expanded, 0x40 condensed, 0x400 fixed pitch
  uint32_t order = 0;                 // position among the family's members (ties in weight distance go to the earlier member)
  bool isFixedPitch = false;
  int familyClass = 0;                // OS/2 sFamilyClass high byte
  bool isSerif = false;               // serif per sFamilyClass, panose, or the Apple families without OS/2 classification
  bool renderable = true;             // false for 'hvgl' fonts (PingFang): names and cmap are known, outlines are not readable
  bool inAppKitTable = false;         // listed in src/fonts/mac/appkit_members.tsv (a system font measured on the reference machine)
  bool isHidden = false;              // ".SF NS" style names: reachable only through system-ui and fallback
  bool isNamedInstance = false;       // an fvar named instance of a variable font
  std::vector<std::pair<uint32_t, float>> instanceCoordinates;  // the instance's axis values
  float italicAngle = 0;
  // cmap subtables for exact coverage queries (file offset, format, kind): Unicode, (3,0) symbol, (1,0) Mac Roman.
  struct CmapSlot {
    uint32_t offset = 0;
    uint16_t format = 0;  // 0 = absent
    uint8_t kind = 0;     // 0 Unicode, 1 symbol (U+0020-00FF looked up at U+F020-F0FF), 2 Mac Roman
  };
  CmapSlot cmaps[3];
  uint64_t id = 0;                    // stable hash of path#faceIndex#postScriptName
};

class FontDatabase {
 public:
  static FontDatabase& instance();
  // A database that scans nothing until files or directories are added (tests: a nonexistent or empty font
  // directory must yield empty results, never a crash).
  static std::unique_ptr<FontDatabase> createEmpty();
  // The built-in last-resort font used when no installed font exists, so FontList::primaryFont() always exists.
  static RefPtr<FontData> builtinFont();
  // Scans the system directories (idempotent) and (re)builds the indexes. Called lazily by the first lookup; a
  // caller that adds files or directories before the first lookup gets exactly that set (no system scan).
  void ensureScanned();
  void addFile(const std::string& path);
  void addDirectory(const std::string& path);
  // Milliseconds ensureScanned() took (0 before the scan); the target is < 150 ms (ARCHITECTURE.md section 11).
  double scanMilliseconds() const { return scanMs_; }
  size_t faceCount() const { return faces_.size(); }
  const std::vector<FaceRecord>& faces() const { return faces_; }

  // Family lookup the way Blink on macOS resolves a CSS family name: case-insensitive match of an installed
  // family (AppKit family, typographic, legacy and localized names), else a PostScript name (then the face is
  // converted to bold/italic when the description asks and the face lacks it, NSFontManager convertFont:). Full
  // names do not match (Chrome: "Helvetica Neue Light" is not a family). Generic keywords are mapped first (see
  // header comment); `locale` selects the script-specific defaults. Hidden (dot-prefixed) faces never match.
  std::vector<const FaceRecord*> facesForFamily(const String& family) const;
  std::vector<const FaceRecord*> facesForFamily(const String& family, const FontDescription& desc) const;
  bool hasFamily(const String& family) const;
  // Exact lookups for @font-face local() and tools (case-insensitive, NFC): PostScript name, then full name.
  const FaceRecord* findByPostScriptName(const String& name) const;
  const FaceRecord* findByFullName(const String& name) const;
  const FaceRecord* findByLocalName(const String& name) const;  // PostScript name, then full name
  // Blink-mac face selection among a family's faces (AppKit traits + weight distance); see database.cpp.
  const FaceRecord* matchStyle(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const;
  // CSS Fonts 4 section 5.2 matching among `candidates` (web fonts and tests).
  const FaceRecord* matchStyleCss(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const;
  // The face system-ui resolves to for a description (SFNS named instance nearest to the weight, italic file for
  // italic); hidden from facesForFamily.
  const FaceRecord* systemUiFace(const FontDescription& desc) const;
  // Maps a generic family or Chrome default to a concrete family name for a locale (BCP 47). Returns a null
  // String when `generic` is not a generic keyword Chrome supports on macOS.
  static String genericFamilyName(const String& generic, const String& locale);
  static bool isGenericKeyword(const String& name);  // CSS generic keywords, including ones Chrome ignores
  // The standard font (-webkit-standard) of a locale: Times, or the script default (Hiragino, PingFang, ...).
  static String standardFamilyName(const String& locale);
  // Best face for `cp` given a script hint and the requested style; nullptr if no installed font covers it.
  // The class of base font CoreText's cascade depends on (serif bases get Songti/Mincho/Myungjo, monospace ones their own
  // CJK and Arabic choices, system-ui the SF scripts): measured as separate fallback tables.
  enum class FallbackBase : uint8_t { Sans, Serif, Mono, SystemUi };
  static FallbackBase fallbackBaseOf(const FaceRecord& base);
  // `renderableOnly` = false returns Chrome's own choice even when its outlines are unreadable (PingFang's 'hvgl').
  const FaceRecord* fallbackFor(uint32_t codePoint, unicode::Script script, const FontDescription& desc, bool renderableOnly = true,
                                bool avoidColor = false, FallbackBase base = FallbackBase::Sans) const;
  // The face for a whole cluster: the single-code-point fallback if it covers every code point, else the first
  // visible face (NSFontManager order) that does; nullptr if none.
  const FaceRecord* fallbackForCluster(const std::vector<uint32_t>& codePoints, unicode::Script script, const FontDescription& desc,
                                       bool renderableOnly = true, bool avoidColor = false, FallbackBase base = FallbackBase::Sans) const;
  // Loads (and caches) the FontData for a record, applying the instance coordinates and `variations`.
  RefPtr<FontData> load(const FaceRecord& record, const std::vector<std::pair<uint32_t, float>>& variations = {}) const;
  // Names in the compiled-in Chrome fallback table that no installed face carries (a table measured on another machine
  // or a font removed since); `total` receives the number of distinct names.
  std::vector<std::string> unresolvedFallbackNames(size_t* total = nullptr) const;
  // True when the face can be drawn: its outlines are readable and FontData loads it (cached).
  bool isLoadable(const FaceRecord& record) const;
  // True when the record's cmap summary says it may cover the code point (page granularity, no file access).
  static bool mayCover(const FaceRecord& record, uint32_t cp);
  // Exact cmap coverage (the face has a glyph for the code point), read straight from the mapped file: no FontData is
  // constructed, so choosing among faces works for fonts the outline parser cannot load.
  bool covers(const FaceRecord& record, uint32_t cp) const;
  // Folds a family name for comparison: NFC then case folding (ASCII fast path).
  static String foldName(const String& name);

 private:
  FontDatabase() = default;
  void addFace(FaceRecord&& rec);
  void addFileImpl(const std::string& path);
  void addDirectoryImpl(const std::string& path);
  void finishScan();
  const FaceRecord* convertTrait(const FaceRecord* face, const FontDescription& desc) const;
  bool scanned_ = false;
  bool dirty_ = false;  // faces were added since the indexes were built
  double scanMs_ = 0;
  std::vector<FaceRecord> faces_;
  std::multimap<String, size_t> byFamily_;      // folded family key -> index (appKit family, typographic, legacy, localized)
  std::map<String, size_t> byPostScript_;       // folded PostScript name -> index
  std::multimap<String, size_t> byFullName_;    // folded full name -> index
  mutable std::map<std::string, RefPtr<FontData>> loaded_;
  struct MappedFiles;
  std::shared_ptr<MappedFiles> maps_;
  mutable std::map<std::string, const FaceRecord*> fallbackCache_;
};

}  // namespace web::fonts
