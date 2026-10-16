// CSSToLengthConversionData: absolutizes relative lengths at computed-value time (CSS Values 4 §6.1, §6.2;
// docs/design/style.md §5). Created by w0-style; later owned by style-cascade.
#pragma once

#include <optional>

#include "css/values/calc.h"
#include "css/values/units.h"
#include "gfx/geometry.h"
#include "style/style_types.h"

namespace web::style {

class CSSToLengthConversionData final : public css::CalcResolver {
 public:
  struct FontSizes {
    float em = 16, rem = 16, ex = 8, rex = 8, ch = 8, rch = 8, ic = 16, ric = 16, cap = 11.2f, rcap = 11.2f;
    float lh = 19.2f, rlh = 19.2f;
    float quirkyEm = 16;
  };
  CSSToLengthConversionData() = default;
  CSSToLengthConversionData(const FontSizes&, gfx::SizeT<double> viewport, const ContainerSizes*, float zoom);

  // Relative units to px with zoom applied; QuirkyEm resolves as em (the resulting Length is marked isQuirky()).
  double lengthToPx(double value, css::Unit) const override;
  std::optional<double> percentageBase() const override { return std::nullopt; }  // none at computed-value time

  const FontSizes& fontSizes() const { return fontSizes_; }
  float zoom() const { return zoom_; }
  // Flags raised while converting (stored in the internal group: hasViewportUnits etc.).
  bool usedViewportUnits() const { return usedViewport_; }
  bool usedRemUnits() const { return usedRem_; }
  bool usedContainerUnits() const { return usedContainer_; }

 private:
  FontSizes fontSizes_;
  gfx::SizeT<double> viewport_{1280, 720};
  const ContainerSizes* containers_ = nullptr;
  float zoom_ = 1;
  mutable bool usedViewport_ = false, usedRem_ = false, usedContainer_ = false;
};

}  // namespace web::style
