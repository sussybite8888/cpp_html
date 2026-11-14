// StyleImage subclasses and the computed value of <image> (CSS Images 3 §2-§5, Images 4 §2.4-§3.5).
#include "style/types/image.h"

#include <algorithm>
#include <cmath>

#include "base/string_utils.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "dom/document.h"
#include "gfx/canvas_ext.h"
#include "style/builder/converters.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_resolver.h"
#include "style/types/backgrounds.h"

namespace web::style {

using css::CSSGradientValue;
using css::CSSValue;
using css::Keyword;

namespace {

bool isKw(const CSSValue* v, Keyword k) { return v && v->isKeyword(k); }

// --- computed value (CSS Images 3 §2, Values 4 §4.5) -----------------------------------------------------------------------

RefPtr<const CSSValue> lengthValue(const Length& l) {
  ComputedValueContext ctx;
  return computedLength(l, ctx);
}

}  // namespace

RefPtr<const CSSValue> computeImageValue(StyleResolverState& s, const CSSValue& v) {
  switch (v.kind()) {
    case CSSValue::Kind::Image: return builder::computeGenericValue(s, v);
    case CSSValue::Kind::Gradient: {
      CSSGradientValue::Data d = v.to<CSSGradientValue>().data();
      auto compute = [&](RefPtr<const CSSValue>& x) {
        if (x) x = builder::computeGenericValue(s, *x);
      };
      // Modern forms write positions as percentages / px (`left top` is `0% 0%`, Blink ComputedStyleUtils); the legacy
      // forms keep their keywords.
      auto position = [&](RefPtr<const CSSValue>& x) {
        if (!x) return;
        x = d.legacy == CSSGradientValue::Legacy::None ? lengthValue(builder::convertPositionComponent(s, *x)) : builder::computeGenericValue(s, *x);
      };
      compute(d.angle); compute(d.sideOrCorner); compute(d.shape); compute(d.size);
      compute(d.secondX); compute(d.secondY); compute(d.firstRadius); compute(d.secondRadius);
      position(d.positionX); position(d.positionY);
      for (css::GradientStop& stop : d.stops) {
        compute(stop.color); compute(stop.position1); compute(stop.position2);
      }
      return CSSGradientValue::create(std::move(d));
    }
    case CSSValue::Kind::ImageSet: {
      const auto& set = v.to<css::CSSImageSetValue>();
      std::vector<css::CSSImageSetValue::Option> options;
      for (const auto& o : set.options()) {
        css::CSSImageSetValue::Option c = o;
        c.image = o.image ? computeImageValue(s, *o.image) : nullptr;
        c.resolution = css::CSSNumericValue::create(o.resolutionDppx, css::Unit::Dppx);
        options.push_back(std::move(c));
      }
      return css::CSSImageSetValue::create(std::move(options), set.webkitPrefixed());
    }
    case CSSValue::Kind::CrossFade: {
      const auto& fade = v.to<css::CSSCrossFadeValue>();
      std::vector<css::CSSCrossFadeValue::Input> inputs;
      for (const auto& in : fade.inputs()) inputs.push_back({in.image ? computeImageValue(s, *in.image) : nullptr, in.percentage});
      return css::CSSCrossFadeValue::create(std::move(inputs), fade.webkitPrefixed());
    }
    case CSSValue::Kind::Function: {
      // light-dark(<image>, <image>) (Color 5 §4): the light scheme's image is the computed value here.
      const auto& fn = v.to<css::CSSFunctionValue>();
      if (fn.name() == css::FunctionName::LightDark && fn.items().size() == 2 && fn.items()[0]) return computeImageValue(s, *fn.items()[0]);
      return builder::computeGenericValue(s, v);
    }
    default: return builder::computeGenericValue(s, v);
  }
}

RefPtr<const CSSValue> resolveImageColors(const CSSValue& v, const ComputedStyle& style) {
  const float zoom = style.effectiveZoom();
  switch (v.kind()) {
    case CSSValue::Kind::Gradient: {
      CSSGradientValue::Data d = v.to<CSSGradientValue>().data();
      auto resolve = [&](RefPtr<const CSSValue>& x) {
        if (x) x = resolvedGenericValue(*x, style, zoom);
      };
      resolve(d.angle); resolve(d.size); resolve(d.positionX); resolve(d.positionY);
      resolve(d.secondX); resolve(d.secondY); resolve(d.firstRadius); resolve(d.secondRadius);
      for (css::GradientStop& stop : d.stops) {
        resolve(stop.color); resolve(stop.position1); resolve(stop.position2);
      }
      return CSSGradientValue::create(std::move(d));
    }
    case CSSValue::Kind::ImageSet: {
      const auto& set = v.to<css::CSSImageSetValue>();
      std::vector<css::CSSImageSetValue::Option> options = set.options();
      for (auto& o : options)
        if (o.image) o.image = resolveImageColors(*o.image, style);
      return css::CSSImageSetValue::create(std::move(options), set.webkitPrefixed());
    }
    case CSSValue::Kind::CrossFade: {
      const auto& fade = v.to<css::CSSCrossFadeValue>();
      std::vector<css::CSSCrossFadeValue::Input> inputs = fade.inputs();
      for (auto& in : inputs)
        if (in.image) in.image = resolveImageColors(*in.image, style);
      return css::CSSCrossFadeValue::create(std::move(inputs), fade.webkitPrefixed());
    }
    default: return RefPtr<const CSSValue>(&v);
  }
}

namespace {

// --- gradient geometry (CSS Images 3 §3) -----------------------------------------------------------------------------------

// Resolves lengths inside a computed gradient: px stay, % take `base`, calc() is evaluated against it.
class BaseResolver final : public css::CalcResolver {
 public:
  explicit BaseResolver(double base) : base_(base) {}
  double lengthToPx(double value, css::Unit) const override { return value; }
  std::optional<double> percentageBase() const override { return base_; }

