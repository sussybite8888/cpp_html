// Painting and hit testing of SVG text (svg_text_painter.h).
#include "svg/layout/text/svg_text_painter.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

#include "fonts/opentype/bitmap_glyphs.h"
#include "gfx/image.h"
#include "dom/document.h"
#include "paint/display_list.h"
#include "style/style_engine.h"
#include "style/types/svg.h"
#include "svg/elements/svg_element.h"
#include "svg/layout/svg_geometry.h"

namespace web::svg {
namespace {

constexpr double kDegrees = 180 / std::numbers::pi;
constexpr double kMaxPaintFontSize = 10000;

// CSS Writing Modes 4 §7.1 (as paint-text's glyph_run.h): an upright glyph's outline is drawn through this transform
// from the page's axes ("upright space") into the rotated line space of vertical text.
const gfx::AffineTransform kLineFromUpright{0, -1, 1, 0, 0, 0};
gfx::DoublePoint uprightFromLine(gfx::DoublePoint p) { return {-p.y, p.x}; }

double scaleOf(const gfx::AffineTransform& m) { return std::sqrt((m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d) / 2); }

// The ink width Chrome 156 on macOS gives a glyph stroke of nominal device width `w` (paint-text's text_glyphs.cpp
// calibration of Skia's glyph stroker, which SVG text strokes go through too).
double effectiveStrokeWidth(double w) {
  struct Knot { double w, eff; };
  static constexpr Knot kKnots[] = {{0, 0}, {0.25, 0.12}, {0.5, 0.26}, {1, 0.62}, {1.5, 1.06}, {2, 1.54}, {3, 2.55}, {4, 3.55}};
  if (!(w > 0)) return 0;
  constexpr size_t n = std::size(kKnots);
  if (w >= kKnots[n - 1].w) return w - (kKnots[n - 1].w - kKnots[n - 1].eff);
  size_t i = 0;
  while (w > kKnots[i + 1].w) ++i;
  const double t = (w - kKnots[i].w) / (kKnots[i + 1].w - kKnots[i].w);
  return kKnots[i].eff + (kKnots[i + 1].eff - kKnots[i].eff) * t;
}

double devicePixelRatioOf(const SVGTextLayout& L) {
  if (L.elements.empty()) return 1;
  if (auto* engine = dynamic_cast<style::StyleEngine*>(L.elements[0].element->document().renderingHost())) {
    const double dpr = engine->mediaEnvironment().devicePixelRatio;
    if (dpr > 0 && std::isfinite(dpr)) return dpr;
  }
  return 1;
}

// A run of consecutive characters painted together: one element's style, one rotation and glyph stretch (so their
// line spaces differ by a translation only).
struct Group {
  uint32_t first = 0, end = 0;
  uint32_t owner = 0;
  double angle = 0, stretch = 1;
};

std::vector<Group> groupsOf(const SVGTextLayout& L) {
  std::vector<Group> out;
  for (uint32_t i = 0; i < L.chars.size(); ++i) {
    const SVGTextCharacter& c = L.chars[i];
    if (c.hidden) continue;
    const double angle = c.angle + L.frameAngle(i);
    if (!out.empty() && out.back().end == i && out.back().owner == c.owner && out.back().angle == angle && out.back().stretch == c.lengthAdjust) {
      out.back().end = i + 1;
      continue;
    }
    out.push_back({i, i + 1, c.owner, angle, c.lengthAdjust});
  }
  return out;
}

// The group's frame: user space = frame * (line-space coordinates relative to the frame origin).
gfx::AffineTransform frameOf(const Group& g) {
  gfx::AffineTransform m;
  if (g.angle != 0) m = gfx::AffineTransform::rotation(g.angle / kDegrees);
  if (g.stretch != 1) m = m * gfx::AffineTransform::scaling(g.stretch, 1);
  return m;
}

// Where character i's line space starts (its left edge on the position's baseline) in the frame's coordinates.
gfx::DoublePoint originInFrame(const SVGTextLayout& L, uint32_t i, const gfx::AffineTransform& inverseFrame) {
  const SVGTextCharacter& c = L.chars[i];
  gfx::DoublePoint p = inverseFrame.map(c.position);
  if (c.rtl && !L.vertical) p.x -= c.advance;
  return p;
}

// A glyph's line-space origin relative to its character's line space.
gfx::DoublePoint glyphLinePosition(const SVGTextLayout& L, uint32_t i, const SVGTextGlyph& g) {
  const SVGTextElementInfo& e = L.elements[L.chars[i].owner];
  return {g.x, (g.upright ? e.dominant - e.central : e.dominant) + g.y};
}

// The glyph outline in the text's user space.
void addGlyphOutline(gfx::Path& out, const SVGTextLayout& L, uint32_t i, const SVGTextGlyph& g) {
  const fonts::Font& font = *L.fonts[g.font];
  const gfx::Path& outline = font.glyphPath(g.id);
  if (outline.isEmpty()) return;
  const double k = L.elements[L.chars[i].owner].fontScale;
  const gfx::DoublePoint p = glyphLinePosition(L, i, g);
  gfx::AffineTransform m = L.charTransform(i);
  if (g.upright) {
    const gfx::DoublePoint u = uprightFromLine(p);
    m = m * kLineFromUpright * gfx::AffineTransform::translation(u.x, u.y);
  } else {
    m = m * gfx::AffineTransform::translation(p.x, p.y);
  }
  out.addPath(outline, m * gfx::AffineTransform::scaling(1 / k, 1 / k));
}

class Painter {
 public:
  Painter(const SVGTextLayout& L, SVGTextPaintContext& ctx)
      : L_(L), ctx_(ctx), paintScale_(scaleOf(ctx.userToTarget())), dsf_(devicePixelRatioOf(L)) {
    if (!(paintScale_ > 0) || !std::isfinite(paintScale_)) paintScale_ = 1;
  }

