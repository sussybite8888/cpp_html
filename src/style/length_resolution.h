// CSSToLengthConversionData: absolutizes relative lengths at computed-value time (CSS Values 4 §6.1 font-relative,
// viewport-percentage and §6.2 absolute lengths; CSS Contain 3 §6.1 container units; docs/design/style.md §5).
// Created by w0-style; owned by style-cascade.
#pragma once

#include <functional>
#include <optional>
#include <tuple>
#include <utility>

#include "css/values/calc.h"
#include "css/values/units.h"
#include "fonts/font.h"
#include "gfx/geometry.h"
#include "style/style_types.h"

namespace web::style {

class CSSToLengthConversionData final : public css::CalcResolver {
 public:
  // Font-relative bases in px (zoom included through the font size). ex, ch, ic and cap come from the primary font's
  // metrics, which are only looked up when a length uses them (metricsProvider), as Blink's FontSizes does.
  struct FontSizes {
    float em = 16, rem = 16, ex = 8, rex = 8, ch = 8, rch = 8, ic = 16, ric = 16, cap = 11.2f, rcap = 11.2f;
    float lh = 19.2f, rlh = 19.2f;
    float quirkyEm = 16;
  };
  // Fills ex/ch/ic/cap (root = false) or rex/rch/ric/rcap (root = true) from real font metrics.
  using MetricsProvider = std::function<void(FontSizes&, bool root)>;

  CSSToLengthConversionData() = default;
  CSSToLengthConversionData(const FontSizes&, gfx::SizeT<double> viewport, const ContainerSizes*, float zoom);

  // Relative units to px with zoom applied; QuirkyEm resolves as em (the resulting Length is marked isQuirky()).
  double lengthToPx(double value, css::Unit) const override;
  std::optional<double> percentageBase() const override { return std::nullopt; }  // none at computed-value time
  double siblingIndex() const override { resolveSiblings(); return siblingIndex_; }
  double siblingCount() const override { resolveSiblings(); return siblingCount_; }

  const FontSizes& fontSizes() const { return fontSizes_; }
  void setFontSizes(const FontSizes& f) { fontSizes_ = f; metricsResolved_ = metricsRootResolved_ = false; }
  void setMetricsProvider(MetricsProvider p) { metrics_ = std::move(p); }
  void setViewport(gfx::SizeT<double> v) { viewport_ = v; }
  void setContainerSizes(const ContainerSizes* c) { containers_ = c; }
  void setZoom(float z) { zoom_ = z > 0 ? z : 1; }
  // CSS Values 4 §6.1.2: vi/vb follow the root element's writing mode.
  void setHorizontalRoot(bool h) { horizontalRoot_ = h; }
  // CSS Values 5 sibling-index() / sibling-count(): computed on first use (they walk the siblings).
  using SiblingProvider = std::function<std::pair<double, double>()>;
  void setSiblingProvider(SiblingProvider p) { siblings_ = std::move(p); siblingsResolved_ = false; }
  float zoom() const { return zoom_; }
  // Flags raised while converting (stored in the internal group: hasViewportUnits etc.).
  bool usedViewportUnits() const { return usedViewport_; }
  bool usedRemUnits() const { return usedRem_; }
  bool usedContainerUnits() const { return usedContainer_; }
  bool usedFontRelativeUnits() const { return usedFont_; }
  bool usedLineHeightUnits() const { return usedLh_; }
  // Some value read the primary font's metrics (ex, ch, ic, cap, lh and their root forms): a web font load changes it.
  bool usedFontMetrics() const { return usedMetrics_; }
  bool usedSiblingFunctions() const { return siblingsResolved_; }  // the style depends on the element's position
  void resetFlags() const { usedViewport_ = usedRem_ = usedContainer_ = usedFont_ = usedLh_ = usedMetrics_ = false; }

 private:
  void resolveMetrics(bool root) const;
  void resolveSiblings() const {
    if (siblingsResolved_) return;
    siblingsResolved_ = true;
    if (siblings_) std::tie(siblingIndex_, siblingCount_) = siblings_();
  }

  mutable FontSizes fontSizes_;
  gfx::SizeT<double> viewport_{1280, 720};
  const ContainerSizes* containers_ = nullptr;
  float zoom_ = 1;
  bool horizontalRoot_ = true;
  mutable double siblingIndex_ = 1, siblingCount_ = 1;
  SiblingProvider siblings_;
  mutable bool siblingsResolved_ = false;
  MetricsProvider metrics_;
  mutable bool metricsResolved_ = false, metricsRootResolved_ = false;
  mutable bool usedViewport_ = false, usedRem_ = false, usedContainer_ = false, usedFont_ = false, usedLh_ = false;
  mutable bool usedMetrics_ = false;
};

// The ex/ch/ic/cap bases of a font (CSS Values 4 §6.1.1): x-height, the advance of "0" (0.5em when the font has no
// such glyph), the advance of U+6C34 (1em when absent) and the cap height.
void fontUnitsFromMetrics(const fonts::ScaledMetrics&, float em, float& ex, float& ch, float& ic, float& cap);

}  // namespace web::style