 private:
  double base_;
};

std::optional<double> resolveLength(const CSSValue* v, double base) {
  if (!v) return std::nullopt;
  if (v->is<css::CSSNumericValue>()) {
    const auto& n = v->to<css::CSSNumericValue>();
    if (n.unit() == css::Unit::Percentage) return n.value() / 100 * base;
    if (css::categoryOf(n.unit()) == css::UnitCategory::Angle) return css::toCanonical(n.value(), n.unit());
    return n.value();
  }
  if (v->is<css::CSSCalcValue>()) return css::evaluateCalc(v->to<css::CSSCalcValue>().root(), BaseResolver(base));
  return std::nullopt;
}

struct Stop {
  gfx::Color color;
  bool hint = false;
  std::optional<double> pos;  // along the gradient line, in the units of `lineLength`
};

constexpr double kPi = 3.14159265358979323846;

// Images 3 §3.4.3 color stop fix-up: first/last default to 0 and the line length, positions never decrease, runs without a
// position are spread evenly. Hints are expanded afterwards (§3.4.4 midpoint transition hints, nine intermediate stops).
std::vector<gfx::ColorStop> fixUpStops(std::vector<Stop> stops, double lineLength, const gfx::Gradient& proto) {
  if (stops.empty() || !(lineLength > 0) || !std::isfinite(lineLength)) return {};
  if (!stops.front().pos) stops.front().pos = 0;
  if (!stops.back().pos) stops.back().pos = lineLength;
  double high = -INFINITY;
  for (Stop& st : stops) {
    if (st.pos) {
      st.pos = std::max(*st.pos, high);
      high = *st.pos;
    }
  }
  for (size_t i = 0; i < stops.size();) {
    if (stops[i].pos) { ++i; continue; }
    size_t j = i;
    while (!stops[j].pos) ++j;
    double a = *stops[i - 1].pos, b = *stops[j].pos;
    for (size_t k = i; k < j; ++k) stops[k].pos = a + (b - a) * double(k - i + 1) / double(j - i + 1);
    i = j;
  }
  std::vector<gfx::ColorStop> out;
  for (size_t i = 0; i < stops.size(); ++i) {
    if (!stops[i].hint) {
      out.push_back({float(*stops[i].pos / lineLength), stops[i].color});
      continue;
    }
    if (i == 0 || i + 1 >= stops.size() || stops[i - 1].hint || stops[i + 1].hint) continue;
    double p0 = *stops[i - 1].pos, p1 = *stops[i + 1].pos, h = *stops[i].pos;
    if (!(p1 > p0)) continue;
    double ratio = std::clamp((h - p0) / (p1 - p0), 0.0, 1.0);
    if (ratio <= 0 || ratio >= 1) continue;
    double exponent = std::log(0.5) / std::log(ratio);
    for (int k = 1; k <= 9; ++k) {
      double t = k / 10.0;
      gfx::Color c = gfx::interpolateColors(stops[i - 1].color, stops[i + 1].color, float(std::pow(t, exponent)), proto.space, proto.hue, true);
      out.push_back({float((p0 + (p1 - p0) * t) / lineLength), c});
    }
  }
  return out;
}

// A gradient laid out for one concrete size, drawn into any destination rectangle (CSS Images 3 §3.5 "paint a gradient").
class GradientImage final : public gfx::Image {
 public:
  GradientImage(gfx::Gradient g, gfx::Size size) : gradient_(std::move(g)), size_(size) {}
  gfx::IntrinsicSize intrinsicSize() const override { return {}; }
  void draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool, double) const override {
    if (src.width <= 0 || src.height <= 0 || dest.isEmpty()) return;
    gfx::AffineTransform toUser = gfx::AffineTransform::translation(dest.x, dest.y) *
                                  gfx::AffineTransform::scaling(dest.width / src.width, dest.height / src.height) *
                                  gfx::AffineTransform::translation(-src.x, -src.y);
    auto g = std::make_shared<gfx::Gradient>(gradient_);
    g->transform = canvas.transform() * toUser;
    gfx::Paint paint;
    paint.kind = gfx::Paint::Kind::Gradient;
    paint.gradient = std::move(g);
    canvas.fillRect(dest, paint);
  }
  bool isOpaque() const override { return false; }
  gfx::Size size() const { return size_; }

