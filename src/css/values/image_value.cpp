// <image> parsing (CSS Images 3 §3, Images 4 §2-§3) and Chrome-style specified-value serialization.
//
// Chrome parity (tests/probes/css-values): the defaults are dropped (linear `to bottom`/180deg, radial `ellipse`,
// `farthest-corner` and a centered position, conic `from 0deg`), a stop with two positions becomes two stops, the
// interpolation method is dropped when it is the default for the stops (srgb when every color is legacy, otherwise
// oklab, with `shorter hue`), a `to` corner is written x first, -webkit-gradient() points become percentages and its
// stop offsets numbers, image-set() strings become url() and gain `1x`, and unprefixed cross-fade() is rejected.
#include "css/values/image_value.h"

#include <cmath>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_parser.h"
#include "css/values/consume.h"

namespace web::css {

namespace {

constexpr uint32_t kLP = consume::categoryBit(UnitCategory::Length) | consume::categoryBit(UnitCategory::Percent);
constexpr uint32_t kAP = consume::categoryBit(UnitCategory::Angle) | consume::categoryBit(UnitCategory::Percent);

bool commaNext(TokenRange& r) {
  r.consumeWhitespace();
  if (r.peek().type != TokenType::Comma) return false;
  r.consume();
  return true;
}

bool identNext(TokenRange& r, std::string_view name) {
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().type != TokenType::Ident || !identEquals(c.peek().value, name)) return false;
  c.consume();
  r = c;
  return true;
}

bool isKw(const CSSValue* v, Keyword k) { return v && v->isKeyword(k); }

std::optional<double> degreesOf(const CSSValue* v) {
  if (!v) return std::nullopt;
  if (v->is<CSSNumericValue>()) return toCanonical(v->to<CSSNumericValue>().value(), v->to<CSSNumericValue>().unit());
  return std::nullopt;   // math functions are never treated as the default (Chrome keeps calc(180deg))
}

bool isCenter(const CSSValue* v) {
  if (!v) return true;
  if (v->isKeyword(Keyword::Center)) return true;
  return v->is<CSSNumericValue>() && v->to<CSSNumericValue>().unit() == Unit::Percentage &&
         v->to<CSSNumericValue>().value() == 50;
}

// Images 4 §3.4 color stops: <color> <length-percentage>{0,2} (angles for conic) and bare hints.
bool parseStops(TokenRange& r, const ParserContext& ctx, uint32_t positions, std::vector<GradientStop>& out) {
  consume::NumericOptions o;
  o.zeroAngle = true;
  bool previousWasHint = true;   // a hint cannot come first
  while (true) {
    r.consumeWhitespace();
    GradientStop s;
    TokenRange c = r;
    if (auto color = parseColor(c, ctx, false)) {
      s.color = color;
      s.position1 = consume::numeric(c, ctx, positions, o);
      if (s.position1) s.position2 = consume::numeric(c, ctx, positions, o);
      out.push_back(s);
      if (s.position2) {
        out.back().position2 = nullptr;
        out.push_back({s.color, s.position2, nullptr, false});
      }
      previousWasHint = false;
    } else if (auto hint = consume::numeric(c, ctx, positions, o)) {
      if (previousWasHint) return false;
      out.push_back({nullptr, hint, nullptr, true});
      previousWasHint = true;
    } else {
      return false;
    }
    r = c;
    if (!commaNext(r)) break;
  }
  r.consumeWhitespace();
  return r.atEnd() && !out.empty() && !out.back().hint;
}

// Images 4 §3.1 <color-interpolation-method>.
bool parseInterpolation(TokenRange& r, ColorInterpolationMethod& m) {
  TokenRange c = r;
  if (!identNext(c, "in")) return false;
  c.consumeWhitespace();
  if (c.peek().type != TokenType::Ident) return false;
  auto space = gfx::interpolationSpaceFromName(toASCIILowerString(String(c.peek().value).toUtf8()));
  if (!space) return false;
  c.consume();
  m.cssSpace = *space;
  m.specified = true;
  switch (*space) {
    case gfx::CssColorSpace::Srgb: m.space = gfx::ColorSpace::Srgb; break;
    case gfx::CssColorSpace::SrgbLinear: m.space = gfx::ColorSpace::SrgbLinear; break;
    case gfx::CssColorSpace::DisplayP3: m.space = gfx::ColorSpace::DisplayP3; break;
    case gfx::CssColorSpace::Lab: m.space = gfx::ColorSpace::Lab; break;
    case gfx::CssColorSpace::Lch: m.space = gfx::ColorSpace::Lch; break;
    case gfx::CssColorSpace::Oklch: m.space = gfx::ColorSpace::Oklch; break;
    case gfx::CssColorSpace::Hsl: m.space = gfx::ColorSpace::Hsl; break;
    case gfx::CssColorSpace::Hwb: m.space = gfx::ColorSpace::Hwb; break;
    case gfx::CssColorSpace::XyzD65: case gfx::CssColorSpace::XyzD50: m.space = gfx::ColorSpace::XyzD65; break;
    default: m.space = gfx::ColorSpace::Oklab; break;
  }
  if (gfx::isPolar(*space)) {
    TokenRange h = c;
    static const std::pair<const char*, gfx::HueMethod> kHue[] = {{"shorter", gfx::HueMethod::Shorter},
        {"longer", gfx::HueMethod::Longer}, {"increasing", gfx::HueMethod::Increasing},
        {"decreasing", gfx::HueMethod::Decreasing}};
    for (const auto& [name, method] : kHue) {
      if (identNext(h, name)) {
        if (!identNext(h, "hue")) return false;
        m.hue = method;
        c = h;
        break;
      }
    }
  }
  r = c;
  return true;
}

RefPtr<const CSSValue> keywordOf(TokenRange& r, std::initializer_list<Keyword> allowed) { return consume::ident(r, allowed); }

// linear-gradient( [ <angle> | <zero> | to <side-or-corner> ] || <color-interpolation-method> ]? , stops ).
bool parseLinear(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  bool any = false;
  for (int i = 0; i < 2; ++i) {
    if (!d.interpolation.specified && parseInterpolation(r, d.interpolation)) { any = true; continue; }
    if (d.angle || d.sideOrCorner) break;
    consume::NumericOptions o;
    o.zeroAngle = true;
    if ((d.angle = consume::numeric(r, ctx, consume::categoryBit(UnitCategory::Angle), o))) { any = true; continue; }
    if (identNext(r, "to")) {
      auto a = keywordOf(r, {Keyword::Left, Keyword::Right, Keyword::Top, Keyword::Bottom});
      if (!a) return false;
      bool ax = isKw(a.get(), Keyword::Left) || isKw(a.get(), Keyword::Right);
      auto b = ax ? keywordOf(r, {Keyword::Top, Keyword::Bottom}) : keywordOf(r, {Keyword::Left, Keyword::Right});
      d.sideOrCorner = !b ? a : ax ? CSSValueList::create(CSSValueList::Separator::Space, {a, b})
                                   : CSSValueList::create(CSSValueList::Separator::Space, {b, a});
      any = true;
      continue;
    }
    break;
  }
  if (any && !commaNext(r)) return false;
  return parseStops(r, ctx, kLP, d.stops);
}

// radial-gradient( [ [ <radial-shape> || <radial-size> ]? [ at <position> ]? ] || <color-interpolation-method> ]?, stops ).
bool parseRadial(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  bool any = false;
  bool geometryDone = false;
  for (int i = 0; i < 2; ++i) {
    if (!d.interpolation.specified && parseInterpolation(r, d.interpolation)) { any = true; continue; }
    if (geometryDone) break;
    bool g = false;
    for (int j = 0; j < 2; ++j) {
      if (!d.shape && (d.shape = keywordOf(r, {Keyword::Circle, Keyword::Ellipse}))) { g = true; continue; }
      if (!d.size) {
        if ((d.size = keywordOf(r, {Keyword::ClosestCorner, Keyword::ClosestSide, Keyword::FarthestCorner,
                                    Keyword::FarthestSide}))) { g = true; continue; }
        consume::NumericOptions o;
        o.range = {0, INFINITY, false};
        TokenRange c = r;
        if (auto a = consume::numeric(c, ctx, kLP, o)) {
          auto b = consume::numeric(c, ctx, kLP, o);
          d.size = b ? CSSValueList::create(CSSValueList::Separator::Space, {a, b}) : a;
          r = c;
          g = true;
          continue;
        }
      }
      break;
    }
    if (identNext(r, "at")) {
      auto p = consume::position(r, ctx);
      if (!p) return false;
      d.positionX = RefPtr<const CSSValue>(&p->to<CSSPairValue>().first());
      d.positionY = RefPtr<const CSSValue>(&p->to<CSSPairValue>().second());
      g = true;
    }
    if (!g) break;
    geometryDone = any = true;
  }
  // Images 3 §3.2: a circle takes one <length>, an ellipse two <length-percentage>s.
  if (d.size && d.size->is<CSSValueList>()) {
    if (isKw(d.shape.get(), Keyword::Circle)) return false;
  } else if (d.size && !d.size->is<CSSKeywordValue>()) {
    if (isKw(d.shape.get(), Keyword::Ellipse)) return false;
    if (d.size->is<CSSNumericValue>() && d.size->to<CSSNumericValue>().unit() == Unit::Percentage) return false;
    if (!d.shape) d.shape = CSSKeywordValue::get(Keyword::Circle);
  }
  if (any && !commaNext(r)) return false;
  return parseStops(r, ctx, kLP, d.stops);
}

// conic-gradient( [ [ from <angle> | <zero> ]? [ at <position> ]? ] || <color-interpolation-method> ]?, stops ).
bool parseConic(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  bool any = false, geometryDone = false;
  for (int i = 0; i < 2; ++i) {
    if (!d.interpolation.specified && parseInterpolation(r, d.interpolation)) { any = true; continue; }
    if (geometryDone) break;
    bool g = false;
    if (identNext(r, "from")) {
      consume::NumericOptions o;
      o.zeroAngle = true;
      if (!(d.angle = consume::numeric(r, ctx, consume::categoryBit(UnitCategory::Angle), o))) return false;
      g = true;
    }
    if (identNext(r, "at")) {
      auto p = consume::position(r, ctx);
      if (!p) return false;
      d.positionX = RefPtr<const CSSValue>(&p->to<CSSPairValue>().first());
      d.positionY = RefPtr<const CSSValue>(&p->to<CSSPairValue>().second());
      g = true;
    }
    if (!g) break;
    geometryDone = any = true;
  }
  if (any && !commaNext(r)) return false;
  return parseStops(r, ctx, kAP, d.stops);
}

// -webkit-linear-gradient( [ <angle> | <side-or-corner> ]? , stops ) (Compat, Blink's legacy syntax).
bool parseWebkitLinear(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  consume::NumericOptions o;
  o.zeroAngle = true;
  if ((d.angle = consume::numeric(r, ctx, consume::categoryBit(UnitCategory::Angle), o))) {
    if (!commaNext(r)) return false;
  } else if (auto a = keywordOf(r, {Keyword::Left, Keyword::Right, Keyword::Top, Keyword::Bottom})) {
    bool ax = isKw(a.get(), Keyword::Left) || isKw(a.get(), Keyword::Right);
    auto b = ax ? keywordOf(r, {Keyword::Top, Keyword::Bottom}) : keywordOf(r, {Keyword::Left, Keyword::Right});
    d.sideOrCorner = !b ? a : CSSValueList::create(CSSValueList::Separator::Space, {a, b});
    if (!commaNext(r)) return false;
  } else {
    d.sideOrCorner = CSSKeywordValue::get(Keyword::Top);
  }
  return parseStops(r, ctx, kLP, d.stops);
}

// -webkit-radial-gradient( [<position>,]? [ [<shape> || <size>] | <length-percentage>{2} ,]? stops ).
bool parseWebkitRadial(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  TokenRange c = r;
  if (auto p = consume::position(c, ctx, consume::PositionSyntax::OneOrTwo)) {
    if (commaNext(c)) {
      d.positionX = RefPtr<const CSSValue>(&p->to<CSSPairValue>().first());
      d.positionY = RefPtr<const CSSValue>(&p->to<CSSPairValue>().second());
      r = c;
    }
  }
  c = r;
  bool geometry = false;
  for (int j = 0; j < 2; ++j) {
    if (!d.shape && (d.shape = keywordOf(c, {Keyword::Circle, Keyword::Ellipse}))) { geometry = true; continue; }
    if (!d.size && (d.size = keywordOf(c, {Keyword::ClosestSide, Keyword::ClosestCorner, Keyword::FarthestSide,
                                           Keyword::FarthestCorner, Keyword::Contain, Keyword::Cover}))) {
      geometry = true;
      continue;
    }
  }
  if (!geometry) {
    consume::NumericOptions o;
    o.range = {0, INFINITY, false};
    TokenRange s = c;
    auto a = consume::numeric(s, ctx, kLP, o);
    auto b = a ? consume::numeric(s, ctx, kLP, o) : nullptr;
    if (b && commaNext(s)) {
      d.size = CSSValueList::create(CSSValueList::Separator::Space, {a, b});
      r = s;
    }
  } else {
    if (!commaNext(c)) return false;
    r = c;
  }
  return parseStops(r, ctx, kLP, d.stops);
}

// -webkit-gradient(linear|radial, <point>, [<radius>,]? <point>, [<radius>,]? <stop>*) (Blink's deprecated form).
RefPtr<const CSSValue> deprecatedPoint(TokenRange& r, const ParserContext& ctx, bool horizontal) {
  r.consumeWhitespace();
  if (r.peek().type == TokenType::Ident) {
    Keyword k = keywordFromName(r.peek().value);
    double v = -1;
    if (k == Keyword::Center) v = 50;
    else if (horizontal && k == Keyword::Left) v = 0;
    else if (horizontal && k == Keyword::Right) v = 100;
    else if (!horizontal && k == Keyword::Top) v = 0;
    else if (!horizontal && k == Keyword::Bottom) v = 100;
    if (v < 0) return nullptr;
    r.consume();
    return CSSNumericValue::create(v, Unit::Percentage);
  }
  return consume::numeric(r, ctx, consume::categoryBit(UnitCategory::Number) | consume::categoryBit(UnitCategory::Percent));
}

bool parseDeprecated(TokenRange& r, const ParserContext& ctx, CSSGradientValue::Data& d) {
  d.legacy = CSSGradientValue::Legacy::WebkitGradient;
  if (identNext(r, "linear")) d.type = CSSGradientValue::Type::Linear;
  else if (identNext(r, "radial")) d.type = CSSGradientValue::Type::Radial;
  else return false;
  bool radial = d.type == CSSGradientValue::Type::Radial;
  auto radius = [&]() -> RefPtr<const CSSValue> {
    if (!commaNext(r)) return nullptr;
    return consume::number(r, ctx, ValueRange{0, INFINITY, false});
  };
  if (!commaNext(r) || !(d.positionX = deprecatedPoint(r, ctx, true)) || !(d.positionY = deprecatedPoint(r, ctx, false)))
    return false;
  if (radial && !(d.firstRadius = radius())) return false;
  if (!commaNext(r) || !(d.secondX = deprecatedPoint(r, ctx, true)) || !(d.secondY = deprecatedPoint(r, ctx, false)))
    return false;
  if (radial && !(d.secondRadius = radius())) return false;
  while (commaNext(r)) {
    r.consumeWhitespace();
    const Token& fn = r.peek();
    if (fn.type != TokenType::Function) return false;
    double offset;
    TokenRange args = r.consumeBlock();
    if (identEquals(fn.value, "from") || identEquals(fn.value, "to")) {
      offset = identEquals(fn.value, "from") ? 0 : 1;
    } else if (identEquals(fn.value, "color-stop")) {
      args.consumeWhitespace();
      const Token& t = args.peek();
      if (t.type == TokenType::Number) offset = t.number;
      else if (t.type == TokenType::Percentage) offset = t.number / 100;
      else return false;
      args.consume();
      if (!commaNext(args)) return false;
    } else {
      return false;
    }
    auto color = parseColor(args, ctx, false);
    args.consumeWhitespace();
    if (!color || !args.atEnd()) return false;
    d.stops.push_back({color, CSSNumericValue::create(offset, Unit::Number), nullptr, false});
  }
  r.consumeWhitespace();
  return r.atEnd();
}

RefPtr<const CSSValue> imageOrNone(TokenRange& r, const ParserContext& ctx) {
  if (auto none = consume::ident(r, {Keyword::None})) return none;
  return parseImage(r, ctx);
}

// Images 4 §2.4 image-set( [ <image> | <string> ] [ <resolution> || type(<string>) ]? # ).
RefPtr<const CSSValue> parseImageSet(TokenRange args, const ParserContext& ctx, bool webkit) {
  std::vector<CSSImageSetValue::Option> options;
  do {
    CSSImageSetValue::Option o;
    args.consumeWhitespace();
    if (args.peek().type == TokenType::String) {
      o.image = CSSImageValue::create(CSSURLValue::create(String(args.peek().value), ctx.baseURL));
      args.consume();
    } else if (!(o.image = parseImage(args, ctx)) || o.image->is<CSSImageSetValue>()) {
      return nullptr;
    }
    for (int i = 0; i < 2; ++i) {
      TokenRange c = args;
      c.consumeWhitespace();
      if (!o.resolution && (o.resolution = consume::resolution(c, ctx))) {
        args = c;
        continue;
      }
      if (o.type.isNull() && c.peek().type == TokenType::Function && identEquals(c.peek().value, "type") && !webkit) {
        TokenRange t = c.consumeBlock();
        auto s = consume::string(t);
        t.consumeWhitespace();
        if (!s || !t.atEnd()) return nullptr;
        o.type = s->to<CSSStringValue>().value();
        args = c;
        continue;
      }
      break;
    }
    if (o.resolution && o.resolution->is<CSSNumericValue>())
      o.resolutionDppx = toCanonical(o.resolution->to<CSSNumericValue>().value(), o.resolution->to<CSSNumericValue>().unit());
    options.push_back(std::move(o));
  } while (commaNext(args));
  args.consumeWhitespace();
  if (!args.atEnd()) return nullptr;
  return CSSImageSetValue::create(std::move(options), webkit);
}

// Blink's -webkit-cross-fade( <image>, <image>, <percentage> | <number> ).
RefPtr<const CSSValue> parseWebkitCrossFade(TokenRange args, const ParserContext& ctx) {
  auto a = parseImage(args, ctx);
  if (!a || !commaNext(args)) return nullptr;
  auto b = parseImage(args, ctx);
  if (!b || !commaNext(args)) return nullptr;
  args.consumeWhitespace();
  const Token& t = args.peek();
  double p;
  if (t.type == TokenType::Number) p = t.number;
  else if (t.type == TokenType::Percentage) p = t.number / 100;
  else return nullptr;
  args.consume();
  args.consumeWhitespace();
  if (!args.atEnd()) return nullptr;
  p = std::clamp(p, 0.0, 1.0);
  return CSSCrossFadeValue::create({{a, (1 - p) * 100}, {b, p * 100}}, true);
}

}  // namespace

