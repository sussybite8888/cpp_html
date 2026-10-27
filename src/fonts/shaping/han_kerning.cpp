// Owner: shaping-ot. Blink's HanKerning (han_kerning.cc): `text-spacing-trim: normal` (CSS Text 4 §4.2, the
// trim-adjacent part, which Chrome applies by default) sets fullwidth punctuation half-width with the font's
// `halt` (`vhal` vertically) feature on single characters:
//   * an opening bracket after an opening bracket, a middle dot, a closing bracket or an ideographic comma/stop;
//   * a closing bracket or comma/stop before a closing bracket, a middle dot or a comma/stop.
// Character classes follow CSS Text 4 §4.1 "Text Spacing Character Classes": East Asian Width F/W with Line_Break
// OP (opening) or CL/CP (closing); the comma, full stop, colon and semicolon are classified from their glyph
// bounds, as Blink does, because Japanese fonts put them at the start of the em and Chinese ones centre them.
// Fonts with `chws` trim adjacent pairs themselves: Blink only enables the feature then.
#include <algorithm>
#include <map>
#include <mutex>

#include "base/utf.h"
#include "fonts/shaping/ot_shape.h"
#include "unicode/properties.h"

namespace web::fonts::ot {

namespace {

enum class CharType : uint8_t { Other, Open, Close, Middle, Dot };

struct HanFontData {
  bool hasAlternateSpacing = false, hasContextualSpacing = false;
  CharType dot = CharType::Other, colon = CharType::Other, semicolon = CharType::Other;
  bool quotesFullwidth = false;
};

// CharTypeFromBounds: ink within the first half em is "closing"; narrow ink centred in the em is "middle".
CharType typeFromBounds(const FontData& d, uint32_t cp, bool vertical) {
  GlyphId g = d.glyphForCodePoint(cp);
  if (!g) return CharType::Other;
  float em = static_cast<float>(d.unitsPerEm()), half = em / 2;
  gfx::Rect r = d.glyphBounds(g);  // font units, y up
  float start, end;
  if (!vertical) {
    start = r.x;
    end = r.x + r.width;
  } else {  // distances below the vertical origin
    float origin = static_cast<float>(d.verticalOriginY(g));
    start = origin - (r.y + r.height);
    end = origin - r.y;
  }
  if (end <= half) return CharType::Close;
  if (end - start <= half && start >= half / 2) return CharType::Middle;
  return CharType::Other;
}

const HanFontData& fontData(const Face& face, bool vertical) {
  static std::mutex mutex;
  static std::map<std::pair<uint64_t, bool>, HanFontData> cache;  // keyed by the face's stable identity
  std::lock_guard<std::mutex> lock(mutex);
  auto key = std::make_pair(face.data().uniqueId(), vertical);
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  if (cache.size() > 64) cache.clear();
  HanFontData h;
  unsigned index;
  auto has = [&](uint32_t tag) { return face.gsub.findFeatureAnywhere(tag, index) || face.gpos.findFeatureAnywhere(tag, index); };
  h.hasAlternateSpacing = has(vertical ? tagOf("vhal") : tagOf("halt"));
  if (h.hasAlternateSpacing) {
    const FontData& d = face.data();
    h.hasContextualSpacing = has(vertical ? tagOf("vchw") : tagOf("chws"));
    CharType comma = typeFromBounds(d, 0x3001, vertical), stop = typeFromBounds(d, 0x3002, vertical);
    h.dot = comma == stop ? (comma == CharType::Close ? CharType::Dot : comma) : CharType::Other;
    h.colon = typeFromBounds(d, 0xFF1A, vertical);
    h.semicolon = typeFromBounds(d, 0xFF1B, vertical);
    GlyphId quote = d.glyphForCodePoint(0x201C);
    h.quotesFullwidth = quote && d.advance(quote) == d.unitsPerEm();
  }
  return cache[key] = h;
}

CharType charType(uint32_t c, const HanFontData& f) {
  switch (c) {
    case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E: return f.dot;
    case 0xFF1A: return f.colon;
    case 0xFF1B: return f.semicolon;
    case 0x00B7: case 0x30FB: return CharType::Middle;
    case 0x2018: case 0x201C: return f.quotesFullwidth ? CharType::Open : CharType::Other;
    case 0x2019: case 0x201D: return f.quotesFullwidth ? CharType::Close : CharType::Other;
    default: break;
  }
  if (!unicode::isWide(c)) return CharType::Other;
  auto lb = unicode::lineBreakClass(c);
  if (lb == unicode::LineBreakClass::OP) return CharType::Open;
  if (lb == unicode::LineBreakClass::CL || lb == unicode::LineBreakClass::CP) return CharType::Close;
  return CharType::Other;
}

bool shouldKern(CharType type, CharType last) {
  return type == CharType::Open &&
         (last == CharType::Open || last == CharType::Middle || last == CharType::Close || last == CharType::Dot);
}

bool shouldKernLast(CharType type, CharType last) {
  return (last == CharType::Close || last == CharType::Dot) &&
         (type == CharType::Close || type == CharType::Middle || type == CharType::Dot);
}

}  // namespace

std::vector<RangeFeature> hanKerningFeatures(const Font& font, StringView text, size_t start, size_t end, bool vertical) {
  std::vector<RangeFeature> out;
  if (start >= end || end > text.size()) return out;
  // Fast exit: only CJK punctuation takes part.
  bool any = false;
  for (size_t i = start; i < end && !any; ++i) any = text[i] >= 0x2018;
  if (!any) return out;
  std::shared_ptr<const Face> face = faceFor(font);
  const HanFontData& f = fontData(*face, vertical);
  if (!f.hasAlternateSpacing) return out;
  uint32_t tag = vertical ? tagOf("vhal") : tagOf("halt");
  auto typeAt = [&](size_t i) {
    size_t j = i;
    return charType(decodeUtf16(text, j), f);
  };
  std::vector<uint32_t> indices;
  CharType last;
  if (start) {
    size_t p = start;
    decodeUtf16Backward(text, p);
    last = typeAt(p);
    CharType type = typeAt(start);
    if (shouldKern(type, last)) indices.push_back(static_cast<uint32_t>(start));
    last = type;
  } else {
    last = typeAt(start);
  }
  if (f.hasContextualSpacing) {
    // The font's `chws` handles the pairs inside the run.
    out.push_back({vertical ? tagOf("vchw") : tagOf("chws"), 1, static_cast<uint32_t>(start), static_cast<uint32_t>(end)});
  } else {
    size_t prev = start;
    for (size_t i = start; i < end;) {
      size_t at = i;
      uint32_t c = decodeUtf16(text, i);
      if (at == start) continue;
      CharType type = charType(c, f);
      if (shouldKernLast(type, last)) indices.push_back(static_cast<uint32_t>(prev));
      else if (shouldKern(type, last)) indices.push_back(static_cast<uint32_t>(at));
      last = type;
      prev = at;
    }
    if (end < text.size() && shouldKernLast(typeAt(end), last)) indices.push_back(static_cast<uint32_t>(prev));
  }
  for (uint32_t i : indices) {
    size_t j = i;
    decodeUtf16(text, j);
    out.push_back({tag, 1, i, static_cast<uint32_t>(j)});
  }
  return out;
}

}  // namespace web::fonts::ot