 private:
  gfx::Gradient gradient_;
  gfx::Size size_;
};

gfx::Color resolveStopColor(const CSSValue& v, gfx::Color currentColor) {
  if (v.kind() == CSSValue::Kind::Color) {
    css::ColorResolveContext ctx;
    ctx.currentColor = currentColor;
    return css::resolveColor(v.to<css::CSSColorValue>().color(), ctx);
  }
  return isKw(&v, Keyword::Currentcolor) ? currentColor : gfx::Color::transparent();
}

bool legacyColor(const CSSValue& v) {
  if (v.kind() != CSSValue::Kind::Color) return true;
  const css::CSSColor& c = v.to<css::CSSColorValue>().color();
  return c.form == css::CSSColor::Form::CurrentColor || (c.space == gfx::CssColorSpace::Srgb && c.legacySyntax);
}

}  // namespace

namespace {

struct Spot {
  double x = 0, y = 0;
};

// Linear gradient line direction (Images 3 §3.1.1-§3.1.2) in screen space (x right, y down). The legacy -webkit- form names the
// side or corner the line starts from and measures angles counterclockwise from east.
void linearDirection(const CSSGradientValue::Data& d, double w, double h, double& dx, double& dy) {
  const bool legacy = d.legacy == CSSGradientValue::Legacy::WebkitPrefixed;
  dx = 0;
  dy = 1;  // to bottom
  if (d.angle) {
    double deg = resolveLength(d.angle.get(), 360).value_or(180);
    if (legacy) deg = 90 - deg;
    dx = std::sin(deg * kPi / 180);
    dy = -std::cos(deg * kPi / 180);
    return;
  }
  if (!d.sideOrCorner) return;
  int sx = 0, sy = 0;
  auto note = [&](const CSSValue& k) {
    if (isKw(&k, Keyword::Left)) sx = -1;
    else if (isKw(&k, Keyword::Right)) sx = 1;
    else if (isKw(&k, Keyword::Top)) sy = -1;
    else if (isKw(&k, Keyword::Bottom)) sy = 1;
  };
  if (d.sideOrCorner->is<css::CSSValueList>())
    for (const auto& k : d.sideOrCorner->to<css::CSSValueList>().items()) { if (k) note(*k); }
  else
    note(*d.sideOrCorner);
  if (legacy) { sx = -sx; sy = -sy; }
  if (sx && sy) {
    double n = std::hypot(w, h);
    if (n > 0) { dx = sx * h / n; dy = sy * w / n; }
  } else if (sx) {
    dx = sx; dy = 0;
  } else if (sy) {
    dx = 0; dy = sy;
  }
}

// Radial ending shape (Images 3 §3.2.1-§3.2.2) for a center inside a w x h box.
void radialRadii(const CSSGradientValue::Data& d, double w, double h, double cx, double cy, double& rx, double& ry) {
  const double xs[2] = {std::fabs(cx), std::fabs(w - cx)}, ys[2] = {std::fabs(cy), std::fabs(h - cy)};
  const double cxs = std::min(xs[0], xs[1]), cys = std::min(ys[0], ys[1]), fxs = std::max(xs[0], xs[1]), fys = std::max(ys[0], ys[1]);
  Keyword size = Keyword::FarthestCorner;
  bool circle = isKw(d.shape.get(), Keyword::Circle);
  if (d.size && d.size->is<css::CSSKeywordValue>()) {
    Keyword k = d.size->to<css::CSSKeywordValue>().keyword();
    size = k == Keyword::Cover ? Keyword::FarthestCorner : k == Keyword::Contain ? Keyword::ClosestSide : k;
  } else if (d.size && d.size->is<css::CSSValueList>() && d.size->to<css::CSSValueList>().size() == 2) {
    const auto& items = d.size->to<css::CSSValueList>().items();
    rx = resolveLength(items[0].get(), w).value_or(0);
    ry = resolveLength(items[1].get(), h).value_or(0);
    return;
  } else if (d.size) {
    rx = ry = resolveLength(d.size.get(), w).value_or(0);
    return;
  }
  auto corner = [&](double dx, double dy, double kx, double ky) {  // an ellipse of aspect kx:ky through (dx, dy)
    if (circle || !(ky > 0) || !(kx > 0)) { rx = ry = std::hypot(dx, dy); return; }
    double k = kx / ky;
    rx = std::sqrt(dx * dx + dy * dy * k * k);
    ry = rx / k;
  };
  switch (size) {
    case Keyword::ClosestSide: rx = circle ? std::min(cxs, cys) : cxs; ry = circle ? rx : cys; break;
    case Keyword::FarthestSide: rx = circle ? std::max(fxs, fys) : fxs; ry = circle ? rx : fys; break;
    case Keyword::ClosestCorner: corner(cxs, cys, cxs, cys); break;
    default: corner(fxs, fys, fxs, fys); break;
  }
}

}  // namespace

