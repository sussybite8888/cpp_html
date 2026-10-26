// Owner: fonts-containers-color. CPAL palettes, COLR v0 layers and the COLR v1 paint graph.
#include "fonts/opentype/color.h"

#include <algorithm>
#include <cmath>

namespace web::fonts::opentype {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kMaxPaintDepth = 64;       // nested paints (cycles are rejected separately)
constexpr int kMaxPaintNodes = 20000;    // paints visited for one glyph; bounds DAGs that fan out exponentially
constexpr uint32_t kNoVariation = 0xFFFFFFFFu;
}  // namespace

// --- CPAL ----------------------------------------------------------------------------------------------------------

std::optional<Cpal> Cpal::parse(ByteSpan d) {
  ByteReader r(d);
  uint16_t version = r.u16be();
  Cpal c;
  c.data_ = d;
  c.numEntries_ = r.u16be();
  c.numPalettes_ = r.u16be();
  c.numRecords_ = r.u16be();
  c.recordsOffset_ = r.u32be();
  for (int i = 0; i < c.numPalettes_; ++i) c.firstIndex_.push_back(r.u16be());
  if (version >= 1) c.typesOffset_ = r.u32be();
  if (r.failed() || c.numPalettes_ == 0) return std::nullopt;
  if (static_cast<uint64_t>(c.recordsOffset_) + 4ull * c.numRecords_ > d.size()) return std::nullopt;
  return c;
}

std::optional<gfx::Color> Cpal::color(int palette, int index) const {
  if (palette < 0 || palette >= numPalettes_ || index < 0 || index >= numEntries_) return std::nullopt;
  size_t rec = static_cast<size_t>(firstIndex_[static_cast<size_t>(palette)]) + static_cast<size_t>(index);
  if (rec >= static_cast<size_t>(numRecords_)) return std::nullopt;
  const uint8_t* p = data_.data() + recordsOffset_ + rec * 4;  // BGRA
  return gfx::Color::fromRGBA8(p[2], p[1], p[0], p[3]);
}

uint32_t Cpal::paletteType(int palette) const {
  if (!typesOffset_ || palette < 0 || palette >= numPalettes_) return 0;
  ByteReader r(data_);
  size_t at = static_cast<size_t>(typesOffset_) + static_cast<size_t>(palette) * 4;
  return at + 4 <= data_.size() ? r.u32beAt(at) : 0;
}

std::optional<int> Cpal::firstPaletteWithType(uint32_t flag) const {
  for (int i = 0; i < numPalettes_; ++i)
    if (paletteType(i) & flag) return i;
  return std::nullopt;
}

// --- COLR ----------------------------------------------------------------------------------------------------------

struct ColorGlyphs::Impl {
  Source src;
  std::optional<Cpal> cpal;
  uint16_t version = 0;
  uint32_t numBaseRecords = 0, baseRecordsOffset = 0, layerRecordsOffset = 0, numLayerRecords = 0;
  uint32_t baseGlyphList = 0, layerList = 0, clipList = 0, varIndexMap = 0, varStore = 0;
  bool hasCoords = false;

  uint8_t u8(size_t at) const { return at < src.colr.size() ? src.colr[at] : 0; }
  uint16_t u16(size_t at) const { return ByteReader(src.colr).u16beAt(at); }
  uint32_t u32(size_t at) const { return ByteReader(src.colr).u32beAt(at); }
  bool inRange(uint64_t at, uint64_t len) const { return at + len <= src.colr.size(); }

