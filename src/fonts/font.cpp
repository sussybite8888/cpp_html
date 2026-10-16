// Owner: fonts-database. Font, FontList and FontCache.
// Split out of fonts_stub.cpp by w0-lower-modules (moved, then extended with the ARCHITECTURE.md §3.7 contracts).
#include <algorithm>
#include <cmath>
#include "base/assert.h"
#include "base/log.h"
#include "base/utf.h"
#include "fonts/font.h"
#include "fonts/font_database.h"
#include "unicode/properties.h"

namespace web::fonts {

// --- Font -------------------------------------------------------------------------

Font::Font(RefPtr<FontData> data, float size, FontSynthesis synthesis, std::optional<MetricsOverride> metricsOverride)
    : data_(std::move(data)), size_(size), synthesis_(synthesis), override_(metricsOverride) {
  const FontMetrics& m = data_->metrics();
  float sizeAdjust = override_ ? override_->sizeAdjust : 1.0f;
  scale_ = size_ * sizeAdjust / static_cast<float>(m.unitsPerEm);
  // Blink (SimpleFontData::PlatformInit on Mac): ascent and descent are
  // rounded; line gap is rounded; lineSpacing is their sum.
  metrics_.ascent = std::round(m.ascent * scale_);
  metrics_.descent = std::round(m.descent * scale_);
  metrics_.lineGap = std::round(m.lineGap * scale_);
  if (override_) {  // @font-face ascent-override / descent-override / line-gap-override (fractions of the size)
    if (override_->ascent) metrics_.ascent = std::round(*override_->ascent * size_);
    if (override_->descent) metrics_.descent = std::round(*override_->descent * size_);
    if (override_->lineGap) metrics_.lineGap = std::round(*override_->lineGap * size_);
  }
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
  // Text-control sizing and canvas TextMetrics baselines. The stub accepts any
  // positive OS/2 average width; fonts-database applies Blink's exclusion list.
  metrics_.avgCharWidth = m.avgCharWidth * scale_;
  metrics_.maxCharWidth = m.maxCharWidth * scale_;
  metrics_.hasValidAvgCharWidth = m.avgCharWidth > 0;
  metrics_.ideographicBaseline = -metrics_.descent;
  metrics_.hangingBaseline = metrics_.ascent * 0.8f;
  uniqueId_ = data_->uniqueId() ^ (static_cast<uint64_t>(size_ * 64) << 1) ^ (synthesis_.bold ? 1 : 0) ^ (synthesis_.italic ? 2 : 0);
  if (override_) {
    auto mix = [&](float v) { uniqueId_ = uniqueId_ * 1099511628211ull ^ static_cast<uint64_t>(static_cast<int64_t>(v * 4096)); };
    mix(override_->sizeAdjust);
    mix(override_->ascent.value_or(-1));
    mix(override_->descent.value_or(-1));
    mix(override_->lineGap.value_or(-1));
  }
}

const gfx::Path& Font::glyphPath(GlyphId g) const {
  auto it = pathCache_.find(g);
  if (it != pathCache_.end()) return it->second;
  gfx::AffineTransform xf(scale_, 0, 0, -scale_, 0, 0);  // flip y
  if (synthesis_.italic) xf = xf * gfx::AffineTransform(1, 0, synthesis_.obliqueSkew, 1, 0, 0);
  gfx::Path p = data_->outline(g).transformed(xf);
  return pathCache_.emplace(g, std::move(p)).first->second;
}

gfx::Rect Font::glyphBoundsPx(GlyphId g) const { return glyphPath(g).bounds(); }

// --- FontList / FontCache ----------------------------------------------------------

namespace {
RefPtr<Font> makeFontFor(const FaceRecord& rec, const FontDescription& desc) {
  RefPtr<FontData> data = FontDatabase::instance().load(rec, desc.variations);
  if (!data) return nullptr;
  bool synthBold = desc.synthesizeBold && desc.weight >= 600 && rec.weight < 600;
  bool synthItalic = desc.synthesizeItalic && desc.style != FontStyle::Normal && rec.style == FontStyle::Normal;
  FontSynthesis synthesis;
  synthesis.bold = synthBold;
  synthesis.italic = synthItalic;
  synthesis.obliqueSkew = std::tan(desc.obliqueAngle * 3.14159265f / 180);
  std::optional<MetricsOverride> override;
  if (desc.sizeAdjust != 1) {  // @font-face size-adjust descriptor
    override = MetricsOverride{};
    override->sizeAdjust = desc.sizeAdjust;
  }
  return FontCache::instance().font(data, desc.computedSize, synthesis, override);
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

RefPtr<Font> FontList::fontForCluster(StringView cluster, unicode::Script script, EmojiPresentation, const String&) {
  // Wave-0 stub: the first family covering the cluster's first code point.
  size_t i = 0;
  uint32_t cp = cluster.empty() ? 0 : decodeUtf16(cluster, i);
  return fontForCodePoint(cp, script);
}

bool FontList::isLoadingFallback(const Font&) const { return false; }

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

// FontDescription is the FontCache key: every field takes part.
static std::string descriptionKey(const FontDescription& d) {
  std::string key;
  auto add = [&](auto v) { key += std::to_string(v) + "|"; };
  for (const String& f : d.families) key += f.toUtf8() + ",";
  key += "|";
  add(d.specifiedSize); add(d.computedSize); add(d.weight); add(d.width); add(static_cast<int>(d.style)); add(d.obliqueAngle);
  key += d.locale.toUtf8() + "|";
  for (auto& [tag, v] : d.variations) key += std::to_string(tag) + "=" + std::to_string(v) + ";";
  key += "|";
  for (const Feature& f : d.featureSettings) key += std::to_string(f.tag) + "=" + std::to_string(f.value) + ";";
  key += "|";
  const auto& l = d.variantLigatures;
  add(static_cast<int>(l.common)); add(static_cast<int>(l.discretionary)); add(static_cast<int>(l.historical)); add(static_cast<int>(l.contextual));
  add(static_cast<int>(d.variantCaps));
  const auto& n = d.variantNumeric;
  add(static_cast<int>(n.figure)); add(static_cast<int>(n.spacing)); add(static_cast<int>(n.fraction)); add(n.ordinal); add(n.slashedZero);
  const auto& e = d.variantEastAsian;
  add(static_cast<int>(e.variant)); add(static_cast<int>(e.width)); add(e.ruby);
  const auto& a = d.variantAlternates;
  add(a.historicalForms);
  for (const std::optional<uint32_t>& v : {a.stylistic, a.swash, a.ornaments, a.annotation}) add(v ? static_cast<int64_t>(*v) : -1);
  for (uint32_t v : a.styleset) key += "s" + std::to_string(v);
  for (uint32_t v : a.characterVariant) key += "c" + std::to_string(v);
  key += "|";
  add(static_cast<int>(d.variantPosition)); add(static_cast<int>(d.variantEmoji)); add(static_cast<int>(d.kerning));
  add(static_cast<int>(d.opticalSizing)); key += d.paletteName.toUtf8() + "|"; add(d.sizeAdjust);
  add(d.fontSizeAdjust ? *d.fontSizeAdjust : -1.0f);
  add(d.synthesizeBold); add(d.synthesizeItalic); add(d.synthesisSmallCaps); add(d.synthesisPosition);
  add(static_cast<int>(d.textRendering)); add(static_cast<int>(d.orientation));
  return key;
}

FontCache::FontCache() : impl_(std::make_unique<Impl>()) {}

FontCache& FontCache::instance() {
  static FontCache* cache = new FontCache();
  return *cache;
}

RefPtr<Font> FontCache::font(RefPtr<FontData> data, float size, FontSynthesis synthesis,
                             std::optional<MetricsOverride> metricsOverride) {
  std::string key = std::to_string(data->uniqueId()) + "/" + std::to_string(size) + (synthesis.bold ? "b" : "") +
                    (synthesis.italic ? "i" + std::to_string(synthesis.obliqueSkew) : "");
  if (metricsOverride) {
    key += "/o" + std::to_string(metricsOverride->sizeAdjust);
    for (const std::optional<float>& v : {metricsOverride->ascent, metricsOverride->descent, metricsOverride->lineGap})
      key += v ? "," + std::to_string(*v) : ",-";
  }
  auto it = impl_->fonts.find(key);
  if (it != impl_->fonts.end()) return it->second;
  auto f = makeRef<Font>(std::move(data), size, synthesis, metricsOverride);
  impl_->fonts[key] = f;
  return f;
}

RefPtr<FontList> FontCache::fontList(const FontDescription& desc, WebFontProvider*) {
  std::string key = descriptionKey(desc) + "|" + std::to_string(impl_->webFontGeneration);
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

}  // namespace web::fonts
