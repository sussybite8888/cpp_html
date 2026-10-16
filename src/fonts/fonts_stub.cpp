// Fonts skeleton. FontData loads TrueType glyf fonts (and the first face of a
// TTC) with cmap 4/12, hmtx and simple/composite glyph outlines so that text
// can be measured and painted today; CFF, variable, color, WOFF/WOFF2 and
// shaping belong to the fonts work packages. The database scans the macOS
// directories and matches Chrome's generic-family defaults.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "base/file.h"
#include "base/log.h"
#include "base/string_utils.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/font_database.h"
#include "fonts/shaper.h"
#include "gfx/canvas_ext.h"
#include "unicode/properties.h"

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
    font->impl_->numberOfHMetrics = ByteReader(hhea).u16beAt(34);
  }
  ByteSpan os2 = font->table(makeTag('O', 'S', '/', '2'));
  if (os2.size() >= 78) {
    ByteReader o(os2);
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

// --- Font -------------------------------------------------------------------------

Font::Font(RefPtr<FontData> data, float size, bool syntheticBold, bool syntheticItalic, float obliqueSkew)
    : data_(std::move(data)), size_(size), syntheticBold_(syntheticBold), syntheticItalic_(syntheticItalic), obliqueSkew_(obliqueSkew) {
  const FontMetrics& m = data_->metrics();
  scale_ = size_ / static_cast<float>(m.unitsPerEm);
  // Blink (SimpleFontData::PlatformInit on Mac): ascent and descent are
  // rounded; line gap is rounded; lineSpacing is their sum.
  metrics_.ascent = std::round(m.ascent * scale_);
  metrics_.descent = std::round(m.descent * scale_);
  metrics_.lineGap = std::round(m.lineGap * scale_);
  metrics_.lineSpacing = metrics_.ascent + metrics_.descent + metrics_.lineGap;
  metrics_.xHeight = m.xHeight ? m.xHeight * scale_ : glyphBoundsPx(data_->glyphForCodePoint('x')).height;
  metrics_.capHeight = m.capHeight ? m.capHeight * scale_ : glyphBoundsPx(data_->glyphForCodePoint('H')).height;
  GlyphId zero = data_->glyphForCodePoint('0');
  metrics_.hasZeroGlyph = zero != kMissingGlyph;
  metrics_.zeroAdvance = zero != kMissingGlyph ? advance(zero) : size_ * 0.5f;
  GlyphId space = data_->glyphForCodePoint(' ');
  metrics_.spaceAdvance = space != kMissingGlyph ? advance(space) : size_ * 0.25f;
  GlyphId water = data_->glyphForCodePoint(0x6C34);
  metrics_.ideographicAdvance = water != kMissingGlyph ? advance(water) : size_;
  metrics_.underlinePosition = m.underlinePosition * scale_;
  metrics_.underlineThickness = m.underlineThickness ? m.underlineThickness * scale_ : std::max(1.f, size_ / 14);
  metrics_.strikeoutPosition = m.strikeoutPosition * scale_;
  metrics_.strikeoutThickness = m.strikeoutThickness ? m.strikeoutThickness * scale_ : metrics_.underlineThickness;
  uniqueId_ = data_->uniqueId() ^ (static_cast<uint64_t>(size_ * 64) << 1) ^ (syntheticBold ? 1 : 0) ^ (syntheticItalic ? 2 : 0);
}

const gfx::Path& Font::glyphPath(GlyphId g) const {
  auto it = pathCache_.find(g);
  if (it != pathCache_.end()) return it->second;
  gfx::AffineTransform xf(scale_, 0, 0, -scale_, 0, 0);  // flip y
  if (syntheticItalic_) xf = xf * gfx::AffineTransform(1, 0, obliqueSkew_, 1, 0, 0);
  gfx::Path p = data_->outline(g).transformed(xf);
  return pathCache_.emplace(g, std::move(p)).first->second;
}

gfx::Rect Font::glyphBoundsPx(GlyphId g) const { return glyphPath(g).bounds(); }

// --- FontDatabase -------------------------------------------------------------------

FontDatabase& FontDatabase::instance() {
  static FontDatabase* db = new FontDatabase();
  return *db;
}

void FontDatabase::ensureScanned() {
  if (scanned_) return;
  scanned_ = true;
  for (const char* dir : {"/System/Library/Fonts", "/System/Library/Fonts/Supplemental", "/Library/Fonts"}) addDirectory(dir);
  std::string home = homeDirectory();
  if (!home.empty()) addDirectory(home + "/Library/Fonts");
}

void FontDatabase::addDirectory(const std::string& path) {
  for (const std::string& file : listDirectory(path)) {
    std::string ext = pathExtension(file);
    if (ext == "ttf" || ext == "otf" || ext == "ttc" || ext == "dfont") addFile(file);
  }
}

void FontDatabase::addFile(const std::string& path) {
  auto bytes = readFile(path);
  if (!bytes) return;
  auto buffer = SharedBuffer::create(std::move(*bytes));
  int faces = FontData::faceCount(buffer->span());
  for (int i = 0; i < faces; ++i) {
    RefPtr<FontData> data = FontData::loadFromMemory(buffer, i);
    if (!data) continue;  // CFF faces etc. until the fonts-cff package lands
    FaceRecord rec;
    rec.path = path;
    rec.faceIndex = i;
    rec.family = data->styleInfo().family;
    rec.fullName = data->styleInfo().fullName;
    rec.postScriptName = data->styleInfo().postScriptName;
    rec.weight = data->styleInfo().weight ? data->styleInfo().weight : 400;
    rec.width = data->styleInfo().width ? data->styleInfo().width : 5;
    rec.style = data->styleInfo().italic ? FontStyle::Italic : data->styleInfo().oblique ? FontStyle::Oblique : FontStyle::Normal;
    rec.isVariable = data->styleInfo().isVariable;
    rec.isColor = data->styleInfo().isColor;
    if (rec.family.isEmpty()) continue;
    byFamily_.emplace(rec.family.toLowerASCII(), faces_.size());
    faces_.push_back(std::move(rec));
  }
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
  if (g == "fangsong") return "STSong";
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

// --- FontList / FontCache ----------------------------------------------------------

namespace {
RefPtr<Font> makeFontFor(const FaceRecord& rec, const FontDescription& desc) {
  RefPtr<FontData> data = FontDatabase::instance().load(rec, desc.variations);
  if (!data) return nullptr;
  bool synthBold = desc.synthesizeBold && desc.weight >= 600 && rec.weight < 600;
  bool synthItalic = desc.synthesizeItalic && desc.style != FontStyle::Normal && rec.style == FontStyle::Normal;
  return FontCache::instance().font(data, desc.size, synthBold, synthItalic, std::tan(desc.obliqueAngle * 3.14159265f / 180));
}
}  // namespace

FontList::FontList(FontDescription description) : description_(std::move(description)) {
  FontDatabase& db = FontDatabase::instance();
  for (const String& family : description_.families) {
    auto faces = db.facesForFamily(family);
    const FaceRecord* rec = db.matchStyle(faces, description_);
    if (!rec) continue;
    if (RefPtr<Font> f = makeFontFor(*rec, description_)) fonts_.push_back(std::move(f));
  }
  if (fonts_.empty()) {
    for (const char* fallback : {"Times", "Helvetica", "Arial", "Geneva"}) {
      const FaceRecord* rec = db.matchStyle(db.facesForFamily(String(fallback)), description_);
      if (rec)
        if (RefPtr<Font> f = makeFontFor(*rec, description_)) {
          fonts_.push_back(std::move(f));
          break;
        }
    }
  }
  if (fonts_.empty()) {
    // No usable system font (e.g. sandboxed test): synthesize an empty face.
    LOG(Warning) << "no system fonts found; text will not render";
  }
}

const Font& FontList::primaryFont() const {
  static RefPtr<Font> empty;
  if (!fonts_.empty()) return *fonts_.front();
  CHECK_MSG(false, "FontList has no fonts");
  return *empty;
}

RefPtr<Font> FontList::fontForCodePoint(uint32_t cp, unicode::Script script) {
  for (auto& f : fonts_)
    if (f->data().hasGlyphFor(cp)) return f;
  auto it = fallbackCache_.find(cp);
  if (it != fallbackCache_.end()) return it->second;
  RefPtr<Font> result = fonts_.empty() ? nullptr : fonts_.front();
  if (const FaceRecord* rec = FontDatabase::instance().fallbackFor(cp, script, description_))
    if (RefPtr<Font> f = makeFontFor(*rec, description_)) result = f;
  fallbackCache_[cp] = result;
  return result;
}

struct FontCache::Impl {
  std::map<std::string, RefPtr<Font>> fonts;
  std::map<std::string, RefPtr<FontList>> lists;
  uint32_t webFontGeneration = 0;
};

FontCache::FontCache() : impl_(std::make_unique<Impl>()) {}

FontCache& FontCache::instance() {
  static FontCache* cache = new FontCache();
  return *cache;
}

RefPtr<Font> FontCache::font(RefPtr<FontData> data, float size, bool bold, bool italic, float skew) {
  std::string key = std::to_string(data->uniqueId()) + "/" + std::to_string(size) + (bold ? "b" : "") + (italic ? "i" : "");
  auto it = impl_->fonts.find(key);
  if (it != impl_->fonts.end()) return it->second;
  auto f = makeRef<Font>(std::move(data), size, bold, italic, skew);
  impl_->fonts[key] = f;
  return f;
}

RefPtr<FontList> FontCache::fontList(const FontDescription& desc, WebFontProvider*) {
  std::string key;
  for (const String& f : desc.families) key += f.toUtf8() + ",";
  key += "|" + std::to_string(desc.size) + "|" + std::to_string(desc.weight) + "|" + std::to_string(static_cast<int>(desc.style)) + "|" +
         std::to_string(desc.width) + "|" + std::to_string(impl_->webFontGeneration);
  auto it = impl_->lists.find(key);
  if (it != impl_->lists.end()) return it->second;
  auto list = makeRef<FontList>(desc);
  impl_->lists[key] = list;
  return list;
}

void FontCache::setWebFontGeneration(uint32_t generation) { impl_->webFontGeneration = generation; }
void FontCache::clear() {
  impl_->fonts.clear();
  impl_->lists.clear();
}

// --- Shaper (skeleton: cmap + advances, no GSUB/GPOS) -------------------------------

float ShapeResult::positionForOffset(size_t offset) const {
  float x = 0;
  for (const ShapedGlyph& g : glyphs) {
    if (direction == TextDirection::Ltr ? g.cluster >= offset : g.cluster < offset) break;
    x += g.advance;
  }
  return x;
}

size_t ShapeResult::offsetForPosition(float x) const {
  float acc = 0;
  for (const ShapedGlyph& g : glyphs) {
    if (x < acc + g.advance / 2) return g.cluster;
    acc += g.advance;
  }
  return textEnd;
}

std::vector<size_t> ShapeResult::safeBreakOffsets() const {
  std::vector<size_t> out;
  for (const ShapedGlyph& g : glyphs)
    if (g.safeToBreakBefore) out.push_back(g.cluster);
  return out;
}

ShapeResult shape(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options) {
  ShapeResult result;
  result.font = RefPtr<Font>(const_cast<Font*>(&font));
  result.textStart = start;
  result.textEnd = end;
  result.direction = options.direction;
  for (size_t i = start; i < end;) {
    size_t cluster = i;
    uint32_t cp = decodeUtf16(text, i);
    if (cp == '\t') cp = ' ';
    if (unicode::isDefaultIgnorable(cp) && cp != 0x00AD) continue;
    GlyphId g = font.data().glyphForCodePoint(cp);
    float adv = font.advance(g);
    if (font.syntheticBold()) adv += 1;
    result.glyphs.push_back({g, adv, gfx::Point(), static_cast<uint32_t>(cluster), true});
    result.width += adv;
  }
  if (options.direction == TextDirection::Rtl) std::reverse(result.glyphs.begin(), result.glyphs.end());
  return result;
}

std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& levels, FontList& fonts) {
  std::vector<Run> runs;
  size_t i = 0;
  while (i < text.size()) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    unicode::Script script = unicode::script(cp);
    if (script == unicode::Script::Common || script == unicode::Script::Inherited) script = unicode::Script::Latin;
    RefPtr<Font> font = fonts.fontForCodePoint(cp, script);
    uint8_t level = start < levels.size() ? levels[start] : 0;
    while (i < text.size()) {
      size_t j = i;
      uint32_t next = decodeUtf16(text, j);
      unicode::Script ns = unicode::script(next);
      bool sameScript = ns == script || ns == unicode::Script::Common || ns == unicode::Script::Inherited;
      uint8_t nl = i < levels.size() ? levels[i] : 0;
      RefPtr<Font> nf = sameScript ? fonts.fontForCodePoint(next, script) : nullptr;
      if (!sameScript || nl != level || nf != font) break;
      i = j;
    }
    runs.push_back({start, i, script, (level & 1) ? TextDirection::Rtl : TextDirection::Ltr, font});
  }
  return runs;
}

}  // namespace web::fonts