RefPtr<const CSSValue> parseGradient(TokenRange& range, const ParserContext& ctx) {
  TokenRange r = range;
  r.consumeWhitespace();
  const Token& fn = r.peek();
  if (fn.type != TokenType::Function) return nullptr;
  std::string name = toASCIILowerString(String(fn.value).toUtf8());
  CSSGradientValue::Data d;
  bool webkit = name.rfind("-webkit-", 0) == 0;
  if (webkit) name = name.substr(8);
  if (name.rfind("repeating-", 0) == 0) {
    d.repeating = true;
    name = name.substr(10);
  }
  TokenRange args = r.consumeBlock();
  bool ok = false;
  if (webkit && name == "gradient" && !d.repeating) {
    ok = parseDeprecated(args, ctx, d);
  } else if (name == "linear-gradient") {
    d.type = CSSGradientValue::Type::Linear;
    if (webkit) d.legacy = CSSGradientValue::Legacy::WebkitPrefixed;
    ok = webkit ? parseWebkitLinear(args, ctx, d) : parseLinear(args, ctx, d);
  } else if (name == "radial-gradient") {
    d.type = CSSGradientValue::Type::Radial;
    if (webkit) d.legacy = CSSGradientValue::Legacy::WebkitPrefixed;
    ok = webkit ? parseWebkitRadial(args, ctx, d) : parseRadial(args, ctx, d);
  } else if (name == "conic-gradient" && !webkit) {
    d.type = CSSGradientValue::Type::Conic;
    ok = parseConic(args, ctx, d);
  }
  if (!ok) return nullptr;
  range = r;
  return CSSGradientValue::create(std::move(d));
}

