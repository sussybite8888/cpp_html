// Owner: fonts-outlines. FontData: loads one face of an sfnt file and exposes metrics, cmap, advances, outlines and
// variable-font instances. The table parsers live in opentype/*.{h,cpp}; this file wires them together.
#include "fonts/font_data.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "base/file.h"
#include "base/log.h"
#include "fonts/opentype/cff.h"
#include "fonts/opentype/cff2.h"
#include "fonts/opentype/bitmap_glyphs.h"
#include "fonts/opentype/cmap.h"
#include "fonts/opentype/color.h"
#include "fonts/opentype/glyf.h"
#include "fonts/opentype/metrics.h"
#include "fonts/opentype/sfnt.h"
#include "fonts/opentype/variations.h"
#include "fonts/opentype/woff2.h"
#include "gfx/canvas_ext.h"

namespace web::fonts {

using namespace opentype;

namespace {
FontData::ContainerDecoder gWoff1Decoder = nullptr;
FontData::ContainerDecoder gWoff2Decoder = nullptr;
std::atomic<bool> gDecodersConfigured{false};

// The WOFF/WOFF2 decoders live in opentype/woff*.cpp; a static library links them only when something references
// them, so FontData installs them on first use unless the embedder already chose decoders with setContainerDecoders
// (the decoders' own startup registrar does not survive static linking).
void ensureContainerDecoders() {
  static std::once_flag once;
  std::call_once(once, [] {
    if (!gDecodersConfigured.load()) opentype::installContainerDecoders();
  });
}

uint64_t fnv(uint64_t h, const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ULL;
  return h;
}

// Weight, width and slant implied by wght / wdth / slnt / ital coordinates.
void applyAxisStyle(FontStyleInfo& s, const std::vector<std::pair<uint32_t, float>>& coords) {
  for (auto& [tag, v] : coords) {
    if (tag == makeTag('w', 'g', 'h', 't')) s.weight = std::max(1, std::min(1000, static_cast<int>(std::lround(v))));
    else if (tag == makeTag('w', 'd', 't', 'h')) {
      static const float kPercent[9] = {50, 62.5f, 75, 87.5f, 100, 112.5f, 125, 150, 200};  // usWidthClass 1..9
      int best = 0;
      for (int i = 1; i < 9; ++i)
        if (std::fabs(kPercent[i] - v) < std::fabs(kPercent[best] - v)) best = i;
      s.width = best + 1;
    } else if (tag == makeTag('s', 'l', 'n', 't')) {
      s.slantDegrees = v;
      if (v != 0) s.oblique = true;
    } else if (tag == makeTag('i', 't', 'a', 'l') && v >= 0.5f) s.italic = true;
  }
}
}  // namespace

// --- internal state ----------------------------------------------------------------------------------

namespace detail {
// Everything parsed from the file once; shared between a font and its variation instances. Spans point into the
// SharedBuffer that every FontData of the family keeps alive.
struct FontShared {
  SfntDirectory dir;
  FaceTables ft;
  std::optional<Cmap> cmap;
  GlyfTable glyf;
  std::unique_ptr<CffFont> cff;
  std::unique_ptr<Cff2Font> cff2;
  Fvar fvar;
  bool haveFvar = false;
  Avar avar;
  bool haveGvar = false;
  Gvar gvar;
  MetricsVariations hvar, vvar;
  Mvar mvar;
  FontMetrics baseMetrics;
  FontStyleInfo baseStyle;
  uint64_t baseId = 0;  // uniqueId of the default master; instances derive theirs from it
};

class GvarVariator : public GlyfVariator {
 public:
  GvarVariator(const Gvar& gvar, const NormalizedCoords& coords) : gvar_(gvar), coords_(coords) {}
  void pointDeltas(GlyphId g, const std::vector<gfx::Point>& points, const std::vector<uint16_t>& ends, std::vector<gfx::Point>& deltas) const override {
    gvar_.deltas(g, coords_, points, ends, deltas);
  }

