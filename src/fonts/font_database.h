// System font discovery and CSS font matching.
//
// FontDatabase enumerates installed fonts (macOS: /System/Library/Fonts,
// /System/Library/Fonts/Supplemental, /Library/Fonts, ~/Library/Fonts; TTC
// collections expand to faces) and records family/style metadata from the
// name/OS/2 tables without keeping files open. Matching follows CSS Fonts 4
// §5 (font-style, then font-width, then font-weight with the 400/500
// special case), after the family name has been resolved through:
//   1. @font-face families registered for the document (FontFaceSet in style/)
//   2. installed family names (case-insensitive, NFC)
//   3. generic families mapped to Chrome's macOS defaults:
//        serif/standard -> Times, sans-serif -> Helvetica, monospace ->
//        Courier, cursive -> Apple Chancery, fantasy -> Papyrus,
//        system-ui -> the system UI font (.AppleSystemUIFont / SF Pro via
//        "SFNS"), ui-monospace -> Menlo, math -> STIX Two Math, emoji ->
//        Apple Color Emoji, fangsong -> STSong.
// Fallback for characters a font lacks: fallbackFor() consults a per-script
// preference list (Hiragino Sans for Japanese, PingFang SC/TC for Chinese,
// Apple SD Gothic Neo for Korean, Geeza Pro for Arabic, Devanagari Sangam MN,
// Apple Color Emoji for emoji, ...) then scans all faces for coverage, caching
// results per (script, style).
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

// A resolved request for one family.
struct FontDescription {
  std::vector<String> families;    // in order, including generic keywords
  float size = 16;                 // px
  int weight = 400;                // 1..1000
  float width = 100;               // percentage (font-width/font-stretch)
  FontStyle style = FontStyle::Normal;
  float obliqueAngle = 14;         // degrees for oblique
  String language;                 // BCP 47 from lang attribute
  std::vector<std::pair<uint32_t, float>> variations;  // font-variation-settings
  bool synthesizeBold = true;      // font-synthesis
  bool synthesizeItalic = true;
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