RefPtr<const CSSValue> parseImage(TokenRange& range, const ParserContext& ctx) {
  TokenRange r = range;
  r.consumeWhitespace();
  const Token& t = r.peek();
  if (t.type == TokenType::Url || (t.type == TokenType::Function && identEquals(t.value, "url"))) {
    auto u = consume::url(r, ctx);
    if (!u) return nullptr;
    range = r;
    return CSSImageValue::create(RefPtr<const CSSURLValue>(&u->to<CSSURLValue>()));
  }
  if (t.type != TokenType::Function) return nullptr;
  if (identEquals(t.value, "image-set") || identEquals(t.value, "-webkit-image-set")) {
    bool webkit = identEquals(t.value, "-webkit-image-set");
    auto v = parseImageSet(r.consumeBlock(), ctx, webkit);
    if (v) range = r;
    return v;
  }
  if (identEquals(t.value, "-webkit-cross-fade")) {
    auto v = parseWebkitCrossFade(r.consumeBlock(), ctx);
    if (v) range = r;
    return v;
  }
  if (identEquals(t.value, "light-dark")) {
    TokenRange args = r.consumeBlock();
    auto a = imageOrNone(args, ctx);
    if (!a || !commaNext(args)) return nullptr;
    auto b = imageOrNone(args, ctx);
    args.consumeWhitespace();
    if (!b || !args.atEnd() || (a->is<CSSKeywordValue>() && b->is<CSSKeywordValue>())) return nullptr;
    range = r;
    return CSSFunctionValue::create(FunctionName::LightDark, {a, b});
  }
  return parseGradient(range, ctx);
}