gfx::Gradient StyleGradientImage::build(gfx::Size size, gfx::Color currentColor) const {
  const CSSGradientValue::Data& d = computed_->data();
  const double w = size.width, h = size.height;
  gfx::Gradient g;
  g.repeating = d.repeating;
  bool legacyOnly = true;
  std::vector<Stop> stops;
  for (const css::GradientStop& s : d.stops) {
    Stop st;
    st.hint = s.hint;
    if (!s.hint && s.color) {
      st.color = resolveStopColor(*s.color, currentColor);
      legacyOnly = legacyOnly && legacyColor(*s.color);
    }
    stops.push_back(st);
  }
  g.space = d.interpolation.specified ? d.interpolation.space : legacyOnly ? gfx::ColorSpace::Srgb : gfx::ColorSpace::Oklab;
  g.hue = d.interpolation.hue;
  auto positions = [&](double base) {
    for (size_t i = 0; i < stops.size(); ++i) {
      stops[i].pos = resolveLength(d.stops[i].position1.get(), base);
      if (stops[i].pos && d.legacy == CSSGradientValue::Legacy::WebkitGradient && d.stops[i].position1->is<css::CSSNumericValue>() &&
          d.stops[i].position1->to<css::CSSNumericValue>().unit() == css::Unit::Number)
        stops[i].pos = d.stops[i].position1->to<css::CSSNumericValue>().value() * base;  // -webkit-gradient offsets are fractions
    }
  };
  double lineLength = 1;
  auto point = [&](const RefPtr<const CSSValue>& x, const RefPtr<const CSSValue>& y, double dflt) {
    return Spot{resolveLength(x.get(), w).value_or(dflt * w), resolveLength(y.get(), h).value_or(dflt * h)};
  };
  if (d.legacy == CSSGradientValue::Legacy::WebkitGradient) {
    Spot a = point(d.positionX, d.positionY, 0), b = point(d.secondX, d.secondY, 1);
    g.start = {float(a.x), float(a.y)};
    if (d.type == CSSGradientValue::Type::Linear) {
      g.kind = gfx::Gradient::Kind::Linear;
      g.end = {float(b.x), float(b.y)};
      lineLength = std::hypot(b.x - a.x, b.y - a.y);
    } else {
      g.kind = gfx::Gradient::Kind::Radial;
      g.twoCircle = true;
      g.focal = {float(a.x), float(a.y)};
      g.focalRadius = float(resolveLength(d.firstRadius.get(), w).value_or(0));
      g.start = {float(b.x), float(b.y)};
      double r = resolveLength(d.secondRadius.get(), w).value_or(0);
      g.radii = {float(r), float(r)};
      lineLength = 1;
    }
    positions(lineLength);
  } else if (d.type == CSSGradientValue::Type::Linear) {
    double dx, dy;
    linearDirection(d, w, h, dx, dy);
    lineLength = std::fabs(w * dx) + std::fabs(h * dy);
    g.kind = gfx::Gradient::Kind::Linear;
    g.start = {float(w / 2 - dx * lineLength / 2), float(h / 2 - dy * lineLength / 2)};
    g.end = {float(w / 2 + dx * lineLength / 2), float(h / 2 + dy * lineLength / 2)};
    positions(lineLength);
  } else if (d.type == CSSGradientValue::Type::Radial) {
    Spot c = point(d.positionX, d.positionY, 0.5);
    double rx = 0, ry = 0;
    radialRadii(d, w, h, c.x, c.y, rx, ry);
    g.kind = gfx::Gradient::Kind::Radial;
    g.start = {float(c.x), float(c.y)};
    g.radii = {float(rx), float(ry)};
    lineLength = rx;
    positions(lineLength);
  } else {
    Spot c = point(d.positionX, d.positionY, 0.5);
    g.kind = gfx::Gradient::Kind::Conic;
    g.start = {float(c.x), float(c.y)};
    g.startAngle = float(resolveLength(d.angle.get(), 360).value_or(0) * kPi / 180);
    lineLength = 360;
    positions(360);
  }
  g.stops = fixUpStops(std::move(stops), lineLength, g);
  if (g.stops.empty()) g.stops.push_back({0, gfx::Color::transparent()});
  return g;
}