  // Binary search of the v0 BaseGlyph records (6 bytes: glyphID, firstLayerIndex, numLayers).
  bool findV0(GlyphId g, uint32_t& first, uint32_t& count) const {
    uint32_t lo = 0, hi = numBaseRecords;
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2;
      size_t at = baseRecordsOffset + static_cast<size_t>(mid) * 6;
      uint16_t id = u16(at);
      if (id == g) {
        first = u16(at + 2);
        count = u16(at + 4);
        return true;
      }
      if (id < g) lo = mid + 1;
      else hi = mid;
    }
    return false;
  }

  // BaseGlyphList (v1): Offset32 paint relative to the list; returns the absolute paint offset.
  bool findV1(GlyphId g, uint32_t& paintAt) const {
    if (!baseGlyphList || !inRange(baseGlyphList, 4)) return false;
    uint32_t n = u32(baseGlyphList), lo = 0, hi = n;
    if (!inRange(baseGlyphList + 4ull, 6ull * n)) return false;
    while (lo < hi) {
      uint32_t mid = (lo + hi) / 2;
      size_t at = baseGlyphList + 4 + static_cast<size_t>(mid) * 6;
      uint16_t id = u16(at);
      if (id == g) {
        uint64_t p = static_cast<uint64_t>(baseGlyphList) + u32(at + 2);
        if (p >= src.colr.size()) return false;
        paintAt = static_cast<uint32_t>(p);
        return true;
      }
      if (id < g) lo = mid + 1;
      else hi = mid;
    }
    return false;
  }

  // --- ItemVariationStore / DeltaSetIndexMap (OpenType "Item variation stores") ---------------------------------

  double regionScalar(uint32_t regionList, uint32_t region) const {
    uint16_t axisCount = u16(regionList), regionCount = u16(regionList + 2);
    if (region >= regionCount) return 0;
    double scalar = 1;
    for (uint32_t a = 0; a < axisCount; ++a) {
      size_t at = regionList + 4 + (static_cast<size_t>(region) * axisCount + a) * 6;
      if (!inRange(at, 6)) return 0;
      double s = static_cast<int16_t>(u16(at)) / 16384.0, p = static_cast<int16_t>(u16(at + 2)) / 16384.0,
             e = static_cast<int16_t>(u16(at + 4)) / 16384.0;
      double coord = a < src.normalizedCoords.size() ? src.normalizedCoords[a] : 0.0;
      if (p == 0 || s > p || p > e || (s < 0 && e > 0)) continue;  // axis does not take part
      if (coord == p) continue;
      if (coord <= s || coord >= e) return 0;
      scalar *= coord < p ? (coord - s) / (p - s) : (e - coord) / (e - p);
    }
    return scalar;
  }

  // Delta for a variation index (outer << 16 | inner) in raw design units.
  double deltaFor(uint32_t outer, uint32_t inner) const {
    if (!varStore || !inRange(varStore, 8)) return 0;
    uint32_t regionList = varStore + u32(varStore + 2);
    uint16_t dataCount = u16(varStore + 6);
    if (outer >= dataCount || !inRange(varStore + 8ull + 4ull * dataCount, 0) || !inRange(regionList, 4)) return 0;
    uint64_t dataAt = static_cast<uint64_t>(varStore) + u32(varStore + 8 + static_cast<size_t>(outer) * 4);
    if (!inRange(dataAt, 6)) return 0;
    uint16_t itemCount = u16(dataAt), wordDeltaCount = u16(dataAt + 2), regionIndexCount = u16(dataAt + 4);
    bool longWords = wordDeltaCount & 0x8000;
    uint32_t words = wordDeltaCount & 0x7FFF;
    if (inner >= itemCount || words > regionIndexCount) return 0;
    size_t wordSize = longWords ? 4 : 2, shortSize = longWords ? 2 : 1;
    size_t rowSize = words * wordSize + (regionIndexCount - words) * shortSize;
    uint64_t row = dataAt + 6 + 2ull * regionIndexCount + static_cast<uint64_t>(inner) * rowSize;
    if (!inRange(row, rowSize)) return 0;
    double sum = 0;
    size_t p = static_cast<size_t>(row);
    for (uint32_t i = 0; i < regionIndexCount; ++i) {
      double d;
      if (i < words) {
        d = longWords ? static_cast<int32_t>(u32(p)) : static_cast<int16_t>(u16(p));
        p += wordSize;
      } else {
        d = longWords ? static_cast<int16_t>(u16(p)) : static_cast<int8_t>(u8(p));
        p += shortSize;
      }
      if (d == 0) continue;
      double s = regionScalar(regionList, u16(dataAt + 6 + 2ull * i));
      sum += d * s;
    }
    return sum;
  }

  // COLR v1: "varIndexBase + n" is looked up in the optional DeltaSetIndexMap, else split into outer/inner halves.
  double varDelta(uint32_t base, uint32_t n) const {
    if (base == kNoVariation || !varStore || !hasCoords) return 0;
    uint32_t index = base + n, outer = index >> 16, inner = index & 0xFFFF;
    if (varIndexMap && inRange(varIndexMap, 4)) {
      uint8_t format = u8(varIndexMap), entryFormat = u8(varIndexMap + 1);
      uint32_t count = format == 0 ? u16(varIndexMap + 2) : u32(varIndexMap + 2);
      size_t dataAt = varIndexMap + (format == 0 ? 4 : 6);
      size_t entrySize = ((entryFormat >> 4) & 3) + 1;
      uint32_t innerBits = (entryFormat & 0xF) + 1;
      if (count == 0) return 0;
      uint32_t i = std::min(index, count - 1);
      if (!inRange(dataAt + static_cast<uint64_t>(i) * entrySize, entrySize)) return 0;
      uint32_t entry = 0;
      for (size_t k = 0; k < entrySize; ++k) entry = (entry << 8) | u8(dataAt + static_cast<size_t>(i) * entrySize + k);
      outer = entry >> innerBits;
      inner = entry & ((1u << innerBits) - 1);
    }
    return deltaFor(outer, inner);
  }

  // Parsed fields of one paint table (COLR v1 "Paint tables"); see readFields.
  struct Fields {
    double v[8] = {};
    uint32_t off[3] = {};
    int nv = 0, no = 0;
    uint32_t varBase = kNoVariation;
  };

  // `spec` lists the fields after the format byte: O Offset24 (relative to the paint), B uint8, W uint16, L uint32;
  // f/F FWORD, u/U UFWORD, h/H F2DOT14, x/X Fixed 16.16. Lowercase letters are variable in the Var* formats: they take
  // consecutive variation indices from the trailing VarIndexBase and have their delta added.
  bool readFields(uint32_t at, const char* spec, bool isVar, Fields& f) const {
    ByteReader r(src.colr, static_cast<size_t>(at) + 1);
    char kinds[8];
    bool variable[8];
    for (const char* s = spec; *s; ++s) {
      char k = *s;
      bool lower = k >= 'a' && k <= 'z';
      char up = lower ? static_cast<char>(k - 32) : k;
      if (up == 'O') {
        if (f.no >= 3) return false;
        f.off[f.no++] = r.u24be();
        continue;
      }
      if (f.nv >= 8) return false;
      double v = 0;
      switch (up) {
        case 'B': v = r.u8(); break;
        case 'W': v = r.u16be(); break;
        case 'L': v = r.u32be(); break;
        case 'F': v = r.i16be(); break;
        case 'U': v = r.u16be(); break;
        case 'H': v = r.i16be() / 16384.0; break;
        case 'X': v = r.i32be() / 65536.0; break;
        default: return false;
      }
      kinds[f.nv] = up;
      variable[f.nv] = lower && isVar;
      f.v[f.nv++] = v;
    }
    if (isVar) f.varBase = r.u32be();
    if (r.failed()) return false;
    uint32_t n = 0;
    for (int i = 0; i < f.nv; ++i) {
      if (!variable[i]) continue;
      double d = varDelta(f.varBase, n++);
      f.v[i] += kinds[i] == 'H' ? d / 16384.0 : kinds[i] == 'X' ? d / 65536.0 : d;
    }
    return true;
  }

  std::optional<gfx::Rect> clipBoxFor(GlyphId g) const {
    if (!clipList || !inRange(clipList, 5) || u8(clipList) != 1) return std::nullopt;
    uint32_t n = u32(clipList + 1);
    if (!inRange(clipList + 5ull, 7ull * n)) return std::nullopt;
    for (uint32_t i = 0; i < n; ++i) {  // sorted by startGlyphID but clips may overlap ranges only trivially; linear is fine
      size_t at = clipList + 5 + static_cast<size_t>(i) * 7;
      if (g < u16(at) || g > u16(at + 2)) continue;
      uint64_t box = static_cast<uint64_t>(clipList) + (u8(at + 4) << 16 | u8(at + 5) << 8 | u8(at + 6));
      if (!inRange(box, 9)) return std::nullopt;
      uint8_t format = u8(box);
      uint32_t base = format == 2 && inRange(box, 13) ? u32(box + 9) : kNoVariation;
      if (format != 1 && format != 2) return std::nullopt;
      double v[4];
      for (int k = 0; k < 4; ++k)
        v[k] = static_cast<int16_t>(u16(box + 1 + 2ull * k)) + (format == 2 ? varDelta(base, static_cast<uint32_t>(k)) : 0.0);
      return gfx::Rect(static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2] - v[0]), static_cast<float>(v[3] - v[1]));
    }
    return std::nullopt;
  }
};