// ---------------------------------------------------------------------------------------------------------------
// Serialization (Blink CSSGradientValue::CustomCSSText; CSSOM §6.7.2).

namespace {

void appendStops(const CSSGradientValue::Data& d, StringBuilder& b, bool wrote) {
  for (const GradientStop& s : d.stops) {
    if (wrote) b.append(", ");
    wrote = true;
    if (s.color) b.append(s.color->cssText());
    if (s.position1) {
      if (s.color) b.append(u' ');
      b.append(s.position1->cssText());
    }
  }
}

bool allLegacy(const CSSGradientValue::Data& d) {
  for (const GradientStop& s : d.stops)
    if (s.color && s.color->is<CSSColorValue>() && !s.color->to<CSSColorValue>().color().isLegacy()) return false;
  return true;
}

bool appendInterpolation(const CSSGradientValue::Data& d, StringBuilder& b, bool wrote) {
  const ColorInterpolationMethod& m = d.interpolation;
  if (!m.specified) return false;
  bool defaultHue = m.hue == gfx::HueMethod::Shorter;
  gfx::CssColorSpace def = allLegacy(d) ? gfx::CssColorSpace::Srgb : gfx::CssColorSpace::Oklab;
  if (m.cssSpace == def && defaultHue) return false;
  if (wrote) b.append(u' ');
  b.append("in ");
  b.appendLatin1(gfx::colorSpaceName(m.cssSpace));
  if (gfx::isPolar(m.cssSpace) && !defaultHue) {
    static const char* const kHue[] = {" shorter hue", " longer hue", " increasing hue", " decreasing hue"};
    b.append(kHue[static_cast<int>(m.hue)]);
  }
  return true;
}

bool appendAtPosition(const CSSGradientValue::Data& d, StringBuilder& b, bool wrote) {
  if (!d.positionX && !d.positionY) return false;
  if (isCenter(d.positionX.get()) && isCenter(d.positionY.get())) return false;
  if (wrote) b.append(u' ');
  b.append("at ");
  b.append(d.positionX->cssText());
  b.append(u' ');
  b.append(d.positionY->cssText());
  return true;
}

void appendDeprecated(const CSSGradientValue::Data& d, StringBuilder& b) {
  bool radial = d.type == CSSGradientValue::Type::Radial;
  b.append(radial ? "-webkit-gradient(radial, " : "-webkit-gradient(linear, ");
  b.append(d.positionX->cssText());
  b.append(u' ');
  b.append(d.positionY->cssText());
  if (radial) {
    b.append(", ");
    b.append(d.firstRadius->cssText());
  }
  b.append(", ");
  b.append(d.secondX->cssText());
  b.append(u' ');
  b.append(d.secondY->cssText());
  if (radial) {
    b.append(", ");
    b.append(d.secondRadius->cssText());
  }
  for (const GradientStop& s : d.stops) {
    double offset = s.position1->to<CSSNumericValue>().value();
    b.append(", ");
    if (offset == 0 || offset == 1) {
      b.append(offset == 0 ? "from(" : "to(");
    } else {
      b.append("color-stop(");
      b.append(serializeNumber(offset));
      b.append(", ");
    }
    b.append(s.color->cssText());
    b.append(u')');
  }
  b.append(u')');
}

}  // namespace

