// Owner: fonts-outlines. FontData: sfnt tables, cmap, hmtx and TrueType glyf outlines.
// Split out of fonts_stub.cpp by w0-lower-modules (moved verbatim).
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include "base/file.h"
#include "base/log.h"
#include "fonts/font_data.h"
#include "gfx/canvas_ext.h"

namespace web::fonts {

// --- FontData ---------------------------------------------------------------------

struct FontData::Impl {
  std::map<uint32_t, std::pair<uint32_t, uint32_t>> tables;  // tag -> (offset, length)
  uint32_t cmapSubtable = 0;
  uint16_t cmapFormat = 0;
  int16_t indexToLocFormat = 0;
  uint16_t numberOfHMetrics = 0;
  mutable std::unordered_map<GlyphId, gfx::Path> outlines;
  mutable std::unordered_map<uint32_t, GlyphId> cmapCache;
};

FontData::~FontData() = default;

bool FontData::sniff(ByteSpan b) {
  if (b.size() < 4) return false;
  uint32_t tag = ByteReader(b).u32be();
  return tag == 0x00010000 || tag == makeTag('t', 'r', 'u', 'e') || tag == makeTag('O', 'T', 'T', 'O') ||
         tag == makeTag('t', 't', 'c', 'f') || tag == makeTag('w', 'O', 'F', 'F') || tag == makeTag('w', 'O', 'F', '2');
}

int FontData::faceCount(ByteSpan b) {
  if (!sniff(b)) return 0;
  ByteReader r(b);
  if (r.u32be() == makeTag('t', 't', 'c', 'f')) {
    r.u32be();
    return static_cast<int>(r.u32be());
  }
  return 1;
}

namespace {
String readNameRecord(ByteReader& r, ByteSpan nameTable, uint16_t wantedId) {
  // Prefer platform 0/3 Unicode (UTF-16BE), fall back to Macintosh Roman.
  ByteReader n(nameTable);
  n.u16be();
  uint16_t count = n.u16be();
  uint16_t stringOffset = n.u16be();
  String mac;
  for (uint16_t i = 0; i < count && !n.failed(); ++i) {
    uint16_t platform = n.u16be(), encoding = n.u16be(), language = n.u16be(), nameId = n.u16be();
    uint16_t length = n.u16be(), offset = n.u16be();
    if (nameId != wantedId) continue;
    size_t at = static_cast<size_t>(stringOffset) + offset;
    if (at + length > nameTable.size()) continue;
    ByteSpan s = nameTable.subspan(at, length);
    if (platform == 0 || (platform == 3 && (encoding == 1 || encoding == 10))) {
      if (platform == 3 && language != 0x409 && language != 0) continue;
      std::u16string u;
      for (size_t k = 0; k + 1 < s.size(); k += 2) u.push_back(static_cast<char16_t>((s[k] << 8) | s[k + 1]));
      return String(StringView(u));
    }
    if (platform == 1 && encoding == 0 && mac.isNull()) mac = String::fromLatin1(asStringView(s));
  }
  (void)r;
  return mac;
}
}  // namespace

RefPtr<FontData> FontData::loadFromMemory(RefPtr<SharedBuffer> bytes, int faceIndex) {
  if (!bytes || !sniff(bytes->span())) return nullptr;
  ByteSpan data = bytes->span();
  ByteReader r(data);
  uint32_t tag = r.u32be();
  if (tag == makeTag('w', 'O', 'F', 'F') || tag == makeTag('w', 'O', 'F', '2')) return nullptr;  // fonts-webfonts package
  size_t base = 0;
  if (tag == makeTag('t', 't', 'c', 'f')) {
    r.u32be();
    uint32_t numFonts = r.u32be();
    if (faceIndex < 0 || static_cast<uint32_t>(faceIndex) >= numFonts) return nullptr;
    r.skip(static_cast<size_t>(faceIndex) * 4);
    base = r.u32be();
    r.seek(base);
    tag = r.u32be();
  }
  if (tag == makeTag('O', 'T', 'T', 'O')) return nullptr;  // CFF: fonts-cff package
  if (tag != 0x00010000 && tag != makeTag('t', 'r', 'u', 'e')) return nullptr;
  auto font = adoptRef(new FontData());
  font->impl_ = std::make_unique<Impl>();
  font->bytes_ = bytes;
  font->faceIndex_ = faceIndex;
  uint16_t numTables = r.u16be();
  r.skip(6);
  for (uint16_t i = 0; i < numTables; ++i) {
    uint32_t t = r.u32be();
    r.u32be();
    uint32_t off = r.u32be(), len = r.u32be();
    if (r.failed()) return nullptr;
    if (off <= data.size()) font->impl_->tables[t] = {off, std::min<uint32_t>(len, static_cast<uint32_t>(data.size() - off))};
  }
  ByteSpan head = font->table(makeTag('h', 'e', 'a', 'd'));
  ByteSpan maxp = font->table(makeTag('m', 'a', 'x', 'p'));
  ByteSpan hhea = font->table(makeTag('h', 'h', 'e', 'a'));
  if (head.size() < 54 || maxp.size() < 6 || !font->hasTable(makeTag('g', 'l', 'y', 'f')) || !font->hasTable(makeTag('l', 'o', 'c', 'a')))
    return nullptr;
  ByteReader hr(head);
  hr.skip(18);
  font->metrics_.unitsPerEm = hr.u16be();
  if (!font->metrics_.unitsPerEm) font->metrics_.unitsPerEm = 1000;
  font->impl_->indexToLocFormat = ByteReader(head).i16beAt(50);
  font->glyphCount_ = ByteReader(maxp).u16beAt(4);
  if (hhea.size() >= 36) {
    ByteReader h(hhea);
    h.skip(4);
    font->metrics_.ascent = h.i16be();
    font->metrics_.descent = -h.i16be();
    font->metrics_.lineGap = h.i16be();
    font->metrics_.maxCharWidth = h.u16be();  // hhea advanceWidthMax
    font->impl_->numberOfHMetrics = ByteReader(hhea).u16beAt(34);
  }
  ByteSpan os2 = font->table(makeTag('O', 'S', '/', '2'));
  if (os2.size() >= 78) {
    ByteReader o(os2);
    font->metrics_.avgCharWidth = ByteReader(os2).i16beAt(2);  // OS/2 xAvgCharWidth
    o.skip(4);
    font->style_.weight = o.u16be();
    font->style_.width = o.u16be();
    uint16_t fsSelection = ByteReader(os2).u16beAt(62);
    font->style_.italic = (fsSelection & 1) != 0;
    font->style_.oblique = (fsSelection & 0x200) != 0;
    font->metrics_.strikeoutThickness = ByteReader(os2).u16beAt(26);
    font->metrics_.strikeoutPosition = ByteReader(os2).u16beAt(28);
    if (os2.size() >= 90) {
      font->metrics_.xHeight = ByteReader(os2).u16beAt(86);
      font->metrics_.capHeight = ByteReader(os2).u16beAt(88);
    }
  }
  ByteSpan post = font->table(makeTag('p', 'o', 's', 't'));
  if (post.size() >= 32) {
    ByteReader p(post);
    p.skip(4);
    font->style_.slantDegrees = static_cast<float>(p.fixed16_16());
    font->metrics_.underlinePosition = p.i16be();
    font->metrics_.underlineThickness = p.i16be();
    font->style_.isMonospace = p.u32be() != 0;
  }
  ByteSpan name = font->table(makeTag('n', 'a', 'm', 'e'));
  if (name.size() >= 6) {
    ByteReader nr(name);
    font->style_.family = readNameRecord(nr, name, 16);
    if (font->style_.family.isEmpty()) font->style_.family = readNameRecord(nr, name, 1);
    font->style_.subfamily = readNameRecord(nr, name, 17);
    if (font->style_.subfamily.isEmpty()) font->style_.subfamily = readNameRecord(nr, name, 2);
    font->style_.fullName = readNameRecord(nr, name, 4);
    font->style_.postScriptName = readNameRecord(nr, name, 6);
  }
  font->style_.isVariable = font->hasTable(makeTag('f', 'v', 'a', 'r'));
  font->style_.isColor = font->hasTable(makeTag('s', 'b', 'i', 'x')) || font->hasTable(makeTag('C', 'O', 'L', 'R'));
  // cmap: prefer (3,10)/(0,4) format 12, then (3,1)/(0,3) format 4.
  ByteSpan cmap = font->table(makeTag('c', 'm', 'a', 'p'));
  if (cmap.size() >= 4) {
    ByteReader c(cmap);
    c.u16be();
    uint16_t n = c.u16be();
    int bestScore = -1;
    for (uint16_t i = 0; i < n && !c.failed(); ++i) {
      uint16_t platform = c.u16be(), encoding = c.u16be();
      uint32_t offset = c.u32be();
      if (offset >= cmap.size()) continue;
      uint16_t format = ByteReader(cmap).u16beAt(offset);
      int score = -1;
      if (platform == 3 && encoding == 10 && format == 12) score = 4;
      else if (platform == 0 && (encoding == 4 || encoding == 6) && format == 12) score = 3;
      else if (platform == 3 && encoding == 1 && format == 4) score = 2;
      else if (platform == 0 && format == 4) score = 1;
      if (score > bestScore) {
        bestScore = score;
        font->impl_->cmapSubtable = offset;
        font->impl_->cmapFormat = format;
      }
    }
  }
  font->uniqueId_ = std::hash<std::string>()(std::string(asStringView(data.subspan(0, std::min<size_t>(data.size(), 4096))))) ^
                    (static_cast<uint64_t>(data.size()) << 20) ^ static_cast<uint64_t>(faceIndex);
  return font;
}

RefPtr<FontData> FontData::loadFromFile(const std::string& path, int faceIndex) {
  auto bytes = readFile(path);
  if (!bytes) return nullptr;
  auto font = loadFromMemory(SharedBuffer::create(std::move(*bytes)), faceIndex);
  if (font) font->path_ = path;
  return font;
}

bool FontData::hasTable(uint32_t tag) const { return impl_ && impl_->tables.count(tag) > 0; }

ByteSpan FontData::table(uint32_t tag) const {
  if (!impl_) return {};
  auto it = impl_->tables.find(tag);
  if (it == impl_->tables.end()) return {};
  return bytes_->span().subspan(it->second.first, it->second.second);
}

GlyphId FontData::glyphForCodePoint(uint32_t cp) const {
  if (!impl_ || !impl_->cmapSubtable) return kMissingGlyph;
  auto cached = impl_->cmapCache.find(cp);
  if (cached != impl_->cmapCache.end()) return cached->second;
  ByteSpan cmap = table(makeTag('c', 'm', 'a', 'p'));
  ByteReader r(cmap, impl_->cmapSubtable);
  GlyphId result = kMissingGlyph;
  if (impl_->cmapFormat == 4 && cp <= 0xFFFF) {
    r.skip(6);
    uint16_t segX2 = r.u16be();
    r.skip(6);
    size_t ends = r.position();
    size_t starts = ends + segX2 + 2;
    size_t deltas = starts + segX2;
    size_t rangeOffsets = deltas + segX2;
    for (uint16_t s = 0; s < segX2 / 2; ++s) {
      uint16_t end = r.u16beAt(ends + s * 2);
      if (cp > end) continue;
      uint16_t start = r.u16beAt(starts + s * 2);
      if (cp < start) break;
      uint16_t delta = r.u16beAt(deltas + s * 2);
      uint16_t rangeOffset = r.u16beAt(rangeOffsets + s * 2);
      if (rangeOffset == 0) {
        result = static_cast<GlyphId>((cp + delta) & 0xFFFF);
      } else {
        size_t addr = rangeOffsets + s * 2 + rangeOffset + (cp - start) * 2;
        uint16_t g = r.u16beAt(addr);
        result = g ? static_cast<GlyphId>((g + delta) & 0xFFFF) : 0;
      }
      break;
    }
  } else if (impl_->cmapFormat == 12) {
    r.skip(12);
    uint32_t nGroups = r.u32be();
    size_t groups = r.position();
    uint32_t lo = 0, hi = nGroups;
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2;
      size_t at = groups + static_cast<size_t>(mid) * 12;
      uint32_t start = r.u32beAt(at), end = r.u32beAt(at + 4), startGlyph = r.u32beAt(at + 8);
      if (cp < start) hi = mid;
      else if (cp > end) lo = mid + 1;
      else {
        result = static_cast<GlyphId>(startGlyph + (cp - start));
        break;
      }
    }
  }
  impl_->cmapCache[cp] = result;
  return result;
}