RefPtr<const gfx::Image> StyleGradientImage::imageForSize(gfx::Size size, const ComputedStyle& style) const {
  return makeRef<GradientImage>(build(size, style.color().resolve(gfx::Color::black())), size);
}

bool StyleGradientImage::equals(const StyleImage& other) const {
  return other.kind() == Kind::Gradient && other.computedValue()->cssText() == computed_->cssText();
}

// --- url() ---------------------------------------------------------------------------------------------------------------------

StyleFetchedImage::StyleFetchedImage(dom::Document& document, RefPtr<const CSSValue> computed, float density)
    : computed_(std::move(computed)), density_(density > 0 ? density : 1) {
  const auto& image = computed_->to<css::CSSImageValue>();
  const url::URL& target = image.url().resolved();
  if (!target.isValid() || !document.host()) return;
  loader::ResourceRequest request;
  request.url = target;
  request.type = loader::ResourceType::Image;
  request.referrer = document.url();
  request.origin = document.origin();
  // CSS Images 3 §2.1 / Fetch: CSS images are no-cors requests unless crossorigin() asks for CORS.
  if (!image.crossOrigin().isEmpty()) {
    request.mode = loader::RequestMode::Cors;
    request.credentials = image.crossOrigin() == "use-credentials" ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
  }
  static const std::pair<const char*, loader::ReferrerPolicy> kPolicies[] = {
      {"no-referrer", loader::ReferrerPolicy::NoReferrer}, {"origin", loader::ReferrerPolicy::Origin},
      {"same-origin", loader::ReferrerPolicy::SameOrigin}, {"unsafe-url", loader::ReferrerPolicy::UnsafeUrl},
      {"strict-origin", loader::ReferrerPolicy::StrictOrigin}, {"no-referrer-when-downgrade", loader::ReferrerPolicy::NoReferrerWhenDowngrade},
      {"origin-when-cross-origin", loader::ReferrerPolicy::OriginWhenCrossOrigin},
      {"strict-origin-when-cross-origin", loader::ReferrerPolicy::StrictOriginWhenCrossOrigin}};
  for (const auto& [name, policy] : kPolicies)
    if (image.referrerPolicy() == name) request.referrerPolicy = policy;
  resource_ = loader::ImageResource::fetch(document.host()->fetcher(), std::move(request), density_);
  if (resource_) resource_->addObserver(this);
}

