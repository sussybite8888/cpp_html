// Owner: fonts-database. FontDatabase lookup, generic family mapping, Blink-mac and CSS style matching, system
// fallback (ARCHITECTURE.md section 11 "Matching" and "Fallback", section 15 "Generic families").
#include "fonts/font_database.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "base/base64.h"
#include "base/json.h"
#include "base/string_utils.h"
#include "fonts/mac/mac_font_data.h"
#include "fonts/mac/sfnt_scan.h"
#include "unicode/properties.h"

namespace web::fonts {

namespace {

// --- locale scripts and generic families ------------------------------------------------------------------------

enum class LocaleScript : uint8_t { Other, Jpan, Hang, Hans, Hant, Deva };

LocaleScript localeScript(const String& locale) {
  std::string l = locale.toLowerASCII().toUtf8();
  if (l.empty()) return LocaleScript::Other;
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t i = 0; i <= l.size(); ++i)
    if (i == l.size() || l[i] == '-' || l[i] == '_') {
      parts.push_back(l.substr(start, i - start));
      start = i + 1;
    }
  const std::string& lang = parts[0];
  if (lang == "ja") return LocaleScript::Jpan;
  if (lang == "ko") return LocaleScript::Hang;
  if (lang == "hi" || lang == "mr" || lang == "ne" || lang == "sa") return LocaleScript::Deva;
  if (lang == "zh" || lang == "yue") {
    for (size_t i = 1; i < parts.size(); ++i) {
      if (parts[i] == "hant" || parts[i] == "tw" || parts[i] == "hk" || parts[i] == "mo") return LocaleScript::Hant;
      if (parts[i] == "hans" || parts[i] == "cn" || parts[i] == "sg") return LocaleScript::Hans;
    }
    return lang == "yue" ? LocaleScript::Hant : LocaleScript::Hans;
  }
  return LocaleScript::Other;
}

// Chrome's per-script defaults on macOS (webkit.webprefs.fonts.* for the scripts whose entries differ from the
// Latin ones); measured from tests/probes/fonts-database/generics.ref.json. Only Latin-covering overrides appear:
// for Arabic, Thai, Armenian, ... Chrome keeps Times/Helvetica and gets the script from system fallback.
struct ScriptFonts {
  const char* standard;
  const char* serif;
  const char* sansSerif;
  const char* cursive;  // nullptr = the global default
};

const ScriptFonts* scriptFonts(LocaleScript s) {
  static const ScriptFonts kJpan = {"Hiragino Kaku Gothic ProN", "Hiragino Mincho ProN", "Hiragino Kaku Gothic ProN", nullptr};
  static const ScriptFonts kHang = {"Apple SD Gothic Neo", "AppleMyungjo", "Apple SD Gothic Neo", nullptr};
  static const ScriptFonts kHans = {"PingFang SC", "Songti SC", "PingFang SC", "PingFang SC"};
  static const ScriptFonts kHant = {"PingFang TC", "Songti TC", "PingFang TC", "PingFang TC"};
  static const ScriptFonts kDeva = {"Times New Roman", "Times New Roman", "Kohinoor Devanagari", nullptr};
  switch (s) {
    case LocaleScript::Jpan: return &kJpan;
    case LocaleScript::Hang: return &kHang;
    case LocaleScript::Hans: return &kHans;
    case LocaleScript::Hant: return &kHant;
    case LocaleScript::Deva: return &kDeva;
    default: return nullptr;
  }
}

// --- AppKit weights ---------------------------------------------------------------------------------------------

// Blink's CSS weight to NSFontManager weight (font_matcher_mac.mm ToAppKitFontWeight): the 100..900 anchors map to
// 2,3,4,5,6,8,9,10,12. Blink rounds to an anchor, but the measured behaviour (5244 Chrome observations over every
// installed family, tests/probes/fonts-database/match-weights-*.ref.json) is reproduced exactly by interpolating
// between the anchors and applying the CSS-style directional search in matchStyle().
float appKitTarget(int cssWeight) {
  static const float kAnchors[9] = {2, 3, 4, 5, 6, 8, 9, 10, 12};
  if (cssWeight <= 100) return kAnchors[0];
  if (cssWeight >= 900) return kAnchors[8];
  float pos = static_cast<float>(cssWeight) / 100.0f - 1.0f;
  int i = static_cast<int>(pos);
  return kAnchors[i] + (kAnchors[i + 1] - kAnchors[i]) * (pos - static_cast<float>(i));
}

constexpr unsigned kTraitItalic = 1, kTraitBold = 2, kTraitCondensed = 0x40;

}  // namespace