String CSSGradientValue::cssText() const {
  const Data& d = data_;
  StringBuilder b;
  if (d.legacy == Legacy::WebkitGradient) {
    appendDeprecated(d, b);
    return b.releaseString();
  }
  if (d.legacy == Legacy::WebkitPrefixed) b.append("-webkit-");
  if (d.repeating) b.append("repeating-");
  bool wrote = false;
  switch (d.type) {
    case Type::Linear:
      b.append("linear-gradient(");
      if (d.legacy == Legacy::WebkitPrefixed) {
        if (d.angle) b.append(d.angle->cssText());
        else if (d.sideOrCorner) b.append(d.sideOrCorner->cssText());
        wrote = d.angle || d.sideOrCorner;
        break;
      }
      if (d.angle && degreesOf(d.angle.get()) != 180.0) {
        b.append(d.angle->cssText());
        wrote = true;
      } else if (d.sideOrCorner && !isKw(d.sideOrCorner.get(), Keyword::Bottom)) {
        b.append("to ");
        b.append(d.sideOrCorner->cssText());
        wrote = true;
      }
      wrote |= appendInterpolation(d, b, wrote);
      break;
    case Type::Radial:
      b.append("radial-gradient(");
      if (d.legacy == Legacy::WebkitPrefixed) {
        if (d.positionX) {
          b.append(d.positionX->cssText());
          b.append(u' ');
          b.append(d.positionY->cssText());
        } else {
          b.append("center");
        }
        if (d.shape || (d.size && d.size->is<CSSKeywordValue>())) {
          b.append(", ");
          b.append(d.shape ? d.shape->cssText() : String("ellipse"));
          b.append(u' ');
          b.append(d.size ? d.size->cssText() : String("cover"));
        } else if (d.size) {
          b.append(", ");
          b.append(d.size->cssText());
        }
        wrote = true;
        break;
      }
      {
        bool sizeKeyword = d.size && d.size->is<CSSKeywordValue>();
        if (isKw(d.shape.get(), Keyword::Circle) && (sizeKeyword || !d.size)) {
          b.append("circle");
          wrote = true;
        }
        if (sizeKeyword && !d.size->isKeyword(Keyword::FarthestCorner)) {
          if (wrote) b.append(u' ');
          b.append(d.size->cssText());
          wrote = true;
        } else if (d.size && !sizeKeyword) {
          if (wrote) b.append(u' ');
          b.append(d.size->cssText());
          wrote = true;
        }
      }
      wrote |= appendAtPosition(d, b, wrote);
      wrote |= appendInterpolation(d, b, wrote);
      break;
    case Type::Conic:
      b.append("conic-gradient(");
      if (d.angle && degreesOf(d.angle.get()) != 0.0) {
        b.append("from ");
        b.append(d.angle->cssText());
        wrote = true;
      }
      wrote |= appendAtPosition(d, b, wrote);
      wrote |= appendInterpolation(d, b, wrote);
      break;
  }
  appendStops(d, b, wrote);
  b.append(u')');
  return b.releaseString();
}

