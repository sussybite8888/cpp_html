// Recording glyphs: outline runs (fill, stroke, synthetic bold) and color glyphs (paint.md §4 TextPainter).
#include <algorithm>
#include <cmath>
#include <deque>
#include <tuple>

#include "canvas.h"
#include "dom/document.h"
#include "fonts/opentype/bitmap_glyphs.h"
#include "fonts/opentype/color.h"
#include "layout/layout_view.h"
#include "paint/text/text_internal.h"
#include "style/fonts/font_palette.h"

namespace web::paint::text {

namespace {

constexpr float kColorOversample = 2;         // COLR glyphs are rasterized at 2x and resampled by the raster
constexpr float kMaxColorGlyphPixels = 1024;  // a COLR glyph bitmap never exceeds this many device pixels per side
constexpr size_t kColorCacheLimit = 96;

struct ColorCacheEntry {
  uint64_t fontId;
  fonts::GlyphId glyph;
  uint32_t rgba;
  int palette;
  uint64_t overrides;   // hash of the override-colors (index and RGBA), so two palettes of equal size stay apart
  RefPtr<gfx::Bitmap> bitmap;
  gfx::Rect rect;   // relative to the glyph origin, CSS px
};

uint64_t hashOverrides(const fonts::opentype::ColorPaintOptions& options) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  mix(options.overrides.size());
  for (const auto& [index, color] : options.overrides) {
    mix(static_cast<uint64_t>(static_cast<uint32_t>(index)));
    mix(color.toRGBA32());
  }
  return h;
}

struct TintEntry {
  uint64_t bitmapId;
  uint32_t generation;
  uint32_t rgba;
  RefPtr<gfx::Bitmap> bitmap;
};

// The silhouette of a color glyph in `color`: every pixel takes the color, with the glyph's alpha times the color's.
RefPtr<const gfx::Bitmap> tintedBitmap(const RefPtr<const gfx::Bitmap>& source, gfx::Color color) {
  static std::deque<TintEntry> cache;
  const uint32_t rgba = color.toRGBA32();
  for (const TintEntry& e : cache)
    if (e.bitmapId == source->uid() && e.generation == source->generation() && e.rgba == rgba) return e.bitmap;
  RefPtr<gfx::Bitmap> out = gfx::Bitmap::create(source->width(), source->height());
  const uint8_t* in = source->data();
  uint8_t* dst = out->data();
  const size_t count = static_cast<size_t>(source->width()) * static_cast<size_t>(source->height());
  const uint8_t r = color.r8(), g = color.g8(), b = color.b8();
  for (size_t i = 0; i < count; ++i) {
    dst[4 * i] = r;
    dst[4 * i + 1] = g;
    dst[4 * i + 2] = b;
    dst[4 * i + 3] = static_cast<uint8_t>(std::lround(in[4 * i + 3] * color.a));
  }
  if (cache.size() >= 32) cache.pop_front();
  cache.push_back({source->uid(), source->generation(), rgba, out});
  return out;
}

// Records a color glyph's bitmap: with the text color's alpha as opacity, or as a silhouette of the shadow color, and
// blurred when it belongs to a blurred text-shadow.
void drawColorBitmap(PaintContext& ctx, RefPtr<const gfx::Bitmap> bitmap, const gfx::Rect& dest, const GlyphPaintSpec& spec) {
  float opacity = 1;
  if (spec.silhouette) bitmap = tintedBitmap(bitmap, spec.fill);
  else opacity = std::clamp(spec.fill.a, 0.0f, 1.0f);
  if (opacity <= 0 || dest.isEmpty()) return;
  const bool blurred = spec.blurSigma > 0;
  const bool layer = opacity < 0.999f || blurred;
  if (layer) {
    LayerParams params;
    params.opacity = opacity;
    if (blurred) {
      gfx::FilterOp blur{gfx::FilterOp::Kind::Blur};
      blur.amount = spec.blurSigma;
      params.filters.push_back(blur);
    }
    const float grow = blurred ? spec.blurSigma * 3 + 1 : 0;
    params.bounds = gfx::Rect(dest.x - grow, dest.y - grow, dest.width + 2 * grow, dest.height + 2 * grow);
    ctx.builder().beginLayer(std::move(params));
  }
  DrawCanvasBitmapItem item;
  item.bitmap = std::move(bitmap);
  item.dest = dest;
  item.sampling = gfx::ImageSampling::HighQuality;
  ctx.builder().drawCanvasBitmap(std::move(item));
  if (layer) ctx.builder().endLayer();
}

std::deque<ColorCacheEntry>& colorCache() {
  static std::deque<ColorCacheEntry> cache;
  return cache;
}

// COLRv0/v1 layered glyphs (CSS Fonts 4 §9 color fonts): painted by fonts::opentype::ColorGlyphs into an offscreen
// canvas around the glyph origin, then recorded as one bitmap.
bool renderLayeredGlyph(const fonts::Font& font, fonts::GlyphId id, gfx::Color foreground,
                        const fonts::opentype::ColorPaintOptions& options, const fonts::opentype::ColorGlyphs& colors,
                        RefPtr<gfx::Bitmap>& bitmap, gfx::Rect& rect) {
  const float em = font.size();
  if (!(em > 0) || em * kColorOversample * 2.0f > kMaxColorGlyphPixels) return false;
  const float advance = std::max(font.advance(id), em * 0.5f);
  const float left = em * 0.3f, right = advance + em * 0.3f, above = em * 1.3f, below = em * 0.5f;
  const int w = std::max(1, static_cast<int>(std::ceil((left + right) * kColorOversample)));
  const int h = std::max(1, static_cast<int>(std::ceil((above + below) * kColorOversample)));
  if (w > kMaxColorGlyphPixels || h > kMaxColorGlyphPixels) return false;
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  ext.concatTransform(gfx::AffineTransform::scaling(kColorOversample, kColorOversample));
  ext.concatTransform(gfx::AffineTransform::translation(left, above));
  if (!colors.paint(id, ext, em, foreground, options)) return false;
  bitmap = ext.readPixels(gfx::IntRect(0, 0, w, h));
  rect = gfx::Rect(-left, -above, static_cast<float>(w) / kColorOversample, static_cast<float>(h) / kColorOversample);
  return bitmap != nullptr;
}

// Chrome 156 on macOS strokes glyph outlines thinner than the nominal width (Skia's glyph stroker on CoreText outlines
// at device resolution): the ink of `-webkit-text-stroke: w` text, measured on Hamburgefons at 40 px, equals a nominal
// stroke of w - 0.45 px for w >= 1.5 and of about half of w below 0.5 (ink ratios in the table below, fitted so the
// engine's ink matches Chrome's: tests/probes/paint-text/stroke.html). A stroke thinner than a pixel renders at roughly
// half its width, the same way Chrome's does.
float effectiveStrokeWidth(float w) {
  struct Knot { float w, eff; };
  static constexpr Knot kKnots[] = {{0, 0}, {0.25f, 0.12f}, {0.5f, 0.26f}, {1, 0.62f}, {1.5f, 1.06f}, {2, 1.54f}, {3, 2.55f}, {4, 3.55f}};
  if (!(w > 0)) return 0;
  constexpr size_t n = std::size(kKnots);
  if (w >= kKnots[n - 1].w) return w - (kKnots[n - 1].w - kKnots[n - 1].eff);
  size_t i = 0;
  while (w > kKnots[i + 1].w) ++i;
  const float t = (w - kKnots[i].w) / (kKnots[i + 1].w - kKnots[i].w);
  return kKnots[i].eff + (kKnots[i + 1].eff - kKnots[i].eff) * t;
}

// Skia's fake bold grows the outline by `syntheticBoldExtra()` (size/24 at 9 px to size/32 at 36 px) in total, but
// Chrome 156 on macOS shows only the part beyond about 0.43 px (a static font at 12-40 px: ink gain over the regular
// text 6, 10, 14, 19, 22, 23, 25 percent at 12, 14, 16, 20, 24, 32 and 40 px, which a stroke of 0.05 to 0.7 px
// reproduces; measured with tests/probes/paint-text/bold.html on a static instance of Geist and on Monaco). The
// emboldened text is also drawn without the coverage-contrast boost (its ink is below the regular text's at 12 px).
float effectiveBoldExtra(const fonts::Font& font) { return std::max(0.0f, font.syntheticBoldExtra() - 0.43f); }

}  // namespace