 private:
  const Gvar& gvar_;
  const NormalizedCoords& coords_;
};
}  // namespace detail

struct FontData::Impl {
  std::shared_ptr<const detail::FontShared> s;
  NormalizedCoords coords;  // empty = default master
  std::unique_ptr<detail::GvarVariator> variator;
  mutable std::mutex mutex;
  mutable std::unordered_map<GlyphId, gfx::Path> outlines;
  mutable std::unordered_map<GlyphId, std::array<int, 2>> phantomAdvances;  // gvar-derived (horizontal, vertical)
  // Color glyph sources, built on first use (they borrow this font's outlines, so they live and die with it).
  mutable std::once_flag colorOnce, bitmapOnce;
  mutable std::unique_ptr<ColorGlyphs> colorGlyphs;
  mutable std::unique_ptr<BitmapGlyphs> bitmapGlyphs;
  // Decoded bitmaps by (glyph, pixel size): BitmapGlyphs decodes on every call.
  mutable std::map<std::pair<GlyphId, uint32_t>, std::optional<BitmapGlyphs::Glyph>> bitmaps;

  bool varying() const { return !coords.empty() && !allZero(coords); }
  GlyfContext glyfContext(const FontMetrics& m) const {
    GlyfContext c;
    c.hmtx = &s->ft.hmtx;
    c.vmtx = s->ft.vmtx.valid() ? &s->ft.vmtx : nullptr;
    c.ascent = m.ascent;
    c.descent = m.descent;
    c.variator = varying() && s->haveGvar ? variator.get() : nullptr;
    return c;
  }
};

FontData::~FontData() = default;

void FontData::setContainerDecoders(ContainerDecoder woff1, ContainerDecoder woff2) {
  gWoff1Decoder = woff1;
  gWoff2Decoder = woff2;
  gDecodersConfigured = true;
}

bool FontData::sniff(ByteSpan b) {
  if (b.size() < 4) return false;
  uint32_t tag = ByteReader(b).u32be();
  return tag == kSfntTrueType || tag == kSfntTrue || tag == kSfntOtto || tag == kSfntTyp1 || tag == kTtcTag ||
         tag == makeTag('w', 'O', 'F', 'F') || tag == makeTag('w', 'O', 'F', '2');
}

int FontData::faceCount(ByteSpan b) {
  if (b.size() >= 4) {
    ensureContainerDecoders();
    // WOFF2 collections: the CollectionDirectory count, without decompressing anything.
    if (ByteReader(b).u32be() == makeTag('w', 'O', 'F', '2') && gWoff2Decoder == &opentype::woff2ContainerDecoder)
      return opentype::woff2FaceCount(b);  // WOFF/WOFF2 containers (including WOFF2 collections): count the faces of the decoded sfnt/ttc
    uint32_t tag = ByteReader(b).u32be();
    if (tag == makeTag('w', 'O', 'F', 'F') || tag == makeTag('w', 'O', 'F', '2')) {
      ContainerDecoder decode = tag == makeTag('w', 'O', 'F', 'F') ? gWoff1Decoder : gWoff2Decoder;
      Bytes sfnt;
      if (!decode || !decode(b, sfnt) || sfnt.size() < 12) return 0;
      uint32_t inner = ByteReader(ByteSpan(sfnt)).u32be();
      if (inner == makeTag('w', 'O', 'F', 'F') || inner == makeTag('w', 'O', 'F', '2')) return 0;
      return SfntDirectory::faceCount(ByteSpan(sfnt));
    }
  }
  return SfntDirectory::faceCount(b);
}

// --- loading ---------------------------------------------------------------------------------------------

RefPtr<FontData> FontData::loadFromMemory(RefPtr<SharedBuffer> bytes, int faceIndex) {
  if (!bytes || !sniff(bytes->span())) return nullptr;
  uint32_t tag = ByteReader(bytes->span()).u32be();
  if (tag == makeTag('w', 'O', 'F', 'F') || tag == makeTag('w', 'O', 'F', '2')) {
    ensureContainerDecoders();
    ContainerDecoder decode = tag == makeTag('w', 'O', 'F', 'F') ? gWoff1Decoder : gWoff2Decoder;
    Bytes sfnt;
    if (!decode || !decode(bytes->span(), sfnt) || sfnt.size() < 12) return nullptr;
    uint32_t inner = ByteReader(ByteSpan(sfnt)).u32be();
    if (inner == makeTag('w', 'O', 'F', 'F') || inner == makeTag('w', 'O', 'F', '2')) return nullptr;
    return loadFromMemory(SharedBuffer::create(std::move(sfnt)), faceIndex);
  }
  ByteSpan data = bytes->span();
  return loadSpan(data, std::shared_ptr<const void>(bytes.get(), [keep = bytes](const void*) mutable { keep = nullptr; }), faceIndex);
}

RefPtr<FontData> FontData::loadSpan(ByteSpan data, std::shared_ptr<const void> storage, int faceIndex) {
  std::optional<SfntDirectory> dir = SfntDirectory::parse(data, faceIndex);
  if (!dir) return nullptr;

  auto shared = std::make_shared<detail::FontShared>();
  shared->dir = *dir;
  FontMetrics metrics;
  FontStyleInfo style;
  parseFaceTables(shared->dir, shared->ft, metrics, style);
  const FaceTables& ft = shared->ft;
  if (!ft.head.valid || ft.numGlyphs <= 0) return nullptr;

  int glyphCount = ft.numGlyphs;
  ByteSpan glyf = shared->dir.table(makeTag('g', 'l', 'y', 'f')), loca = shared->dir.table(makeTag('l', 'o', 'c', 'a'));
  if (!glyf.empty() && !loca.empty()) {
    shared->glyf.init(glyf, loca, ft.head.indexToLocFormat, glyphCount);
  } else if (shared->dir.hasTable(makeTag('C', 'F', 'F', '2'))) {
    shared->cff2 = Cff2Font::parse(shared->dir.table(makeTag('C', 'F', 'F', '2')));
    if (shared->cff2) glyphCount = static_cast<int>(std::min<uint32_t>(shared->cff2->glyphCount(), 65535));
  } else if (shared->dir.hasTable(makeTag('C', 'F', 'F', ' '))) {
    shared->cff = CffFont::parse(shared->dir.table(makeTag('C', 'F', 'F', ' ')));
    if (shared->cff) glyphCount = static_cast<int>(std::min<uint32_t>(shared->cff->glyphCount(), 65535));
  }
  const bool hasOutlines = shared->glyf.valid() || shared->cff || shared->cff2;
  const bool bitmapOnly = shared->dir.hasTable(makeTag('s', 'b', 'i', 'x')) || shared->dir.hasTable(makeTag('C', 'B', 'D', 'T')) ||
                          shared->dir.hasTable(makeTag('E', 'B', 'D', 'T')) || shared->dir.hasTable(makeTag('S', 'V', 'G', ' ')) ||
                          shared->dir.hasTable(makeTag('b', 'd', 'a', 't'));
  if ((!hasOutlines && !bitmapOnly) || (hasOutlines && !shared->dir.hasTable(makeTag('h', 'h', 'e', 'a')))) return nullptr;

  shared->cmap = Cmap::parse(shared->dir.table(makeTag('c', 'm', 'a', 'p')));

  // Variations (fvar needs gvar for TrueType outlines or CFF2 for PostScript ones to have any effect).
  if (shared->dir.hasTable(makeTag('f', 'v', 'a', 'r')) && shared->fvar.init(shared->dir.table(makeTag('f', 'v', 'a', 'r')))) {
    shared->haveFvar = true;
    shared->avar.init(shared->dir.table(makeTag('a', 'v', 'a', 'r')));
    if (shared->glyf.valid()) shared->haveGvar = shared->gvar.init(shared->dir.table(makeTag('g', 'v', 'a', 'r')), static_cast<uint32_t>(glyphCount));
    shared->hvar.init(shared->dir.table(makeTag('H', 'V', 'A', 'R')), false);
    shared->vvar.init(shared->dir.table(makeTag('V', 'V', 'A', 'R')), true);
    shared->mvar.init(shared->dir.table(makeTag('M', 'V', 'A', 'R')));
  }

  auto font = adoptRef(new FontData());
  font->storage_ = std::move(storage);
  font->faceIndex_ = faceIndex;
  font->glyphCount_ = glyphCount;
  font->metrics_ = metrics;
  font->style_ = style;
  font->impl_ = std::make_unique<Impl>();
  font->impl_->s = shared;
  if (shared->haveFvar) {
    NameTable names(shared->dir.table(makeTag('n', 'a', 'm', 'e')));
    for (const FvarAxis& a : shared->fvar.axes()) {
      VariationAxis axis{a.tag, a.minValue, a.defaultValue, a.maxValue, names.get(a.nameId), (a.flags & 1) != 0};
      if (axis.name.isEmpty()) {
        char t[5] = {static_cast<char>(a.tag >> 24), static_cast<char>(a.tag >> 16), static_cast<char>(a.tag >> 8), static_cast<char>(a.tag), 0};
        axis.name = String(t);
      }
      font->axes_.push_back(std::move(axis));
    }
    for (const FvarInstance& in : shared->fvar.instances()) {
      NamedInstance ni;
      ni.name = names.get(in.nameId);
      if (in.postScriptNameId != 0xFFFF) ni.postScriptName = names.get(in.postScriptNameId);
      for (size_t i = 0; i < in.coordinates.size() && i < shared->fvar.axes().size(); ++i) ni.coordinates.emplace_back(shared->fvar.axes()[i].tag, in.coordinates[i]);
      font->namedInstances_.push_back(std::move(ni));
    }
    font->style_.isVariable = true;
  }
  // x-height and cap height fall back to the glyph bounds of 'x' and 'H' (what Skia does for fonts without OS/2 v2).
  if (font->metrics_.xHeight <= 0) {
    GlyphId g = font->glyphForCodePoint('x');
    if (g) font->metrics_.xHeight = static_cast<int>(std::lround(font->glyphBounds(g).bottom()));
  }
  if (font->metrics_.capHeight <= 0) {
    GlyphId g = font->glyphForCodePoint('H');
    if (g) font->metrics_.capHeight = static_cast<int>(std::lround(font->glyphBounds(g).bottom()));
  }
  shared->baseMetrics = font->metrics_;
  shared->baseStyle = font->style_;

  // Identity: sampled content hash + size + face (hashing a 20 MB CJK font in full would cost milliseconds per load).
  uint64_t h = 14695981039346656037ULL;
  size_t n = data.size();
  h = fnv(h, reinterpret_cast<const uint8_t*>(&n), sizeof n);
  h = fnv(h, data.data(), std::min<size_t>(n, 4096));
  if (n > 8192) h = fnv(h, data.data() + n - 4096, 4096);
  for (size_t i = 1; i < 32 && n > 65536; ++i) h = fnv(h, data.data() + n / 32 * i, 64);
  h = fnv(h, reinterpret_cast<const uint8_t*>(&faceIndex), sizeof faceIndex);
  font->uniqueId_ = h;
  shared->baseId = h;
  return font;
}

namespace {
#if defined(__unix__) || defined(__APPLE__)
// A read-only private mapping of a whole file, unmapped with the last FontData that uses it.
struct FileMapping {
  const uint8_t* data = nullptr;
  size_t size = 0;
  ~FileMapping() {
    if (data) munmap(const_cast<uint8_t*>(data), size);
  }
};

// Note: MAP_PRIVATE of a file that is truncated or replaced in place while the font is in use raises SIGBUS on the lost
// pages instead of failing cleanly. Skia (SkData::MakeFromFileName) and Blink accept the same risk; we do too.
std::shared_ptr<FileMapping> mapFile(const std::string& path) {
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return nullptr;
  struct stat st;
  std::shared_ptr<FileMapping> m;
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 12 && static_cast<uint64_t>(st.st_size) < (1ull << 31)) {
    void* p = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    if (p != MAP_FAILED) {
      m = std::make_shared<FileMapping>();
      m->data = static_cast<const uint8_t*>(p);
      m->size = static_cast<size_t>(st.st_size);
    }
  }
  close(fd);
  return m;
}
#endif
}  // namespace

