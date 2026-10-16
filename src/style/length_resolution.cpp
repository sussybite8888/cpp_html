// CSSToLengthConversionData (CSS Values 4 §6). Created by w0-style; later owned by style-cascade.
#include "style/length_resolution.h"

#include <algorithm>

namespace web::style {

CSSToLengthConversionData::CSSToLengthConversionData(const FontSizes& sizes, gfx::SizeT<double> viewport,
                                                     const ContainerSizes* containers, float zoom)
    : fontSizes_(sizes), viewport_(viewport), containers_(containers), zoom_(zoom) {}

double CSSToLengthConversionData::lengthToPx(double v, css::Unit unit) const {
  using U = css::Unit;
  const double w = viewport_.width, h = viewport_.height;
  // CSS Values 4 §6.1.2: small, large and dynamic viewport units are equal in this engine (no browser UI).
  auto vw = [&](double f) { usedViewport_ = true; return v * w * f / 100.0 * zoom_; };
  auto vh = [&](double f) { usedViewport_ = true; return v * h * f / 100.0 * zoom_; };
  // CSS Contain 3 §6.1: container units fall back to the small viewport size when there is no container.
  auto cq = [&](std::optional<double> size, double fallback) {
    usedContainer_ = true;
    return v * size.value_or(fallback) / 100.0;
  };
  switch (unit) {
    // Font-relative lengths are already zoomed through the font size.
    case U::Em: case U::QuirkyEm: return v * fontSizes_.em;
    case U::Rem: usedRem_ = true; return v * fontSizes_.rem;
    case U::Ex: return v * fontSizes_.ex;
    case U::Rex: usedRem_ = true; return v * fontSizes_.rex;
    case U::Ch: return v * fontSizes_.ch;
    case U::Rch: usedRem_ = true; return v * fontSizes_.rch;
    case U::Ic: return v * fontSizes_.ic;
    case U::Ric: usedRem_ = true; return v * fontSizes_.ric;
    case U::Cap: return v * fontSizes_.cap;
    case U::Rcap: usedRem_ = true; return v * fontSizes_.rcap;
    case U::Lh: return v * fontSizes_.lh;
    case U::Rlh: usedRem_ = true; return v * fontSizes_.rlh;
    case U::Vw: case U::Svw: case U::Lvw: case U::Dvw: return vw(1);
    case U::Vh: case U::Svh: case U::Lvh: case U::Dvh: return vh(1);
    case U::Vi: case U::Svi: case U::Lvi: case U::Dvi: return vw(1);  // horizontal writing mode assumed
    case U::Vb: case U::Svb: case U::Lvb: case U::Dvb: return vh(1);
    case U::Vmin: case U::Svmin: case U::Lvmin: case U::Dvmin: return std::min(vw(1), vh(1));
    case U::Vmax: case U::Svmax: case U::Lvmax: case U::Dvmax: return std::max(vw(1), vh(1));
    case U::Cqw: return cq(containers_ ? containers_->width : std::nullopt, w) * zoom_;
    case U::Cqh: return cq(containers_ ? containers_->height : std::nullopt, h) * zoom_;
    case U::Cqi: return cq(containers_ ? containers_->inlineSize : std::nullopt, w) * zoom_;
    case U::Cqb: return cq(containers_ ? containers_->blockSize : std::nullopt, h) * zoom_;
    case U::Cqmin:
      return std::min(cq(containers_ ? containers_->inlineSize : std::nullopt, w),
                      cq(containers_ ? containers_->blockSize : std::nullopt, h)) * zoom_;
    case U::Cqmax:
      return std::max(cq(containers_ ? containers_->inlineSize : std::nullopt, w),
                      cq(containers_ ? containers_->blockSize : std::nullopt, h)) * zoom_;
    default:
      // Absolute units (CSS Values 4 §6.2) and px.
      return css::toCanonical(v, unit) * zoom_;
  }
}

}  // namespace web::style
