// Value types of the svg property group (SVG 2 §13 painting, §9.3 path data; Fill and Stroke 3; Masking 1; Filter
// Effects 1): <paint>, paint-order, stroke-dasharray, marker references and the `d` path. Owned by props-svg.
#pragma once

#include <array>
#include <optional>
#include <vector>

#include "gfx/path.h"
#include "style/style_types.h"

namespace web::style {

class ComputedStyle;
struct ComputedValueContext;

// <paint> (SVG 2 §13.2, Fill and Stroke 3 §3.1): none | <color> | <url> [none | <color>]? | context-fill |
// context-stroke. `url` is the computed form: fragment-only references stay "#id", others are absolute.
class SVGPaint {
 public:
  enum class Type : uint8_t { None, Color, URI, URIWithNone, URIWithColor, ContextFill, ContextStroke };
  static SVGPaint none() { return SVGPaint(Type::None); }
  static SVGPaint color(StyleColor c) { SVGPaint p(Type::Color); p.color_ = std::move(c); return p; }
  static SVGPaint black() { return color(StyleColor::absolute(gfx::Color::black())); }
  static SVGPaint uri(String url) { SVGPaint p(Type::URI); p.url_ = std::move(url); return p; }
  static SVGPaint uriWithNone(String url) { SVGPaint p(Type::URIWithNone); p.url_ = std::move(url); return p; }
  static SVGPaint uriWithColor(String url, StyleColor c) {
    SVGPaint p(Type::URIWithColor); p.url_ = std::move(url); p.color_ = std::move(c); return p;
  }
  static SVGPaint contextFill() { return SVGPaint(Type::ContextFill); }
  static SVGPaint contextStroke() { return SVGPaint(Type::ContextStroke); }

  Type type() const { return type_; }
  bool isNone() const { return type_ == Type::None; }
  bool hasURL() const { return type_ == Type::URI || type_ == Type::URIWithNone || type_ == Type::URIWithColor; }
  bool isContext() const { return type_ == Type::ContextFill || type_ == Type::ContextStroke; }
  // The color of a Color paint or of a URI fallback; currentcolor stays unresolved until paint time.
  bool hasColor() const { return type_ == Type::Color || type_ == Type::URIWithColor; }
  const StyleColor& color() const { return color_; }
  const String& url() const { return url_; }
  bool operator==(const SVGPaint& o) const { return type_ == o.type_ && url_ == o.url_ && color_ == o.color_; }

 private:
  explicit SVGPaint(Type t) : type_(t) {}
  Type type_ = Type::None;
  StyleColor color_ = StyleColor::absolute(gfx::Color::black());
  String url_;
};

// paint-order (SVG 2 §13.5): `normal`, or an order of the three painting layers. Blink keeps `normal` apart from the
// explicit `fill stroke markers`, and serializes the shortest list that reproduces the order.
enum class PaintLayer : uint8_t { Fill, Stroke, Markers };
class PaintOrder {
 public:
  PaintOrder() = default;   // normal
  // `listed` are the keywords the author wrote (1-3 distinct); missing layers follow in fill, stroke, markers order.
  static PaintOrder fromListed(const std::vector<PaintLayer>& listed);
  bool isNormal() const { return normal_; }
  const std::array<PaintLayer, 3>& layers() const { return layers_; }   // painting order, first painted first
  // The layers of the serialization (`normal`: empty): the first one, then the second when the rest is not in default order.
  std::vector<PaintLayer> serializedLayers() const;
  bool operator==(const PaintOrder&) const = default;

 private:
  bool normal_ = true;
  std::array<PaintLayer, 3> layers_{PaintLayer::Fill, PaintLayer::Stroke, PaintLayer::Markers};
};

// stroke-dasharray (SVG 2 §13.4): empty is `none`; a list with an odd length repeats (the painter's job).
using StrokeDashArray = std::vector<Length>;

// The `d` property (SVG 2 §9.2, Chrome's `path("...")` form): the computed path text, with every coordinate absolute
// (`M 10 20 H 30 Z`); empty is `none`.
class SVGPathData {
 public:
  SVGPathData() = default;
  // `specified` is the normalized path text of the parser (relative commands kept); the computed form is derived.
  static SVGPathData fromNormalizedText(const String& specified);
  bool isNone() const { return text_.isEmpty(); }
  const String& text() const { return text_; }
  gfx::Path toPath() const;
  bool operator==(const SVGPathData& o) const { return text_ == o.text_; }

 private:
  String text_;
};

// Path text with relative commands turned into absolute ones (SVG 2 §9.3.9 current point rules), commands otherwise
// unchanged; empty for text that is not canonical `<cmd> <numbers>` (as the parser produces).
String absolutizePathText(const String& canonical);

// getComputedStyle serializers.
RefPtr<const css::CSSValue> paintToCSSValue(const SVGPaint&, const ComputedStyle&);
RefPtr<const css::CSSValue> paintOrderToCSSValue(const PaintOrder&);
RefPtr<const css::CSSValue> dashArrayToCSSValue(const StrokeDashArray&, const ComputedValueContext&);
RefPtr<const css::CSSValue> markerToCSSValue(const std::optional<String>&);
RefPtr<const css::CSSValue> pathToCSSValue(const SVGPathData&);

}  // namespace web::style