  void run() {
    for (const Group& g : groupsOf(L_)) {
      const SVGTextElementInfo& owner = L_.elements[g.owner];
      if (owner.style->visibility() != style::EVisibility::Visible) continue;
      const gfx::AffineTransform frame = frameOf(g);
      std::optional<gfx::AffineTransform> inverse = frame.inverse();
      if (!inverse) continue;
      // SVG 2 §11.10.1.1: underline and overline are painted before the glyphs, line-through after them.
      decorations(g, frame, *inverse, false);
      glyphs(g, frame, *inverse);
      decorations(g, frame, *inverse, true);
    }
  }

 private:
  // The paint-space font for a layout font: the same face at the size the glyphs reach the target (the text
  // rasterizer's glyph masks and contrast depend on it), or null when that size is unusable.
  RefPtr<fonts::Font> paintFont(uint32_t index, double fontScale) {
    const fonts::Font& f = *L_.fonts[index];
    const double size = f.size() / fontScale * paintScale_;
    if (!(size > 0) || size > kMaxPaintFontSize) return nullptr;
    if (std::fabs(size - f.size()) < 1e-4) return L_.fonts[index];
    return fonts::FontCache::instance().font(f.dataRef(), static_cast<float>(size), f.synthesis(), f.metricsOverride());
  }

