// Owner: fonts-database. Font (scaled metrics), FontList (CSS family list + per-cluster fallback) and FontCache.
#include "fonts/font.h"

#include <algorithm>
#include <cmath>

#include "base/assert.h"
#include "base/log.h"
#include "base/utf.h"
#include "fonts/font_database.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"

namespace web::fonts {

// --- Font -------------------------------------------------------------------------

namespace {

// Blink's HasValidAvgCharWidth exclusion list (LayoutTextControl): families whose OS/2 xAvgCharWidth is unusable for
// text-control sizing. For these (and fonts without an average width) the control uses the advance of '0'.
bool avgCharWidthExcluded(const std::string& family) {
  static const char* const kExcluded[] = {
      "American Typewriter", "Arial Hebrew", "Chalkboard", "Cochin", "Corsiva Hebrew", "Courier", "Euphemia UCAS", "Geneva", "Gill Sans",
      "Hei", "Helvetica", "Hoefler Text", "InaiMathi", "Kai", "Lucida Grande", "Marker Felt", "Monaco", "Mshtakan", "New Peninim MT",
      "Osaka", "Raanana", "STHeiti", "Symbol", "Times", "Apple Braille", "Apple LiGothic", "Apple LiSung", "Apple Symbols", "AppleGothic",
      "AppleMyungjo", "#GungSeo", "#HeadLineA", "#PCMyungjo", "#PilGi"};
  for (const char* e : kExcluded)
    if (family == e) return true;
  return false;
}

// The families whose ascent Blink inflates on macOS (SimpleFontData::PlatformInit, kept from WebKit): without it
// 16px Helvetica would have ascent 12 instead of Chrome's 14.
bool ascentAdjustedFamily(const std::string& family) { return family == "Times" || family == "Helvetica" || family == "Courier"; }

}  // namespace

Font::Font(RefPtr<FontData> data, float size, FontSynthesis synthesis, std::optional<MetricsOverride> metricsOverride, String cssFamily)
    : data_(std::move(data)), size_(size), synthesis_(synthesis), override_(metricsOverride) {
  const FontMetrics& m = data_->metrics();
  const std::string family = data_->styleInfo().family.toUtf8();
  float sizeAdjust = override_ ? override_->sizeAdjust : 1.0f;
  scale_ = size_ * sizeAdjust / static_cast<float>(m.unitsPerEm);
  // Chrome on macOS (SimpleFontData::PlatformInit over Skia's CoreText scaler = CTFontGetAscent/Descent/Leading):
  // hhea always (OS/2 USE_TYPO_METRICS ignored, verified with the ProbeTypo web font in metrics.chrome.json), each
  // value rounded to an integer, except that ascent and descent stay unrounded for tiny fonts (-ascent < 3 or
  // ascent + descent < 2, Blink's subpixel_ascent_descent). Times, Helvetica and Courier get
  // round(0.15 * (ascent + descent)) added to the rounded ascent.
  // CoreText quantizes the per-em metrics of TrueType-outline fonts to 16.16 fixed point (Optima's 0.025 em gap is
  // really 1638/65536 and scales to 2.4994 px at 100px); CFF fonts are not quantized.
  const bool quantize = !data_->isCff();
  auto scaled = [&](float v) {
    float em = v / static_cast<float>(m.unitsPerEm);
    if (quantize) em = std::round(em * 65536.0f) / 65536.0f;
    return em * size_ * sizeAdjust;
  };
  const float rawAscent = scaled(static_cast<float>(m.ascent));
  const float rawDescent = scaled(static_cast<float>(m.descent));
  const float rawGap = scaled(static_cast<float>(m.lineGap));
  if (rawAscent < 3 || rawAscent + rawDescent < 2) {
    metrics_.ascent = rawAscent;
    metrics_.descent = rawDescent;
  } else {
    metrics_.ascent = std::round(rawAscent);
    metrics_.descent = std::round(rawDescent);
    if (ascentAdjustedFamily(family)) metrics_.ascent += std::round(0.15f * (metrics_.ascent + metrics_.descent));
  }
  // lroundf semantics (halves up). Optima at 100px has a nominal 2.5 px gap, but the 16.16 quantization above makes it
  // 2.4994 px, so it rounds down and Chrome's line box is 121 (92 + 27 + 2).
  metrics_.lineGap = std::round(rawGap);
  if (override_) {
    // @font-face ascent-override / descent-override / line-gap-override (CSS Fonts 5 section 2.2-2.4): fractions of the used
    // font size, which size-adjust has already scaled (Chrome: ascent-override 80% with size-adjust 120% at 24px is 23.04px).
    const float adjusted = size_ * sizeAdjust;
    if (override_->ascent) metrics_.ascent = std::round(*override_->ascent * adjusted);
    if (override_->descent) metrics_.descent = std::round(*override_->descent * adjusted);
    if (override_->lineGap) metrics_.lineGap = std::round(*override_->lineGap * adjusted);
  }
  // FontMetrics::SetLineSpacing(lroundf(ascent) + lroundf(descent) + lroundf(lineGap)).
  metrics_.lineSpacing = std::round(metrics_.ascent) + std::round(metrics_.descent) + std::round(metrics_.lineGap);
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
  // Text-control sizing (LayoutTextControl::PreferredContentLogicalWidth): OS/2 xAvgCharWidth and hhea
  // advanceWidthMax, unrounded; consumers add maxCharWidth - avgCharWidth only when hasValidAvgCharWidth.
  metrics_.avgCharWidth = m.avgCharWidth * scale_;
  metrics_.maxCharWidth = m.maxCharWidth * scale_;
  metrics_.hasValidAvgCharWidth = m.avgCharWidth > 0 && !avgCharWidthExcluded(cssFamily.toUtf8());
  // Canvas TextMetrics baselines (verified against measureText in metrics.chrome.json): ideographic = -descent,
  // hanging = 0.8 * ascent, both from the rounded metrics.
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

float Font::syntheticBoldExtra() const {
  if (!synthesis_.bold) return 0;
  // SkScalerContext fake bold: scale = interp(size; 9 -> 1/24, 36 -> 1/32), clamped outside; extra = size * scale.
  constexpr float kAt9 = 1.0f / 24.0f, kAt36 = 1.0f / 32.0f;
  float t = std::clamp((size_ - 9.0f) / (36.0f - 9.0f), 0.0f, 1.0f);
  return size_ * (kAt9 + (kAt36 - kAt9) * t);
}

// --- FontList -----------------------------------------------------------------------

namespace {

constexpr uint32_t kZwj = 0x200D, kZwnj = 0x200C, kVs15 = 0xFE0E, kVs16 = 0xFE0F, kKeycap = 0x20E3;

bool isRegionalIndicator(uint32_t cp) { return cp >= 0x1F1E6 && cp <= 0x1F1FF; }
bool isTagChar(uint32_t cp) { return cp >= 0xE0020 && cp <= 0xE007F; }

// A code point a font need not cover: HarfBuzz treats default-ignorable characters (ZWJ, variation selectors, tag
// characters, ...) as invisible when the font lacks them, so they never send a cluster to the next font.
bool needsGlyph(uint32_t cp) {
  if (cp == kZwj || cp == kZwnj || cp == kVs15 || cp == kVs16) return false;
  if (isTagChar(cp)) return false;
  if (unicode::isDefaultIgnorable(cp) || unicode::isVariationSelector(cp)) return false;
  return true;
}

// Skia's fake italic is exactly 1/4 (-0.25 skew); oblique with an explicit angle uses its tangent.
float syntheticSkew(const FontDescription& desc) {
  if (desc.style == FontStyle::Oblique && std::fabs(desc.obliqueAngle - 14) > 0.01f) return std::tan(desc.obliqueAngle * 3.14159265f / 180);
  return 0.25f;
}

String firstFamily(const FontDescription& desc) { return desc.families.empty() ? String() : desc.families.front(); }

RefPtr<Font> makeFontFor(const FaceRecord& rec, const FontDescription& desc) {
  FontDatabase& db = FontDatabase::instance();
  std::vector<std::pair<uint32_t, float>> variations;
  // Automatic optical size: font-optical-sizing: auto sets opsz to the used font size in CSS px (CSS Fonts 4 5.5.3).
  if (desc.opticalSizing == FontOpticalSizing::Auto)
    for (const VariationAxis& ax : rec.axes)
      if (ax.tag == makeTag('o', 'p', 's', 'z')) variations.emplace_back(ax.tag, std::clamp(desc.computedSize, ax.minValue, ax.maxValue));
  // system-ui (SF): the weight is the wght coordinate of the variable file; the named instance only picks Regular/Bold.
  if (rec.isHidden && rec.isVariable && rec.path.find("/SFNS") != std::string::npos)
    for (const VariationAxis& ax : rec.axes)
      if (ax.tag == makeTag('w', 'g', 'h', 't')) variations.emplace_back(ax.tag, std::clamp(static_cast<float>(desc.weight), ax.minValue, ax.maxValue));
  for (const auto& v : desc.variations) {
    auto it = std::find_if(variations.begin(), variations.end(), [&](const auto& e) { return e.first == v.first; });
    if (it != variations.end()) it->second = v.second;
    else variations.push_back(v);
  }
  RefPtr<FontData> data = db.load(rec, variations);
  if (!data) return nullptr;
  // font_cache_mac.mm: synthetic bold when the requested AppKit weight is bold (CSS >= 600) and the face's is not
  // (< 7); synthetic italic when an italic/oblique style is requested and the face lacks the italic trait.
  FontSynthesis synthesis;
  synthesis.bold = desc.synthesizeBold && desc.weight >= 600 && rec.appKitWeight < 7;
  synthesis.italic = desc.synthesizeItalic && desc.style != FontStyle::Normal && !(rec.appKitTraits & 1);
  synthesis.obliqueSkew = syntheticSkew(desc);
  std::optional<MetricsOverride> override;
  if (desc.sizeAdjust != 1) {  // @font-face size-adjust descriptor
    override = MetricsOverride{};
    override->sizeAdjust = desc.sizeAdjust;
  }
  return FontCache::instance().font(data, desc.computedSize, synthesis, override, firstFamily(desc));
}

// A web font returned by the provider. CSS Fonts 4 section 5.4: synthesis follows the face's @font-face descriptors (a
// regular file declared `font-weight: 700` or `100 900` is not emboldened, one declared `normal` is), not the file's own
// OS/2 values; without descriptors (a provider that only returns font data) the file decides.
RefPtr<Font> makeWebFont(RefPtr<FontData> data, const FontDescription& desc, std::optional<MetricsOverride> override,
                         const std::optional<WebFontSegment::FaceStyle>& faceStyle = std::nullopt) {
  const FontStyleInfo& info = data->styleInfo();
  const float faceWeight = faceStyle ? faceStyle->weightMax : static_cast<float>(info.weight);
  const bool faceItalic = faceStyle ? faceStyle->italicCapable : (info.italic || info.oblique);
  FontSynthesis synthesis;
  synthesis.bold = desc.synthesizeBold && desc.weight >= 600 && faceWeight < 600;
  synthesis.italic = desc.synthesizeItalic && desc.style != FontStyle::Normal && !faceItalic;
  synthesis.obliqueSkew = syntheticSkew(desc);
  if (desc.sizeAdjust != 1) {
    if (!override) override = MetricsOverride{};
    override->sizeAdjust = desc.sizeAdjust;
  }
  return FontCache::instance().font(std::move(data), desc.computedSize, synthesis, override, firstFamily(desc));
}

}  // namespace

std::vector<WebFontSegment> WebFontProvider::matchWebFonts(const FontDescription& desc, const String& family) {
  std::vector<WebFontSegment> out;
  bool stillLoading = false;
  WebFontSegment segment;
  if (RefPtr<FontData> data = matchWebFont(desc, family, stillLoading)) {
    segment.state = WebFontSegment::State::Loaded;
    segment.data = std::move(data);
    segment.metricsOverride = metricsOverrideFor(desc, family);
    out.push_back(std::move(segment));
  } else if (stillLoading) {
    segment.state = WebFontSegment::State::Blocking;
    out.push_back(std::move(segment));
  }
  return out;
}

FontList::FontList(FontDescription description) : FontList(std::move(description), nullptr) {}

FontList::FontList(FontDescription description, WebFontProvider* webFonts) : description_(std::move(description)) {
  FontDatabase& db = FontDatabase::instance();
  std::vector<size_t> pendingLoading;  // positions in entries_ where a still-loading web font's stand-in goes
  for (const String& family : description_.families) {
    if (webFonts) {
      std::vector<WebFontSegment> segments = webFonts->matchWebFonts(description_, family);
      if (segments.size() == 1 && segments[0].ranges.empty()) {
        // One face for every code point: resolved now (the load of an unloaded face starts here).
        WebFontSegment seg = std::move(segments[0]);
        if (seg.state == WebFontSegment::State::Unloaded && seg.request) seg = seg.request();
        if (seg.state == WebFontSegment::State::Loaded && seg.data) {
          Entry e;
          e.font = makeWebFont(seg.data, description_, seg.metricsOverride, seg.faceStyle);
          entries_.push_back(std::move(e));
          continue;
        }
        if (seg.state == WebFontSegment::State::Blocking) {
          pendingLoading.push_back(entries_.size());
          continue;  // the stand-in is added below, once the rest of the list is known
        }
      } else if (!segments.empty()) {
        // CSS Fonts 4 section 5.2: faces split by unicode-range. Each cluster picks its segment (webFontFor), and a
        // segment's load starts the first time text in its range needs it.
        Entry e;
        e.segmentFonts.resize(segments.size());
        for (size_t i = 0; i < segments.size(); ++i) {
          WebFontSegment& seg = segments[i];
          if (seg.state != WebFontSegment::State::Loaded || !seg.data) continue;
          e.segmentFonts[i] = makeWebFont(seg.data, description_, seg.metricsOverride, seg.faceStyle);
          if (!e.font || (seg.covers('a') && !segments[0].covers('a'))) e.font = e.segmentFonts[i];
        }
        e.segments = std::move(segments);
        entries_.push_back(std::move(e));
        continue;
      }
    }
    const FaceRecord* rec = db.matchStyle(db.facesForFamily(family, description_), description_);
    if (!rec) continue;
    Entry e;
    e.face = rec;
    e.font = makeFontFor(*rec, description_);
    entries_.push_back(std::move(e));
  }
  auto usable = [&]() {
    for (const Entry& e : entries_)
      if (e.font) return true;
    return false;
  };
  if (!usable()) {
    // No family produced a font: the locale's standard font (Blink's last-resort fallback: Times, or Hiragino /
    // PingFang / ...), then the other defaults. These entries are substitutes: the Chrome-parity selection of
    // faceNameForCluster ignores them while a real family exists. A standard font whose file cannot be loaded still
    // gets an entry (without a Font) so that selection by name stays Chrome's; the first loadable one ends the search.
    for (const String& name : {FontDatabase::standardFamilyName(description_.locale), String("Times"), String("Helvetica"), String("Arial"), String("Geneva")}) {
      const FaceRecord* rec = db.matchStyle(db.facesForFamily(name, description_), description_);
      if (!rec) continue;
      Entry e;
      e.face = rec;
      e.font = makeFontFor(*rec, description_);
      e.substitute = true;
      bool loaded = e.font != nullptr;
      entries_.push_back(std::move(e));
      if (loaded) break;
    }
  }
  if (!usable()) {
    // No installed font at all (sandbox, missing font directory): the built-in last-resort font keeps primaryFont()
    // valid so layout and painting never dereference nothing.
    LOG(Warning) << "no system fonts found; using the built-in last-resort font";
    if (RefPtr<FontData> builtin = FontDatabase::builtinFont()) {
      Entry e;
      e.font = FontCache::instance().font(builtin, description_.computedSize, FontSynthesis());
      e.substitute = true;
      entries_.push_back(std::move(e));
    }
  }
  // A web font in its block period: layout uses the fallback's metrics, paint draws it transparent. The stand-in is a
  // distinct copy of the font that takes the family's place (the next family, or the standard font).
  if (!entries_.empty())
    for (size_t k = pendingLoading.size(); k-- > 0;) {
      size_t at = pendingLoading[k], src = std::min(at, entries_.size() - 1);
      while (src + 1 < entries_.size() && !entries_[src].font) ++src;
      if (!entries_[src].font) continue;
      Entry copy = entries_[src];
      copy.font = makeRef<Font>(copy.font->dataRef(), copy.font->size(), copy.font->synthesis(), copy.font->metricsOverride(), firstFamily(description_));
      copy.loadingStandIn = true;
      entries_.insert(entries_.begin() + static_cast<long>(at), std::move(copy));
    }
  for (const Entry& e : entries_)
    if (e.font) {
      fonts_.push_back(e.font);
      faces_.push_back(e.face);
    }
}

const Font& FontList::primaryFont() const {
  if (!fonts_.empty()) return *fonts_.front();
  // Only reachable if even the built-in font failed to load (a bug): fail loudly instead of returning garbage.
  CHECK_MSG(false, "FontList has no fonts and the built-in font did not load");
  return *fonts_.front();
}

bool FontList::isLoadingFallback(const Font& font) const {
  for (const Entry& e : entries_) {
    if (e.loadingStandIn && e.font.get() == &font) return true;
    if (e.standIn.get() == &font) return true;
  }
  return false;
}

// The stand-in for text whose web font segment is in its block period: a distinct copy of the font that takes the
// family's place (the next family with a font, else the first font of the list), so layout uses the fallback's metrics
// and paint draws it transparent (CSS Fonts 4 section 4.7 "block period").
RefPtr<Font> FontList::standInFor(size_t entryIndex) {
  Entry& e = entries_[entryIndex];
  if (e.standIn) return e.standIn;
  RefPtr<Font> source;
  for (size_t i = entryIndex + 1; i < entries_.size() && !source; ++i)
    if (entries_[i].font && !entries_[i].loadingStandIn) source = entries_[i].font;
  if (!source && !fonts_.empty()) source = fonts_.front();
  if (!source) return nullptr;
  e.standIn = makeRef<Font>(source->dataRef(), source->size(), source->synthesis(), source->metricsOverride(), firstFamily(description_));
  return e.standIn;
}

RefPtr<Font> FontList::segmentFont(Entry& e, size_t index) {
  if (!e.segmentFonts[index]) {
    const WebFontSegment& seg = e.segments[index];
    if (seg.state == WebFontSegment::State::Loaded && seg.data)
      e.segmentFonts[index] = makeWebFont(seg.data, description_, seg.metricsOverride, seg.faceStyle);
  }
  return e.segmentFonts[index];
}

// CSS Fonts 4 section 5.2: among the faces of the family whose unicode-range contains the cluster, the highest
// priority (last declared) that is loaded and has the glyphs wins; the first one still in its block period makes the text
// invisible (the stand-in). A face nobody asked for yet is loaded now. `lenientBase` accepts a segment that has only the
// cluster's first code point (a base plus marks split across subsets).
RefPtr<Font> FontList::webFontFor(size_t entryIndex, const std::vector<uint32_t>& needed, bool lenientBase) {
  Entry& e = entries_[entryIndex];
  for (size_t i = 0; i < e.segments.size(); ++i) {
    WebFontSegment* seg = &e.segments[i];
    bool inRange = lenientBase ? seg->covers(needed[0]) : std::all_of(needed.begin(), needed.end(), [&](uint32_t cp) { return seg->covers(cp); });
    if (!inRange) continue;
    if (seg->state == WebFontSegment::State::Unloaded && seg->request) {
      WebFontSegment updated = seg->request();
      e.segments[i] = std::move(updated);
      seg = &e.segments[i];
    }
    switch (seg->state) {
      case WebFontSegment::State::Loaded: {
        RefPtr<Font> font = segmentFont(e, i);
        if (!font) break;
        bool covered = true;
        for (uint32_t cp : lenientBase ? std::vector<uint32_t>{needed[0]} : needed) covered = covered && font->data().hasGlyphFor(cp);
        if (covered) return font;
        break;
      }
      case WebFontSegment::State::Blocking: {
        RefPtr<Font> standIn = standInFor(entryIndex);
        if (standIn) return standIn;
        break;
      }
      default: break;
    }
  }
  return nullptr;
}

String FontList::postScriptNameFor(const Font& font) const {
  for (const Entry& e : entries_)
    if (e.font.get() == &font) return e.face ? e.face->postScriptName : font.data().styleInfo().postScriptName;
  auto it = fallbackFaces_.find(&font);
  if (it != fallbackFaces_.end() && it->second) return it->second->postScriptName;
  return font.data().styleInfo().postScriptName;
}

namespace {

// UTS #51 presentation of a cluster: explicit selectors win, then sequence structure, then the first code point's
// Emoji_Presentation property; font-variant-emoji can force either side for emoji-capable code points.
EmojiPresentation resolvePresentation(const std::vector<uint32_t>& cps, EmojiPresentation requested, FontVariantEmoji variant) {
  bool vs15 = false, vs16 = false, zwj = false, keycap = false, modifier = false, flag = false, anyEmoji = false;
  for (uint32_t cp : cps) {
    if (cp == kVs15) vs15 = true;
    else if (cp == kVs16) vs16 = true;
    else if (cp == kZwj) zwj = true;
    else if (cp == kKeycap) keycap = true;
    else if (unicode::isEmojiModifier(cp)) modifier = true;
    else if (isRegionalIndicator(cp)) flag = true;
    if (unicode::isEmoji(cp) || unicode::isExtendedPictographic(cp)) anyEmoji = true;
  }
  if (vs15) return EmojiPresentation::Text;
  if (vs16 || keycap || modifier || flag || (zwj && anyEmoji)) return EmojiPresentation::Emoji;
  if (requested != EmojiPresentation::Default) return requested;
  uint32_t first = cps.empty() ? 0 : cps[0];
  switch (variant) {
    case FontVariantEmoji::Text:
      if (anyEmoji) return EmojiPresentation::Text;
      break;
    case FontVariantEmoji::Emoji:
      if (anyEmoji) return EmojiPresentation::Emoji;
      break;
    default: break;
  }
  return unicode::isEmojiPresentation(first) ? EmojiPresentation::Emoji : EmojiPresentation::Default;
}

}  // namespace

// The font-selection core, shared by fontForCluster (renderable fonts only) and faceNameForCluster (Chrome's own
// choice, including fonts whose outlines we cannot read).
void FontList::rememberFallback(const FaceRecord* face) {
  runFallbacks_.erase(std::remove(runFallbacks_.begin(), runFallbacks_.end(), face), runFallbacks_.end());
  runFallbacks_.insert(runFallbacks_.begin(), face);
  if (runFallbacks_.size() > 3) runFallbacks_.pop_back();
}

FontList::Choice FontList::choose(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale, bool renderableOnly) {
  Choice choice;
  std::vector<uint32_t> cps;
  for (size_t i = 0; i < cluster.size();) cps.push_back(decodeUtf16(cluster, i));
  std::vector<uint32_t> needed;
  for (uint32_t cp : cps)
    if (needsGlyph(cp)) needed.push_back(cp);
  if (needed.empty()) return choice;  // empty, or only joiners/selectors: the primary font (caller default)

  FontDatabase& db = FontDatabase::instance();
  const EmojiPresentation presentation = resolvePresentation(cps, emoji, description_.variantEmoji);
  // HarfBuzz normalizes to what the font has (hb-ot-shape-normalize): it composes a base and its marks into the
  // precomposed character when the font has that glyph (Avenir has e-acute but no U+0301) and decomposes a
  // precomposed one the font lacks into base and marks (Menlo lacks U+1EBF but has U+0065 U+0302 U+0301). A font
  // therefore covers the cluster if it covers any of the three forms.
  std::vector<std::vector<uint32_t>> forms;
  for (unicode::NormalizationForm nf : {unicode::NormalizationForm::NFC, unicode::NormalizationForm::NFD}) {
    bool ascii = true;
    for (uint32_t cp : needed) ascii = ascii && cp < 0x80;
    if (ascii) break;
    String norm = unicode::normalize(String(cluster), nf);
    std::vector<uint32_t> form;
    for (size_t i = 0; i < norm.length();) {
      uint32_t cp = decodeUtf16(norm.view(), i);
      if (needsGlyph(cp)) form.push_back(cp);
    }
    if (form != needed) forms.push_back(std::move(form));
  }
  // HarfBuzz's fallbacks count as coverage (hb-ot-shape-normalize.cc decompose_current_character): a Zs character the
  // font lacks is shaped with its U+0020 glyph (U+1680 has no space type) and U+2011 with its U+2010 glyph. Blink
  // keeps such characters in the primary font because only .notdef glyphs trigger fallback.
  auto coversWithShaperFallback = [](uint32_t cp, auto&& has) {
    if (has(cp)) return true;
    if (cp == 0x2011) return has(0x2010);
    return cp != 0x20 && cp != 0x1680 && unicode::generalCategory(cp) == unicode::GeneralCategory::Zs && has(0x20);
  };
  auto faceCoversCluster = [&](const FaceRecord& f) {
    auto all = [&](const std::vector<uint32_t>& cps) {
      for (uint32_t cp : cps)
        if (!coversWithShaperFallback(cp, [&](uint32_t c) { return db.covers(f, c); })) return false;
      return true;
    };
    if (all(needed)) return true;
    for (const auto& form : forms)
      if (all(form)) return true;
    return false;
  };
  bool hasRealEntry = false;
  FontDatabase::FallbackBase base = FontDatabase::FallbackBase::Sans;  // CoreText's cascade depends on the primary font
  for (const Entry& e : entries_)
    if (!e.substitute && (e.face || e.font)) hasRealEntry = true;
  // The base is the primary font, the substituted standard font (Times) included when no family resolved.
  for (const Entry& e : entries_)
    if (e.face) {
      base = FontDatabase::fallbackBaseOf(*e.face);
      break;
    }
  auto entryCovers = [&](const Entry& e) {
    if (e.face) return faceCoversCluster(*e.face);
    if (!e.font) return false;
    for (uint32_t cp : needed)
      if (!coversWithShaperFallback(cp, [&](uint32_t c) { return e.font->data().hasGlyphFor(c); })) return false;
    return true;
  };
  auto entryIsColor = [&](const Entry& e) { return e.face ? e.face->isColor : (e.font && e.font->data().styleInfo().isColor); };
  auto entryUsable = [&](const Entry& e) {
    if (renderableOnly) return e.font != nullptr;
    return !(e.substitute && hasRealEntry) && (e.face || e.font);
  };

  // 1. The family list in order. Emoji presentation wants a colour font; text presentation avoids the colour font.
  for (size_t index = 0; index < entries_.size(); ++index) {
    Entry& e = entries_[index];
    if (!e.segments.empty()) {
      RefPtr<Font> font = webFontFor(index, needed, false);
      if (!font) continue;
      bool color = font->data().styleInfo().isColor;
      if ((presentation == EmojiPresentation::Emoji && !color) || (presentation == EmojiPresentation::Text && color)) continue;
      choice.entry = &e;
      choice.font = std::move(font);
      return choice;
    }
    if (!entryUsable(e) || e.loadingStandIn) continue;
    if (presentation == EmojiPresentation::Emoji && !entryIsColor(e)) continue;
    if (presentation == EmojiPresentation::Text && entryIsColor(e)) continue;
    if (entryCovers(e)) {
      choice.entry = &e;
      return choice;
    }
  }
  // The loading stand-in is the font for text whose web font is still loading (the stand-in is invisible).
  for (const Entry& e : entries_)
    if (e.loadingStandIn && entryUsable(e) && entryCovers(e)) {
      choice.entry = &e;
      return choice;
    }

  // Private-use code points never go to system fallback (Chrome draws the primary font's .notdef for U+E000 and the
  // Apple logo U+F8FF alike: measured in scripts.ref.json), although a family that has them is used above.
  if (unicode::generalCategory(needed[0]) == unicode::GeneralCategory::Co) return choice;

  // 1b. The locale's standard font (Times, or Hiragino/PingFang/... for CJK locales) with the requested weight and
  // style comes before system fallback: measured with Latin text in fonts that lack Latin (every Arabic, Hebrew or
  // Indic family in match-weights-*.ref.json reports "<family> + Times-<style>" for the letters). Colour emoji skip it.
  FontDescription desc = description_;
  if (!locale.isEmpty()) desc.locale = locale;
  // (For Latin-script text always; for other scripts only where the standard font is a CJK one, which carries its own
  // Latin and CJK repertoire. Times New Roman, Devanagari's standard, is not consulted for Arabic or Thai.)
  bool latinOnly = true;
  for (uint32_t cp : needed) {
    unicode::Script sc = unicode::script(cp);
    latinOnly = latinOnly && (sc == unicode::Script::Latin || sc == unicode::Script::Common || sc == unicode::Script::Inherited);
  }
  if (presentation != EmojiPresentation::Emoji && (latinOnly || FontDatabase::standardFamilyName(desc.locale) != String("Times New Roman"))) {
    const FaceRecord* standard = db.matchStyle(db.facesForFamily(FontDatabase::standardFamilyName(desc.locale), desc), desc);
    if (standard && (!renderableOnly || db.isLoadable(*standard))) {
      if (faceCoversCluster(*standard) && !(presentation == EmojiPresentation::Text && standard->isColor)) {
        choice.fallback = standard;
        return choice;
      }
    }
  }

  // 1c. Sticky fallback (see beginRun): the system fonts already picked for this run come before a fresh lookup.
  for (const FaceRecord* recent : runFallbacks_) {
    bool all = !(presentation == EmojiPresentation::Emoji && !recent->isColor) && !(presentation == EmojiPresentation::Text && recent->isColor);
    if (all && faceCoversCluster(*recent) && (!renderableOnly || db.isLoadable(*recent))) {
      choice.fallback = recent;
      return choice;
    }
  }

  // 2. A font that covers the base character at least, when no font covers the whole cluster and the cluster is a
  // base plus marks (the marks then render from the next font, as after HarfBuzz's per-cluster re-shape). Emoji
  // sequences do not get this treatment: they need the colour font.
  if (presentation != EmojiPresentation::Emoji && needed.size() > 1 && unicode::isMark(needed[1])) {
    const FaceRecord* whole = db.fallbackForCluster(needed, script, desc, renderableOnly, presentation == EmojiPresentation::Text, base);
    if (whole) {
      choice.fallback = whole;
      rememberFallback(whole);
      return choice;
    }
    for (size_t index = 0; index < entries_.size(); ++index) {
      Entry& e = entries_[index];
      if (!e.segments.empty()) {
        if (RefPtr<Font> font = webFontFor(index, needed, true)) {
          choice.entry = &e;
          choice.font = std::move(font);
          return choice;
        }
        continue;
      }
      if (!entryUsable(e)) continue;
      bool base = e.face ? db.covers(*e.face, needed[0]) : (e.font && e.font->data().hasGlyphFor(needed[0]));
      if (base) {
        choice.entry = &e;
        return choice;
      }
    }
  }

  // 3. System fallback measured from Chrome, then the coverage scan.
  const FaceRecord* rec = nullptr;
  if (presentation == EmojiPresentation::Emoji) {
    // Colour emoji font: Apple Color Emoji (the CoreText answer for every emoji code point in the measured table).
    rec = db.matchStyle(db.facesForFamily(String("Apple Color Emoji"), desc), desc);
    if (rec && !db.covers(*rec, needed[0])) rec = nullptr;
  }
  if (!rec) rec = db.fallbackFor(needed[0], script, desc, renderableOnly, presentation == EmojiPresentation::Text, base);
  choice.fallback = rec;
  if (rec) rememberFallback(rec);
  return choice;
}

RefPtr<Font> FontList::fontForCluster(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale) {
  if (fonts_.empty()) return nullptr;
  Choice c = choose(cluster, script, emoji, locale, true);
  if (c.entry) return c.font ? c.font : c.entry->font;
  if (c.fallback) {
    FontDescription desc = description_;
    if (!locale.isEmpty()) desc.locale = locale;
    std::string key = c.fallback->postScriptName.toUtf8() + "|" + desc.locale.toUtf8();
    auto cached = fallbackCache_.find(key);
    if (cached != fallbackCache_.end()) return cached->second ? cached->second : fonts_.front();
    RefPtr<Font> f = makeFontFor(*c.fallback, desc);
    fallbackCache_[key] = f;
    if (f) fallbackFaces_[f.get()] = c.fallback;
    if (f) return f;
  }
  return fonts_.front();  // nothing covers it: the primary font's .notdef
}

String FontList::faceNameForCluster(StringView cluster, unicode::Script script, EmojiPresentation emoji, const String& locale) {
  Choice c = choose(cluster, script, emoji, locale, false);
  if (c.entry && c.font) return c.font->data().styleInfo().postScriptName;
  if (c.entry) return c.entry->face ? c.entry->face->postScriptName : (c.entry->font ? c.entry->font->data().styleInfo().postScriptName : String());
  if (c.fallback) return c.fallback->postScriptName;
  for (const Entry& e : entries_)
    if (!e.substitute && e.face) return e.face->postScriptName;
  return fonts_.empty() ? String() : postScriptNameFor(*fonts_.front());
}

// --- FontCache --------------------------------------------------------------------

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

RefPtr<Font> FontCache::font(RefPtr<FontData> data, float size, FontSynthesis synthesis, std::optional<MetricsOverride> metricsOverride,
                             String cssFamily) {
  std::string key = std::to_string(data->uniqueId()) + "/" + std::to_string(size) + (synthesis.bold ? "b" : "") +
                    (synthesis.italic ? "i" + std::to_string(synthesis.obliqueSkew) : "") + "@" + cssFamily.toUtf8();
  if (metricsOverride) {
    key += "/o" + std::to_string(metricsOverride->sizeAdjust);
    for (const std::optional<float>& v : {metricsOverride->ascent, metricsOverride->descent, metricsOverride->lineGap})
      key += v ? "," + std::to_string(*v) : ",-";
  }
  auto it = impl_->fonts.find(key);
  if (it != impl_->fonts.end()) return it->second;
  auto f = makeRef<Font>(std::move(data), size, synthesis, metricsOverride, std::move(cssFamily));
  impl_->fonts[key] = f;
  return f;
}

RefPtr<FontList> FontCache::fontList(const FontDescription& desc, WebFontProvider* webFonts) {
  std::string key = descriptionKey(desc) + "|" + std::to_string(impl_->webFontGeneration) + "|" +
                    std::to_string(reinterpret_cast<uintptr_t>(webFonts));
  auto it = impl_->lists.find(key);
  if (it != impl_->lists.end()) return it->second;
  auto list = makeRef<FontList>(desc, webFonts);
  impl_->lists[key] = list;
  return list;
}

void FontCache::setWebFontGeneration(uint32_t generation) {
  if (impl_->webFontGeneration == generation) return;
  impl_->webFontGeneration = generation;
  // FontLists built with a web font provider are stale; system-only lists stay valid but are cheap to rebuild.
  impl_->lists.clear();
}

void FontCache::clear() {
  impl_->fonts.clear();
  impl_->lists.clear();
}

}  // namespace web::fonts