String CSSImageSetValue::cssText() const {
  StringBuilder b;
  b.append("image-set(");
  for (size_t i = 0; i < options_.size(); ++i) {
    if (i) b.append(", ");
    if (options_[i].image) b.append(options_[i].image->cssText());
    b.append(u' ');
    if (options_[i].resolution) {
      b.append(options_[i].resolution->cssText());
    } else {
      b.append(serializeNumber(options_[i].resolutionDppx));
      b.append(u'x');
    }
    if (!options_[i].type.isNull()) {
      b.append(" type(");
      serializeString(options_[i].type.view(), b);
      b.append(u')');
    }
  }
  b.append(u')');
  return b.releaseString();
}

String CSSCrossFadeValue::cssText() const {
  StringBuilder b;
  if (webkit_ && inputs_.size() == 2) {
    b.append("-webkit-cross-fade(");
    b.append(inputs_[0].image->cssText());
    b.append(", ");
    b.append(inputs_[1].image->cssText());
    b.append(", ");
    b.append(serializeNumber(inputs_[1].percentage.value_or(50) / 100));
    b.append(u')');
    return b.releaseString();
  }
  b.append("cross-fade(");
  for (size_t i = 0; i < inputs_.size(); ++i) {
    if (i) b.append(", ");
    if (inputs_[i].image) b.append(inputs_[i].image->cssText());
    if (inputs_[i].percentage) {
      b.append(u' ');
      b.append(serializeNumber(*inputs_[i].percentage));
      b.append(u'%');
    }
  }
  b.append(u')');
  return b.releaseString();
}

}  // namespace web::css