GlyphId FontData::glyphForCodePointWithVariation(uint32_t cp, uint32_t) const { return glyphForCodePoint(cp); }

int FontData::advance(GlyphId g) const {
  ByteSpan hmtx = table(makeTag('h', 'm', 't', 'x'));
  if (!impl_ || hmtx.empty() || !impl_->numberOfHMetrics) return metrics_.unitsPerEm / 2;
  uint16_t index = std::min<uint16_t>(g, impl_->numberOfHMetrics - 1);
  return ByteReader(hmtx).u16beAt(static_cast<size_t>(index) * 4);
}

int FontData::verticalAdvance(GlyphId) const { return metrics_.ascent + metrics_.descent; }

namespace {
struct GlyphBuilder {
  const FontData& font;
  const ByteReader glyf;
  const ByteReader loca;
  int16_t locFormat;
  int glyphCount;

  bool glyphRange(GlyphId g, uint32_t& off, uint32_t& len) const {
    if (g >= glyphCount) return false;
    if (locFormat == 0) {
      off = static_cast<uint32_t>(loca.u16beAt(g * 2)) * 2;
      len = static_cast<uint32_t>(loca.u16beAt(g * 2 + 2)) * 2 - off;
    } else {
      off = loca.u32beAt(g * 4);
      len = loca.u32beAt(g * 4 + 4) - off;
    }
    return off + len <= glyf.data().size() && len >= 10;
  }