  void glyphs(const Group& g, const gfx::AffineTransform& frame, const gfx::AffineTransform& inverse) {
    const SVGTextElementInfo& owner = L_.elements[g.owner];
    const style::ComputedStyle& s = *owner.style;
    const style::SVGPaint& fill = s.fill();
    const style::SVGPaint& stroke = s.stroke();
    // Solid fills and strokes go through glyph runs (Chrome draws SVG text with its text renderer); any other paint
    // (gradients, patterns, context paints, non-scaling strokes) is the SVG painter's outline painting of the glyph
    // outlines.
    const bool solidFill = fill.isNone() || fill.type() == style::SVGPaint::Type::Color;
    const bool solidStroke = stroke.isNone() || (stroke.type() == style::SVGPaint::Type::Color && s.vectorEffect() == style::EVectorEffect::None);
    if (solidFill && solidStroke) {
      Runs runs;
      if (!fill.isNone()) {
        gfx::Color color = fill.color().resolve(currentColorOf(s));
        color.a *= std::clamp(s.fillOpacity(), 0.0f, 1.0f);
        if (color.a > 0) runs.fill = color;
      }
      if (!stroke.isNone()) {
        gfx::StrokeStyle style = strokeStyleFor(*owner.element, s, nullptr);
        gfx::Color color = stroke.color().resolve(currentColorOf(s));
        color.a *= std::clamp(s.strokeOpacity(), 0.0f, 1.0f);
        if (style.width > 0 && color.a > 0) {
          runs.stroke = color;
          runs.strokeStyle = style;
        }
      }
      runs.strokeFirst = false;
      for (style::PaintLayer layer : s.paintOrder().layers()) {
        if (layer == style::PaintLayer::Stroke) runs.strokeFirst = true;
        if (layer == style::PaintLayer::Fill) break;
      }
      if (!runs.fill && !runs.stroke) return;
      if (glyphRuns(g, frame, inverse, runs)) return;
    }
    gfx::Path outline;
    for (uint32_t i = g.first; i < g.end; ++i)
      for (uint32_t k = 0; k < L_.chars[i].glyphCount; ++k) addGlyphOutline(outline, L_, i, L_.glyphs[L_.chars[i].firstGlyph + k]);
    if (outline.isEmpty()) return;
    ctx_.paintOutline(*owner.element, s, outline, boxOf(g.owner), {});
  }

  struct Runs {
    std::optional<gfx::Color> fill, stroke;
    gfx::StrokeStyle strokeStyle;   // user units
    bool strokeFirst = false;
  };