bool fontHasColorGlyphs(const fonts::Font& font) { return font.data().colorGlyphs() || font.data().bitmapGlyphs(); }

bool emitColorGlyph(PaintContext& ctx, const layout::PhysicalTextFragment& f, const fonts::Font& font, fonts::GlyphId id,
                    gfx::Point pos, float advance, const GlyphPaintSpec& spec, gfx::Point shift) {
  const fonts::FontData& data = font.data();
  gfx::Color foreground = spec.fill;
  foreground.a = 1;   // the text color's alpha is applied to the whole glyph (drawColorBitmap)
  // sbix / CBDT bitmap strikes (Apple Color Emoji, Noto Color Emoji): one bitmap at the strike's scale.
  if (const fonts::opentype::BitmapGlyphs* bitmaps = data.bitmapGlyphs()) {
    if (bitmaps->hasGlyph(id)) {
      if (auto glyph = bitmaps->glyph(id, font.size()); glyph && glyph->bitmap && glyph->scale > 0) {
        // Chrome 156 on macOS draws an sbix image `advance / em` times larger than ppem scaling gives (Apple Color
        // Emoji: 1.245, a 16 px emoji spans 20 px; measured on tests/pages/text/emoji-01.ref.png), anchored at the
        // image's left edge (the glyph's shaped advance over the em). CBDT strikes (advance in the bitmap metrics) are
        // drawn at their scale. Vertically CoreText sets the image's bottom edge below the baseline by 0.11 em plus
        // 0.56 of the stretch's excess (and up to 0.8 px more from 16 to 24 px) (measured on tests/probes/paint-text/emoji-sizes.html at 11 to 64 px, every
        // strike: the stretched small sizes reach 0.25 em below the baseline, the large ones 0.11 em), not by the
        // strike's origin offset scaled with the stretch.
        const bool sbix = glyph->advance <= 0;
        float stretch = !sbix || font.size() <= 0 ? 1.0f : std::clamp(advance / font.size(), 1.0f, 1.5f);
        float scale = glyph->scale * stretch;
        float w = static_cast<float>(glyph->bitmap->width()) * scale, h = static_cast<float>(glyph->bitmap->height()) * scale;
        float top = pos.y + shift.y + glyph->offset.y * glyph->scale;
        if (sbix) {
          const float bottom = pos.y + shift.y + (glyph->offset.y + static_cast<float>(glyph->bitmap->height())) * glyph->scale +
                               font.size() * (0.11f + 0.56f * (stretch - 1.0f)) + 0.8f * std::clamp((font.size() - 16.0f) / 8.0f, 0.0f, 1.0f);
          top = bottom - h;
        }
        drawColorBitmap(ctx, glyph->bitmap, gfx::Rect(pos.x + shift.x + glyph->offset.x * glyph->scale, top, w, h), spec);
        return true;
      }
    }
  }
  const fonts::opentype::ColorGlyphs* colors = data.colorGlyphs();
  if (!colors || !colors->hasGlyph(id)) return false;
  // CSS Fonts 4 §9.2 font-palette: the palette and overrides the style asks for.
  fonts::opentype::ColorPaintOptions options;
  const style::ComputedStyle& s = f.style();
  const fonts::FontDescription& desc = s.fontDescription();
  if (!desc.paletteName.isEmpty()) {
    for (const String& family : desc.families) {
      options = style::resolveFontPalette(ctx.view().document(), desc, family, data);
      if (options.palette != 0 || !options.overrides.empty()) break;
    }
  }
  uint32_t rgba = foreground.toRGBA32();
  const uint64_t overridesKey = hashOverrides(options);
  std::deque<ColorCacheEntry>& cache = colorCache();
  const ColorCacheEntry* hit = nullptr;
  for (const ColorCacheEntry& e : cache)
    if (e.fontId == font.uniqueId() && e.glyph == id && e.rgba == rgba && e.palette == options.palette &&
        e.overrides == overridesKey) {
      hit = &e;
      break;
    }
  if (!hit) {
    ColorCacheEntry e{font.uniqueId(), id, rgba, options.palette, overridesKey, nullptr, {}};
    if (!renderLayeredGlyph(font, id, foreground, options, *colors, e.bitmap, e.rect)) return false;
    if (cache.size() >= kColorCacheLimit) cache.pop_front();
    cache.push_back(std::move(e));
    hit = &cache.back();
  }
  drawColorBitmap(ctx, hit->bitmap, gfx::Rect(pos.x + shift.x + hit->rect.x, pos.y + shift.y + hit->rect.y, hit->rect.width, hit->rect.height), spec);
  return true;
}

