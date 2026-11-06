#include "paint/text/text_contrast.h"

#include <algorithm>
#include <cmath>

#include "paint/text/text_painter.h"

namespace web::paint {

namespace {

// The LUT, fitted on the Chrome 156 screenshots of the pages of tests/pages/text whose layout already matches (text
// rate 1: 20 pages of black text) and on probe pages of grey, coloured and light-on-dark Helvetica and Times text at
// 11-28 px (tests/probes/paint-text/contrast-*.html, regenerated with tools/chrome/chrome_ref.mjs). For each text
// luminance the (gamma, embolden) pair that minimizes the mean absolute difference over the ink pixels of both
// images was found by grid search; the residual (about 9.7 levels on black text) is Chrome's vertical glyph hinting,
// which no coverage curve reproduces. Chrome's text gets heavier as the text gets lighter: black text wants gamma 1.0
// with stems 0.010 em thicker per side, mid greys 1.3-1.7 with less thickening, light text gamma 2.6-2.8 with none.
// `textContrastFor` interpolates linearly between these knots by the luminance of the text color.
// The glyph rasterizer's other Chrome calibrations are recorded where they are applied (text_glyphs.cpp): the effective
// -webkit-text-stroke width (w - 0.45 px beyond 1.5 px, half of w below 0.5 px), the fake-bold extra (Skia's extra less
// 0.43 px, drawn as a path without this LUT), and the sbix emoji placement; text_painter.cpp: the blurred text-shadow's
// heavier mask. Probes: tests/probes/paint-text/{stroke,bold,emoji-sizes,shadow-blur}.html with Chrome 156 references.
struct Knot {
  float luminance, gamma, emboldenPerEm;
};
constexpr Knot kKnots[] = {{0.0f, 1.0f, 0.010f}, {0.4f, 1.3f, 0.007f}, {0.6f, 1.7f, 0.003f}, {0.87f, 2.6f, 0.0f}, {1.0f, 2.8f, 0.0f}};

float luminance(gfx::Color c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

}  // namespace

TextContrast textContrastFor(gfx::Color fill) {
  const float l = std::clamp(luminance(fill), 0.0f, 1.0f);
  size_t i = 0;
  while (i + 2 < std::size(kKnots) && l > kKnots[i + 1].luminance) ++i;
  const Knot& a = kKnots[i];
  const Knot& b = kKnots[i + 1];
  const float t = std::clamp((l - a.luminance) / (b.luminance - a.luminance), 0.0f, 1.0f);
  TextContrast out;
  out.gamma = a.gamma + (b.gamma - a.gamma) * t;
  out.emboldenPerEm = a.emboldenPerEm + (b.emboldenPerEm - a.emboldenPerEm) * t;
  return out;
}

void rasterizeGlyphs(gfx::ExtCanvas& canvas, const DrawGlyphsItem& item, float deviceScale, bool contrastBoost) {
  if (item.invisible || item.glyphs.empty()) return;
  if (item.stroke) {
    canvas.strokeGlyphs(item.glyphs, item.paint, *item.stroke);
    return;
  }
  if (!contrastBoost || !item.font || item.paint.kind != gfx::Paint::Kind::Solid) {
    canvas.drawGlyphs(item.glyphs, item.paint);
    return;
  }
  TextContrast lut = textContrastFor(item.paint.color);
  float scale = std::isfinite(deviceScale) && deviceScale > 0 ? deviceScale : 1.0f;
  canvas.setTextContrast(lut.gamma);
  canvas.setTextEmbolden(lut.emboldenPerEm * item.font->size() * scale);
  canvas.drawGlyphs(item.glyphs, item.paint);
  canvas.setTextContrast(1);
  canvas.setTextEmbolden(0);
}

}  // namespace web::paint
