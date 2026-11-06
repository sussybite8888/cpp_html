#include "style/fonts/font_face_descriptors.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

#include "css/om/descriptors.h"
#include "css/parser/parser_context.h"
#include "css/parser/tokenizer.h"

namespace web::style {

namespace {

bool isSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool isHex(char16_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int hexValue(char16_t c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }

}  // namespace

// Splits at commas that are outside strings and parentheses (the normalized src and unicode-range lists).
std::vector<String> splitTopLevelList(const String& text) {
  std::vector<String> out;
  StringView v = text.view();
  size_t start = 0;
  int depth = 0;
  char16_t quote = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    char16_t c = v[i];
    if (quote) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++depth;
    else if (c == ')') depth = std::max(0, depth - 1);
    else if (c == ',' && depth == 0) {
      out.push_back(String(v.substr(start, i - start)).stripWhitespace());
      start = i + 1;
    }
  }
  out.push_back(String(v.substr(start)).stripWhitespace());
  return out;
}

namespace {

// Reads the argument of `name(` ... `)` starting at v[pos] == '(' and returns the raw argument text (quotes kept).
// `pos` ends after the closing parenthesis. False when unbalanced.
bool readCall(StringView v, size_t& pos, StringView& argument) {
  if (pos >= v.size() || v[pos] != '(') return false;
  size_t start = ++pos;
  char16_t quote = 0;
  for (; pos < v.size(); ++pos) {
    char16_t c = v[pos];
    if (quote) {
      if (c == '\\') ++pos;
      else if (c == quote) quote = 0;
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == ')') {
      argument = v.substr(start, pos - start);
      ++pos;
      return true;
    }
  }
  return false;
}

// A quoted or bare argument -> its text.
String argumentText(StringView arg) {
  String s = String(arg).stripWhitespace();
  if (s.length() >= 2 && (s[0] == '"' || s[0] == '\'') && s[s.length() - 1] == s[0]) return unescapeCSSString(s.view().substr(1, s.length() - 2));
  return s;
}

}  // namespace

String unescapeCSSString(StringView s) {
  StringBuilder b;
  for (size_t i = 0; i < s.size(); ++i) {
    char16_t c = s[i];
    if (c != '\\') {
      b.append(c);
      continue;
    }
    if (++i >= s.size()) break;
    if (s[i] == '\n') continue;  // escaped newline: a line continuation
    if (!isHex(s[i])) {
      b.append(s[i]);
      continue;
    }
    uint32_t cp = 0;
    int digits = 0;
    while (i < s.size() && digits < 6 && isHex(s[i])) {
      cp = cp * 16 + static_cast<uint32_t>(hexValue(s[i]));
      ++i;
      ++digits;
    }
    if (i < s.size() && isSpace(s[i])) {
      if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
    } else {
      --i;
    }
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    b.appendCodePoint(cp);
  }
  return b.releaseString();
}

String serializeFaceFamilyName(const String& name) {
  StringView v = name.view();
  auto nameStart = [](char16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; };
  auto nameChar = [&](char16_t c) { return nameStart(c) || (c >= '0' && c <= '9') || c == '-'; };
  bool ident = !v.empty();
  size_t i = 0;
  if (ident && v[0] == '-') {
    i = 1;
    ident = v.size() > 1 && (nameStart(v[1]) || v[1] == '-');
  } else if (ident) {
    ident = nameStart(v[0]);
  }
  for (; ident && i < v.size(); ++i) ident = nameChar(v[i]);
  if (ident) {
    static const char* const kReserved[] = {"serif", "sans-serif", "cursive", "fantasy", "monospace", "system-ui", "ui-serif",
                                            "ui-sans-serif", "ui-monospace", "ui-rounded", "emoji", "math", "fangsong", "inherit",
                                            "initial", "unset", "revert", "revert-layer", "default"};
    for (const char* k : kReserved)
      if (name.equalsIgnoringASCIICase(StringView(String(k).view()))) ident = false;
  }
  if (ident) return name;
  StringBuilder b;
  b.append(u'"');
  for (char16_t c : v) {
    if (c == '"' || c == '\\') b.append(u'\\');
    if (c == '\n') b.append(StringView(u"\\a "));
    else b.append(c);
  }
  b.append(u'"');
  return b.releaseString();
}

String familyNameFromDescriptor(const String& normalized) {
  String s = normalized.stripWhitespace();
  if (s.length() >= 2 && (s[0] == '"' || s[0] == '\'') && s[s.length() - 1] == s[0]) return unescapeCSSString(s.view().substr(1, s.length() - 2));
  return s;
}

// --- src -------------------------------------------------------------------------------------------------------

bool FontFaceSourceEntry::supported() const {
  if (kind == Kind::Local) return true;
  // Fonts 4 §4.3.1: format() names a container this engine decodes (sfnt, collections, WOFF, WOFF2, their variable
  // spellings); embedded-opentype and svg fonts are skipped without being fetched.
  if (!format.isEmpty()) {
    static const char* const kFormats[] = {"woff2", "woff", "truetype", "opentype", "collection", "woff2-variations",
                                           "woff-variations", "truetype-variations", "opentype-variations"};
    bool ok = false;
    for (const char* f : kFormats) ok |= format == f;
    if (!ok) return false;
  }
  // §4.3.2: every listed tech must be supported (color-svg and features-graphite are not in the grammar we accept).
  for (const String& t : techs) {
    static const char* const kTechs[] = {"features-opentype", "features-aat", "variations", "palettes",
                                         "color-colrv0",      "color-colrv1", "color-sbix", "color-cbdt"};
    bool ok = false;
    for (const char* f : kTechs) ok |= t == f;
    if (!ok) return false;
  }
  return true;
}

std::vector<FontFaceSourceEntry> parseSourceList(const String& normalized) {
  std::vector<FontFaceSourceEntry> out;
  for (const String& item : splitTopLevelList(normalized)) {
    if (item.isEmpty()) continue;
    StringView v = item.view();
    FontFaceSourceEntry entry;
    size_t pos = 0;
    while (pos < v.size() && isSpace(v[pos])) ++pos;
    auto word = [&](size_t from) {
      size_t e = from;
      while (e < v.size() && v[e] != '(' && !isSpace(v[e])) ++e;
      return e;
    };
    size_t e = word(pos);
    String head = String(v.substr(pos, e - pos)).toLowerASCII();
    pos = e;
    StringView arg;
    if (!readCall(v, pos, arg)) return {};
    if (head == "local") {
      entry.kind = FontFaceSourceEntry::Kind::Local;
      entry.value = argumentText(arg);
    } else if (head == "url") {
      entry.kind = FontFaceSourceEntry::Kind::Url;
      entry.value = argumentText(arg);
    } else {
      return {};
    }
    while (pos < v.size()) {
      while (pos < v.size() && isSpace(v[pos])) ++pos;
      if (pos >= v.size()) break;
      size_t we = word(pos);
      String fn = String(v.substr(pos, we - pos)).toLowerASCII();
      pos = we;
      if (!readCall(v, pos, arg)) return {};
      if (fn == "format") entry.format = argumentText(arg).toLowerASCII();
      else if (fn == "tech")
        for (const String& t : splitTopLevelList(String(arg))) entry.techs.push_back(argumentText(t.view()).toLowerASCII());
    }
    out.push_back(std::move(entry));
  }
  return out;
}

// --- unicode-range ---------------------------------------------------------------------------------------------

std::vector<UnicodeRange> parseUnicodeRanges(const String& normalized) {
  std::vector<UnicodeRange> out;
  for (const String& item : splitTopLevelList(normalized)) {
    StringView v = item.view();
    if (v.size() < 3 || (v[0] != 'U' && v[0] != 'u') || v[1] != '+') return {};
    size_t i = 2;
    auto readHex = [&](uint32_t& value) {
      size_t digits = 0;
      value = 0;
      while (i < v.size() && isHex(v[i]) && digits < 8) {
        value = value * 16 + static_cast<uint32_t>(hexValue(v[i]));
        ++i;
        ++digits;
      }
      return digits > 0;
    };
    UnicodeRange r;
    if (!readHex(r.first)) return {};
    r.last = r.first;
    if (i < v.size() && v[i] == '-') {
      ++i;
      if (!readHex(r.last)) return {};
    }
    if (i != v.size() || r.first > r.last || r.last > 0x10FFFF) return {};
    out.push_back(r);
  }
  return out;
}

bool rangesIntersect(const std::vector<UnicodeRange>& ranges, const std::vector<uint32_t>& codePoints) {
  for (uint32_t cp : codePoints)
    for (const UnicodeRange& r : ranges)
      if (r.contains(cp)) return true;
  return false;
}

bool rangesContainAny(const std::vector<UnicodeRange>& ranges, uint32_t first, uint32_t last) {
  for (const UnicodeRange& r : ranges)
    if (r.first <= last && r.last >= first) return true;
  return false;
}

FontDisplay parseFontDisplay(const String& normalized) {
  if (normalized == "block") return FontDisplay::Block;
  if (normalized == "swap") return FontDisplay::Swap;
  if (normalized == "fallback") return FontDisplay::Fallback;
  if (normalized == "optional") return FontDisplay::Optional;
  return FontDisplay::Auto;
}

// --- weight, width, style ---------------------------------------------------------------------------------------

namespace {

std::vector<String> words(const String& s) { return s.splitOnWhitespace(); }

std::optional<double> number(const String& s, size_t suffixLength = 0) {
  if (s.length() <= suffixLength) return std::nullopt;
  return s.substring(0, s.length() - suffixLength).toDouble();
}

}  // namespace

bool parseWeightRange(const String& normalized, float& min, float& max) {
  std::vector<String> w = words(normalized.toLowerASCII());
  if (w.empty() || w.size() > 2) return false;
  auto one = [](const String& s) -> std::optional<float> {
    if (s == "normal") return 400.f;
    if (s == "bold") return 700.f;
    // A resolved math function keeps its wrapper ("calc(300)": Chrome's serialization of `calc(100 + 200)`).
    StringView text = s.view();
    if (text.size() > 6 && s.startsWith(u"calc(") && s[s.length() - 1] == ')') text = text.substr(5, text.size() - 6);
    auto n = number(String(text));
    if (!n || *n < 1 || *n > 1000) return std::nullopt;
    return static_cast<float>(*n);
  };
  auto a = one(w[0]);
  if (!a) return false;
  auto b = w.size() == 2 ? one(w[1]) : a;
  if (!b) return false;
  min = std::min(*a, *b);
  max = std::max(*a, *b);
  return true;
}

bool parseWidthRange(const String& normalized, float& min, float& max) {
  static const std::map<std::string, float> kKeywords = {
      {"ultra-condensed", 50},  {"extra-condensed", 62.5f}, {"condensed", 75},       {"semi-condensed", 87.5f}, {"normal", 100},
      {"semi-expanded", 112.5f}, {"expanded", 125},          {"extra-expanded", 150}, {"ultra-expanded", 200}};
  std::vector<String> w = words(normalized.toLowerASCII());
  if (w.empty() || w.size() > 2) return false;
  auto one = [&](const String& s) -> std::optional<float> {
    auto it = kKeywords.find(s.toUtf8());
    if (it != kKeywords.end()) return it->second;
    if (!s.endsWith(u"%")) return std::nullopt;
    auto n = number(s, 1);
    if (!n || *n < 0) return std::nullopt;
    return static_cast<float>(*n);
  };
  auto a = one(w[0]);
  if (!a) return false;
  auto b = w.size() == 2 ? one(w[1]) : a;
  if (!b) return false;
  min = std::min(*a, *b);
  max = std::max(*a, *b);
  return true;
}

bool parseStyleCaps(const String& normalized, FontStyleCaps& out) {
  std::vector<String> w = words(normalized.toLowerASCII());
  if (w.empty() || w.size() > 3) return false;
  if (w[0] == "normal") {
    if (w.size() != 1) return false;
    out.kind = FontStyleCaps::Kind::Normal;
    return true;
  }
  if (w[0] == "italic") {
    if (w.size() != 1) return false;
    out.kind = FontStyleCaps::Kind::Italic;
    return true;
  }
  if (w[0] != "oblique") return false;
  out.kind = FontStyleCaps::Kind::Oblique;
  if (w.size() == 1) {
    out.obliqueMin = out.obliqueMax = 14;
    return true;
  }
  float angles[2];
  for (size_t i = 1; i < w.size(); ++i) {
    const String& s = w[i];
    double scale = 1;
    size_t unit = 0;
    if (s.endsWith(u"deg")) unit = 3;
    else if (s.endsWith(u"grad")) unit = 4, scale = 0.9;
    else if (s.endsWith(u"rad")) unit = 3, scale = 180.0 / M_PI;
    else if (s.endsWith(u"turn")) unit = 4, scale = 360.0;
    else return false;
    auto n = number(s, unit);
    if (!n) return false;
    angles[i - 1] = static_cast<float>(std::clamp(*n * scale, -90.0, 90.0));
  }
  if (w.size() == 2) angles[1] = angles[0];
  out.obliqueMin = std::min(angles[0], angles[1]);
  out.obliqueMax = std::max(angles[0], angles[1]);
  return true;
}

std::optional<float> parsePercentFraction(const String& normalized) {
  String s = normalized.stripWhitespace();
  if (!s.endsWith(u"%")) return std::nullopt;  // "normal" and anything else: no override
  auto n = number(s, 1);
  if (!n || *n < 0) return std::nullopt;
  return static_cast<float>(*n / 100.0);
}

// --- CSS Fonts 4 §5.2 -------------------------------------------------------------------------------------------

namespace {

using Rank = std::pair<int, float>;  // (group, distance): lexicographically smaller is a closer match
constexpr float kEps = 1e-4f;

bool sameRank(const Rank& a, const Rank& b) { return a.first == b.first && std::fabs(a.second - b.second) < kEps; }
bool better(const Rank& a, const Rank& b) { return a.first != b.first ? a.first < b.first : a.second < b.second - kEps; }

// Keeps the candidates whose rank equals the best rank.
template <class Fn>
void narrow(std::vector<size_t>& candidates, Fn rankOf) {
  if (candidates.size() < 2) return;
  Rank best = rankOf(candidates[0]);
  for (size_t i : candidates)
    if (better(rankOf(i), best)) best = rankOf(i);
  std::vector<size_t> kept;
  for (size_t i : candidates)
    if (sameRank(rankOf(i), best)) kept.push_back(i);
  candidates = std::move(kept);
}

// §5.2 step 4: "If the desired width is <= 100%, narrower widths are checked first (closest, descending), then wider
// widths (closest, ascending); for > 100% the other way round." A face with a width range matches at the point of
// its range that is closest in that order.
Rank widthRank(const FontStyleCaps& f, float desired) {
  if (desired >= f.widthMin && desired <= f.widthMax) return {0, 0};
  if (desired <= 100) return f.widthMax < desired ? Rank{0, desired - f.widthMax} : Rank{1, f.widthMin - desired};
  return f.widthMin > desired ? Rank{0, f.widthMin - desired} : Rank{1, desired - f.widthMax};
}

// §5.2 step 5 for font-style, including the oblique angle search order.
Rank styleRank(const FontStyleCaps& f, const FontStyleRequest& r) {
  using K = FontStyleCaps::Kind;
  static const K kNormalOrder[] = {K::Normal, K::Oblique, K::Italic};
  static const K kItalicOrder[] = {K::Italic, K::Oblique, K::Normal};
  static const K kObliqueOrder[] = {K::Oblique, K::Italic, K::Normal};
  const K* order = r.kind == K::Normal ? kNormalOrder : r.kind == K::Italic ? kItalicOrder : kObliqueOrder;
  int group = 0;
  while (order[group] != f.kind) ++group;
  float distance = 0;
  if (f.kind == K::Oblique && r.kind == K::Oblique) {
    // "If oblique <angle> is desired: angles >= 14 deg are tried from the desired one upwards then downwards; below
    // 14 deg from the desired one downwards then upwards."
    float a = r.oblique;
    if (a >= f.obliqueMin && a <= f.obliqueMax) distance = 0;
    else if (a >= 14) distance = f.obliqueMin > a ? f.obliqueMin - a : 1000 + (a - f.obliqueMax);
    else distance = f.obliqueMax < a ? a - f.obliqueMax : 1000 + (f.obliqueMin - a);
  }
  return {group, distance};
}

// §5.2 step 6: font-weight. 400 tries 500 first, 500 tries 400 first (both then lighter weights, then heavier).
Rank weightRank(const FontStyleCaps& f, float d) {
  if (d >= f.weightMin && d <= f.weightMax) return {0, 0};
  auto above = [&] { return Rank{0, f.weightMin - d}; };  // closest heavier first
  if (d >= 400 && d <= 500) {
    if (f.weightMin > d && f.weightMin <= 500) return above();
    if (f.weightMax < d) return {1, d - f.weightMax};  // lighter, closest first
    return {2, f.weightMin - 500};                      // heavier than 500
  }
  if (d < 400) return f.weightMax < d ? Rank{0, d - f.weightMax} : Rank{1, f.weightMin - d};
  return f.weightMin > d ? above() : Rank{1, d - f.weightMax};
}

}  // namespace

std::vector<size_t> matchFontStyle(const std::vector<FontStyleCaps>& faces, const FontStyleRequest& request) {
  std::vector<size_t> candidates(faces.size());
  for (size_t i = 0; i < faces.size(); ++i) candidates[i] = i;
  narrow(candidates, [&](size_t i) { return widthRank(faces[i], request.width); });
  narrow(candidates, [&](size_t i) { return styleRank(faces[i], request); });
  narrow(candidates, [&](size_t i) { return weightRank(faces[i], request.weight); });
  return candidates;
}

// --- parsing through the CSS parser -----------------------------------------------------------------------------

std::string_view descriptorNameFor(std::string_view idl) {
  if (idl == "family") return "font-family";
  if (idl == "style") return "font-style";
  if (idl == "weight") return "font-weight";
  if (idl == "stretch") return "font-stretch";
  if (idl == "unicodeRange") return "unicode-range";
  if (idl == "featureSettings") return "font-feature-settings";
  if (idl == "variationSettings") return "font-variation-settings";
  if (idl == "display") return "font-display";
  if (idl == "ascentOverride") return "ascent-override";
  if (idl == "descentOverride") return "descent-override";
  if (idl == "lineGapOverride") return "line-gap-override";
  if (idl == "sizeAdjust") return "size-adjust";
  if (idl == "src") return "src";
  return {};
}

std::optional<String> normalizeFaceDescriptor(std::string_view idlName, const String& text) {
  std::string_view name = descriptorNameFor(idlName);
  if (name.empty()) return std::nullopt;
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  if (!tokens) return std::nullopt;
  css::ParserContext ctx;
  auto result = css::normalizeDescriptor("font-face", String::fromLatin1(name).view(), tokens->range(), false, ctx);
  if (!result) return std::nullopt;
  return result->text;
}

}  // namespace web::style
