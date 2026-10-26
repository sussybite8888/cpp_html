// <image> values (CSS Images 3/4): url images, gradients, image-set(),
// cross-fade(). Parsing and Chrome-style specified-value serialization are
// css-values'; props-backgrounds-borders computes them.
#pragma once

#include <optional>
#include <vector>

#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/css_value.h"
#include "gfx/color_space.h"
#include "gfx/gradient.h"

namespace web::css {

// url(...) used as an image, with crossorigin()/referrerpolicy() modifiers.
class CSSImageValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Image;
  static RefPtr<const CSSImageValue> create(RefPtr<const CSSURLValue> url, String crossOrigin = String(),
                                            String referrerPolicy = String()) {
    return makeRef<CSSImageValue>(std::move(url), std::move(crossOrigin), std::move(referrerPolicy));
  }
  const CSSURLValue& url() const { return *url_; }
  const String& crossOrigin() const { return crossOrigin_; }
  const String& referrerPolicy() const { return referrerPolicy_; }
  String cssText() const override { return url_->cssText(); }
  bool equals(const CSSValue& o) const override { return o.is<CSSImageValue>() && o.to<CSSImageValue>().url_->equals(*url_); }
  CSSImageValue(RefPtr<const CSSURLValue> u, String co, String rp)
      : CSSValue(kKind), url_(std::move(u)), crossOrigin_(std::move(co)), referrerPolicy_(std::move(rp)) {}

 private:
  RefPtr<const CSSURLValue> url_;
  String crossOrigin_, referrerPolicy_;
};

struct ColorInterpolationMethod {
  gfx::ColorSpace space = gfx::ColorSpace::Oklab;   // nearest space gfx can interpolate in
  gfx::HueMethod hue = gfx::HueMethod::Shorter;
  bool specified = false;    // "in <space>" was written
  gfx::CssColorSpace cssSpace = gfx::CssColorSpace::Oklab;   // the space as written (a98-rgb, xyz-d50, ...)
};

struct GradientStop {
  RefPtr<const CSSValue> color;       // null for a color hint
  RefPtr<const CSSValue> position1, position2;
  bool hint = false;
};

class CSSGradientValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Gradient;
  enum class Type : uint8_t { Linear, Radial, Conic };
  enum class Legacy : uint8_t { None, WebkitPrefixed /* -webkit-linear-gradient() */, WebkitGradient /* -webkit-gradient() */ };
  struct Data {
    Type type = Type::Linear;
    bool repeating = false;
    Legacy legacy = Legacy::None;
    // Geometry, as parsed: linear angle or side/corner keywords; radial shape,
    // size and position; conic from-angle and position.
    RefPtr<const CSSValue> angle, sideOrCorner, shape, size, positionX, positionY;
    std::vector<GradientStop> stops;
    ColorInterpolationMethod interpolation;
    // -webkit-gradient(): the second point and the radii of the radial form (positionX/Y are the first point).
    RefPtr<const CSSValue> secondX, secondY, firstRadius, secondRadius;
  };
  static RefPtr<const CSSGradientValue> create(Data d) { return makeRef<CSSGradientValue>(std::move(d)); }
  const Data& data() const { return data_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSGradientValue>() && o.cssText() == cssText(); }
  explicit CSSGradientValue(Data d) : CSSValue(kKind), data_(std::move(d)) {}

 private:
  Data data_;
};

class CSSImageSetValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::ImageSet;
  struct Option { RefPtr<const CSSValue> image; double resolutionDppx = 1; String type;
                  RefPtr<const CSSValue> resolution; /* as written (1x, 2dppx, calc()); null = 1x */ };
  static RefPtr<const CSSImageSetValue> create(std::vector<Option> o, bool webkitPrefixed = false) {
    return makeRef<CSSImageSetValue>(std::move(o), webkitPrefixed);
  }
  const std::vector<Option>& options() const { return options_; }
  bool webkitPrefixed() const { return webkit_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSImageSetValue>() && o.cssText() == cssText(); }
  CSSImageSetValue(std::vector<Option> o, bool w) : CSSValue(kKind), options_(std::move(o)), webkit_(w) {}

 private:
  std::vector<Option> options_;
  bool webkit_;
};

class CSSCrossFadeValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::CrossFade;
  struct Input { RefPtr<const CSSValue> image; std::optional<double> percentage; };
  static RefPtr<const CSSCrossFadeValue> create(std::vector<Input> in, bool webkitPrefixed = false) {
    return makeRef<CSSCrossFadeValue>(std::move(in), webkitPrefixed);
  }
  const std::vector<Input>& inputs() const { return inputs_; }
  // -webkit-cross-fade(a, b, p): inputs {a, 1 - p}, {b, p}; serialized in the prefixed form.
  bool webkitPrefixed() const { return webkit_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSCrossFadeValue>() && o.cssText() == cssText(); }
  explicit CSSCrossFadeValue(std::vector<Input> in, bool w = false) : CSSValue(kKind), inputs_(std::move(in)), webkit_(w) {}

 private:
  std::vector<Input> inputs_;
  bool webkit_ = false;
};

// <image> (CSS Images 4 §2.1) as Chrome 156 accepts it: url(), the gradient functions (Images 3 §3, Images 4 §3.3
// conic, the -webkit- prefixed forms and -webkit-gradient()), image-set() / -webkit-image-set() (Images 4 §2.4),
// -webkit-cross-fade() and light-dark(<image> | none, <image> | none). Unprefixed cross-fade(), element(), image()
// and paint() are not supported by Chrome and are rejected.
RefPtr<const CSSValue> parseImage(TokenRange&, const ParserContext&);
RefPtr<const CSSValue> parseGradient(TokenRange&, const ParserContext&);

}  // namespace web::css