  void build(GlyphId g, gfx::Path& out, const gfx::AffineTransform& xf, int depth) const {
    uint32_t off, len;
    if (depth > 8 || !glyphRange(g, off, len)) return;
    ByteReader r(glyf.data(), off);
    int16_t contours = r.i16be();
    r.skip(8);
    if (contours >= 0) buildSimple(r, contours, out, xf);
    else buildComposite(r, out, xf, depth);
  }

  void buildSimple(ByteReader& r, int contours, gfx::Path& out, const gfx::AffineTransform& xf) const {
    std::vector<uint16_t> ends(contours);
    for (int i = 0; i < contours; ++i) ends[i] = r.u16be();
    int points = contours ? ends.back() + 1 : 0;
    if (points <= 0 || points > 10000) return;
    uint16_t insLen = r.u16be();
    r.skip(insLen);
    std::vector<uint8_t> flags(points);
    for (int i = 0; i < points;) {
      uint8_t f = r.u8();
      flags[i++] = f;
      if (f & 8) {
        int rep = r.u8();
        while (rep-- > 0 && i < points) flags[i++] = f;
      }
    }
    std::vector<int> xs(points), ys(points);
    int v = 0;
    for (int i = 0; i < points; ++i) {
      uint8_t f = flags[i];
      if (f & 2) {
        int d = r.u8();
        v += (f & 16) ? d : -d;
      } else if (!(f & 16)) {
        v += r.i16be();
      }
      xs[i] = v;
    }
    v = 0;
    for (int i = 0; i < points; ++i) {
      uint8_t f = flags[i];
      if (f & 4) {
        int d = r.u8();
        v += (f & 32) ? d : -d;
      } else if (!(f & 32)) {
        v += r.i16be();
      }
      ys[i] = v;
    }
    if (r.failed()) return;
    int start = 0;
    for (int c = 0; c < contours; ++c) {
      int end = ends[c];
      if (end < start) break;
      int n = end - start + 1;
      auto pt = [&](int i) { return xf.map(gfx::Point(static_cast<float>(xs[start + i % n]), static_cast<float>(ys[start + i % n]))); };
      auto onCurve = [&](int i) { return (flags[start + i % n] & 1) != 0; };
      // Find a starting on-curve point (or synthesize a midpoint).
      int firstOn = -1;
      for (int i = 0; i < n; ++i)
        if (onCurve(i)) {
          firstOn = i;
          break;
        }
      gfx::Point startPt;
      if (firstOn < 0) {
        gfx::Point a = pt(0), b = pt(1);
        startPt = gfx::Point((a.x + b.x) / 2, (a.y + b.y) / 2);
        firstOn = 0;
      } else {
        startPt = pt(firstOn);
      }
      out.moveTo(startPt);
      gfx::Point prevCtrl;
      bool haveCtrl = false;
      for (int k = 1; k <= n; ++k) {
        int i = firstOn + k;
        gfx::Point p = pt(i);
        bool on = onCurve(i);
        if (k == n && !(flags[start + firstOn % n] & 1)) {
          p = startPt;
          on = true;
        }
        if (on) {
          if (haveCtrl) out.quadTo(prevCtrl, p);
          else out.lineTo(p);
          haveCtrl = false;
        } else {
          if (haveCtrl) {
            gfx::Point mid((prevCtrl.x + p.x) / 2, (prevCtrl.y + p.y) / 2);
            out.quadTo(prevCtrl, mid);
          }
          prevCtrl = p;
          haveCtrl = true;
        }
      }
      if (haveCtrl) out.quadTo(prevCtrl, startPt);
      out.close();
      start = end + 1;
    }
  }

