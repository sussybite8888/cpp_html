#include "paint/text/text_decoration.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include "layout/layout_object.h"
#include "paint/display_list.h"
#include "style/computed_style.h"

namespace web::paint::text {

namespace {

using Line = style::AppliedTextDecoration;
using Interval = std::pair<float, float>;

constexpr float kMaxDilation = 13;     // Blink kDecorationClipMaxDilation
constexpr size_t kMaxMarks = 4096;     // dots, dashes and wave segments per line: hostile widths stay bounded

// The box whose font decorates line `index` of `own`'s list. CSS Text Decoration 3 §2.1 names the box that applied the
// decoration, but Blink (and so Chrome) uses the font of the block that holds the line: the inline ancestors up to
// and including the containing block. A decoration propagated into a block from an ancestor therefore takes that
// block's font (`<a underline><h2 32px>` gets the heading's 3 px line), while a smaller span inside an underlined
// paragraph keeps the paragraph's line.
const style::ComputedStyle& decoratingStyle(const layout::LayoutObject& text, size_t index, const style::ComputedStyle& own) {
  const style::ComputedStyle* best = nullptr;
  for (const layout::LayoutObject* o = text.parent(); o; o = o->parent()) {
    if (o->style().appliedTextDecorations().list().size() <= index) break;
    best = &o->style();
    if (!o->isInline()) break;
  }
  return best ? *best : own;
}

// CSS Text Decoration 3 §3.2 text-decoration-thickness; Blink ComputeDecorationThickness (minimum 1 px).
float resolvedThickness(const Line& d, const fonts::Font& font) {
  const float autoThickness = std::max(1.0f, font.size() / 10.0f);
  if (d.thicknessFromFont) {
    float t = font.metrics().underlineThickness;
    return t > 0 ? std::max(1.0f, t) : autoThickness;
  }
  if (d.thickness.isSpecified()) return std::max(1.0f, d.thickness.resolveFloat(font.size()));
  return autoThickness;
}

// Skia draws the non-AA solid decoration rect on whole pixel rows: the thickness is floored (Chrome 155 shows 2 rows
// for the 2.8 px auto thickness of a 28 px font), the position stays that of the unsnapped thickness.
float snappedThickness(float t) { return std::max(1.0f, std::floor(t)); }

struct LineGeometry {
  float top = 0;         // y of the line's top edge
  float thickness = 0;   // resolved (unsnapped)
};

// Text Decoration 3 §3.3 text-underline-position and §3.4 text-underline-offset; Blink
// TextDecorationInfo::ComputeUnderlineOffset: auto sits `gap` below the alphabetic baseline, under below the
// descenders, from-font at the font's underline position.
float underlineOffset(const Line& d, const style::ComputedStyle& s, const fonts::Font& font, float thickness) {
  const style::TextUnderlinePosition pos = s.textUnderlinePosition();
  const float offset = d.underlineOffset.isSpecified() ? d.underlineOffset.resolveFloat(font.size()) : 0.0f;
  const bool hasOffset = d.underlineOffset.isSpecified();
  if (pos.under) return font.metrics().descent + offset;
  if (pos.fromFont && font.metrics().underlinePosition != 0) return -font.metrics().underlinePosition + offset;
  if (hasOffset) return offset;
  float gap = std::max(1.0f, std::ceil(thickness / 2.0f));
  return gap;
}

// x extents (relative to the glyph origin) of the outline inside the band [bandTop, bandBottom] (y down, relative to
// the baseline): every flattened segment clipped to the band contributes its x range (Skia SkFont::getIntercepts).
std::vector<Interval> glyphIntercepts(const gfx::Path& outline, float bandTop, float bandBottom) {
  std::vector<Interval> out;
  gfx::Rect bounds = outline.bounds();
  if (bounds.isEmpty() || bounds.bottom() < bandTop || bounds.y > bandBottom) return out;
  for (const std::vector<gfx::Point>& poly : outline.flatten(0.2f)) {
    for (size_t i = 0; i + 1 < poly.size() + 1 && poly.size() > 1; ++i) {
      gfx::Point a = poly[i], b = poly[(i + 1) % poly.size()];
      if ((a.y < bandTop && b.y < bandTop) || (a.y > bandBottom && b.y > bandBottom)) continue;
      auto at = [&](float y) {
        if (a.y == b.y) return a.x;
        return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y));
      };
      float x0 = a.x, x1 = b.x;
      if (a.y != b.y) {
        float ya = std::clamp(a.y, bandTop, bandBottom), yb = std::clamp(b.y, bandTop, bandBottom);
        x0 = at(ya);
        x1 = at(yb);
      }
      out.push_back({std::min(x0, x1), std::max(x0, x1)});
    }
  }
  return out;
}

