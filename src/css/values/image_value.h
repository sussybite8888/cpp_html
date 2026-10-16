// <image> values (CSS Images 3/4): url images, gradients, image-set(),
// cross-fade(). Owned later by css-values (parsing) and props-backgrounds-borders.
#pragma once

#include <optional>
#include <vector>

#include "css/values/css_value.h"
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
  gfx::ColorSpace space = gfx::ColorSpace::Oklab;
  gfx::HueMethod hue = gfx::HueMethod::Shorter;
  bool specified = false;    // "in <space>" was written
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
  struct Option { RefPtr<const CSSValue> image; double resolutionDppx = 1; String type; };
  static RefPtr<const CSSImageSetValue> create(std::vector<Option> o, bool webkitPrefixed = false) {
    return makeRef<CSSImageSetValue>(std::move(o), webkitPrefixed);
  }
  const std::vector<Option>& options() const { return options_; }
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
  static RefPtr<const CSSCrossFadeValue> create(std::vector<Input> in) { return makeRef<CSSCrossFadeValue>(std::move(in)); }
  const std::vector<Input>& inputs() const { return inputs_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSCrossFadeValue>() && o.cssText() == cssText(); }
  explicit CSSCrossFadeValue(std::vector<Input> in) : CSSValue(kKind), inputs_(std::move(in)) {}

 private:
  std::vector<Input> inputs_;
};

}  // namespace web::css
