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
  size_t overrides;
  RefPtr<gfx::Bitmap> bitmap;
  gfx::Rect rect;   // relative to the glyph origin, CSS px
};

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

}  // namespace

bool fontHasColorGlyphs(const fonts::Font& font) { return font.data().colorGlyphs() || font.data().bitmapGlyphs(); }

bool emitColorGlyph(PaintContext& ctx, const layout::PhysicalTextFragment& f, const fonts::Font& font, fonts::GlyphId id,
                    gfx::Point pos, float advance, gfx::Color foreground, gfx::Point shift) {
  const fonts::FontData& data = font.data();
  // sbix / CBDT bitmap strikes (Apple Color Emoji, Noto Color Emoji): one bitmap at the strike's scale.
  if (const fonts::opentype::BitmapGlyphs* bitmaps = data.bitmapGlyphs()) {
    if (bitmaps->hasGlyph(id)) {
      if (auto glyph = bitmaps->glyph(id, font.size()); glyph && glyph->bitmap && glyph->scale > 0) {
        // Chrome 156 on macOS draws an sbix image `advance / em` times larger than ppem scaling gives (Apple Color
        // Emoji: 1.245, a 16 px emoji spans 20 px; measured on tests/pages/text/emoji-01.ref.png), anchored at the
        // image's top-left corner (the glyph's shaped advance over the em). CBDT strikes (advance in the bitmap metrics) are drawn at their scale.
        float stretch = glyph->advance > 0 || font.size() <= 0 ? 1.0f : std::clamp(advance / font.size(), 1.0f, 1.5f);
        float scale = glyph->scale * stretch;
        float w = static_cast<float>(glyph->bitmap->width()) * scale, h = static_cast<float>(glyph->bitmap->height()) * scale;
        DrawCanvasBitmapItem item;
        item.bitmap = glyph->bitmap;
        item.dest = gfx::Rect(pos.x + shift.x + glyph->offset.x * glyph->scale, pos.y + shift.y + glyph->offset.y * glyph->scale, w, h);
        item.sampling = gfx::ImageSampling::HighQuality;
        ctx.builder().drawCanvasBitmap(std::move(item));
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
  std::deque<ColorCacheEntry>& cache = colorCache();
  const ColorCacheEntry* hit = nullptr;
  for (const ColorCacheEntry& e : cache)
    if (e.fontId == font.uniqueId() && e.glyph == id && e.rgba == rgba && e.palette == options.palette &&
        e.overrides == options.overrides.size()) {
      hit = &e;
      break;
    }
  if (!hit) {
    ColorCacheEntry e{font.uniqueId(), id, rgba, options.palette, options.overrides.size(), nullptr, {}};
    if (!renderLayeredGlyph(font, id, foreground, options, *colors, e.bitmap, e.rect)) return false;
    if (cache.size() >= kColorCacheLimit) cache.pop_front();
    cache.push_back(std::move(e));
    hit = &cache.back();
  }
  DrawCanvasBitmapItem item;
  item.bitmap = hit->bitmap;
  item.dest = gfx::Rect(pos.x + shift.x + hit->rect.x, pos.y + shift.y + hit->rect.y, hit->rect.width, hit->rect.height);
  item.sampling = gfx::ImageSampling::HighQuality;
  ctx.builder().drawCanvasBitmap(std::move(item));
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
    const fonts::FontList& list = s.fontList();
    const bool invisible = list.isLoadingFallback(*font) || list.isLoadingFallback(list.primaryFont());
    const bool colorFont = fontHasColorGlyphs(*font);
    std::vector<gfx::ExtCanvas::GlyphDraw> draws;
    draws.reserve(j - i);
    for (size_t k = i; k < j; ++k) {
      const PositionedGlyph& g = run.glyphs[k];
      if (colorFont && spec.drawFill && !invisible && emitColorGlyph(ctx, f, *font, g.id, g.pos, g.advance, spec.fill, shift)) continue;
      const gfx::Path& outline = font->glyphPath(g.id);
      if (outline.isEmpty()) continue;
      draws.push_back({&outline, gfx::Point(g.pos.x + shift.x, g.pos.y + shift.y), font->uniqueId(), g.id});
    }
    i = j;
    if (draws.empty()) continue;
    auto fill = [&] {
      if (!spec.drawFill) return;
      DrawGlyphsItem item;
      item.glyphs = draws;
      item.font = font;
      item.paint = gfx::Paint::solid(spec.fill);
      item.invisible = invisible;
      ctx.builder().drawGlyphs(std::move(item));
      // Skia's fake bold (SkFont::setEmbolden) grows the outline by half the extra width on every side: fill and
      // stroke of the same width in the same color.
      if (font->syntheticBold() && font->syntheticBoldExtra() > 0) {
        DrawGlyphsItem bold;
        bold.glyphs = draws;
        bold.font = font;
        bold.paint = gfx::Paint::solid(spec.fill);
        gfx::StrokeStyle stroke;
        stroke.width = font->syntheticBoldExtra();
        stroke.join = gfx::LineJoin::Miter;
        stroke.miterLimit = 4;
        bold.stroke = stroke;
        bold.invisible = invisible;
        ctx.builder().drawGlyphs(std::move(bold));
      }
    };
    auto stroke = [&] {
      if (!(spec.strokeWidth > 0) || spec.stroke.isTransparent()) return;
      DrawGlyphsItem item;
      item.glyphs = draws;
      item.font = font;
      item.paint = gfx::Paint::solid(spec.stroke);
      gfx::StrokeStyle style;
      style.width = spec.strokeWidth;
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

gfx::Path glyphOutlines(const GlyphRun& run, size_t begin, size_t end) {
  gfx::Path path;
  end = std::min(end, run.glyphs.size());
  for (size_t k = begin; k < end; ++k) {
    const PositionedGlyph& g = run.glyphs[k];
    const gfx::Path& outline = run.font(g).glyphPath(g.id);
    if (!outline.isEmpty()) path.addPath(outline, gfx::AffineTransform::translation(g.pos.x, g.pos.y));
  }
  return path;
}

}  // namespace web::paint::text