namespace {

bool isFillFormat(uint8_t f) { return f >= 2 && f <= 9; }
bool isVarFormat(uint8_t f) {
  return f == 3 || f == 5 || f == 7 || f == 9 || (f >= 13 && f <= 31 && (f & 1) && f != 11);
}

// COLR v1 PaintComposite modes (CompositeMode enum) -> canvas blend modes. CLEAR/SRC/DEST are handled by the caller.
gfx::BlendMode blendFor(uint8_t mode) {
  using B = gfx::BlendMode;
  static const B table[28] = {B::Normal,      B::Copy,        B::Normal,    B::SourceOver, B::DestinationOver, B::SourceIn,
                              B::DestinationIn, B::SourceOut, B::DestinationOut, B::SourceAtop, B::DestinationAtop, B::Xor,
                              B::PlusLighter, B::Screen,      B::Overlay,   B::Darken,     B::Lighten,         B::ColorDodge,
                              B::ColorBurn,   B::HardLight,   B::SoftLight, B::Difference, B::Exclusion,       B::Multiply,
                              B::Hue,         B::Saturation,  B::Color,     B::Luminosity};
  return table[mode < 28 ? mode : 3];
}

gfx::AffineTransform around(double a, double b, double c, double d, double cx, double cy) {
  return gfx::AffineTransform(a, b, c, d, cx - (a * cx + c * cy), cy - (b * cx + d * cy));
}

struct Painter {
  const ColorGlyphs::Impl& d;
  gfx::ExtCanvas& c;
  gfx::Color foreground;
  const ColorPaintOptions& opt;
  int nodes = 0;
  std::vector<uint32_t> active;