// CSS Text Decoration 4 §3.5 text-decoration-skip-ink: auto: the line is interrupted where it would touch glyph ink,
// each interruption padded by the line thickness (Blink dilates every intercept by the thickness, at most 13 px).
std::vector<Interval> skipInk(const GlyphRun& run, float x0, float x1, float bandTop, float bandBottom, float thickness) {
  std::vector<Interval> cuts;
  const float dilation = std::min(thickness, kMaxDilation);
  // The band in glyph space depends on the glyph's vertical offset, so the cache keys on it too.
  std::map<std::tuple<uint32_t, fonts::GlyphId, int>, std::vector<Interval>> cache;
  for (const PositionedGlyph& g : run.glyphs) {
    auto key = std::make_tuple(g.fontIndex, g.id, static_cast<int>(std::lround(g.pos.y * 8)));
    auto it = cache.find(key);
    if (it == cache.end()) {
      const gfx::Path& outline = run.font(g).glyphPath(g.id);
      it = cache.emplace(key, glyphIntercepts(outline, bandTop - g.pos.y, bandBottom - g.pos.y)).first;
    }
    for (const Interval& iv : it->second) cuts.push_back({g.pos.x + iv.first - dilation, g.pos.x + iv.second + dilation});
  }
  std::sort(cuts.begin(), cuts.end());
  std::vector<Interval> segments;
  float cursor = x0;
  for (const Interval& c : cuts) {
    if (c.second <= cursor) continue;
    if (c.first >= x1) break;
    if (c.first > cursor) segments.push_back({cursor, std::min(c.first, x1)});
    cursor = std::max(cursor, c.second);
    if (cursor >= x1) break;
  }
  if (cursor < x1) segments.push_back({cursor, x1});
  return segments;
}

// Blink StrokeData::SelectBestDashGap for an open stroke.
float bestDashGap(float length, float dash, float gap) {
  float available = length + gap;
  float minDashes = std::floor(available / (dash + gap));
  if (minDashes < 1) return gap;
  float maxDashes = minDashes + 1;
  float minGap = minDashes > 1 ? (length - minDashes * dash) / (minDashes - 1) : gap;
  float maxGap = (length - maxDashes * dash) / (maxDashes - 1);
  return (maxGap <= 0 || std::fabs(minGap - gap) < std::fabs(maxGap - gap)) ? minGap : maxGap;
}

// Dots (dotted: round, diameter = thickness, gap = thickness) or dashes (dashed: Blink's 3:2 ratios below 3 px,
// 2:1 from 3 px) along [x0, x1) at the line's vertical center `cy`.
void addDashes(gfx::Path& out, float x0, float x1, float cy, float thickness, bool dotted) {
  float length = x1 - x0;
  if (length <= 0) return;
  float dash = dotted ? thickness : thickness * (thickness >= 3 ? 2.0f : 3.0f);
  float gap = dotted ? thickness : thickness * (thickness >= 3 ? 1.0f : 2.0f);
  if (length <= dash) {
    gap = 0;
  } else {
    gap = bestDashGap(length, dash, gap);
  }
  float pitch = dash + gap;
  if (pitch <= 0) return;
  if (length / pitch > kMaxMarks) return;
  for (float x = x0; x < x1 - 0.01f; x += pitch) {
    float w = std::min(dash, x1 - x);
    if (dotted) out.addEllipse(gfx::Rect(x, cy - thickness / 2, w, thickness));
    else out.addRect(gfx::Rect(x, cy - thickness / 2, w, thickness));
  }
}

// Wavy geometry, fitted on Chrome 156 renderings of `text-decoration: underline wavy` at thickness 1 to 4 (the probe
// tests/probes/paint-text/wavy.html): the line is a chain of cubic curves, each `2t + 1.5` wide (period 4t + 3: 7, 11,
// 15, 19 px), starting at the line's left edge on its center line and going down first; both control points sit near the middle of
// the curve (0.45 and 0.55 of its width), `1.2t + 0.5` off the center line (so the wave peaks 0.75 of that off center); the center
// line is `t + 1.5` below the top of the solid line that the same decoration would draw.
float wavyHalfPeriod(float t) { return 2 * t + 1.5f; }
float wavyControlOffset(float t) { return 1.2f * t + 0.5f; }
float wavyCenterBelowTop(float t) { return t + 1.5f; }
// Half the peak-to-peak height of the stroked wave: what an ink-skipping wave must clear.
// A 1 px wave is drawn about 0.88 px wide in Chrome (its thin strokes carry less ink than the nominal width gives).
float wavyStrokeWidth(float t) { return t - 0.12f * std::clamp(2.0f - t, 0.0f, 1.0f); }
float wavyReach(float t) { return 0.75f * wavyControlOffset(t) + t / 2; }