void emitGlyphs(PaintContext& ctx, const layout::PhysicalTextFragment& f, const GlyphRun& run, size_t begin, size_t end,
                const GlyphPaintSpec& spec, gfx::Point shift) {
  end = std::min(end, run.glyphs.size());
  const style::ComputedStyle& s = f.style();
  size_t i = begin;
  while (i < end) {
    const uint32_t fontIndex = run.glyphs[i].fontIndex;
    size_t j = i;
    while (j < end && run.glyphs[j].fontIndex == fontIndex) ++j;
    const RefPtr<fonts::Font>& font = run.fonts[fontIndex];
    // CSS Fonts 4 §5.3.1 font-display: a font in its block period lays out with its fallback but paints nothing.
    // Blink shapes every character of a run with the invisible stand-in when the web font is the first family, so a
    // stand-in primary font hides the whole fragment even where fontForCluster chose the fallback's glyphs (fonts'
    // in-order pass skips the stand-in); a stand-in further down the stack hides only the glyphs drawn from it.
    const bool invisible = inBlockPeriod(s, *font);
    const bool colorFont = fontHasColorGlyphs(*font);
    std::vector<gfx::ExtCanvas::GlyphDraw> draws;
    draws.reserve(j - i);
    for (size_t k = i; k < j; ++k) {
      const PositionedGlyph& g = run.glyphs[k];
      if (colorFont && spec.drawFill && !invisible && emitColorGlyph(ctx, f, *font, g.id, g.pos, g.advance, spec, shift)) continue;
      if (spec.colorOnly) continue;
      const gfx::Path& outline = font->glyphPath(g.id);
      if (outline.isEmpty()) continue;
      draws.push_back({&outline, gfx::Point(g.pos.x + shift.x, g.pos.y + shift.y), font->uniqueId(), g.id});
    }
    i = j;
    if (draws.empty()) continue;
    auto fill = [&] {
      if (!spec.drawFill) return;
      const float boldExtra = font->syntheticBold() ? effectiveBoldExtra(*font) : 0.0f;
      if (font->syntheticBold()) {
        // Fake bold is drawn as a path (fill and an outline of the extra width, both in the text color), which keeps the
        // contrast boost of the glyph rasterizer off it as in Chrome.
        if (invisible) return;
        gfx::Path path;
        for (const gfx::ExtCanvas::GlyphDraw& d : draws) path.addPath(*d.outline, gfx::AffineTransform::translation(d.position.x, d.position.y));
        if (path.isEmpty()) return;
        gfx::StrokeStyle outline;
        outline.width = boldExtra;
        outline.join = gfx::LineJoin::Miter;
        outline.miterLimit = 4;
        ctx.builder().fillPath(path, gfx::FillRule::NonZero, gfx::Paint::solid(spec.fill));
        if (boldExtra > 0) ctx.builder().strokePath(std::move(path), outline, gfx::Paint::solid(spec.fill));
        return;
      }
      DrawGlyphsItem item;
      item.glyphs = draws;
      item.font = font;
      item.paint = gfx::Paint::solid(spec.fill);
      item.invisible = invisible;
      ctx.builder().drawGlyphs(std::move(item));
    };
    auto stroke = [&] {
      if (!(spec.strokeWidth > 0) || spec.stroke.isTransparent()) return;
      DrawGlyphsItem item;
      item.glyphs = draws;
      item.font = font;
      item.paint = gfx::Paint::solid(spec.stroke);
      gfx::StrokeStyle style;
      style.width = effectiveStrokeWidth(spec.strokeWidth);
      if (!(style.width > 0)) return;
      style.join = gfx::LineJoin::Miter;
      style.miterLimit = 4;
      item.stroke = style;
      item.invisible = invisible;
      ctx.builder().drawGlyphs(std::move(item));
    };
    if (spec.strokeFirst) {
      stroke();
      fill();
    } else {
      fill();
      stroke();
    }
  }
}

bool inBlockPeriod(const style::ComputedStyle& s, const fonts::Font& font) {
  const fonts::FontList& list = s.fontList();
  return list.isLoadingFallback(font) || list.isLoadingFallback(list.primaryFont());
}

gfx::Path glyphOutlines(const GlyphRun& run, size_t begin, size_t end, const style::ComputedStyle* style) {
  gfx::Path path;
  end = std::min(end, run.glyphs.size());
  for (size_t k = begin; k < end; ++k) {
    const PositionedGlyph& g = run.glyphs[k];
    if (style && inBlockPeriod(*style, run.font(g))) continue;
    const gfx::Path& outline = run.font(g).glyphPath(g.id);
    if (!outline.isEmpty()) path.addPath(outline, gfx::AffineTransform::translation(g.pos.x, g.pos.y));
  }
  return path;
}

}  // namespace web::paint::text
