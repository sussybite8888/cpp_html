// TextPainter (docs/design/paint.md §4): one text fragment at a time, in Blink's order (TextFragmentPainter):
// highlight backgrounds, text-shadow layers (decorations and glyphs), underline and overline, the glyph runs (fill,
// stroke, synthetic bold, color glyphs) with ::selection and custom highlights recoloring their ranges,
// line-through, emphasis marks.
#include "paint/text/text_painter.h"

#include <algorithm>
#include <cmath>

#include "layout/fragment/physical_fragment.h"
#include "layout/inline/shape_result_view.h"
#include "layout/layout_object.h"
#include "paint/painters.h"
#include "paint/text/text_decoration.h"
#include "paint/text/text_internal.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

using namespace text;

struct Segment {
  size_t begin = 0, end = 0;
  int overlay = -1;   // index into the overlays, -1: the fragment's own paint
};

// Consecutive glyphs covered by the same (topmost) highlight form one segment. A glyph belongs to a highlight when
// the start of its cluster does (a ligature is highlighted whole).
std::vector<Segment> segmentGlyphs(const GlyphRun& run, const std::vector<HighlightOverlay>& overlays) {
  std::vector<Segment> segments;
  for (size_t i = 0; i < run.glyphs.size(); ++i) {
    int owner = -1;
    if (!run.glyphs[i].isHyphen) {
      for (size_t o = overlays.size(); o-- > 0;) {
        if (overlays[o].paintsText && run.glyphs[i].cluster >= overlays[o].begin && run.glyphs[i].cluster < overlays[o].end) {
          owner = static_cast<int>(o);
          break;
        }
      }
    }
    if (!segments.empty() && segments.back().overlay == owner) segments.back().end = i + 1;
    else segments.push_back({i, i + 1, owner});
  }
  return segments;
}

// The margin around a fragment's box that its ink can reach: glyphs overhang by up to an em, decorations, emphasis
// marks and shadows add to it.
float inkMargin(const style::ComputedStyle& s, const TextPaintStyle& paint) {
  float em = s.fontDescription().computedSize;
  float margin = em * 1.6f + paint.strokeWidth;
  for (const ShadowLayer& sh : paint.shadows)
    margin = std::max(margin, em * 1.6f + std::max(std::fabs(sh.x), std::fabs(sh.y)) + sh.blur * 1.5f);
  return std::isfinite(margin) ? margin : em * 1.6f;
}

// Chrome blurs the heavier mask of its smoothed text, not the bare outline: the ink of `color: transparent;
// text-shadow: 0 0 Bpx #000` is 1.25 to 1.45 times that of the bare outline's blur at 16 to 40 px and blurs of 1 to 10
// px (the factor falls as the glyphs grow, their edges being a smaller share of the ink, and as the blur widens). The
// blurred outline is drawn a second time, with that share of the shadow's alpha (tests/probes/paint-text/shadow-blur.html).
float blurredShadowExtraAlpha(float fontSize, float blurRadius) {
  return std::clamp(0.7f / (1.0f + blurRadius / 4.0f) * (1.0f + 6.0f / std::max(fontSize, 1.0f)), 0.0f, 0.9f);
}

float snapToDevice(float v, float dsf) { return std::round(v * dsf) / dsf; }

gfx::Rect snapRect(float x1, float y1, float x2, float y2, float dsf) {
  return gfx::Rect::fromEdges(snapToDevice(x1, dsf), snapToDevice(y1, dsf), snapToDevice(x2, dsf), snapToDevice(y2, dsf));
}

// paint.md §4: the baseline snaps to device pixels; x stays fractional (subpixel glyph positioning).
float snappedBaseline(const layout::PhysicalTextFragment& f, float top, float dsf) {
  return snapToDevice(top + f.metrics().ascent.toFloat(), dsf);
}

}  // namespace