  // DrawGlyphs items in the frame scaled to paint size, one per font and orientation, fill and stroke in paint-order;
  // false when the sizes do not allow it (the caller paints outlines instead).
  bool glyphRuns(const Group& g, const gfx::AffineTransform& frame, const gfx::AffineTransform& inverse, const Runs& runs) {
    const double fontScale = L_.elements[g.owner].fontScale;
    struct Batch {
      RefPtr<fonts::Font> font;
      bool upright = false;
      std::vector<gfx::ExtCanvas::GlyphDraw> glyphs;
      std::vector<std::pair<fonts::GlyphId, gfx::Point>> bitmaps;   // color bitmap glyphs (sbix / CBDT)
    };
    std::vector<Batch> batches;
    std::vector<RefPtr<fonts::Font>> fonts(L_.fonts.size());
    std::vector<bool> tried(L_.fonts.size(), false);
    for (uint32_t i = g.first; i < g.end; ++i) {
      const gfx::DoublePoint origin = originInFrame(L_, i, inverse);
      for (uint32_t k = 0; k < L_.chars[i].glyphCount; ++k) {
        const SVGTextGlyph& gl = L_.glyphs[L_.chars[i].firstGlyph + k];
        if (!tried[gl.font]) {
          tried[gl.font] = true;
          fonts[gl.font] = paintFont(gl.font, fontScale);
        }
        const RefPtr<fonts::Font>& font = fonts[gl.font];
        if (!font) return false;
        const gfx::DoublePoint lp = glyphLinePosition(L_, i, gl);
        gfx::DoublePoint p{(origin.x + lp.x) * paintScale_, (origin.y + lp.y) * paintScale_};
        if (gl.upright) p = uprightFromLine(p);
        auto it = std::find_if(batches.begin(), batches.end(), [&](const Batch& b) { return b.font == font && b.upright == gl.upright; });
        if (it == batches.end()) {
          batches.push_back({font, gl.upright, {}, {}});
          it = batches.end() - 1;
        }
        const gfx::Point at(static_cast<float>(p.x), static_cast<float>(p.y));
        if (const fonts::opentype::BitmapGlyphs* bitmaps = font->data().bitmapGlyphs(); bitmaps && bitmaps->hasGlyph(gl.id)) {
          it->bitmaps.push_back({gl.id, at});
          continue;
        }
        const gfx::Path& outline = font->glyphPath(gl.id);
        if (!outline.isEmpty()) it->glyphs.push_back({&outline, at, font->uniqueId(), gl.id});
      }
    }
    const gfx::AffineTransform space = frame * gfx::AffineTransform::scaling(1 / paintScale_, 1 / paintScale_);
    for (Batch& b : batches) {
      if (b.glyphs.empty() && b.bitmaps.empty()) continue;
      const gfx::AffineTransform local = b.upright ? space * kLineFromUpright : space;
      ctx_.withUserSpace(local, [&] {
        paint::DisplayListBuilder& builder = ctx_.builder();
        auto fill = [&] {
          if (!runs.fill) return;
          for (const auto& [id, at] : b.bitmaps) bitmapGlyph(builder, *b.font, id, at, runs.fill->a);
          if (b.glyphs.empty()) return;
          if (b.font->syntheticBold()) {
            // Skia's fake bold, as paint-text draws it on macOS: the outline filled and stroked by the extra width
            // less the part Chrome's text rendering does not show (0.43 px).
            gfx::Path path;
            for (const auto& d : b.glyphs) path.addPath(*d.outline, gfx::AffineTransform::translation(d.position.x, d.position.y));
            builder.fillPath(path, gfx::FillRule::NonZero, gfx::Paint::solid(*runs.fill));
            gfx::StrokeStyle bold;
            bold.width = std::max(0.0f, b.font->syntheticBoldExtra() - 0.43f);
            bold.join = gfx::LineJoin::Miter;
            bold.miterLimit = 4;
            if (bold.width > 0) builder.strokePath(std::move(path), bold, gfx::Paint::solid(*runs.fill));
            return;
          }
          paint::DrawGlyphsItem item;
          item.glyphs = b.glyphs;
          item.font = RefPtr<const fonts::Font>(b.font.get());
          item.paint = gfx::Paint::solid(*runs.fill);
          builder.drawGlyphs(std::move(item));
        };
        auto stroke = [&] {
          if (!runs.stroke || b.glyphs.empty()) return;
          paint::DrawGlyphsItem item;
          item.glyphs = b.glyphs;
          item.font = RefPtr<const fonts::Font>(b.font.get());
          item.paint = gfx::Paint::solid(*runs.stroke);
          gfx::StrokeStyle style = runs.strokeStyle;
          // Chrome strokes glyph outlines at the device size thinner than nominal (paint-text's calibration of
          // Skia's glyph stroker on macOS, tests/probes/paint-text/stroke.html).
          const double device = style.width * paintScale_ * dsf_;
          style.width = static_cast<float>(effectiveStrokeWidth(device) / dsf_);
          if (!(style.width > 0)) return;
          for (float& d : style.dash) d = static_cast<float>(d * paintScale_);
          style.dashOffset = static_cast<float>(style.dashOffset * paintScale_);
          item.stroke = style;
          builder.drawGlyphs(std::move(item));
        };
        if (runs.strokeFirst) {
          stroke();
          fill();
        } else {
          fill();
          stroke();
        }
      });
    }
    return true;
  }

  // A color bitmap glyph (Apple Color Emoji's sbix, CBDT) at the strike nearest its size.
  void bitmapGlyph(paint::DisplayListBuilder& builder, const fonts::Font& font, fonts::GlyphId id, gfx::Point at, float alpha) {
    std::optional<fonts::opentype::BitmapGlyphs::Glyph> g = font.data().bitmapGlyphs()->glyph(id, font.size());
    if (!g || !g->bitmap || !(g->scale > 0)) return;
    paint::DrawImageItem item;
    item.image = gfx::BitmapImage::create(g->bitmap);
    const float w = static_cast<float>(g->bitmap->width()), h = static_cast<float>(g->bitmap->height());
    item.dest = gfx::Rect(at.x + g->offset.x * g->scale, at.y + g->offset.y * g->scale, w * g->scale, h * g->scale);
    item.src = gfx::Rect(0, 0, w, h);
    item.opacity = alpha;
    builder.drawImage(std::move(item));
  }