// --- FontDatabase: singleton, generics --------------------------------------------------------------------------

FontDatabase& FontDatabase::instance() {
  static FontDatabase* db = new FontDatabase();
  return *db;
}

std::unique_ptr<FontDatabase> FontDatabase::createEmpty() {
  std::unique_ptr<FontDatabase> db(new FontDatabase());
  db->scanned_ = true;
  return db;
}

RefPtr<FontData> FontDatabase::builtinFont() {
  static RefPtr<FontData>* font = [] {
    auto* f = new RefPtr<FontData>();
    if (auto bytes = base64Decode(mac::kBuiltinFontBase64)) *f = FontData::loadFromMemory(SharedBuffer::create(std::move(*bytes)), 0);
    return f;
  }();
  return *font;
}

bool FontDatabase::isGenericKeyword(const String& name) {
  String g = name.toLowerASCII();
  static const char* const kKeywords[] = {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui", "ui-serif", "ui-sans-serif",
                                          "ui-monospace", "ui-rounded", "math", "emoji", "fangsong", "-webkit-body", "-webkit-standard",
                                          "-apple-system", "blinkmacsystemfont"};
  for (const char* k : kKeywords)
    if (g == k) return true;
  return false;
}

String FontDatabase::standardFamilyName(const String& locale) {
  if (const ScriptFonts* f = scriptFonts(localeScript(locale))) return String(f->standard);
  return String("Times");
}

String FontDatabase::genericFamilyName(const String& generic, const String& locale) {
  String g = generic.toLowerASCII();
  const ScriptFonts* sf = scriptFonts(localeScript(locale));
  if (g == "-webkit-standard" || g == "-webkit-body") return standardFamilyName(locale);
  if (g == "serif") return String(sf ? sf->serif : "Times");
  if (g == "sans-serif") return String(sf ? sf->sansSerif : "Helvetica");
  if (g == "monospace") return String("Menlo");  // differs from ARCHITECTURE.md section 15 (Courier): Chrome 156 measured
  if (g == "cursive") return String(sf && sf->cursive ? sf->cursive : "Apple Chancery");
  if (g == "fantasy") return String("Papyrus");
  if (g == "math") return String("STIX Two Math");
  if (g == "system-ui") return String(".AppleSystemUIFont");
  return String();  // ui-*, emoji, fangsong, -apple-system, BlinkMacSystemFont: unknown families in Chrome on macOS
}

// --- FontDatabase: lookups --------------------------------------------------------------------------------------

bool FontDatabase::mayCover(const FaceRecord& rec, uint32_t cp) {
  if (rec.coverageBlocks.empty()) return true;
  if (mac::coveragePage(cp) < 0) return true;  // outside the summary: unknown, ask the font
  return mac::coverageHas(rec.coverageBlocks, cp);
}

const FaceRecord* FontDatabase::findByPostScriptName(const String& name) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  auto it = byPostScript_.find(foldName(name));
  return it == byPostScript_.end() ? nullptr : &faces_[it->second];
}

const FaceRecord* FontDatabase::findByFullName(const String& name) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  auto it = byFullName_.find(foldName(name));
  return it == byFullName_.end() ? nullptr : &faces_[it->second];
}

const FaceRecord* FontDatabase::findByLocalName(const String& name) const {
  if (const FaceRecord* f = findByPostScriptName(name)) return f;
  return findByFullName(name);
}

std::vector<const FaceRecord*> FontDatabase::facesForFamily(const String& family) const {
  return facesForFamily(family, FontDescription());
}