  void buildComposite(ByteReader& r, gfx::Path& out, const gfx::AffineTransform& xf, int depth) const {
    while (true) {
      uint16_t flags = r.u16be();
      GlyphId glyphIndex = r.u16be();
      if (r.failed()) return;
      float dx, dy;
      if (flags & 1) {
        dx = static_cast<float>(r.i16be());
        dy = static_cast<float>(r.i16be());
      } else {
        dx = static_cast<float>(static_cast<int8_t>(r.u8()));
        dy = static_cast<float>(static_cast<int8_t>(r.u8()));
      }
      double a = 1, b = 0, c = 0, d = 1;
      if (flags & 8) {
        a = d = r.f2dot14();
      } else if (flags & 0x40) {
        a = r.f2dot14();
        d = r.f2dot14();
      } else if (flags & 0x80) {
        a = r.f2dot14();
        b = r.f2dot14();
        c = r.f2dot14();
        d = r.f2dot14();
      }
      gfx::AffineTransform sub(a, b, c, d, dx, dy);
      build(glyphIndex, out, xf * sub, depth + 1);
      if (!(flags & 0x20)) break;
    }
  }
};
}  // namespace

const gfx::Path& FontData::outline(GlyphId g) const {
  static const gfx::Path empty;
  if (!impl_) return empty;
  auto it = impl_->outlines.find(g);
  if (it != impl_->outlines.end()) return it->second;
  gfx::Path path;
  ByteSpan glyf = table(makeTag('g', 'l', 'y', 'f')), loca = table(makeTag('l', 'o', 'c', 'a'));
  if (!glyf.empty() && !loca.empty()) {
    GlyphBuilder builder{*this, ByteReader(glyf), ByteReader(loca), impl_->indexToLocFormat, glyphCount_};
    builder.build(g, path, gfx::AffineTransform(), 0);
  }
  return impl_->outlines.emplace(g, std::move(path)).first->second;
}

gfx::Rect FontData::glyphBounds(GlyphId g) const { return outline(g).bounds(); }
bool FontData::hasColorGlyph(GlyphId) const { return false; }
RefPtr<gfx::Bitmap> FontData::colorBitmap(GlyphId, float, float*, gfx::Point*) const { return nullptr; }
std::vector<ColorGlyphLayer> FontData::colorLayers(GlyphId) const { return {}; }
gfx::Color FontData::paletteColor(int, int) const { return gfx::Color::black(); }
bool FontData::paintColorGlyph(GlyphId, gfx::ExtCanvas&, float, gfx::Color) const { return false; }
RefPtr<FontData> FontData::instance(const std::vector<std::pair<uint32_t, float>>&) const { return RefPtr<FontData>(const_cast<FontData*>(this)); }

}  // namespace web::fonts
