#include "paint/text/text_decoration.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include "dom/element.h"
#include "layout/layout_object.h"
#include "paint/display_list.h"
#include "paint/text/text_internal.h"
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

// CSS Text Decoration 3 §3.2 text-decoration-thickness; Blink ComputeDecorationThickness (minimum 1 px), in device px:
// Chrome lays out and paints at device size, and this geometry is fitted to it (decoration*.dpr2.ref.png).
float resolvedThickness(const Line& d, const fonts::Font& font, float dsf) {
  const float autoThickness = std::max(1.0f, font.size() * dsf / 10.0f);
  if (d.thicknessFromFont) {
    float t = font.metrics().underlineThickness * dsf;
    return t > 0 ? std::max(1.0f, t) : autoThickness;
  }
  if (d.thickness.isSpecified()) return std::max(1.0f, d.thickness.resolveFloat(font.size()) * dsf);
  return autoThickness;
}

// Skia draws the non-AA solid decoration rect on whole device pixel rows: the thickness is floored (Chrome 155 shows 2
// rows for the 2.8 px auto thickness of a 28 px font), the position stays that of the unsnapped thickness.
float snappedThickness(float t) { return std::max(1.0f, std::floor(t)); }

// Blink FontDescription::GetScript: the language of the text picks the script-specific default. `lang` does not reach
// the font description's locale yet, so the DOM's language stands in for it.
bool usesKanaOrHangul(const layout::LayoutObject& text, const style::ComputedStyle& s) {
  String language = s.fontDescription().locale;
  for (const layout::LayoutObject* o = text.parent(); o && language.isEmpty(); o = o->parent())
    if (dom::Node* node = o->node(); node && node->isElementNode()) {
      language = static_cast<dom::Element*>(node)->computeInheritedLanguage().string();
      break;
    }
  const StringView v = language.view();
  return (v.substr(0, 2) == u"ja" || v.substr(0, 2) == u"ko") && (v.size() == 2 || v[2] == u'-');
}