RefPtr<FontData> FontData::loadFromFile(const std::string& path, int faceIndex) {
#if defined(__unix__) || defined(__APPLE__)
  if (std::shared_ptr<FileMapping> m = mapFile(path)) {
    ByteSpan span(m->data, m->size);
    uint32_t tag = ByteReader(span).u32be();
    if (tag != makeTag('w', 'O', 'F', 'F') && tag != makeTag('w', 'O', 'F', '2') && sniff(span)) {  // containers need decoding
      const uint8_t* base = m->data;
      auto font = loadSpan(span, std::shared_ptr<const void>(base, [m](const void*) mutable { m = nullptr; }), faceIndex);
      if (font) font->path_ = path;
      return font;
    }
  }
#endif
  auto bytes = readFile(path);
  if (!bytes) return nullptr;
  auto font = loadFromMemory(SharedBuffer::create(std::move(*bytes)), faceIndex);
  if (font) font->path_ = path;
  return font;
}

// --- tables --------------------------------------------------------------------------------------------------

bool FontData::hasTable(uint32_t tag) const { return impl_ && impl_->s->dir.hasTable(tag); }
ByteSpan FontData::table(uint32_t tag) const { return impl_ ? impl_->s->dir.table(tag) : ByteSpan(); }
bool FontData::isCff() const { return impl_ && (impl_->s->cff || impl_->s->cff2); }
const std::vector<float>& FontData::normalizedCoordinates() const {
  static const std::vector<float> kNone;
  return impl_ ? impl_->coords : kNone;
}