// A face found by PostScript name is not matched by weight like a family member, but Blink converts it when the
// description asks for a trait it lacks (NSFontManager convertFont:toHaveTrait:). Measured behaviour
// (match-names.ref.json): at weight >= 600 a face without the bold trait becomes the family member the regular
// matcher would pick for that weight and style (HelveticaNeue-Light -> -Bold, Futura-CondensedMedium -> Futura-Bold:
// the condensed trait is not kept); a face with the bold trait (HiraginoSans-W5, trait 2 at weight 6) is kept; an
// italic request on an upright face does the same with the description's weight (AvenirNext-DemiBold at 400 italic
// -> AvenirNext-Italic); otherwise the face stays as named (HelveticaNeue-Light at 400 is Light).
const FaceRecord* FontDatabase::convertTrait(const FaceRecord* face, const FontDescription& desc) const {
  const bool wantBold = desc.weight >= 600 && !(face->appKitTraits & kTraitBold);
  const bool wantItalic = desc.style != FontStyle::Normal && !(face->appKitTraits & kTraitItalic);
  if (!wantBold && !wantItalic) return face;
  std::vector<const FaceRecord*> members;
  for (const FaceRecord& f : faces_)
    if (f.appKitFamily == face->appKitFamily && !f.isHidden) members.push_back(&f);
  const FaceRecord* best = matchStyle(members, desc);
  return best ? best : face;
}

#ifdef __EMSCRIPTEN__
// html_web: a font set without the macOS families the generic families name (CPP_HTML_WEB_FONTS=open,
// cmake/WebFonts.cmake) ships /fonts/aliases.txt, lines "<family or generic> = <installed family>" ('#' comments). A
// family (or generic keyword) that resolves to no installed face is looked up there, first as asked, then as the macOS
// family its generic maps to (serif -> Times -> Liberation Serif).
namespace {
const std::map<String, String>& webAliases() {
  static const std::map<String, String>* aliases = [] {
    auto* m = new std::map<String, String>();
    if (FILE* f = std::fopen("/fonts/aliases.txt", "rb")) {
      char line[512];
      while (std::fgets(line, sizeof line, f)) {
        std::string l(line);
        if (l.empty() || l[0] == '#') continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        auto trim = [](std::string t) {
          size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
          return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
        };
        std::string from = trim(l.substr(0, eq)), to = trim(l.substr(eq + 1));
        if (!from.empty() && !to.empty()) m->emplace(String::fromUtf8(from).toLowerASCII(), String::fromUtf8(to));
      }
      std::fclose(f);
    }
    return m;
  }();
  return *aliases;
}
}  // namespace

#endif

std::vector<const FaceRecord*> FontDatabase::facesForFamily(const String& family, const FontDescription& desc) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  std::vector<const FaceRecord*> out;
  // html_web: faces of the family /fonts/aliases.txt names for `family` or its generic's macOS family.
  auto addAliasFaces = [&](const String& asked, const String& generic) {
#ifdef __EMSCRIPTEN__
    const auto& aliases = webAliases();
    for (const String& name : {asked, generic}) {
      if (name.isNull() || !out.empty()) continue;
      auto a = aliases.find(name.toLowerASCII());
      if (a == aliases.end()) continue;
      auto range = byFamily_.equal_range(foldName(a->second));
      for (auto it = range.first; it != range.second; ++it) out.push_back(&faces_[it->second]);
    }
#else
    (void)asked, (void)generic;
#endif
  };
  String lower = family.toLowerASCII();
  if (lower == "system-ui") {
    if (const FaceRecord* f = systemUiFace(desc)) out.push_back(f);
    else addAliasFaces(family, String());
    return out;
  }
  String generic = genericFamilyName(family, desc.locale);
  if (generic.isNull() && isGenericKeyword(family)) return out;  // generic keyword Chrome ignores on macOS
  String key = foldName(generic.isNull() ? family : generic);
  auto range = byFamily_.equal_range(key);
  for (auto it = range.first; it != range.second; ++it) out.push_back(&faces_[it->second]);
  if (out.empty() && generic.isNull()) {
    auto ps = byPostScript_.find(key);
    if (ps != byPostScript_.end() && !faces_[ps->second].isHidden) out.push_back(convertTrait(&faces_[ps->second], desc));
  }
  if (out.empty()) addAliasFaces(family, generic);
  std::sort(out.begin(), out.end(), [](const FaceRecord* a, const FaceRecord* b) { return a->order < b->order; });
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool FontDatabase::hasFamily(const String& family) const { return !facesForFamily(family).empty(); }