  std::optional<gfx::Color> paletteColor(uint16_t index, double alpha) const {
    alpha = std::clamp(alpha, 0.0, 1.0);
    if (index == 0xFFFF) return foreground.multipliedAlpha(static_cast<float>(alpha));
    for (const auto& o : opt.overrides)
      if (o.first == index) return o.second.multipliedAlpha(static_cast<float>(alpha));
    auto col = d.cpal ? d.cpal->color(opt.palette, index) : std::nullopt;
    if (!col) return std::nullopt;
    return col->multipliedAlpha(static_cast<float>(alpha));
  }

  // ColorLine / VarColorLine (COLR v1 "ColorLine"): stops sorted by offset, extend mode applied to the stop list.
  bool readColorLine(uint64_t at, bool isVar, std::vector<gfx::ColorStop>& stops, uint8_t& extend) const {
    if (at + 3 > d.src.colr.size()) return false;
    extend = d.u8(at);
    uint16_t n = d.u16(at + 1);
    size_t size = isVar ? 10 : 6;
    if (!d.inRange(at + 3, size * n) || extend > 2) return false;
    for (uint16_t i = 0; i < n; ++i) {
      size_t p = static_cast<size_t>(at) + 3 + i * size;
      double offset = static_cast<int16_t>(d.u16(p)) / 16384.0, alpha = static_cast<int16_t>(d.u16(p + 4)) / 16384.0;
      if (isVar) {
        uint32_t base = d.u32(p + 6);
        offset += d.varDelta(base, 0) / 16384.0;
        alpha += d.varDelta(base, 1) / 16384.0;
      }
      auto col = paletteColor(d.u16(p + 2), alpha);
      if (!col) col = gfx::Color::transparent();
      stops.push_back({static_cast<float>(offset), *col});
    }
    std::stable_sort(stops.begin(), stops.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
    if (extend == 2 && stops.size() > 1) {  // reflect: append the mirrored stops so one period runs forward then back
      float last = stops.back().offset;
      size_t count = stops.size();
      for (size_t i = count - 1; i-- > 0;) stops.push_back({2 * last - stops[i].offset, stops[i].color});
    }
    return !stops.empty();
  }

  // Builds the gradient for a fill paint at `at`; transform maps gradient space (the current user space) to device.
  std::optional<gfx::Paint> makeFill(uint32_t at) const {
    uint8_t format = d.u8(at);
    bool isVar = isVarFormat(format);
    ColorGlyphs::Impl::Fields f;
    if (format == 2 || format == 3) {
      if (!d.readFields(at, "Wh", isVar, f)) return std::nullopt;
      auto col = paletteColor(static_cast<uint16_t>(f.v[0]), f.v[1]);
      if (!col) return std::nullopt;
      return gfx::Paint::solid(*col);
    }
    const char* spec = format <= 5 ? "Offffff" : format <= 7 ? "Offuffu" : "Offhh";
    if (!d.readFields(at, spec, isVar, f)) return std::nullopt;
    std::vector<gfx::ColorStop> stops;
    uint8_t extend;
    if (!readColorLine(static_cast<uint64_t>(at) + f.off[0], isVar, stops, extend)) return std::nullopt;
    if (stops.size() == 1) return gfx::Paint::solid(stops[0].color);
    auto g = std::make_shared<gfx::Gradient>();
    g->premultiplied = false;  // COLR gradients interpolate unpremultiplied sRGB like Skia's default
    g->repeating = extend != 0;
    g->transform = c.transform();
    if (extend != 0 && stops.back().offset <= stops.front().offset) return std::nullopt;  // empty period
    if (format <= 5) {
      // Section "PaintLinearGradient": p1 is projected onto the line through p0 perpendicular to p0p2.
      double x0 = f.v[0], y0 = f.v[1], x1 = f.v[2], y1 = f.v[3], x2 = f.v[4], y2 = f.v[5];
      double px = -(y2 - y0), py = x2 - x0, len2 = px * px + py * py;
      if (len2 == 0) return std::nullopt;
      double k = ((x1 - x0) * px + (y1 - y0) * py) / len2;
      if (k == 0) return std::nullopt;  // p0p1 parallel to p0p2: degenerate, nothing is drawn
      g->kind = gfx::Gradient::Kind::Linear;
      g->start = gfx::Point(static_cast<float>(x0), static_cast<float>(y0));
      g->end = gfx::Point(static_cast<float>(x0 + k * px), static_cast<float>(y0 + k * py));
    } else if (format <= 7) {
      g->kind = gfx::Gradient::Kind::Radial;
      g->twoCircle = true;
      g->focal = gfx::Point(static_cast<float>(f.v[0]), static_cast<float>(f.v[1]));
      g->focalRadius = static_cast<float>(f.v[2]);
      g->start = gfx::Point(static_cast<float>(f.v[3]), static_cast<float>(f.v[4]));
      g->radii = gfx::Size(static_cast<float>(f.v[5]), static_cast<float>(f.v[5]));
    } else {
      // Sweep angles are counter-clockwise degrees from +x in the y-up glyph space (what atan2 of the gradient-space
      // point gives; gfx's conic uses start angle pi/2 for "0 turns at +x"). They are stored as F2DOT14 half-turns with a
      // bias of 1.0 so that +360 degrees can be encoded: degrees = (value + 1) * 180 (COLR, PaintSweepGradient).
      double a0 = (f.v[2] + 1.0) * 180.0, a1 = (f.v[3] + 1.0) * 180.0;
      if (a0 == a1) return std::nullopt;
      g->kind = gfx::Gradient::Kind::Conic;
      g->start = gfx::Point(static_cast<float>(f.v[0]), static_cast<float>(f.v[1]));
      g->startAngle = static_cast<float>(kPi / 2);
      for (auto& s : stops) s.offset = static_cast<float>((a0 + s.offset * (a1 - a0)) / 360.0);
    }
    g->stops = std::move(stops);
    gfx::Paint p;
    p.kind = gfx::Paint::Kind::Gradient;
    p.gradient = std::move(g);
    return p;
  }

  void fillRegion(const gfx::Paint& paint) {
    auto inv = c.transform().inverse();
    gfx::IntRect clip = c.clipBounds();
    if (!inv || clip.isEmpty()) return;
    gfx::Rect r = inv->mapRect(gfx::Rect(static_cast<float>(clip.x), static_cast<float>(clip.y), static_cast<float>(clip.width),
                                         static_cast<float>(clip.height)));
    c.fillRect(r, paint);
  }

  bool paintChild(uint32_t at, uint32_t rel, const gfx::AffineTransform* t) {
    uint64_t child = static_cast<uint64_t>(at) + rel;
    if (child >= d.src.colr.size()) return false;
    c.save();
    if (t) c.concatTransform(*t);
    bool ok = paintAt(static_cast<uint32_t>(child));
    c.restore();
    return ok;
  }

  bool paintAt(uint32_t at) {
    if (at >= d.src.colr.size() || ++nodes > kMaxPaintNodes || active.size() >= kMaxPaintDepth) return false;
    if (std::find(active.begin(), active.end(), at) != active.end()) return false;  // a cycle: spec forbids, we skip
    active.push_back(at);
    bool ok = paintNode(at);
    active.pop_back();
    return ok;
  }

  bool paintNode(uint32_t at) {
    uint8_t format = d.u8(at);
    bool isVar = isVarFormat(format);
    ColorGlyphs::Impl::Fields f;
    if (isFillFormat(format)) {
      auto paint = makeFill(at);
      if (!paint) return false;
      fillRegion(*paint);
      return true;
    }
    switch (format) {
      case 1: {  // PaintColrLayers
        if (!d.readFields(at, "BL", false, f) || !d.layerList || !d.inRange(d.layerList, 4)) return false;
        uint32_t numLayers = static_cast<uint32_t>(f.v[0]), first = static_cast<uint32_t>(f.v[1]), total = d.u32(d.layerList);
        if (first > total || numLayers > total - first || !d.inRange(d.layerList + 4ull, 4ull * total)) return false;
        bool ok = true;
        for (uint32_t i = 0; i < numLayers; ++i) {
          uint64_t p = static_cast<uint64_t>(d.layerList) + d.u32(d.layerList + 4 + static_cast<size_t>(first + i) * 4);
          if (p >= d.src.colr.size()) {
            ok = false;
            continue;
          }
          ok &= paintAt(static_cast<uint32_t>(p));
        }
        return ok;
      }
      case 10: {  // PaintGlyph: fill/clip the child paint with the glyph outline
        if (!d.readFields(at, "OW", false, f)) return false;
        uint64_t child = static_cast<uint64_t>(at) + f.off[0];
        if (child >= d.src.colr.size() || !d.src.outline) return false;
        const gfx::Path& outline = d.src.outline(static_cast<GlyphId>(f.v[0]));
        if (outline.isEmpty()) return true;
        if (isFillFormat(d.u8(child))) {
          auto paint = makeFill(static_cast<uint32_t>(child));
          if (!paint) return false;
          c.fillPath(outline, *paint);
          return true;
        }
        c.save();
        c.clipPath(outline);
        bool ok = paintAt(static_cast<uint32_t>(child));
        c.restore();
        return ok;
      }
      case 11: {  // PaintColrGlyph: another base glyph's paint graph
        if (!d.readFields(at, "W", false, f)) return false;
        uint32_t target;
        return d.findV1(static_cast<GlyphId>(f.v[0]), target) && paintAt(target);
      }
      case 12:
      case 13: {  // PaintTransform: Affine2x3 / VarAffine2x3
        if (!d.readFields(at, "OO", false, f)) return false;
        ColorGlyphs::Impl::Fields m;
        uint64_t mat = static_cast<uint64_t>(at) + f.off[1];
        if (mat + 24 > d.src.colr.size()) return false;
        // Re-read the matrix as a field block starting at mat - 1 (readFields skips a format byte).
        if (!d.readFields(static_cast<uint32_t>(mat - 1), "xxxxxx", format == 13, m)) return false;
        gfx::AffineTransform t(m.v[0], m.v[1], m.v[2], m.v[3], m.v[4], m.v[5]);
        return paintChild(at, f.off[0], &t);
      }
      case 14: case 15: {
        if (!d.readFields(at, "Off", isVar, f)) return false;
        auto t = gfx::AffineTransform::translation(f.v[0], f.v[1]);
        return paintChild(at, f.off[0], &t);
      }
      case 16: case 17: {
        if (!d.readFields(at, "Ohh", isVar, f)) return false;
        gfx::AffineTransform t(f.v[0], 0, 0, f.v[1], 0, 0);
        return paintChild(at, f.off[0], &t);
      }
      case 18: case 19: {
        if (!d.readFields(at, "Ohhff", isVar, f)) return false;
        auto t = around(f.v[0], 0, 0, f.v[1], f.v[2], f.v[3]);
        return paintChild(at, f.off[0], &t);
      }
      case 20: case 21: {
        if (!d.readFields(at, "Oh", isVar, f)) return false;
        gfx::AffineTransform t(f.v[0], 0, 0, f.v[0], 0, 0);
        return paintChild(at, f.off[0], &t);
      }
      case 22: case 23: {
        if (!d.readFields(at, "Ohff", isVar, f)) return false;
        auto t = around(f.v[0], 0, 0, f.v[0], f.v[1], f.v[2]);
        return paintChild(at, f.off[0], &t);
      }
      case 24: case 25: case 26: case 27: {  // rotation is counter-clockwise (y up): x' = cos x - sin y
        bool center = format >= 26;
        if (!d.readFields(at, center ? "Ohff" : "Oh", isVar, f)) return false;
        double a = f.v[0] * kPi, co = std::cos(a), si = std::sin(a);
        auto t = center ? around(co, si, -si, co, f.v[1], f.v[2]) : gfx::AffineTransform(co, si, -si, co, 0, 0);
        return paintChild(at, f.off[0], &t);
      }
      case 28: case 29: case 30: case 31: {  // skew: x' = x + tan(-xSkew) y, y' = y + tan(ySkew) x
        bool center = format >= 30;
        if (!d.readFields(at, center ? "Ohhff" : "Ohh", isVar, f)) return false;
        double cx = std::tan(-f.v[0] * kPi), cy = std::tan(f.v[1] * kPi);
        auto t = center ? around(1, cy, cx, 1, f.v[2], f.v[3]) : gfx::AffineTransform(1, cy, cx, 1, 0, 0);
        return paintChild(at, f.off[0], &t);
      }
      case 32:  // PaintComposite
        return paintComposite(at);
      default:
        return false;
    }
  }

  // PaintComposite: backdrop drawn into an isolated group, source composited onto it with the Porter-Duff or blend mode
  // (Compositing and Blending Level 1), then the group onto the canvas.
  bool paintComposite(uint32_t at) {
    ColorGlyphs::Impl::Fields f;
    if (!d.readFields(at, "OBO", false, f)) return false;
    uint8_t mode = static_cast<uint8_t>(f.v[0]);
    if (mode == 0) return true;  // CLEAR
    if (mode == 2) return paintChild(at, f.off[1], nullptr);   // DEST
    if (mode == 1) return paintChild(at, f.off[0], nullptr);   // SRC
    gfx::IntRect bounds = c.clipBounds();
    if (bounds.isEmpty()) return true;
    gfx::LayerOptions group;
    group.bounds = bounds;
    group.isolate = true;
    c.beginLayer(group);
    bool ok = paintChild(at, f.off[1], nullptr);
    gfx::LayerOptions src = group;
    src.blend = blendFor(mode);
    c.beginLayer(src);
    ok &= paintChild(at, f.off[0], nullptr);
    c.endLayer();
    c.endLayer();
    return ok;
  }
};

}  // namespace

// --- ColorGlyphs ---------------------------------------------------------------------------------------------------

ColorGlyphs::ColorGlyphs(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ColorGlyphs::~ColorGlyphs() = default;

std::unique_ptr<ColorGlyphs> ColorGlyphs::create(Source source) {
  ByteReader r(source.colr);
  auto impl = std::make_unique<Impl>();
  impl->src = std::move(source);
  const Source& src = impl->src;
  impl->version = r.u16be();
  impl->numBaseRecords = r.u16be();
  impl->baseRecordsOffset = r.u32be();
  impl->layerRecordsOffset = r.u32be();
  impl->numLayerRecords = r.u16be();
  if (r.failed() || impl->version > 1) return nullptr;
  if (impl->version == 1) {
    impl->baseGlyphList = r.u32be();
    impl->layerList = r.u32be();
    impl->clipList = r.u32be();
    impl->varIndexMap = r.u32be();
    impl->varStore = r.u32be();
    if (r.failed()) return nullptr;
  }
  if (!impl->inRange(impl->baseRecordsOffset, 6ull * impl->numBaseRecords) ||
      !impl->inRange(impl->layerRecordsOffset, 4ull * impl->numLayerRecords))
    return nullptr;
  for (float v : src.normalizedCoords)
    if (v != 0) impl->hasCoords = true;
  if (!src.cpal.empty()) impl->cpal = Cpal::parse(src.cpal);
  return std::unique_ptr<ColorGlyphs>(new ColorGlyphs(std::move(impl)));
}

bool ColorGlyphs::hasPaintGraph(GlyphId g) const {
  uint32_t p;
  return impl_->findV1(g, p);
}

bool ColorGlyphs::hasGlyph(GlyphId g) const {
  uint32_t a, b;
  return hasPaintGraph(g) || impl_->findV0(g, a, b);
}

int ColorGlyphs::version() const { return impl_->version; }
const std::optional<Cpal>& ColorGlyphs::palettes() const { return impl_->cpal; }

std::vector<ColorGlyphLayer> ColorGlyphs::layersV0(GlyphId g) const {
  std::vector<ColorGlyphLayer> out;
  uint32_t first, count;
  if (!impl_->findV0(g, first, count) || first > impl_->numLayerRecords || count > impl_->numLayerRecords - first) return out;
  for (uint32_t i = 0; i < count; ++i) {
    size_t at = impl_->layerRecordsOffset + static_cast<size_t>(first + i) * 4;
    out.push_back({static_cast<GlyphId>(impl_->u16(at)), impl_->u16(at + 2)});
  }
  return out;
}

gfx::Color ColorGlyphs::paletteColor(int palette, int index) const {
  if (!impl_->cpal) return gfx::Color::black();
  return impl_->cpal->color(palette, index).value_or(gfx::Color::black());
}

std::optional<gfx::Rect> ColorGlyphs::clipBox(GlyphId g) const { return impl_->clipBoxFor(g); }

bool ColorGlyphs::paint(GlyphId g, gfx::ExtCanvas& canvas, float pixelSize, gfx::Color foreground, const ColorPaintOptions& options) const {
  if (!(pixelSize > 0) || impl_->src.unitsPerEm <= 0 || !impl_->src.outline) return false;
  uint32_t paintAt = 0;
  bool v1 = impl_->findV1(g, paintAt);
  std::vector<ColorGlyphLayer> v0;
  if (!v1) {
    v0 = layersV0(g);
    if (v0.empty()) return false;
  }
  double s = static_cast<double>(pixelSize) / impl_->src.unitsPerEm;
  canvas.save();
  canvas.concatTransform(gfx::AffineTransform(s, 0, 0, -s, 0, 0));  // font units y-up -> pixels y-down
  Painter p{*impl_, canvas, foreground, options, 0, {}};
  bool ok = true;
  if (v1) {
    if (auto box = clipBox(g)) {
      canvas.clipRect(*box);
    } else {
      // Deliberate bound (Skia also limits glyph images to a few em): a glyph without a ClipBox is clipped to
      // [-2em, 3em]^2 so the isolated groups of PaintComposite never allocate a canvas-sized surface.
      double em = impl_->src.unitsPerEm;
      canvas.clipRect(gfx::Rect(static_cast<float>(-2 * em), static_cast<float>(-2 * em), static_cast<float>(5 * em), static_cast<float>(5 * em)));
    }
    ok = p.paintAt(paintAt);
  } else {
    for (const ColorGlyphLayer& layer : v0) {
      auto col = p.paletteColor(static_cast<uint16_t>(layer.paletteIndex), 1.0);
      if (!col) continue;
      canvas.fillPath(impl_->src.outline(layer.glyph), gfx::Paint::solid(*col));
    }
  }
  canvas.restore();
  return ok;
}

}  // namespace web::fonts::opentype