void TextPainter::paint(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (phase != PaintPhase::Foreground) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  const float left = offset.left.toFloat(), top = offset.top.toFloat();
  const float width = f.size().width.toFloat(), height = f.size().height.toFloat();
  if (!std::isfinite(left) || !std::isfinite(top)) return;
  if (paintSymbolMarker(f, offset, ctx)) return;
  // Blink's NGFragmentItem::IsHiddenForPaint: a fragment with an empty shape draws nothing, decorations included.
  if (f.textType() != layout::PhysicalTextFragment::TextType::FlowControl && f.shape().isEmpty()) return;
  const TextPaintStyle paint = resolveTextPaintStyle(s);
  const bool decorated = hasVisibleDecoration(f);
  const bool flowControl = f.textType() == layout::PhysicalTextFragment::TextType::FlowControl;
  const bool hasInk = !flowControl && (paint.paintsFill() || paint.paintsStroke());
  if (!hasInk && !decorated && paint.shadows.empty() && s.textEmphasisStyle().mark == style::TextEmphasisStyle::Mark::None) {
    // Nothing of the fragment shows, except a highlight over it (selected transparent text still has its background).
    if (!ctx.options().paintSelection || !ctx.options().selection) return;
  }
  // Cull against the conservative clip in the current space.
  const bool vertical = !s.isHorizontalWritingMode();
  const float margin = inkMargin(s, paint);
  const gfx::Rect ink(left - margin, top - margin, width + 2 * margin, height + 2 * margin);
  const gfx::Rect& cull = ctx.cullRectInLocalSpace();
  if (!cull.isEmpty() && !ink.intersects(cull)) return;

  // Vertical text is painted in its line space (glyph_run.h): the horizontal run turned 90 degrees clockwise about the
  // box (sideways-lr: counter-clockwise), the alphabetic baseline a descent from the box's left edge.
  const float dsf = deviceScale(ctx.view());
  float originX = left, baseline = snappedBaseline(f, top, dsf);
  float runWidth = width;
  bool rotated = false;
  if (vertical) {
    rotated = true;
    originX = 0;
    baseline = 0;
    runWidth = height;
    ctx.builder().save();
    ctx.builder().transform(lineToPage(f, left, top));
  }
  GlyphRun run = buildGlyphRun(f, originX, baseline);
  const std::vector<HighlightOverlay> overlays = collectOverlays(f, ctx);

  // 1. Highlight backgrounds, full line height (CSS Pseudo 4 §3: highlights paint under the text).
  for (const HighlightOverlay& o : overlays) {
    if (o.background.isTransparent() || !run.result) continue;
    float x1 = run.x + caretXForOffset(run, o.begin), x2 = run.x + caretXForOffset(run, o.end);
    if (x1 > x2) std::swap(x1, x2);
    gfx::Rect r;
    if (rotated) {
      // In the rotated space the line runs along x and the box spans its ascent above and descent below the baseline.
      r = snapRect(x1, -f.metrics().ascent.toFloat(), x2, f.metrics().descent.toFloat(), dsf);
    } else {
      auto [lineTop, lineHeight] = lineExtent(f, offset);
      r = snapRect(x1, lineTop, x2, lineTop + lineHeight, dsf);
    }
    if (!r.isEmpty()) ctx.builder().fillRect(r, gfx::Paint::solid(o.background));
  }

  const std::vector<Segment> segments = segmentGlyphs(run, overlays);
  auto paintFor = [&](const Segment& seg) -> const TextPaintStyle& {
    return seg.overlay >= 0 ? overlays[static_cast<size_t>(seg.overlay)].paint : paint;
  };

  // 2. text-shadow layers (CSS Text Decoration 3 §4.3: the first shadow is the top-most, so paint the last first);
  // each layer repeats the under/overline, the glyphs and the line-through in the shadow's color.
  auto shadowLayers = [&](const std::vector<ShadowLayer>& shadows, size_t gBegin, size_t gEnd, bool withDecorations) {
    for (size_t k = shadows.size(); k-- > 0;) {
      const ShadowLayer& sh = shadows[k];
      DecorationPaint how;
      how.color = sh.color;
      how.offset = gfx::Point(sh.x, sh.y);
      how.blurSigma = sh.blur / 2;
      if (withDecorations && decorated) paintDecorations(f, run, runWidth, DecorationPass::UnderAndOver, how, ctx);
      if (!flowControl && gEnd > gBegin) {   // a shadow shows even when the text itself is transparent
        GlyphPaintSpec spec;
        spec.fill = sh.color;
        spec.silhouette = true;   // color glyphs cast a shadow of their shape in the shadow's color
        if (sh.blur > 0) {
          // Glyphs in their font's block period cast no shadow (Blink skips the whole draw). The offset of an upright
          // glyph's shadow is on the page's axes (emitGlyphs), which in line space is (y, -x).
          for (const bool upright : {false, true}) {
            if (upright && !vertical) break;
            gfx::Path outline = glyphOutlines(run, gBegin, gEnd, &s, upright);
            if (outline.isEmpty()) continue;
            gfx::Shadow shadow;
            shadow.color = sh.color;
            shadow.offset = upright ? gfx::Point(sh.y, -sh.x) : gfx::Point(sh.x, sh.y);
            shadow.blurSigma = sh.blur / 2;   // paint.md §4 blur table: sigma = radius / 2
            ctx.builder().drawPathShadow({outline, shadow});
            shadow.color.a *= blurredShadowExtraAlpha(s.fontDescription().computedSize * dsf, sh.blur * dsf);
            ctx.builder().drawPathShadow({std::move(outline), shadow});
          }
          spec.colorOnly = true;
          spec.blurSigma = sh.blur / 2;
        }
        emitGlyphs(ctx, f, run, gBegin, gEnd, spec, gfx::Point(sh.x, sh.y));
      }
      if (withDecorations && decorated) paintDecorations(f, run, runWidth, DecorationPass::LineThrough, how, ctx);
    }
  };
  if (!paint.shadows.empty()) {
    // Decorations follow the fragment's own shadows; glyphs follow their segment's (a highlight can restyle them).
    shadowLayers(paint.shadows, 0, 0, true);   // decorations only
  }
  for (const Segment& seg : segments) {
    const TextPaintStyle& p = paintFor(seg);
    if (p.shadows.empty()) continue;
    shadowLayers(p.shadows, seg.begin, seg.end, false);
  }

  // 3. Underline and overline, below the text (Text Decoration 3 §2.2).
  if (decorated) paintDecorations(f, run, runWidth, DecorationPass::UnderAndOver, {}, ctx);

  // 4. The glyph runs.
  if (hasInk) {
    for (const Segment& seg : segments) {
      const TextPaintStyle& p = paintFor(seg);
      GlyphPaintSpec spec;
      spec.fill = p.fill;
      spec.drawFill = p.paintsFill();
      spec.stroke = p.stroke;
      spec.strokeWidth = p.paintsStroke() ? p.strokeWidth : 0;
      spec.strokeFirst = p.strokeFirst;
      if (!spec.drawFill && !(spec.strokeWidth > 0)) continue;
      emitGlyphs(ctx, f, run, seg.begin, seg.end, spec, gfx::Point(0, 0));
    }
  }

  // 5. Line-through above the text; 6. emphasis marks.
  if (decorated) paintDecorations(f, run, runWidth, DecorationPass::LineThrough, {}, ctx);
  if (hasInk) paintEmphasisMarks(f, run, paint, ctx);
  if (rotated) ctx.builder().restore();
}