std::vector<LocalizedName> FontData::localizedNames(uint16_t nameId) const {
  std::vector<LocalizedName> out;
  if (!impl_) return out;
  for (NameEntry& e : NameTable(impl_->s->dir.table(makeTag('n', 'a', 'm', 'e'))).all(nameId)) out.push_back({e.platform, e.language, std::move(e.value)});
  return out;
}

// --- cmap ----------------------------------------------------------------------------------------------------

GlyphId FontData::glyphForCodePoint(uint32_t cp) const {
  if (!impl_ || !impl_->s->cmap) return kMissingGlyph;
  GlyphId g = impl_->s->cmap->lookup(cp);
  return g < glyphCount_ ? g : kMissingGlyph;
}

FontData::VariationSequence FontData::variationSequence(uint32_t cp, uint32_t selector, GlyphId& glyph) const {
  glyph = kMissingGlyph;
  if (!impl_ || !impl_->s->cmap) return VariationSequence::NotListed;
  switch (impl_->s->cmap->lookupVariation(cp, selector, glyph)) {
    case Cmap::VariationResult::NonDefault: return glyph < glyphCount_ ? VariationSequence::VariantGlyph : VariationSequence::NotListed;
    case Cmap::VariationResult::UseDefault: glyph = glyphForCodePoint(cp); return VariationSequence::DefaultGlyph;
    case Cmap::VariationResult::NotInSequence: break;
  }
  return VariationSequence::NotListed;
}