// system-ui is the font CTFontCreateUIFontForLanguage returns: the SFNS variable font. Chrome reports only two
// PostScript names for it, ".SFNS-Regular" below weight 600 and ".SFNS-Bold" from 600 up (".SFNS-RegularItalic" and
// ".SFNS-BoldItalic" from SFNSItalic for italic and oblique; measured in match-system-ui.ref.json for every weight from
// 1 to 1000): the weight between is the variable font's wght coordinate, which makeFontFor sets to the CSS weight.
const FaceRecord* FontDatabase::systemUiFace(const FontDescription& desc) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  const bool italic = desc.style != FontStyle::Normal, bold = desc.weight >= 600;
  const char* names[2][2] = {{".SFNS-Regular", ".SFNS-Bold"}, {".SFNS-RegularItalic", ".SFNS-BoldItalic"}};
  for (int pass = 0; pass < 2; ++pass) {
    const char* want = names[italic && pass == 0][bold];
    auto it = byPostScript_.find(foldName(String(want)));
    if (it != byPostScript_.end()) return &faces_[it->second];
  }
  return nullptr;
}

// --- FontDatabase: style matching -------------------------------------------------------------------------------

// Blink's FontMatcherMac, fitted to Chrome 156 (see appKitTarget). The desired traits are italic (for italic and
// oblique styles); bold is not a trait Blink requests. Candidates are ranked by
//   1. italic trait mismatch (a missing italic is synthesized, not replaced by a bold face),
//   2. condensed trait (never wanted), plus the bold trait for weights strictly between 400 and 500,
//   3. direction in the AppKit weight scale: below 400 lighter-or-equal faces come first, from 400 to 500 the faces
//      up to 500 then lighter ones then heavier, above 500 heavier-or-equal faces first (CSS Fonts 4 5.2 shape),
//   4. distance in the scale, 5. NSFontManager member order.
const FaceRecord* FontDatabase::matchStyle(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const {
  if (candidates.empty()) return nullptr;
  if (candidates.size() == 1) return candidates[0];
  const float t = appKitTarget(desc.weight);
  const bool wantItalic = desc.style != FontStyle::Normal;
  struct Key {
    int italic, traits, dir;
    float dist;
    uint32_t order;
    bool operator<(const Key& o) const {
      if (italic != o.italic) return italic < o.italic;
      if (traits != o.traits) return traits < o.traits;
      if (dir != o.dir) return dir < o.dir;
      if (dist != o.dist) return dist < o.dist;
      return order < o.order;
    }
  };
  const FaceRecord* best = nullptr;
  Key bestKey{};
  for (const FaceRecord* f : candidates) {
    float aw = static_cast<float>(f->appKitWeight);
    float d = aw - t;
    Key k;
    k.italic = ((f->appKitTraits & kTraitItalic) != 0) != wantItalic;
    k.traits = ((f->appKitTraits & kTraitCondensed) ? 1 : 0) + ((t > 5 && t < 6 && (f->appKitTraits & kTraitBold)) ? 1 : 0);
    if (t <= 5) k.dir = d <= 0 ? 0 : 1;
    else if (t <= 6) k.dir = (d >= 0 && aw <= 6) ? 0 : (d < 0 ? 1 : 2);
    else k.dir = d >= 0 ? 0 : 1;
    k.dist = std::fabs(d);
    k.order = f->order;
    if (!best || k < bestKey) {
      best = f;
      bestKey = k;
    }
  }
  return best;
}

// CSS Fonts 4 section 5.2 "Font Matching Algorithm", step 4: font-width, then font-style, then font-weight.
const FaceRecord* FontDatabase::matchStyleCss(const std::vector<const FaceRecord*>& candidates, const FontDescription& desc) const {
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
  const double wantWidth = desc.width;
  keepBest([&](const FaceRecord* f) {
    static const double widthPct[10] = {100, 50, 62.5, 75, 87.5, 100, 112.5, 125, 150, 200};
    double w = widthPct[std::clamp(f->width, 1, 9)];
    double d = std::fabs(w - wantWidth);
    return wantWidth <= 100 ? (w > wantWidth ? 1000 + d : d) : (w < wantWidth ? 1000 + d : d);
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
  return pool.front();
}

// --- FontDatabase: fallback -------------------------------------------------------------------------------------

namespace {

// chrome_fallback.json: one JSON object per line, {"ps":"<PostScript name>","r":[[lo,hi],...]} plus optional
// "l" (locale class: ja, ko, zh-Hans, zh-Hant; absent = every locale without its own entry), "b" (base font class:
// serif, mono, ui; absent = sans) and "w" (CSS weight) / "s" (0 normal, 1 italic) for entries valid only for that
// weight/style. The ranges are runs of consecutive code points that Chrome renders with that font when the base
// font lacks them.
struct FallbackRun {
  uint32_t lo, hi;
  std::string ps;
  int weight;  // 0 = any
  int style;   // -1 = any
};

struct FallbackTable {
  // Keyed "<locale>|<base>" (locale: "", ja, ko, zh-Hans, zh-Hant; base: "", serif, mono, ui); sorted by lo within a key.
  std::map<std::string, std::vector<FallbackRun>> byKey;
};

const FallbackTable& fallbackTable() {
  static const FallbackTable* table = [] {
    auto* t = new FallbackTable();
    std::string_view text(mac::kChromeFallbackJson);
    size_t pos = 0;
    while (pos < text.size()) {
      size_t eol = text.find('\n', pos);
      if (eol == std::string_view::npos) eol = text.size();
      std::string_view line = text.substr(pos, eol - pos);
      pos = eol + 1;
      size_t brace = line.find('{');
      if (brace == std::string_view::npos) continue;
      std::string_view body = line.substr(brace);
      while (!body.empty() && (body.back() == ',' || body.back() == ' ' || body.back() == '\r')) body.remove_suffix(1);
      auto value = JsonValue::parse(body);
      if (!value || !value->isObject()) continue;
      std::string ps = value->get("ps").asString("");
      int weight = value->get("w").asInt(0), style = value->get("s").asInt(-1);
      std::vector<FallbackRun>& runs = t->byKey[value->get("l").asString("") + "|" + value->get("b").asString("")];
      for (const JsonValue& range : value->get("r").asArray()) {
        FallbackRun run;
        run.lo = static_cast<uint32_t>(range[0].asNumber());
        run.hi = static_cast<uint32_t>(range[1].asNumber(run.lo));
        run.ps = ps;
        run.weight = weight;
        run.style = style;
        if (!ps.empty() && run.hi >= run.lo) runs.push_back(std::move(run));
      }
    }
    for (auto& [key, runs] : t->byKey)
      std::stable_sort(runs.begin(), runs.end(), [](const FallbackRun& a, const FallbackRun& b) { return a.lo < b.lo; });
    return t;
  }();
  return *table;
}

std::string localeClass(const String& locale) {
  switch (localeScript(locale)) {
    case LocaleScript::Jpan: return "ja";
    case LocaleScript::Hang: return "ko";
    case LocaleScript::Hans: return "zh-Hans";
    case LocaleScript::Hant: return "zh-Hant";
    case LocaleScript::Deva: return "hi";
    default: break;
  }
  // Languages whose own script CoreText cascades differently from the default (measured for the scripts in l_<lang>_a).
  std::string l = locale.toLowerASCII().toUtf8();
  std::string lang = l.substr(0, l.find_first_of("-_"));
  for (const char* known : {"bn", "ta", "te", "kn", "ml", "gu", "pa", "ar", "he", "th"})
    if (lang == known) return lang;
  return "";
}

const FallbackRun* findRun(const std::vector<FallbackRun>& runs, uint32_t cp, int weight, int style) {
  // Runs of one locale may overlap only through weight/style exceptions: scan the candidates around the position.
  auto it = std::upper_bound(runs.begin(), runs.end(), cp, [](uint32_t c, const FallbackRun& r) { return c < r.lo; });
  const FallbackRun* general = nullptr;
  const FallbackRun* upright = nullptr;  // same weight, upright: fallback fonts rarely have italics
  size_t back = 0;
  for (auto p = it; p != runs.begin() && back < 64; --p, ++back) {
    const FallbackRun& r = *(p - 1);
    if (cp < r.lo || cp > r.hi) continue;
    if (r.weight == weight && r.style == style) return &r;
    if (style == 1 && r.weight == weight && r.style == 0 && !upright) upright = &r;
    if (r.weight == 0 && r.style == -1 && !general) general = &r;
  }
  return upright ? upright : general;
}

// Chrome's cascade names variable faces by CoreText's variation PostScript name, e.g. ".ZitherIndia-Regular_opsz100000_wght2BC0000"
// (hex 16.16 axis values); the installed face is the font's default instance, ".ZitherIndia-Regular".
std::string installedPsName(const std::string& ps) {
  size_t at = ps.find("_opsz");
  return at == std::string::npos ? ps : ps.substr(0, at);
}

}  // namespace

FontDatabase::FallbackBase FontDatabase::fallbackBaseOf(const FaceRecord& base) {
  if (base.isHidden && base.path.find("SFNS") != std::string::npos) return FallbackBase::SystemUi;
  if (base.isFixedPitch || (base.appKitTraits & 0x400)) return FallbackBase::Mono;
  if (base.isSerif) return FallbackBase::Serif;
  return FallbackBase::Sans;
}

std::vector<std::string> FontDatabase::unresolvedFallbackNames(size_t* total) const {
  const_cast<FontDatabase*>(this)->ensureScanned();
  std::set<std::string> names;
  for (const auto& [key, runs] : fallbackTable().byKey)
    for (const FallbackRun& r : runs) names.insert(r.ps);
  std::vector<std::string> missing;
  for (const std::string& ps : names)
    if (!byPostScript_.count(foldName(String::fromUtf8(installedPsName(ps))))) missing.push_back(ps);
  if (total) *total = names.size();
  return missing;
}

bool FontDatabase::isLoadable(const FaceRecord& rec) const { return rec.renderable && load(rec) != nullptr; }

const FaceRecord* FontDatabase::fallbackFor(uint32_t cp, unicode::Script script, const FontDescription& desc, bool renderableOnly,
                                            bool avoidColor, FallbackBase base) const {
  (void)script;
  const_cast<FontDatabase*>(this)->ensureScanned();
  std::string lc = localeClass(desc.locale);
  int styleKey = desc.style == FontStyle::Normal ? 0 : 1;
  std::string cacheKey = std::to_string(cp) + "|" + lc + "|" + std::to_string(desc.weight) + "|" + std::to_string(styleKey) + (renderableOnly ? "|r" : "|a") + (avoidColor ? "|t" : "") + "|b" + std::to_string(static_cast<int>(base));
  auto cached = fallbackCache_.find(cacheKey);
  if (cached != fallbackCache_.end()) return cached->second;

  auto pickFromRun = [&](const FallbackRun* run) -> const FaceRecord* {
    if (!run) return nullptr;
    auto it = byPostScript_.find(foldName(String::fromUtf8(installedPsName(run->ps))));
    if (it == byPostScript_.end()) return nullptr;
    const FaceRecord* face = &faces_[it->second];
    // Hidden faces and runs measured for one weight/style name their face; so does the baseline run (400, normal).
    if (run->weight != 0 || (desc.weight == 400 && desc.style == FontStyle::Normal)) return covers(*face, cp) ? face : nullptr;
    // The run names the face Chrome picked for the measured style; other weights/styles take the same family's
    // member that the matcher selects (CoreText keeps the cascade entry's family and re-matches the traits).
    std::vector<const FaceRecord*> members;
    for (const FaceRecord& f : faces_)
      if (f.appKitFamily == face->appKitFamily && f.isHidden == face->isHidden && (!face->isHidden || f.path == face->path)) members.push_back(&f);
    const FaceRecord* chosen = members.size() > 1 ? matchStyle(members, desc) : face;
    return chosen && covers(*chosen, cp) ? chosen : (covers(*face, cp) ? face : nullptr);
  };
  auto acceptable = [&](const FaceRecord* f) { return f && !(avoidColor && f->isColor) && (!renderableOnly || isLoadable(*f)); };

  const FaceRecord* result = nullptr;
  bool measured = false;  // a table entry named a face for this code point
  const FallbackTable& table = fallbackTable();
  const char* baseKey = base == FallbackBase::Serif ? "serif" : base == FallbackBase::Mono ? "mono" : base == FallbackBase::SystemUi ? "ui" : "";
  // Most specific first. CJK locales choose the font family of the whole cascade (Hiragino vs PingFang), so their entries
  // come before the base class's (so does Hindi: Devanagari MT for lang=hi whatever the base); for the other scripts the base class (serif, monospace, system-ui) decides and the
  // locale only adds what the default has not (Devanagari's Devanagari MT for lang=hi).
  const bool cjkLocale = lc == "ja" || lc == "ko" || lc == "zh-Hans" || lc == "zh-Hant" || lc == "hi";
  std::vector<std::string> keys;
  auto addKey = [&](const std::string& k) {
    if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
  };
  if (!lc.empty() && baseKey[0]) addKey(lc + "|" + baseKey);
  if (cjkLocale && !lc.empty()) addKey(lc + "|");
  if (baseKey[0]) addKey("|" + std::string(baseKey));
  if (!cjkLocale && !lc.empty()) addKey(lc + "|");
  addKey("|");
  for (size_t i = 0; i < keys.size() && !result; ++i) {
    auto it = table.byKey.find(keys[i]);
    if (it == table.byKey.end()) continue;
    const FaceRecord* picked = pickFromRun(findRun(it->second, cp, desc.weight, styleKey));
    if (picked) measured = true;
    if (acceptable(picked)) result = picked;
  }
  if (!acceptable(result)) result = nullptr;  // PingFang (hvgl), fonts the outline parser cannot load, colour fonts for text
  if (!result && measured && renderableOnly) {
    // Chrome's font for this character cannot be drawn by the engine (PingFang's hvgl outlines, or a file FontData does
    // not read yet): stand in with the first installed face that covers it and can be drawn.
    for (const FaceRecord& f : faces_) {
      if (f.isHidden || (avoidColor && f.isColor) || !covers(f, cp) || !isLoadable(f)) continue;
      std::vector<const FaceRecord*> members;
      for (const FaceRecord& g : faces_)
        if (g.appKitFamily == f.appKitFamily && !g.isHidden && !(avoidColor && g.isColor) && covers(g, cp) && isLoadable(g)) members.push_back(&g);
      result = members.size() > 1 ? matchStyle(members, desc) : &f;
      break;
    }
  }
  if (!result) {
    // No measured entry: Chrome found nothing better than the base font, so either Helvetica (the sweep's base)
    // covers the code point, or nothing installed does. Helvetica first, then fonts the reference machine did not
    // have (user-installed ones join CoreText's cascade), then nothing: the caller draws the base font's .notdef.
    auto tryFace = [&](const FaceRecord& f) {
      return !f.isHidden && !(avoidColor && f.isColor) && (!renderableOnly || isLoadable(f)) && covers(f, cp);
    };
    std::vector<const FaceRecord*> helvetica;
    FontDescription hd = desc;
    for (const FaceRecord* f : facesForFamily(String("Helvetica"), hd)) helvetica.push_back(f);
    if (const FaceRecord* h = matchStyle(helvetica, desc))
      if (tryFace(*h)) result = h;
    for (const FaceRecord& f : faces_) {
      if (result) break;
      if (f.inAppKitTable || !tryFace(f)) continue;
      std::vector<const FaceRecord*> members;
      for (const FaceRecord& g : faces_)
        if (g.appKitFamily == f.appKitFamily && !g.inAppKitTable && tryFace(g)) members.push_back(&g);
      result = members.size() > 1 ? matchStyle(members, desc) : &f;
    }
  }
  const_cast<FontDatabase*>(this)->fallbackCache_[cacheKey] = result;
  return result;
}

const FaceRecord* FontDatabase::fallbackForCluster(const std::vector<uint32_t>& cps, unicode::Script script, const FontDescription& desc,
                                                   bool renderableOnly, bool avoidColor, FallbackBase base) const {
  if (cps.empty()) return nullptr;
  auto coversAll = [&](const FaceRecord& f) {
    for (uint32_t cp : cps)
      if (!covers(f, cp)) return false;
    return true;
  };
  const FaceRecord* single = fallbackFor(cps[0], script, desc, renderableOnly, avoidColor, base);
  if (single && coversAll(*single)) return single;
  std::string key = "cluster";
  for (uint32_t cp : cps) key += "," + std::to_string(cp);
  key += "|" + desc.locale.toUtf8() + "|" + std::to_string(desc.weight) + (desc.style == FontStyle::Normal ? "n" : "i") + (renderableOnly ? "r" : "a") + (avoidColor ? "t" : "") + std::to_string(static_cast<int>(base));
  auto cached = fallbackCache_.find(key);
  if (cached != fallbackCache_.end()) return cached->second;
  const FaceRecord* result = nullptr;
  // A cluster no single measured entry covers: Helvetica, then user-installed fonts (see fallbackFor).
  auto tryFace = [&](const FaceRecord& f) {
    return !f.isHidden && !(avoidColor && f.isColor) && (!renderableOnly || isLoadable(f)) && coversAll(f);
  };
  std::vector<const FaceRecord*> helvetica = facesForFamily(String("Helvetica"), desc);
  if (const FaceRecord* h = matchStyle(helvetica, desc))
    if (tryFace(*h)) result = h;
  for (const FaceRecord& f : faces_) {
    if (result) break;
    if (f.inAppKitTable || !tryFace(f)) continue;
    result = &f;
  }
  const_cast<FontDatabase*>(this)->fallbackCache_[key] = result;
  return result;
}

RefPtr<FontData> FontDatabase::load(const FaceRecord& rec, const std::vector<std::pair<uint32_t, float>>& variations) const {
  std::string key = rec.path + "#" + std::to_string(rec.faceIndex);
  std::vector<std::pair<uint32_t, float>> coords = rec.instanceCoordinates;
  for (const auto& [tag, v] : variations) {
    auto it = std::find_if(coords.begin(), coords.end(), [&](const auto& c) { return c.first == tag; });
    if (it != coords.end()) it->second = v;
    else coords.emplace_back(tag, v);
  }
  for (auto& [tag, v] : coords) key += ";" + std::to_string(tag) + "=" + std::to_string(v);
  auto it = loaded_.find(key);
  if (it != loaded_.end()) return it->second;
  RefPtr<FontData> data = FontData::loadFromFile(rec.path, rec.faceIndex);
  if (data && !coords.empty() && !data->variationAxes().empty()) {
    if (RefPtr<FontData> inst = data->instance(coords)) data = inst;
  }
  // Bound the cache: probing fallback candidates loads many large files. Entries nobody else references are dropped
  // oldest-name-first once the map grows past 48 (FontCache keeps the ones in use alive).
  if (loaded_.size() >= 48)
    for (auto victim = loaded_.begin(); victim != loaded_.end() && loaded_.size() > 32;)
      victim = (!victim->second || victim->second->refCount() == 1) ? loaded_.erase(victim) : std::next(victim);
  loaded_[key] = data;
  return data;
}

}  // namespace web::fonts