StyleFetchedImage::~StyleFetchedImage() {
  if (resource_) resource_->removeObserver(this);
}

gfx::IntrinsicSize StyleFetchedImage::intrinsicSize(float zoom) const {
  if (!resource_) return {};
  gfx::IntrinsicSize s = resource_->intrinsicSize();
  const float scale = zoom;  // ImageResource already divides by the decode density (BitmapImage::density)
  if (s.width) s.width = *s.width * scale;
  if (s.height) s.height = *s.height * scale;
  return s;
}

RefPtr<const gfx::Image> StyleFetchedImage::imageForSize(gfx::Size, const ComputedStyle&) const {
  return resource_ ? RefPtr<const gfx::Image>(resource_->image()) : nullptr;
}

bool StyleFetchedImage::equals(const StyleImage& other) const {
  return other.kind() == Kind::Fetched && static_cast<const StyleFetchedImage&>(other).computed_->cssText() == computed_->cssText() &&
         static_cast<const StyleFetchedImage&>(other).density_ == density_;
}

// --- image-set() -----------------------------------------------------------------------------------------------------------

namespace {
bool supportedImageType(const String& type) {
  if (type.isEmpty()) return true;
  static const char* const kTypes[] = {"image/png", "image/jpeg", "image/jpg", "image/gif", "image/webp", "image/bmp", "image/svg+xml",
                                       "image/x-icon", "image/vnd.microsoft.icon", "image/apng"};
  for (const char* t : kTypes)
    if (toASCIILowerString(type.toUtf8()) == t) return true;
  return false;
}
}  // namespace

