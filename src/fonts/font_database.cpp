// Owner: fonts-database. FontDatabase lookup, generic family mapping, style matching and fallback.
// Split out of fonts_stub.cpp by w0-lower-modules (moved verbatim).
#include <algorithm>
#include "base/string_utils.h"
#include "fonts/font_database.h"
#include "unicode/properties.h"

namespace web::fonts {

// --- FontDatabase -------------------------------------------------------------------

FontDatabase& FontDatabase::instance() {
  static FontDatabase* db = new FontDatabase();
  return *db;
}

String FontDatabase::genericFamilyName(const String& generic, const String&) {
  String g = generic.toLowerASCII();
  if (g == "serif" || g == "-webkit-standard") return "Times";
  if (g == "sans-serif") return "Helvetica";
  if (g == "monospace") return "Courier";
  if (g == "cursive") return "Apple Chancery";
  if (g == "fantasy") return "Papyrus";
  if (g == "system-ui" || g == "-apple-system" || g == "blinkmacsystemfont" || g == "ui-sans-serif") return ".AppleSystemUIFont";
  if (g == "ui-serif") return "New York";
  if (g == "ui-monospace") return "Menlo";
  if (g == "ui-rounded") return ".AppleSystemUIFontRounded";
  if (g == "math") return "STIX Two Math";
  if (g == "emoji") return "Apple Color Emoji";
  if (g == "fangsong") return "STFangsong";
  return String();
}

std::vector<const FaceRecord*> FontDatabase::facesForFamily(const String& family) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  std::vector<const FaceRecord*> out;
  String key = family.toLowerASCII();
  String generic = genericFamilyName(family, String());
  if (!generic.isNull()) key = generic.toLowerASCII();
  auto range = byFamily_.equal_range(key);
  for (auto it = range.first; it != range.second; ++it) out.push_back(&faces_[it->second]);
  return out;
}

bool FontDatabase::hasFamily(const String& family) const { return !facesForFamily(family).empty(); }

const FaceRecord* FontDatabase::matchStyle(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const {
  // CSS Fonts 4 §5.2 step 4: width, then style, then weight.
  if (candidates.empty()) return nullptr;
  std::vector<const FaceRecord*> pool = candidates;
  auto keepBest = [&](auto score) {
    double best = 1e18;
    for (auto* f : pool) best = std::min(best, score(f));
    std::vector<const FaceRecord*> kept;
    for (auto* f : pool)
      if (score(f) == best) kept.push_back(f);
    pool = kept;
  };
  double wantWidth = desc.width;
  keepBest([&](const FaceRecord* f) {
    static const double widthPct[10] = {100, 50, 62.5, 75, 87.5, 100, 112.5, 125, 150, 200};
    double w = widthPct[std::clamp(f->width, 1, 9)];
    double d = std::fabs(w - wantWidth);
    return (wantWidth <= 100 ? (w > wantWidth ? 1000 + d : d) : (w < wantWidth ? 1000 + d : d));
  });
  keepBest([&](const FaceRecord* f) {
    if (f->style == desc.style) return 0.0;
    if (desc.style == FontStyle::Italic) return f->style == FontStyle::Oblique ? 1.0 : 2.0;
    if (desc.style == FontStyle::Oblique) return f->style == FontStyle::Italic ? 1.0 : 2.0;
    return f->style == FontStyle::Oblique ? 1.0 : 2.0;
  });
  keepBest([&](const FaceRecord* f) {
    int w = f->weight, want = desc.weight;
    if (w == want) return 0.0;
    if (want >= 400 && want <= 500) {
      if (w > want && w <= 500) return static_cast<double>(w - want);
      if (w < want) return 100.0 + (want - w);
      return 1000.0 + (w - want);
    }
    if (want < 400) return w < want ? static_cast<double>(want - w) : 1000.0 + (w - want);
    return w > want ? static_cast<double>(w - want) : 1000.0 + (want - w);
  });
  return pool.empty() ? nullptr : pool.front();
}

const FaceRecord* FontDatabase::fallbackFor(uint32_t cp, unicode::Script script, const FontDescription& desc) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  // Script-based preferences mirroring CoreText/Chrome on macOS.
  static const std::vector<std::pair<unicode::Script, const char*>> kPrefs = {
      {unicode::Script::Han, "PingFang SC"}, {unicode::Script::Han, "Hiragino Sans"}, {unicode::Script::Han, "Heiti SC"},
      {unicode::Script::Hiragana, "Hiragino Sans"}, {unicode::Script::Katakana, "Hiragino Sans"},
      {unicode::Script::Hangul, "Apple SD Gothic Neo"}, {unicode::Script::Arabic, "Geeza Pro"},
      {unicode::Script::Hebrew, "Arial Hebrew"}, {unicode::Script::Thai, "Thonburi"}, {unicode::Script::Devanagari, "Devanagari Sangam MN"},
      {unicode::Script::Bengali, "Bangla Sangam MN"}, {unicode::Script::Tamil, "Tamil Sangam MN"}, {unicode::Script::Cyrillic, "Helvetica"},
      {unicode::Script::Greek, "Helvetica"}, {unicode::Script::Armenian, "Mshtakan"}, {unicode::Script::Georgian, "Helvetica"}};
  auto tryFamily = [&](const char* fam) -> const FaceRecord* {
    auto faces = facesForFamily(String(fam));
    const FaceRecord* best = matchStyle(faces, desc);
    if (!best) return nullptr;
    RefPtr<FontData> data = load(*best);
    return data && data->hasGlyphFor(cp) ? best : nullptr;
  };
  if (unicode::isExtendedPictographic(cp) || unicode::isEmojiPresentation(cp))
    if (auto* f = tryFamily("Apple Color Emoji")) return f;
  for (const auto& [s, fam] : kPrefs)
    if (s == script)
      if (auto* f = tryFamily(fam)) return f;
  for (const char* fam : {"Helvetica", "Arial Unicode MS", "Apple Symbols", "Geneva"})
    if (auto* f = tryFamily(fam)) return f;
  // Exhaustive scan (cached by callers).
  for (const FaceRecord& rec : faces_) {
    RefPtr<FontData> data = load(rec);
    if (data && data->hasGlyphFor(cp)) return &rec;
  }
  return nullptr;
}

RefPtr<FontData> FontDatabase::load(const FaceRecord& rec, const std::vector<std::pair<uint32_t, float>>& variations) const {
  std::string key = rec.path + "#" + std::to_string(rec.faceIndex);
  for (auto& [tag, v] : variations) key += ";" + std::to_string(tag) + "=" + std::to_string(v);
  auto it = loaded_.find(key);
  if (it != loaded_.end()) return it->second;
  RefPtr<FontData> data = FontData::loadFromFile(rec.path, rec.faceIndex);
  if (data && !variations.empty()) data = data->instance(variations);
  loaded_[key] = data;
  return data;
}

}  // namespace web::fonts