GlyphId FontData::glyphForCodePointWithVariation(uint32_t cp, uint32_t selector) const {
  // hb-ot-cmap-table.hh get_variation_glyph: format 14 decides. A default UVS uses the nominal glyph; a sequence the font
  // does not list has no glyph, so the shaper keeps the selector as its own zero-width glyph.
  GlyphId g;
  switch (variationSequence(cp, selector, g)) {
    case VariationSequence::VariantGlyph: return g;
    case VariationSequence::DefaultGlyph: return glyphForCodePoint(cp);
    case VariationSequence::NotListed: break;
  }
  return kMissingGlyph;
}

std::vector<std::pair<uint32_t, uint32_t>> FontData::codePointRanges() const {
  return impl_ && impl_->s->cmap ? impl_->s->cmap->ranges() : std::vector<std::pair<uint32_t, uint32_t>>();
}

// --- metrics and advances -------------------------------------------------------------------------------------

int FontData::leftSideBearing(GlyphId g) const { return impl_ ? impl_->s->ft.hmtx.bearing(g) : 0; }

int FontData::advance(GlyphId g) const {
  if (!impl_) return 0;
  const detail::FontShared& s = *impl_->s;
  int base = s.ft.hmtx.valid() ? s.ft.hmtx.advance(g) : metrics_.unitsPerEm;  // HarfBuzz: default advance = upem
  if (!impl_->varying()) return base;
  if (s.hvar.valid()) return std::max(0, base + static_cast<int>(std::lround(s.hvar.delta(MetricsVariations::Kind::Advance, g, impl_->coords))));
  if (s.haveGvar) {  // no HVAR: advance = right phantom - left phantom after gvar deltas
    {
      std::lock_guard<std::mutex> lock(impl_->mutex);
      auto it = impl_->phantomAdvances.find(g);
      if (it != impl_->phantomAdvances.end()) return it->second[0];
    }
    GlyphOutline o;
    int adv = base;
    if (s.glyf.load(g, impl_->glyfContext(metrics_), o)) adv = std::max(0, static_cast<int>(std::lround(o.phantom[1].x - o.phantom[0].x)));
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->phantomAdvances[g] = {adv, 0};
    return adv;
  }
  return base;
}