gfx::Path wavyPath(float x0, float x1, float cy, float thickness) {
  gfx::Path path;
  const float step = wavyHalfPeriod(thickness), ctrl = wavyControlOffset(thickness);
  if (x1 <= x0 || (x1 - x0) / step > kMaxMarks) return path;
  path.moveTo(gfx::Point(x0, cy));
  float sign = 1;
  for (float x = x0; x < x1; x += step) {
    // The last curve is cut at x1 by shrinking it, which keeps the wave's slope at the cut.
    float w = std::min(step, x1 - x);
    path.cubicTo(gfx::Point(x + w * 0.45f, cy + sign * ctrl), gfx::Point(x + w * 0.55f, cy + sign * ctrl), gfx::Point(x + w, cy));
    sign = -sign;
  }
  return path;
}

struct Painter {
  PaintContext& ctx;
  const DecorationPaint& paint;

  gfx::Color colorOf(const Line& d) const { return paint.color ? *paint.color : d.color; }

  void fillPath(gfx::Path path, gfx::Color color) {
    if (path.isEmpty() || color.isTransparent()) return;
    if (paint.blurSigma > 0) {
      gfx::Shadow shadow;
      shadow.color = color;
      shadow.offset = paint.offset;
      shadow.blurSigma = paint.blurSigma;
      ctx.builder().drawPathShadow({std::move(path), shadow});
      return;
    }
    if (paint.offset.x != 0 || paint.offset.y != 0)
      path = path.transformed(gfx::AffineTransform::translation(paint.offset.x, paint.offset.y));
    ctx.builder().fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(color));
  }

  void fillRect(const gfx::Rect& rect, gfx::Color color) {
    if (rect.isEmpty() || color.isTransparent()) return;
    if (paint.blurSigma > 0) {
      gfx::Path p;
      p.addRect(rect);
      fillPath(std::move(p), color);
      return;
    }
    gfx::Rect moved = rect;
    moved.x += paint.offset.x;
    moved.y += paint.offset.y;
    ctx.builder().fillRect(moved, gfx::Paint::solid(color));
  }

  void strokeWave(gfx::Path path, float thickness, gfx::Color color) {
    if (path.isEmpty() || color.isTransparent()) return;
    gfx::StrokeStyle stroke;
    stroke.width = wavyStrokeWidth(thickness);
    stroke.cap = gfx::LineCap::Butt;
    stroke.join = gfx::LineJoin::Round;
    if (paint.blurSigma > 0) {
      // A blurred shadow of the stroke: the shadow of the stroke's fill is approximated by a thickened path.
      gfx::Shadow shadow;
      shadow.color = color;
      shadow.offset = paint.offset;
      shadow.blurSigma = paint.blurSigma;
      gfx::Path band;
      for (const std::vector<gfx::Point>& poly : path.flatten(0.25f))
        for (size_t i = 0; i + 1 < poly.size(); ++i)
          band.addRect(gfx::Rect(std::min(poly[i].x, poly[i + 1].x), std::min(poly[i].y, poly[i + 1].y) - thickness / 2,
                                 std::fabs(poly[i + 1].x - poly[i].x) + 0.01f,
                                 std::fabs(poly[i + 1].y - poly[i].y) + thickness));
      ctx.builder().drawPathShadow({std::move(band), shadow});
      return;
    }
    if (paint.offset.x != 0 || paint.offset.y != 0)
      path = path.transformed(gfx::AffineTransform::translation(paint.offset.x, paint.offset.y));
    ctx.builder().strokePath(std::move(path), stroke, gfx::Paint::solid(color));
  }
};

}  // namespace

bool hasVisibleDecoration(const layout::PhysicalTextFragment& f) {
  for (const Line& d : f.style().appliedTextDecorations().list())
    if (d.lines & (Line::kUnderline | Line::kOverline | Line::kLineThrough)) return true;
  return false;
}