size_t StyleImageSet::select(const std::vector<css::CSSImageSetValue::Option>& options, double deviceScale) {
  size_t best = SIZE_MAX;
  for (size_t i = 0; i < options.size(); ++i) {
    if (!supportedImageType(options[i].type) || !options[i].image) continue;
    if (best == SIZE_MAX) { best = i; continue; }
    const double r = options[i].resolutionDppx, b = options[best].resolutionDppx;
    // The smallest resolution that is at least the device's, else the largest below it (the first of equals wins).
    const bool candidateOk = r >= deviceScale, bestOk = b >= deviceScale;
    if (candidateOk && (!bestOk || r < b)) best = i;
    else if (!candidateOk && !bestOk && r > b) best = i;
  }
  return best;
}

gfx::IntrinsicSize StyleImageSet::intrinsicSize(float zoom) const {
  const StyleImage* image = selectedImage();
  return image ? image->intrinsicSize(zoom) : gfx::IntrinsicSize{};
}

RefPtr<const gfx::Image> StyleImageSet::imageForSize(gfx::Size size, const ComputedStyle& style) const {
  const StyleImage* image = selectedImage();
  return image ? image->imageForSize(size, style) : nullptr;
}

// --- cross-fade() ------------------------------------------------------------------------------------------------------------

namespace {
class CrossfadeGfxImage final : public gfx::Image {
 public:
  struct Layer {
    RefPtr<const gfx::Image> image;
    float opacity;
  };
  explicit CrossfadeGfxImage(std::vector<Layer> layers) : layers_(std::move(layers)) {}
  // An animated image inside animates the blend (draw passes the time on).
  bool isAnimated() const override {
    for (const Layer& l : layers_)
      if (l.image && l.image->isAnimated()) return true;
    return false;
  }
  gfx::IntrinsicSize intrinsicSize() const override {
    gfx::IntrinsicSize out;
    float w = 0, h = 0;
    bool haveW = true, haveH = true;
    for (const Layer& l : layers_) {
      gfx::IntrinsicSize s = l.image->intrinsicSize();
      haveW = haveW && s.width.has_value();
      haveH = haveH && s.height.has_value();
      w += s.width.value_or(0) * l.opacity;
      h += s.height.value_or(0) * l.opacity;
    }
    if (haveW) out.width = w;
    if (haveH) out.height = h;
    return out;
  }
  void draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool smooth, double time) const override {
    const float outer = canvas.globalAlpha();
    for (const Layer& l : layers_) {
      canvas.setGlobalAlpha(outer * l.opacity);
      l.image->draw(canvas, dest, src, smooth, time);
    }
    canvas.setGlobalAlpha(outer);
  }

 private:
  std::vector<Layer> layers_;
};
}  // namespace

gfx::IntrinsicSize StyleCrossfadeImage::intrinsicSize(float zoom) const {
  gfx::IntrinsicSize out;
  float w = 0, h = 0;
  bool haveW = true, haveH = true;
  const auto& inputs = computed_->inputs();
  for (size_t i = 0; i < images_.size() && i < inputs.size(); ++i) {
    if (!images_[i]) return {};
    gfx::IntrinsicSize s = images_[i]->intrinsicSize(zoom);
    const float share = float(inputs[i].percentage.value_or(i == 0 ? 0.5 : 0.5));
    haveW = haveW && s.width.has_value();
    haveH = haveH && s.height.has_value();
    w += s.width.value_or(0) * share;
    h += s.height.value_or(0) * share;
  }
  if (haveW) out.width = w;
  if (haveH) out.height = h;
  return out;
}

RefPtr<const gfx::Image> StyleCrossfadeImage::imageForSize(gfx::Size size, const ComputedStyle& style) const {
  std::vector<CrossfadeGfxImage::Layer> layers;
  const auto& inputs = computed_->inputs();
  for (size_t i = 0; i < images_.size() && i < inputs.size(); ++i) {
    RefPtr<const gfx::Image> image = images_[i] ? images_[i]->imageForSize(size, style) : nullptr;
    if (image) layers.push_back({image, float(inputs[i].percentage.value_or(0.5))});
  }
  return layers.empty() ? nullptr : RefPtr<const gfx::Image>(makeRef<CrossfadeGfxImage>(std::move(layers)));
}

