// <input type=range>, <progress> and <meter> (HTML §15.5.10-§15.5.12; Chrome's NativeThemeBase PaintSlider*, PaintProgressBar,
// and the meter gauge): all drawn from the host box and the element's state, so they do not depend on the UA shadow
// tree's boxes. Geometry and colors measured on Chrome 156 (macOS) for host sizes 129x16, 200x30, 140x14 and 200x24.
#include <algorithm>
#include <cmath>

#include "dom/element.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_input_element.h"
#include "paint/forms/theme.h"

namespace web::paint::forms {

namespace {

gfx::RoundedRect pill(const gfx::Rect& r, float radius) {
  gfx::RoundedRect rr;
  rr.rect = r;
  rr.topLeft = rr.topRight = rr.bottomRight = rr.bottomLeft = gfx::Size(radius, radius);
  return rr;
}

// An annulus of the two pills in `color`.
void fillRing(DisplayListBuilder& b, const gfx::RoundedRect& outer, const gfx::RoundedRect& inner, gfx::Color color) {
  gfx::Path ring = outer.toPath();
  ring.addPath(inner.toPath());
  b.fillPath(std::move(ring), gfx::FillRule::EvenOdd, gfx::Paint::solid(color));
}

gfx::Color mix(gfx::Color a, gfx::Color b, float t) {
  return gfx::Color(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

const gfx::Color kSliderDisabledFill = gfx::Color::fromRGBA8(203, 203, 203);
const gfx::Color kDisabledTrack = gfx::Color::fromRGBA8(250, 250, 250);

}  // namespace

// CSS UI 4 / HTML §15.5.10: a horizontal slider is a track 8px thick, filled with the accent color up to the thumb, and a
// 16px round thumb centered on the track; the thumb's center travels from 8px inside the left edge to 8px inside the right.
bool paintSlider(const Control& c) {
  using namespace theme;
  const auto* input = dynamic_cast<const html::HTMLInputElement*>(c.element);
  if (!input || c.rect.width <= 0 || c.rect.height <= 0) return true;
  paintOuterShadow(c);
  DisplayListBuilder& b = c.builder();
  // A vertical writing mode runs the slider along the block axis of the page (top to bottom): it is drawn as a horizontal
  // one in the transposed box and reflected over the diagonal through the box's corner.
  const bool vertical = !c.style.isHorizontalWritingMode();
  const gfx::Rect r = vertical ? gfx::Rect(c.rect.x, c.rect.y, c.rect.height, c.rect.width) : c.rect;
  if (vertical) {
    b.save();
    b.transform(gfx::AffineTransform{0, 1, 1, 0, c.rect.x - c.rect.y, c.rect.y - c.rect.x});
  }
  const float trackHeight = 8, thumbRadius = 7.6f;   // the thumb is 16px across; Chrome's circle edge sits 0.4px inside
  const float trackY = r.y + std::floor((r.height - trackHeight) / 2);
  double ratio = input->valueRatio();
  if (!(ratio >= 0)) ratio = 0;
  ratio = std::min(1.0, ratio);
  const bool rtl = (c.style.direction() == gfx::TextDirection::Rtl) != (c.style.writingMode() == gfx::WritingMode::SidewaysLr);
  const float travel = std::max(0.f, r.width - 16);
  const float centerX = rtl ? r.right() - 8 - static_cast<float>(ratio) * travel : r.x + 8 + static_cast<float>(ratio) * travel;
  const float centerY = r.y + r.height / 2;
  const gfx::Rect track(r.x, trackY, r.width, trackHeight);
  const gfx::RoundedRect outer = pill(track, trackHeight / 2), inner = pill(gfx::Rect(track.x + 1, track.y + 1, track.width - 2, track.height - 2), trackHeight / 2 - 1);
  const gfx::Color accent = accentOf(c);
  b.fillRoundedRect(outer, gfx::Paint::solid(c.disabled ? kDisabledTrack : kTrack));
  // The filled part, from the start edge to the thumb's center.
  b.save();
  b.clipRoundedRect(outer);
  const gfx::Rect filled = rtl ? gfx::Rect(centerX, trackY, r.right() - centerX, trackHeight) : gfx::Rect(r.x, trackY, centerX - r.x, trackHeight);
  b.fillRect(filled, gfx::Paint::solid(c.disabled ? kSliderDisabledFill : accent));
  b.restore();
  fillRing(b, outer, inner, c.disabled ? kDisabledBorder : kTrackBorder);
  gfx::Path thumb;
  thumb.addEllipse(gfx::Rect(centerX - thumbRadius, centerY - thumbRadius, 2 * thumbRadius, 2 * thumbRadius));
  b.fillPath(std::move(thumb), gfx::FillRule::NonZero, gfx::Paint::solid(c.disabled ? gfx::Color::fromRGBA8(190, 190, 190) : accent));
  if (vertical) b.restore();
  return true;
}

// The bar of <progress> (HTML §15.5.11): 8px at the default 14px height, half the box height rounded up to even otherwise,
// three nested pills for the track (e6e6e6, d0d0d0, efefef) and the same for the filled part.
bool paintProgress(const Control& c) {
  using namespace theme;
  const auto* progress = dynamic_cast<const html::HTMLProgressElement*>(c.element);
  if (!progress || c.rect.width <= 0 || c.rect.height <= 0) return true;
  paintOuterShadow(c);
  DisplayListBuilder& b = c.builder();
  const gfx::Rect r = c.rect;
  const float h = std::min(r.height, 2 * std::ceil(r.height / 4));
  const gfx::Rect bar(r.x, r.y + std::floor((r.height - h) / 2), r.width, h);
  const gfx::Color accent = accentOf(c);
  struct Layer { float inset; gfx::Color track, fill; };
  const Layer layers[3] = {
      {0, gfx::Color::fromRGBA8(230, 230, 230), mix(accent, gfx::Color::fromRGBA8(225, 225, 225), 0.778f)},
      {1, gfx::Color::fromRGBA8(208, 208, 208), mix(accent, gfx::Color::fromRGBA8(118, 118, 118), 0.25f)},
      {2, gfx::Color::fromRGBA8(239, 239, 239), accent},
  };
  const double position = progress->position();   // -1 when indeterminate
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  if (h >= 10) {
    // A tall bar (host 20px or more) is drawn like a slider track: 1px #767676 at half opacity around the fill. Chrome's
    // 8px default bar has the soft three-ring look above (both measured on Chrome 156).
    const gfx::RoundedRect outer = pill(bar, h / 2), inner = pill(gfx::Rect(bar.x + 1, bar.y + 1, bar.width - 2, bar.height - 2), h / 2 - 1);
    b.fillRoundedRect(outer, gfx::Paint::solid(kTrack));
    float from = bar.x, to = bar.x;
    if (position >= 0) {
      to = bar.x + bar.width * static_cast<float>(std::min(1.0, position));
      if (rtl) { from = bar.right() - (to - bar.x); to = bar.right(); }
    } else {
      const float chunk = bar.width * 0.2f;
      const double phase = c.ctx.options().headless ? 0.393 : std::fmod(0.393 + c.ctx.options().animationTime / 2000.0, 1.0);
      from = bar.x + static_cast<float>(phase) * (bar.width - chunk);
      to = from + chunk;
    }
    if (to > from) {
      b.save();
      b.clipRoundedRect(outer);
      b.fillRect(gfx::Rect(from, bar.y, to - from, bar.height), gfx::Paint::solid(accent));
      b.restore();
    }
    fillRing(b, outer, inner, kTrackBorder);
    return true;
  }
  auto layerShape = [&](const Layer& l) {
    return pill(gfx::Rect(bar.x + l.inset, bar.y + l.inset, std::max(0.f, bar.width - 2 * l.inset), std::max(0.f, bar.height - 2 * l.inset)),
                std::max(0.f, h / 2 - l.inset));
  };
  for (const Layer& l : layers) b.fillRoundedRect(layerShape(l), gfx::Paint::solid(l.track));
  // The value: from the start edge for a determinate bar (cut straight where the value ends). An indeterminate bar shows a
  // 20%-wide pill (Chrome animates it across the bar every 2s; a headless frame holds the phase Chrome's reference frames catch).
  if (position >= 0) {
    float from = bar.x, to = bar.x + bar.width * static_cast<float>(std::min(1.0, position));
    if (rtl) { from = bar.right() - (to - bar.x); to = bar.right(); }
    if (to <= from) return true;
    b.save();
    b.clipRect(gfx::Rect(from, bar.y, to - from, bar.height));
    for (const Layer& l : layers) b.fillRoundedRect(layerShape(l), gfx::Paint::solid(l.fill));
    b.restore();
    return true;
  }
  const float chunk = bar.width * 0.2f;
  const double phase = c.ctx.options().headless ? 0.393 : std::fmod(0.393 + c.ctx.options().animationTime / 2000.0, 1.0);
  const float from = bar.x + static_cast<float>(phase) * (bar.width - chunk);
  for (const Layer& l : layers) {
    const float h2 = std::max(0.f, bar.height - 2 * l.inset);
    b.fillRoundedRect(pill(gfx::Rect(from + l.inset, bar.y + l.inset, std::max(0.f, chunk - 2 * l.inset), h2), std::max(0.f, h2 / 2)), gfx::Paint::solid(l.fill));
  }
  return true;
}

// <meter> (HTML §15.5.12): a 50%-high pill with a 1px #cbcbcb frame whose value bar takes the color of its gauge region.
bool paintMeter(const Control& c) {
  const auto* meter = dynamic_cast<const html::HTMLMeterElement*>(c.element);
  if (!meter || c.rect.width <= 0 || c.rect.height <= 0) return true;
  paintOuterShadow(c);
  DisplayListBuilder& b = c.builder();
  const gfx::Rect r = c.rect;
  const float h = std::round(r.height / 2);
  const gfx::Rect bar(r.x, r.y + std::ceil((r.height - h) / 2), r.width, h);
  const gfx::Color frame = gfx::Color::fromRGBA8(203, 203, 203);
  const gfx::RoundedRect outer = pill(bar, h / 2);
  const gfx::RoundedRect inner = pill(gfx::Rect(bar.x + 1, bar.y + 1, std::max(0.f, bar.width - 2), std::max(0.f, bar.height - 2)), std::max(0.f, h / 2 - 1));
  b.fillRoundedRect(outer, gfx::Paint::solid(frame));
  b.fillRoundedRect(inner, gfx::Paint::solid(gfx::Color::fromRGBA8(239, 239, 239)));
  const double min = meter->min(), max = meter->max();
  const double ratio = max > min ? std::clamp((meter->value() - min) / (max - min), 0.0, 1.0) : 0.0;
  const std::string region = meter->gaugeRegionPseudo();
  gfx::Color fill = gfx::Color::fromRGBA8(16, 124, 16);                                   // optimum
  if (region == "-webkit-meter-suboptimum-value") fill = gfx::Color::fromRGBA8(255, 185, 0);
  else if (region == "-webkit-meter-even-less-good-value") fill = gfx::Color::fromRGBA8(216, 59, 1);
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  const float width = inner.rect.width * static_cast<float>(ratio);
  if (width <= 0) return true;
  b.save();
  b.clipRoundedRect(inner);
  b.fillRect(rtl ? gfx::Rect(inner.rect.right() - width, inner.rect.y, width, inner.rect.height) : gfx::Rect(inner.rect.x, inner.rect.y, width, inner.rect.height),
             gfx::Paint::solid(fill));
  b.restore();
  return true;
}

}  // namespace web::paint::forms