int FontData::verticalAdvance(GlyphId g) const {
  if (!impl_) return 0;
  const detail::FontShared& s = *impl_->s;
  int base = s.ft.vmtx.valid() ? s.ft.vmtx.advance(g) : metrics_.ascent + metrics_.descent;
  if (!impl_->varying() || !s.ft.vmtx.valid()) return base;
  if (s.vvar.valid()) return std::max(0, base + static_cast<int>(std::lround(s.vvar.delta(MetricsVariations::Kind::Advance, g, impl_->coords))));
  return base;
}

int FontData::verticalOriginY(GlyphId g) const {
  if (!impl_) return metrics_.ascent;
  const detail::FontShared& s = *impl_->s;
  if (s.ft.vorg.valid()) {
    int y = s.ft.vorg.originY(g);
    if (impl_->varying() && s.vvar.has(MetricsVariations::Kind::VerticalOrigin))
      y += static_cast<int>(std::lround(s.vvar.delta(MetricsVariations::Kind::VerticalOrigin, g, impl_->coords)));
    return y;
  }
  if (s.ft.vmtx.valid()) return static_cast<int>(std::lround(glyphBounds(g).bottom())) + s.ft.vmtx.bearing(g);  // y up: bottom() is yMax
  return metrics_.ascent;
}

// --- outlines ---------------------------------------------------------------------------------------------------

