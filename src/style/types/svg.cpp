// Value types of the svg property group: paint-order canonical forms, `d` path text and the getComputedStyle
// serializers of the group (SVG 2 §13, §9.3; Chrome 156 normal forms, tests/probes/props-svg).
#include "style/types/svg.h"

#include <cstdlib>
#include <string>

#include "css/om/serialize.h"
#include "css/values/css_value.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"

namespace web::style {

namespace {

constexpr std::array<PaintLayer, 3> kDefaultOrder{PaintLayer::Fill, PaintLayer::Stroke, PaintLayer::Markers};

css::Keyword keywordOfLayer(PaintLayer l) {
  switch (l) {
    case PaintLayer::Fill: return css::Keyword::Fill;
    case PaintLayer::Stroke: return css::Keyword::Stroke;
    case PaintLayer::Markers: return css::Keyword::Markers;
  }
  return css::Keyword::Fill;
}

int pathArity(char c) {
  switch (c) {
    case 'M': case 'L': case 'T': return 2;
    case 'H': case 'V': return 1;
    case 'C': return 6;
    case 'S': case 'Q': return 4;
    case 'A': return 7;
    case 'Z': return 0;
    default: return -1;
  }
}

}  // namespace

// SVG 2 §13.5 "paint-order": the listed layers are painted first in the written order, then the omitted ones in
// the initial order fill, stroke, markers.
PaintOrder PaintOrder::fromListed(const std::vector<PaintLayer>& listed) {
  PaintOrder o;
  o.normal_ = false;
  size_t n = 0;
  bool seen[3] = {false, false, false};
  for (PaintLayer l : listed) {
    if (n >= 3 || seen[static_cast<int>(l)]) continue;
    seen[static_cast<int>(l)] = true;
    o.layers_[n++] = l;
  }
  for (PaintLayer l : kDefaultOrder)
    if (!seen[static_cast<int>(l)]) o.layers_[n++] = l;
  return o;
}

std::vector<PaintLayer> PaintOrder::serializedLayers() const {
  if (normal_) return {};
  std::vector<PaintLayer> out{layers_[0]};
  // The default completion after the first layer is the remaining layers in initial order.
  PaintLayer expected = layers_[0] == PaintLayer::Fill ? PaintLayer::Stroke : PaintLayer::Fill;
  if (layers_[1] != expected) out.push_back(layers_[1]);
  return out;
}

gfx::Path SVGPathData::toPath() const {
  gfx::Path p;
  if (!text_.isEmpty()) p.parseSvgPathData(text_.toUtf8());
  return p;
}

SVGPathData SVGPathData::fromNormalizedText(const String& specified) {
  SVGPathData d;
  d.text_ = absolutizePathText(specified);
  return d;
}

// SVG 2 §9.3.9 (the current point after each command; closepath returns to the subpath start).
String absolutizePathText(const String& canonical) {
  const std::string in = canonical.toUtf8();
  std::string out;
  double cx = 0, cy = 0, sx = 0, sy = 0;
  size_t i = 0;
  auto skipSpace = [&] { while (i < in.size() && in[i] == ' ') ++i; };
  auto append = [&](double v) { out += ' '; out += css::serializeNumber(v).toUtf8(); };
  while (true) {
    skipSpace();
    if (i >= in.size()) break;
    const char cmd = in[i++];
    const char upper = static_cast<char>(cmd >= 'a' && cmd <= 'z' ? cmd - 32 : cmd);
    const bool rel = cmd != upper;
    const int arity = pathArity(upper);
    if (arity < 0) return String();
    double v[7] = {0};
    for (int k = 0; k < arity; ++k) {
      skipSpace();
      char* end = nullptr;
      v[k] = std::strtod(in.c_str() + i, &end);
      if (end == in.c_str() + i) return String();
      i = static_cast<size_t>(end - in.c_str());
    }
    if (!out.empty()) out += ' ';
    out += upper;
    if (upper == 'Z') {
      cx = sx, cy = sy;
      continue;
    }
    const double ox = rel ? cx : 0, oy = rel ? cy : 0;
    switch (upper) {
      case 'H': v[0] += ox; append(v[0]); cx = v[0]; break;
      case 'V': v[0] += oy; append(v[0]); cy = v[0]; break;
      case 'A':   // only the endpoint is a position: radii, rotation and flags are kept
        for (int k = 0; k < 5; ++k) append(v[k]);
        v[5] += ox, v[6] += oy;
        append(v[5]); append(v[6]);
        cx = v[5], cy = v[6];
        break;
      default:    // M L T Q S C: every pair is a point
        for (int k = 0; k < arity; k += 2) {
          v[k] += ox, v[k + 1] += oy;
          append(v[k]); append(v[k + 1]);
        }
        cx = v[arity - 2], cy = v[arity - 1];
        if (upper == 'M') sx = cx, sy = cy;
        break;
    }
  }
  return String::fromUtf8(out);
}

RefPtr<const css::CSSValue> paintToCSSValue(const SVGPaint& p, const ComputedStyle& style) {
  using css::CSSKeywordValue;
  auto urlValue = [&] { return RefPtr<const css::CSSValue>(css::CSSURLValue::create(p.url(), url::URL::parse(std::string_view("about:blank")))); };
  switch (p.type()) {
    case SVGPaint::Type::None: return CSSKeywordValue::get(css::Keyword::None);
    case SVGPaint::Type::ContextFill: return CSSKeywordValue::get(css::Keyword::ContextFill);
    case SVGPaint::Type::ContextStroke: return CSSKeywordValue::get(css::Keyword::ContextStroke);
    case SVGPaint::Type::Color: return computedColor(p.color(), style);
    case SVGPaint::Type::URI: return urlValue();
    case SVGPaint::Type::URIWithNone:
      return css::CSSValueList::create(css::CSSValueList::Separator::Space, {urlValue(), CSSKeywordValue::get(css::Keyword::None)});
    case SVGPaint::Type::URIWithColor:
      return css::CSSValueList::create(css::CSSValueList::Separator::Space, {urlValue(), computedColor(p.color(), style)});
  }
  return CSSKeywordValue::get(css::Keyword::None);
}

RefPtr<const css::CSSValue> paintOrderToCSSValue(const PaintOrder& o) {
  auto layers = o.serializedLayers();
  if (layers.empty()) return css::CSSKeywordValue::get(css::Keyword::Normal);
  css::CSSValueVector items;
  for (PaintLayer l : layers) items.push_back(css::CSSKeywordValue::get(keywordOfLayer(l)));
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
}

RefPtr<const css::CSSValue> dashArrayToCSSValue(const StrokeDashArray& a, const ComputedValueContext& ctx) {
  if (a.empty()) return css::CSSKeywordValue::get(css::Keyword::None);
  css::CSSValueVector items;
  for (const Length& l : a) items.push_back(computedLength(l, ctx));
  if (items.size() == 1) return items[0];
  return css::CSSValueList::create(css::CSSValueList::Separator::Comma, std::move(items));
}

RefPtr<const css::CSSValue> markerToCSSValue(const std::optional<String>& m) {
  if (!m) return css::CSSKeywordValue::get(css::Keyword::None);
  return css::CSSURLValue::create(*m, url::URL::parse(std::string_view("about:blank")));
}

RefPtr<const css::CSSValue> pathToCSSValue(const SVGPathData& d) {
  if (d.isNone()) return css::CSSKeywordValue::get(css::Keyword::None);
  return css::CSSFunctionValue::create(css::FunctionName::Path, {css::CSSStringValue::create(d.text())});
}

}  // namespace web::style