bool StyleCrossfadeImage::isLoaded() const {
  return std::all_of(images_.begin(), images_.end(), [](const RefPtr<StyleImage>& i) { return i && i->isLoaded(); });
}
bool StyleCrossfadeImage::errorOccurred() const {
  return std::any_of(images_.begin(), images_.end(), [](const RefPtr<StyleImage>& i) { return !i || i->errorOccurred(); });
}

// --- factory -----------------------------------------------------------------------------------------------------------------

namespace {

RefPtr<StyleImage> makeImage(dom::Document& doc, const CSSValue& v, const ComputedStyle& style, float density) {
  switch (v.kind()) {
    case CSSValue::Kind::Image:
      if (v.to<css::CSSImageValue>().url().specified().isEmpty() || !v.to<css::CSSImageValue>().url().resolved().isValid())
        return makeRef<StyleInvalidImage>(RefPtr<const CSSValue>(&v));
      return makeRef<StyleFetchedImage>(doc, RefPtr<const CSSValue>(&v), density);
    case CSSValue::Kind::Gradient: return makeRef<StyleGradientImage>(RefPtr<const CSSGradientValue>(&v.to<CSSGradientValue>()));
    case CSSValue::Kind::ImageSet: {
      const auto& set = v.to<css::CSSImageSetValue>();
      const double dsf = doc.host() ? doc.host()->deviceScaleFactor() : 1;
      size_t chosen = StyleImageSet::select(set.options(), dsf);
      std::vector<RefPtr<StyleImage>> images(set.options().size());
      if (chosen != SIZE_MAX) images[chosen] = makeImage(doc, *set.options()[chosen].image, style, float(set.options()[chosen].resolutionDppx));
      return makeRef<StyleImageSet>(RefPtr<const css::CSSImageSetValue>(&set), std::move(images), chosen);
    }
    case CSSValue::Kind::CrossFade: {
      const auto& fade = v.to<css::CSSCrossFadeValue>();
      std::vector<RefPtr<StyleImage>> images;
      for (const auto& in : fade.inputs()) images.push_back(in.image ? makeImage(doc, *in.image, style, 1) : nullptr);
      return makeRef<StyleCrossfadeImage>(RefPtr<const css::CSSCrossFadeValue>(&fade), std::move(images));
    }
    default: return makeRef<StyleInvalidImage>(RefPtr<const CSSValue>(&v));  // e.g. paint(): no worklet in this engine
  }
}

}  // namespace

RefPtr<StyleImage> createStyleImage(dom::Document& document, const CSSValue& computed, const ComputedStyle& forZoom) {
  if (isKw(&computed, Keyword::None)) return nullptr;
  return makeImage(document, computed, forZoom, 1);
}

RefPtr<StyleImage> styleImageFor(StyleResolverState& s, const CSSValue& specified) {
  ensureStyleImageFactory();
  if (isKw(&specified, Keyword::None)) return nullptr;
  RefPtr<const CSSValue> computed = computeImageValue(s, specified);
  return computed ? s.imageLoader().load(*computed, s.style().style()) : nullptr;
}

void ensureStyleImageFactory() { setStyleImageFactory(&createStyleImage); }

// The factory is installed when this translation unit loads (it is always linked: the background appliers reference it), so
// the other <image> properties (mask-image, list-style-image, content, cursor) get StyleImages too.
namespace {
[[maybe_unused]] const bool kFactoryInstalled = (ensureStyleImageFactory(), true);
}

bool ImageList::operator==(const ImageList& other) const {
  if (items.size() != other.items.size()) return false;
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i] == other.items[i]) continue;
    if (!items[i] || !other.items[i] || !items[i]->equals(*other.items[i])) return false;
  }
  return true;
}

}  // namespace web::style