void paintDecorations(const layout::PhysicalTextFragment& f, const GlyphRun& run, float width, DecorationPass pass,
                      const DecorationPaint& how, PaintContext& ctx) {
  const style::ComputedStyle& s = f.style();
  const auto& list = s.appliedTextDecorations().list();
  if (list.empty() || width <= 0 || !std::isfinite(width)) return;
  Painter painter{ctx, how};
  const layout::LayoutObject& object = f.layoutText();
  for (size_t index = 0; index < list.size(); ++index) {
    const Line& d = list[index];
    const style::ComputedStyle& decorating = decoratingStyle(object, index, s);
    const fonts::Font& font = decorating.fontList().primaryFont();
    const float thickness = resolvedThickness(d, font);
    const float painted = snappedThickness(thickness);
    const gfx::Color color = painter.colorOf(d);
    const float x0 = run.x, x1 = run.x + width;
    const float fragmentTop = run.baseline - f.metrics().ascent.toFloat();
    struct Placed { uint8_t line; float top; };
    std::vector<Placed> placed;
    // Text Decoration 3 §2.2: underline then overline below the text, line-through above it.
    if (pass == DecorationPass::UnderAndOver) {
      if (d.lines & Line::kUnderline) placed.push_back({Line::kUnderline, run.baseline + underlineOffset(d, s, font, thickness)});
      // Blink places the overline just above the top of the fragment's box (its bottom edge on that top: Chrome 156
      // draws a 3 px overline of a 32 px fragment at -3..0 from the box top), not at the decorating font's ascent line:
      // with mixed font sizes the line follows the box (Chrome parity over the CSS wording).
      if (d.lines & Line::kOverline) placed.push_back({Line::kOverline, fragmentTop - painted});
    } else if (d.lines & Line::kLineThrough) {
      // Blink: the line-through is centered 2/3 of the decorating font's ascent below the top of the fragment's box
      // (the same spot as a third of the ascent above the baseline when the fragment uses that font; a fragment of
      // another size gets a line that follows the box, not the baseline).
      float center = fragmentTop + font.metrics().ascent * (2.0f / 3.0f);
      placed.push_back({Line::kLineThrough, std::round(center - thickness / 2.0f)});
    }
    for (const Placed& p : placed) {
      // CSS Text Decoration 4 §3.5: `auto` interrupts underline and overline at glyph ink (wavy ones too: Chrome breaks
      // them at descenders over the wave's whole height), `all` every line including the line-through, `none` never.
      const auto skip = s.textDecorationSkipInk();
      const bool inkSkippable = skip == style::ETextDecorationSkipInk::All ||
                                (skip == style::ETextDecorationSkipInk::Auto && p.line != Line::kLineThrough);
      const bool wavy = d.style == css::Keyword::Wavy;
      const float bandTop = wavy ? p.top + wavyCenterBelowTop(thickness) - wavyReach(thickness) : p.top;
      const float bandBottom = wavy ? p.top + wavyCenterBelowTop(thickness) + wavyReach(thickness) : p.top + painted;
      std::vector<Interval> segments;
      if (inkSkippable && !run.empty()) segments = skipInk(run, x0, x1, bandTop, bandBottom, thickness);
      else segments.push_back({x0, x1});
      const float top = p.top;
      for (const Interval& seg : segments) {
        if (seg.second - seg.first <= 0) continue;
        if (d.style == css::Keyword::Dotted || d.style == css::Keyword::Dashed) {
          gfx::Path dashes;
          // Chrome 155 draws dots and dashes with the thickness rounded (3 px dots for the 2.8 px of a 28 px font), where
          // solid lines floor it.
          float rounded = std::max(1.0f, std::round(thickness));
          addDashes(dashes, seg.first, seg.second, top + rounded / 2, rounded, d.style == css::Keyword::Dotted);
          painter.fillPath(std::move(dashes), color);
        } else if (d.style == css::Keyword::Wavy) {
          painter.strokeWave(wavyPath(seg.first, seg.second, top + wavyCenterBelowTop(thickness), thickness), thickness, color);
        } else if (d.style == css::Keyword::Double) {
          // Blink: the second line `thickness + 1` away, below an underline and above an overline.
          float other = p.line == Line::kOverline ? top - (painted + 1) : top + painted + 1;
          painter.fillRect(gfx::Rect(seg.first, top, seg.second - seg.first, painted), color);
          painter.fillRect(gfx::Rect(seg.first, other, seg.second - seg.first, painted), color);
        } else {
          painter.fillRect(gfx::Rect(seg.first, top, seg.second - seg.first, painted), color);
        }
      }
    }
  }
}

}  // namespace web::paint::text