const gfx::Path& FontData::outline(GlyphId g) const {
  static const gfx::Path empty;
  if (!impl_) return empty;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->outlines.find(g);
    if (it != impl_->outlines.end()) return it->second;
  }
  const detail::FontShared& s = *impl_->s;
  gfx::Path path;
  if (g < glyphCount_) {
    if (s.glyf.valid()) {
      GlyphOutline o;
      if (s.glyf.load(g, impl_->glyfContext(metrics_), o)) GlyfTable::toPath(o, path);
    } else if (s.cff2) {
      s.cff2->outline(g, impl_->coords, path);
    } else if (s.cff) {
      s.cff->outline(g, path);
    }
  }
  if (!path.isFinite()) path.clear();
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->outlines.emplace(g, std::move(path)).first->second;
}

gfx::Rect FontData::glyphBounds(GlyphId g) const { return outline(g).bounds(); }

// --- color glyphs ----------------------------------------------------------------------------------------------------
// COLRv0/v1 + CPAL (opentype/color.h) and sbix / CBDT+CBLC bitmaps (opentype/bitmap_glyphs.h) are built on first use
// from this face's tables. SVG-in-OpenType glyphs are rendered by the svg module (opentype/svg_glyphs.h), not here.

const ColorGlyphs* FontData::colorGlyphs() const {
  if (!impl_) return nullptr;
  std::call_once(impl_->colorOnce, [&] {
    if (!hasTable(makeTag('C', 'O', 'L', 'R'))) return;
    ColorGlyphs::Source src;
    src.colr = table(makeTag('C', 'O', 'L', 'R'));
    src.cpal = table(makeTag('C', 'P', 'A', 'L'));
    src.glyphCount = glyphCount_;
    src.unitsPerEm = unitsPerEm();
    src.outline = [this](GlyphId g) -> const gfx::Path& { return outline(g); };
    src.normalizedCoords = normalizedCoordinates();
    impl_->colorGlyphs = ColorGlyphs::create(std::move(src));
  });
  return impl_->colorGlyphs.get();
}

const BitmapGlyphs* FontData::bitmapGlyphs() const {
  if (!impl_) return nullptr;
  std::call_once(impl_->bitmapOnce, [&] {
    bool sbix = hasTable(makeTag('s', 'b', 'i', 'x')), cbdt = hasTable(makeTag('C', 'B', 'D', 'T')) && hasTable(makeTag('C', 'B', 'L', 'C'));
    if (sbix || cbdt)
      impl_->bitmapGlyphs = BitmapGlyphs::create(table(makeTag('s', 'b', 'i', 'x')), glyphCount_, table(makeTag('C', 'B', 'L', 'C')), table(makeTag('C', 'B', 'D', 'T')));
  });
  return impl_->bitmapGlyphs.get();
}

bool FontData::hasColorGlyph(GlyphId g) const {
  if (const ColorGlyphs* c = colorGlyphs()) {
    if (c->hasGlyph(g)) return true;
  }
  const BitmapGlyphs* b = bitmapGlyphs();
  return b && b->hasGlyph(g);
}

RefPtr<gfx::Bitmap> FontData::colorBitmap(GlyphId g, float pixelSize, float* scaleOut, gfx::Point* offsetOut) const {
  const BitmapGlyphs* b = bitmapGlyphs();
  if (!b || !(pixelSize > 0) || !std::isfinite(pixelSize)) return nullptr;
  uint32_t sizeKey;
  std::memcpy(&sizeKey, &pixelSize, sizeof sizeKey);
  std::lock_guard<std::mutex> lock(impl_->mutex);
  auto key = std::make_pair(g, sizeKey);
  auto it = impl_->bitmaps.find(key);
  if (it == impl_->bitmaps.end()) {
    if (impl_->bitmaps.size() >= 512) impl_->bitmaps.clear();  // bounded: decoded emoji are tens of KB each
    it = impl_->bitmaps.emplace(key, b->glyph(g, pixelSize)).first;
  }
  if (!it->second || !it->second->bitmap) return nullptr;
  if (scaleOut) *scaleOut = it->second->scale;
  if (offsetOut) *offsetOut = it->second->offset;
  return it->second->bitmap;
}