// Text Decoration 3 §3.3 text-underline-position and §3.4 text-underline-offset; Blink ResolveUnderlinePosition and
// TextDecorationOffset, the top of the line relative to the alphabetic baseline: auto sits `gap` below the baseline,
// under below the descenders, from-font at the font's underline position. A vertical line on the central baseline (not
// sideways) has no auto: the line goes one device pixel under the text, or over it in Japanese and Korean, unless left
// or right says otherwise (vertical-decoration.html).
float underlineTop(const Line& d, const layout::LayoutObject& text, const style::ComputedStyle& s, const fonts::Font& font, float thickness,
                   float painted, float dsf) {
  const style::TextUnderlinePosition pos = s.textUnderlinePosition();
  const bool hasOffset = d.underlineOffset.isSpecified();
  const float offset = hasOffset ? d.underlineOffset.resolveFloat(font.size()) : 0.0f;
  bool over = false, centralBaseline = false;
  const auto orientation = static_cast<gfx::TextOrientation>(s.textOrientation());
  if (!s.isHorizontalWritingMode() && orientation != gfx::TextOrientation::Sideways && s.writingMode() != gfx::WritingMode::SidewaysRl &&
      s.writingMode() != gfx::WritingMode::SidewaysLr) {
    over = usesKanaOrHangul(text, s) ? !pos.left : pos.right;
    centralBaseline = true;
  }
  if (over) return -font.metrics().ascent - painted - 1 / dsf - offset;
  if (centralBaseline) return font.metrics().descent + 1 / dsf + offset;
  if (pos.under) return font.metrics().descent + offset;
  if (pos.fromFont && font.metrics().underlinePosition != 0) return -font.metrics().underlinePosition + offset;
  if (hasOffset) return offset;
  return std::max(1.0f, std::ceil(thickness / 2.0f)) / dsf;   // of the thickness in device px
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
std::vector<Interval> skipInk(const GlyphRun& run, float x0, float x1, float bandTop, float bandBottom, float dilation) {
  std::vector<Interval> cuts;
  // The band in glyph space depends on the glyph's vertical offset, so the cache keys on it too.
  std::map<std::tuple<uint32_t, fonts::GlyphId, int>, std::vector<Interval>> cache;
  for (const PositionedGlyph& g : run.glyphs) {
    auto key = std::make_tuple(g.fontIndex, g.id, static_cast<int>(std::lround(g.pos.y * 8)));
    auto it = cache.find(key);
    if (it == cache.end()) {
      const gfx::Path& outline = run.font(g).glyphPath(g.id);
      it = cache.emplace(key, glyphIntercepts(g.upright ? outline.transformed(lineFromUpright()) : outline, bandTop - g.pos.y, bandBottom - g.pos.y)).first;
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

// Dots (dotted: round, diameter = thickness, gap = thickness) or dashes (dashed: Blink's 3:2 ratios below 3 device px,
// 2:1 from 3) along [x0, x1) at the line's vertical center `cy`.
void addDashes(gfx::Path& out, float x0, float x1, float cy, float thickness, bool dotted, float dsf) {
  float length = x1 - x0;
  if (length <= 0) return;
  const bool wide = thickness * dsf >= 3;
  float dash = dotted ? thickness : thickness * (wide ? 2.0f : 3.0f);
  float gap = dotted ? thickness : thickness * (wide ? 1.0f : 2.0f);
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
// line is `t + 1.5` below the top of the solid line that the same decoration would draw. All in device px, with the
// thickness rounded down to half pixels for the shape (a sweep of auto thicknesses at 10 to 48 px: 9 px period at
// 1.6 and 1.8, 11 at 2 to 2.4, 21 at 4.8).
float waveT(float t) { return std::floor(t * 2) / 2; }
float wavyHalfPeriod(float t) { return 2 * waveT(t) + 1.5f; }
float wavyControlOffset(float t) { return 1.2f * waveT(t) + 0.5f; }
float wavyCenterBelowTop(float t) { return waveT(t) + 1.5f; }
// Half the peak-to-peak height of the stroked wave: what an ink-skipping wave must clear.
// A 1 px wave is drawn about 0.88 px wide in Chrome (its thin strokes carry less ink than the nominal width gives).
float wavyStrokeWidth(float t) { return t - 0.12f * std::clamp(2.0f - t, 0.0f, 1.0f); }
float wavyReach(float t) { return 0.75f * wavyControlOffset(t) + t / 2; }

gfx::Path wavyPath(float x0, float x1, float cy, float deviceThickness, float dsf) {
  gfx::Path path;
  const float step = wavyHalfPeriod(deviceThickness) / dsf, ctrl = wavyControlOffset(deviceThickness) / dsf;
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

  void strokeWave(gfx::Path path, float deviceThickness, float dsf, gfx::Color color) {
    if (path.isEmpty() || color.isTransparent()) return;
    const float thickness = deviceThickness / dsf;
    gfx::StrokeStyle stroke;
    stroke.width = wavyStrokeWidth(deviceThickness) / dsf;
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
  const float dsf = deviceScale(ctx.view());
  for (size_t index = 0; index < list.size(); ++index) {
    const Line& d = list[index];
    const style::ComputedStyle& decorating = decoratingStyle(object, index, s);
    const fonts::Font& font = decorating.fontList().primaryFont();
    const float thickness = resolvedThickness(d, font, dsf);    // device px, from here on as the names say
    const float painted = snappedThickness(thickness) / dsf;
    const gfx::Color color = painter.colorOf(d);
    const float x0 = run.x, x1 = run.x + width;
    const float fragmentTop = run.baseline - f.metrics().ascent.toFloat();
    struct Placed { uint8_t line; float top; };
    std::vector<Placed> placed;
    // Text Decoration 3 §2.2: underline then overline below the text, line-through above it.
    if (pass == DecorationPass::UnderAndOver) {
      if (d.lines & Line::kUnderline) placed.push_back({Line::kUnderline, run.baseline + underlineTop(d, object, s, font, thickness, painted, dsf)});
      // Blink places the overline just above the top of the fragment's box (its bottom edge on that top: Chrome 156
      // draws a 3 px overline of a 32 px fragment at -3..0 from the box top), not at the decorating font's ascent line:
      // with mixed font sizes the line follows the box (Chrome parity over the CSS wording).
      if (d.lines & Line::kOverline) placed.push_back({Line::kOverline, fragmentTop - painted});
    } else if (d.lines & Line::kLineThrough) {
      // Blink: the line-through is centered 2/3 of the decorating font's ascent below the top of the fragment's box
      // (the same spot as a third of the ascent above the baseline when the fragment uses that font; a fragment of
      // another size gets a line that follows the box, not the baseline).
      float center = fragmentTop + font.metrics().ascent * (2.0f / 3.0f);
      placed.push_back({Line::kLineThrough, std::round(center * dsf - thickness / 2.0f) / dsf});
    }
    const float waveCenter = wavyCenterBelowTop(thickness) / dsf, waveReach = wavyReach(thickness) / dsf;
    for (const Placed& p : placed) {
      // CSS Text Decoration 4 §3.5: `auto` interrupts underline and overline at glyph ink (wavy ones too: Chrome breaks
      // them at descenders over the wave's whole height), `all` every line including the line-through, `none` never.
      const auto skip = s.textDecorationSkipInk();
      const bool inkSkippable = skip == style::ETextDecorationSkipInk::All ||
                                (skip == style::ETextDecorationSkipInk::Auto && p.line != Line::kLineThrough);
      const bool wavy = d.style == css::Keyword::Wavy;
      const float bandTop = wavy ? p.top + waveCenter - waveReach : p.top;
      const float bandBottom = wavy ? p.top + waveCenter + waveReach : p.top + painted;
      std::vector<Interval> segments;
      if (inkSkippable && !run.empty()) segments = skipInk(run, x0, x1, bandTop, bandBottom, std::min(thickness, kMaxDilation) / dsf);
      else segments.push_back({x0, x1});
      const float top = p.top;
      for (const Interval& seg : segments) {
        if (seg.second - seg.first <= 0) continue;
        if (d.style == css::Keyword::Dotted || d.style == css::Keyword::Dashed) {
          gfx::Path dashes;
          // Chrome 155 draws dots and dashes with the thickness rounded (3 px dots for the 2.8 px of a 28 px font), where
          // solid lines floor it.
          const float rounded = std::max(1.0f, std::round(thickness)) / dsf;
          addDashes(dashes, seg.first, seg.second, top + rounded / 2, rounded, d.style == css::Keyword::Dotted, dsf);
          painter.fillPath(std::move(dashes), color);
        } else if (d.style == css::Keyword::Wavy) {
          painter.strokeWave(wavyPath(seg.first, seg.second, top + waveCenter, thickness, dsf), thickness, dsf, color);
        } else if (d.style == css::Keyword::Double) {
          // Blink: the second line `thickness + 1` away (rounded: 3 rows for the 1.6 px of a 16 px font, 7 for 5.6 px; the
          // unsnapped thickness), below an underline and above an overline.
          const float apart = std::round(thickness + 1) / dsf;
          float other = p.line == Line::kOverline ? top - apart : top + apart;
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
