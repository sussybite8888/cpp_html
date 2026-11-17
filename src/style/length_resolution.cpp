// CSSToLengthConversionData (CSS Values 4 §6, CSS Contain 3 §6.1, CSS Viewport 1 zoom). Created by w0-style; owned
// by style-cascade.
#include "style/length_resolution.h"

#include <algorithm>

namespace web::style {

CSSToLengthConversionData::CSSToLengthConversionData(const FontSizes& sizes, gfx::SizeT<double> viewport,
                                                     const ContainerSizes* containers, float zoom)
    : fontSizes_(sizes), viewport_(viewport), containers_(containers), zoom_(zoom > 0 ? zoom : 1) {}

// CSS Values 4 §6.1.1: x-height, "0" advance, water ideograph advance and cap height of the first available font;
// where the font cannot tell, ex and ch are 0.5em and ic is 1em (the spec's fallbacks, as Blink).
void fontUnitsFromMetrics(const fonts::ScaledMetrics& m, float em, float& ex, float& ch, float& ic, float& cap) {
  ex = m.xHeight > 0 ? m.xHeight : em / 2;
  ch = m.hasZeroGlyph && m.zeroAdvance > 0 ? m.zeroAdvance : em / 2;
  ic = m.ideographicAdvance > 0 ? m.ideographicAdvance : em;
  cap = m.capHeight > 0 ? m.capHeight : m.ascent > 0 ? m.ascent : em * 0.7f;
}

void CSSToLengthConversionData::resolveMetrics(bool root) const {
  usedMetrics_ = true;
  bool& done = root ? metricsRootResolved_ : metricsResolved_;
  if (done) return;
  done = true;
  if (metrics_) metrics_(fontSizes_, root);
}

double CSSToLengthConversionData::lengthToPx(double v, css::Unit unit) const {
  using U = css::Unit;
  const double w = viewport_.width, h = viewport_.height;
  // CSS Values 4 §6.1.2: small, large and dynamic viewport sizes are equal in this engine (no browser UI).
  auto vw = [&](double f) { usedViewport_ = true; return v * w * f / 100.0 * zoom_; };
  auto vh = [&](double f) { usedViewport_ = true; return v * h * f / 100.0 * zoom_; };
  // CSS Contain 3 §6.1: container units fall back to the small viewport size when there is no eligible container.
  auto cq = [&](std::optional<double> size, double fallback) {
    usedContainer_ = true;
    return v * size.value_or(fallback) / 100.0;
  };
  const bool horizontal = horizontalRoot_;
  switch (unit) {
    // Font-relative lengths are already zoomed through the font size.
    case U::Em: case U::QuirkyEm: usedFont_ = true; return v * fontSizes_.em;
    case U::Rem: usedRem_ = true; return v * fontSizes_.rem;
    case U::Ex: usedFont_ = true; resolveMetrics(false); return v * fontSizes_.ex;
    case U::Rex: usedRem_ = true; resolveMetrics(true); return v * fontSizes_.rex;
    case U::Ch: usedFont_ = true; resolveMetrics(false); return v * fontSizes_.ch;
    case U::Rch: usedRem_ = true; resolveMetrics(true); return v * fontSizes_.rch;
    case U::Ic: usedFont_ = true; resolveMetrics(false); return v * fontSizes_.ic;
    case U::Ric: usedRem_ = true; resolveMetrics(true); return v * fontSizes_.ric;
    case U::Cap: usedFont_ = true; resolveMetrics(false); return v * fontSizes_.cap;
    case U::Rcap: usedRem_ = true; resolveMetrics(true); return v * fontSizes_.rcap;
    // CSS Values 4 §6.1.1: lh / rlh are the (root) element's computed line-height, which in the font-size and line-height
    // declarations themselves is the parent's (Chrome: 1lh = 30px under a 30px line-height); the provider fills them.
    case U::Lh: usedFont_ = usedLh_ = true; resolveMetrics(false); return v * fontSizes_.lh;
    case U::Rlh: usedRem_ = true; resolveMetrics(true); return v * fontSizes_.rlh;
    case U::Vw: case U::Svw: case U::Lvw: case U::Dvw: return vw(1);
    case U::Vh: case U::Svh: case U::Lvh: case U::Dvh: return vh(1);
    case U::Vi: case U::Svi: case U::Lvi: case U::Dvi: return horizontal ? vw(1) : vh(1);
    case U::Vb: case U::Svb: case U::Lvb: case U::Dvb: return horizontal ? vh(1) : vw(1);
    case U::Vmin: case U::Svmin: case U::Lvmin: case U::Dvmin: return std::min(vw(1), vh(1));
    case U::Vmax: case U::Svmax: case U::Lvmax: case U::Dvmax: return std::max(vw(1), vh(1));
    case U::Cqw: return cq(containers_ ? containers_->width : std::nullopt, w) * zoom_;
    case U::Cqh: return cq(containers_ ? containers_->height : std::nullopt, h) * zoom_;
    case U::Cqi: return cq(containers_ ? containers_->inlineSize : std::nullopt, horizontal ? w : h) * zoom_;
    case U::Cqb: return cq(containers_ ? containers_->blockSize : std::nullopt, horizontal ? h : w) * zoom_;
    case U::Cqmin:
      return std::min(cq(containers_ ? containers_->inlineSize : std::nullopt, horizontal ? w : h),
                      cq(containers_ ? containers_->blockSize : std::nullopt, horizontal ? h : w)) * zoom_;
    case U::Cqmax:
      return std::max(cq(containers_ ? containers_->inlineSize : std::nullopt, horizontal ? w : h),
                      cq(containers_ ? containers_->blockSize : std::nullopt, horizontal ? h : w)) * zoom_;
    default:
      // Absolute units (CSS Values 4 §6.2) and px.
      return css::toCanonical(v, unit) * zoom_;
  }
}

}  // namespace web::style