std::vector<ColorGlyphLayer> FontData::colorLayers(GlyphId g) const {
  const ColorGlyphs* c = colorGlyphs();
  return c ? c->layersV0(g) : std::vector<ColorGlyphLayer>();
}

gfx::Color FontData::paletteColor(int palette, int index) const {
  const ColorGlyphs* c = colorGlyphs();
  return c ? c->paletteColor(palette, index) : gfx::Color::black();
}

bool FontData::paintColorGlyph(GlyphId g, gfx::ExtCanvas& canvas, float pixelSize, gfx::Color foreground) const {
  const ColorGlyphs* c = colorGlyphs();
  return c && c->paint(g, canvas, pixelSize, foreground);
}

// --- variable-font instances ------------------------------------------------------------------------------------------

RefPtr<FontData> FontData::instance(const std::vector<std::pair<uint32_t, float>>& requested) const {
  if (!impl_ || !impl_->s->haveFvar) return RefPtr<FontData>(const_cast<FontData*>(this));
  const detail::FontShared& s = *impl_->s;
  NormalizedCoords nc = normalizeCoordinates(s.fvar, &s.avar, requested);
  if (allZero(nc) && !impl_->varying()) return RefPtr<FontData>(const_cast<FontData*>(this));

  auto font = adoptRef(new FontData());
  font->storage_ = storage_;
  font->path_ = path_;
  font->faceIndex_ = faceIndex_;
  font->glyphCount_ = glyphCount_;
  font->axes_ = axes_;
  font->namedInstances_ = namedInstances_;
  font->impl_ = std::make_unique<Impl>();
  font->impl_->s = impl_->s;
  font->impl_->coords = allZero(nc) ? NormalizedCoords() : nc;
  if (!allZero(nc)) font->impl_->variator = std::make_unique<detail::GvarVariator>(s.gvar, font->impl_->coords);

  // Effective user coordinates: every axis, clamped, defaults for the unspecified. The default master has none
  // (coordinates() empty, the base identity), so equal coordinates give equal ids whichever font instance() was called on.
  uint64_t h = fnv(14695981039346656037ULL, reinterpret_cast<const uint8_t*>(&s.baseId), sizeof s.baseId);
  for (const FvarAxis& a : s.fvar.axes()) {
    if (allZero(nc)) break;
    float v = a.defaultValue;
    for (auto it = requested.rbegin(); it != requested.rend(); ++it)
      if (it->first == a.tag && std::isfinite(it->second)) {
        v = std::max(a.minValue, std::min(a.maxValue, it->second));
        break;
      }
    font->coordinates_.emplace_back(a.tag, v);
    h = fnv(h, reinterpret_cast<const uint8_t*>(&a.tag), sizeof a.tag);
    h = fnv(h, reinterpret_cast<const uint8_t*>(&v), sizeof v);
  }
  font->uniqueId_ = allZero(nc) ? s.baseId : h;
  if (allZero(nc)) font->coordinates_.clear();

  font->style_ = s.baseStyle;
  applyAxisStyle(font->style_, font->coordinates_);
  font->metrics_ = s.baseMetrics;
  if (s.mvar.valid() && !allZero(nc)) {  // §MVAR value tags
    auto d = [&](const char* t) { return static_cast<int>(std::lround(s.mvar.delta(makeTag(t[0], t[1], t[2], t[3]), nc))); };
    FontMetrics& m = font->metrics_;
    m.ascent += d("hasc");
    m.descent -= d("hdsc");  // hdsc moves the (negative) descender; descent is its negation
    m.lineGap += d("hlgp");
    m.verticalAscent += d("vasc");
    m.verticalDescent -= d("vdsc");
    m.xHeight += d("xhgt");
    m.capHeight += d("cpht");
    m.underlinePosition += d("undo");
    m.underlineThickness += d("unds");
    m.strikeoutPosition += d("stro");
    m.strikeoutThickness += d("strs");
  }
  return font;
}

}  // namespace web::fonts