  // SVG 2 §11.10.1.1 / CSS Text Decoration 3: each decoration of the group's style, painted with the fill and stroke
  // of the element that applied it, as one rectangle per run of adjoining characters on one baseline. Geometry
  // follows Blink's TextDecorationInfo at the screen size: thickness auto 1/10 em (at least one device pixel), the
  // underline a gap of half the thickness under the alphabetic baseline, the overline on top of the cell, the
  // line-through 2/3 of the ascent down from it.
  void decorations(const Group& g, const gfx::AffineTransform& frame, const gfx::AffineTransform& inverse, bool lineThrough) {
    const SVGTextElementInfo& owner = L_.elements[g.owner];
    const auto& list = owner.style->appliedTextDecorations().list();
    for (size_t index = 0; index < list.size(); ++index) {
      const style::AppliedTextDecoration& d = list[index];
      const uint8_t lines = d.lines & (lineThrough ? style::AppliedTextDecoration::kLineThrough
                                                   : (style::AppliedTextDecoration::kUnderline | style::AppliedTextDecoration::kOverline));
      if (!lines) continue;
      // The decorating element: the outermost text content element on the owner's chain whose parent does not have
      // the decoration yet (the <text> for one inherited from outside).
      uint32_t decorating = g.owner;
      for (uint32_t e = g.owner; e != kNoIndex; e = L_.elements[e].parent) {
        if (L_.elements[e].style->appliedTextDecorations().list().size() <= index) break;
        decorating = e;
      }
      const SVGTextElementInfo& dec = L_.elements[decorating];
      const double k = dec.fontScale;
      const double zoom = std::max(0.01f, dec.style->effectiveZoom());
      double thickness = dec.fontSize / 10;
      if (d.thicknessFromFont && dec.underlineThickness > 0) thickness = dec.underlineThickness;
      else if (!d.thicknessFromFont && d.thickness.isSpecified()) thickness = d.thickness.resolveFloat(static_cast<float>(dec.fontSize * zoom)) / zoom;
      thickness = std::max(thickness, 1 / k);
      for (uint8_t line : {style::AppliedTextDecoration::kUnderline, style::AppliedTextDecoration::kOverline,
                           style::AppliedTextDecoration::kLineThrough}) {
        if (!(lines & line)) continue;
        const double baseline = owner.dominant, top = owner.dominant - owner.ascent;
        double y = 0;
        if (line == style::AppliedTextDecoration::kUnderline) {
          const double offset = d.underlineOffset.isSpecified() ? d.underlineOffset.resolveFloat(static_cast<float>(dec.fontSize * zoom)) / zoom : 0;
          y = baseline + (d.underlineOffset.isSpecified() ? offset : std::max(1.0, std::ceil(thickness * k / 2)) / k);
        } else if (line == style::AppliedTextDecoration::kOverline) {
          y = top - thickness;
        } else {
          y = top + dec.ascent * 2 / 3 - thickness / 2;
        }
        gfx::Path path;
        double spanLeft = 0, spanRight = 0, spanY = 0;
        bool open = false;
        auto flush = [&] {
          if (open && spanRight > spanLeft)
            path.addRect(gfx::Rect(static_cast<float>(spanLeft), static_cast<float>(spanY + y), static_cast<float>(spanRight - spanLeft),
                                   static_cast<float>(thickness)));
          open = false;
        };
        for (uint32_t i = g.first; i < g.end; ++i) {
          const gfx::DoublePoint o = originInFrame(L_, i, inverse);
          const double right = o.x + L_.chars[i].advance;
          if (open && std::fabs(o.y - spanY) < 1e-6 && std::fabs(o.x - spanRight) < 0.5) {
            spanRight = std::max(spanRight, right);
            spanLeft = std::min(spanLeft, o.x);
            continue;
          }
          flush();
          spanLeft = o.x;
          spanRight = right;
          spanY = o.y;
          open = true;
        }
        flush();
        if (path.isEmpty()) continue;
        path.transform(frame);
        ctx_.paintOutline(*dec.element, *dec.style, path, boxOf(decorating), {});
      }
    }
  }