namespace text {

gfx::AffineTransform lineToPage(const layout::PhysicalTextFragment& f, float left, float top) {
  // sideways-lr reads bottom to top with the glyph tops to the left: an ascent from the box's left edge.
  if (f.style().writingMode() == gfx::WritingMode::SidewaysLr)
    return {0, -1, 1, 0, left + f.metrics().ascent.toFloat(), top + f.size().height.toFloat()};
  return {0, 1, -1, 0, left + f.metrics().descent.toFloat(), top};
}

}  // namespace text

gfx::Path TextPainterTools::glyphOutline(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset) {
  const float left = offset.left.toFloat(), top = offset.top.toFloat();
  if (!f.style().isHorizontalWritingMode()) {
    GlyphRun run = buildGlyphRun(f, 0, 0);
    return glyphOutlines(run, 0, run.glyphs.size(), &f.style()).transformed(lineToPage(f, left, top));
  }
  GlyphRun run = buildGlyphRun(f, left, snappedBaseline(f, top, deviceScale(f.layoutText().view())));
  return glyphOutlines(run, 0, run.glyphs.size(), &f.style());
}

std::optional<gfx::Rect> TextPainterTools::caretRect(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset,
                                                     uint32_t textContentOffset, float width) {
  if (textContentOffset < f.startOffset() || textContentOffset > f.endOffset()) return std::nullopt;
  const float left = offset.left.toFloat(), top = offset.top.toFloat();
  const float dsf = deviceScale(f.layoutText().view());
  if (!f.style().isHorizontalWritingMode()) {
    // The bar lies across the line: `width` px along it, the fragment's thickness across it.
    GlyphRun run = buildGlyphRun(f, 0, 0);
    if (!run.result) return gfx::Rect(left, top, f.size().width.toFloat(), width);
    const float along = caretXForOffset(run, textContentOffset);
    const float y = f.style().writingMode() == gfx::WritingMode::SidewaysLr ? top + f.size().height.toFloat() - along : top + along;
    return gfx::Rect(left, snapToDevice(y, dsf), f.size().width.toFloat(), width);
  }
  GlyphRun run = buildGlyphRun(f, left, snappedBaseline(f, top, dsf));
  if (!run.result) return gfx::Rect(left, top, width, f.size().height.toFloat());
  float x = run.x + caretXForOffset(run, textContentOffset);
  auto [lineTop, lineHeight] = lineExtent(f, offset);
  return gfx::Rect(snapToDevice(x, dsf), lineTop, width, lineHeight);
}

bool TextPainterTools::paintCaret(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset, uint32_t textContentOffset,
                                  gfx::Color color, PaintContext& ctx, float width) {
  if (!ctx.options().paintCaret) return false;
  std::optional<gfx::Rect> rect = caretRect(f, offset, textContentOffset, width);
  if (!rect || rect->isEmpty()) return false;
  ctx.builder().drawCaret({*rect, color});
  return true;
}

}  // namespace web::paint