  // The object bounding box of an element (the reference box of its paint servers), computed once per paint.
  gfx::DoubleRect boxOf(uint32_t element) {
    auto it = boxes_.find(element);
    if (it == boxes_.end()) it = boxes_.emplace(element, L_.boundingBox(element).value_or(gfx::DoubleRect())).first;
    return it->second;
  }

  const SVGTextLayout& L_;
  SVGTextPaintContext& ctx_;
  std::unordered_map<uint32_t, gfx::DoubleRect> boxes_;
  double paintScale_;
  double dsf_;
};

}  // namespace

void paintSVGText(const SVGTextLayout& layout, SVGTextPaintContext& context) {
  if (layout.empty()) return;
  Painter(layout, context).run();
}

gfx::Path svgTextOutline(const SVGTextLayout& L) {
  gfx::Path out;
  for (uint32_t i = 0; i < L.chars.size(); ++i) {
    const SVGTextCharacter& c = L.chars[i];
    if (c.hidden || L.elements[c.owner].style->visibility() != style::EVisibility::Visible) continue;
    for (uint32_t k = 0; k < c.glyphCount; ++k) addGlyphOutline(out, L, i, L.glyphs[c.firstGlyph + k]);
  }
  return out;
}

const SVGElement* hitTestSVGText(const SVGTextLayout& L, gfx::DoublePoint user) {
  if (L.elements.empty()) return nullptr;
  const style::ComputedStyle& textStyle = *L.elements[0].style;
  if (textStyle.pointerEvents() == style::EPointerEvents::BoundingBox) {
    std::optional<gfx::DoubleRect> box = L.boundingBox(0);
    if (box && user.x >= box->x && user.x <= box->right() && user.y >= box->y && user.y <= box->bottom()) return L.elements[0].element;
  }
  for (uint32_t i = static_cast<uint32_t>(L.chars.size()); i-- > 0;) {
    const SVGTextCharacter& c = L.chars[i];
    if (c.hidden) continue;
    const style::ComputedStyle& s = *L.elements[c.owner].style;
    // SVG 2 §15.6 pointer-events (Blink's PointerEventsHitRules for text): which of the visibility, fill and stroke
    // conditions the value requires; the character cell is what is hit.
    using P = style::EPointerEvents;
    const P pe = s.pointerEvents();
    if (pe == P::None || pe == P::BoundingBox) continue;
    const bool needVisible = pe == P::Auto || pe == P::Visiblepainted || pe == P::Visiblefill || pe == P::Visiblestroke || pe == P::Visible;
    if (needVisible && s.visibility() != style::EVisibility::Visible) continue;
    const bool canFill = pe != P::Visiblestroke && pe != P::Stroke, canStroke = pe != P::Visiblefill && pe != P::Fill;
    const bool requirePaint = pe == P::Auto || pe == P::Visiblepainted || pe == P::Painted;
    const bool hits = (canFill && (!requirePaint || !s.fill().isNone())) || (canStroke && (!requirePaint || !s.stroke().isNone()));
    if (!hits) continue;
    std::optional<gfx::AffineTransform> inverse = L.charTransform(i).inverse();
    if (!inverse) continue;
    const gfx::DoublePoint local = inverse->map(user);
    const gfx::DoubleRect r = L.localCell(i);
    if (local.x >= r.x && local.x <= r.right() && local.y >= r.y && local.y <= r.bottom()) return L.elements[c.owner].element;
  }
  return nullptr;
}

}  // namespace web::svg
