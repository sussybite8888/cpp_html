// <color> parsing: CSS Color 4 §5 (hex), §6 (named, system, currentcolor, transparent), §7 (rgb), §8 (hsl, hwb), §9 (lab,
// lch, oklab, oklch), §10 (color()), CSS Color 5 §3 (color-mix()), §4 (relative colors, light-dark()), §6
// (contrast-color()). Component values may be calc() and the CSS Values 4 §10 math functions, evaluated at parse time
// unless they mention a relative color's channel keywords.
//
// The grammar accepted is Chrome 155's, probed with tests/probes/css-color/serialize.js: e.g. color-mix()'s `in <space>`
// is optional (oklab), legacy comma syntax allows no `none` and no mixing of numbers and percentages, a hue clause is
// only valid for polar spaces, device-cmyk() and color(--custom ...) are not colors.
#include "css/values/color_parser.h"

#include <cmath>
#include <optional>
#include <string>

#include "base/string_utils.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_registry.h"

namespace web::css {

namespace {

using gfx::CssColorSpace;
using Type = ColorExpr::Type;
using Value = ColorExpr::Value;
using ExprPtr = RefPtr<const ColorExpr>;

constexpr int kMaxDepth = 24;   // nesting of color functions and of calc() groups

std::string asciiLower(StringView s) {
  std::string out;
  for (char16_t c : s) {
    if (c >= 0x80) return std::string();
    out.push_back(static_cast<char>(toASCIILower(c)));
  }
  return out;
}

double clamp01(double v) { return std::isnan(v) ? 0 : std::clamp(v, 0.0, 1.0); }

// CSS Color 4 §5.2: 3, 4, 6 or 8 hex digits.
std::optional<gfx::Color> parseHex(StringView s) {
  if (s.size() != 3 && s.size() != 4 && s.size() != 6 && s.size() != 8) return std::nullopt;
  uint32_t d[8];
  for (size_t i = 0; i < s.size(); ++i) {
    if (!isASCIIHexDigit(s[i])) return std::nullopt;
    d[i] = static_cast<uint32_t>(hexDigitValue(s[i]));
  }
  auto pair = [&](size_t i) { return static_cast<uint8_t>(d[i] * 16 + d[i + 1]); };
  auto dup = [&](size_t i) { return static_cast<uint8_t>(d[i] * 17); };
  if (s.size() <= 4) return gfx::Color::fromRGBA8(dup(0), dup(1), dup(2), s.size() == 4 ? dup(3) : 255);
  return gfx::Color::fromRGBA8(pair(0), pair(2), pair(4), s.size() == 8 ? pair(6) : 255);
}

// Hex colors keep the exact byte/255 doubles so the corpus' six-decimal rgb() output is exact.
CSSColor hexColor(const gfx::Color& c) {
  CSSColor out;
  out.components = {c.r8() / 255.0, c.g8() / 255.0, c.b8() / 255.0};
  out.alpha = c.a8() / 255.0;
  return out;
}

// ---- Component expressions (CSS Values 4 §10 subset valid in colors) -----------------------------------------------

struct ExprEnv {
  const ColorFunctionInfo* info = nullptr;   // channel keywords of a relative color; null: none allowed
  mutable int nodes = 0;                     // expression nodes built so far (the tree is evaluated recursively)
};
constexpr int kMaxExprNodes = 256;
bool charge(const ExprEnv& env) { return ++env.nodes <= kMaxExprNodes; }

std::optional<double> angleToDegrees(const Token& t) {
  if (identEquals(t.unit, "deg")) return t.number;
  if (identEquals(t.unit, "grad")) return t.number * 0.9;
  if (identEquals(t.unit, "rad")) return t.number * 180 / 3.14159265358979323846;
  if (identEquals(t.unit, "turn")) return t.number * 360;
  return std::nullopt;
}

ExprPtr parseSum(TokenRange& r, const ExprEnv& env, int depth);

ExprPtr parseMathFunction(const Token& fn, TokenRange inner, const ExprEnv& env, int depth) {
  using Fn = ColorExpr::Fn;
  std::string name = asciiLower(fn.value);
  if (depth > kMaxDepth) return nullptr;
  struct Entry { const char* name; Fn fn; };
  static const Entry kFns[] = {{"min", Fn::Min},     {"max", Fn::Max},     {"clamp", Fn::Clamp}, {"abs", Fn::Abs},
                               {"sign", Fn::Sign},   {"round", Fn::Round}, {"mod", Fn::Mod},     {"rem", Fn::Rem},
                               {"sqrt", Fn::Sqrt},   {"pow", Fn::Pow},     {"hypot", Fn::Hypot}, {"sin", Fn::Sin},
                               {"cos", Fn::Cos},     {"tan", Fn::Tan},     {"asin", Fn::Asin},   {"acos", Fn::Acos},
                               {"atan", Fn::Atan},   {"atan2", Fn::Atan2}, {"exp", Fn::Exp},     {"log", Fn::Log}};
  inner.consumeWhitespace();
  if (name == "calc") {
    ExprPtr e = parseSum(inner, env, depth + 1);
    inner.consumeWhitespace();
    return e && inner.atEnd() ? e : nullptr;
  }
  const Entry* entry = nullptr;
  for (const Entry& e : kFns)
    if (name == e.name) entry = &e;
  if (!entry) return nullptr;
  ColorExpr::Rounding rounding = ColorExpr::Rounding::Nearest;
  if (entry->fn == Fn::Round && inner.peek().is(TokenType::Ident)) {   // round(<strategy>, A, B)
    const Token& s = inner.peek();
    bool strategy = true;
    if (identEquals(s.value, "nearest")) rounding = ColorExpr::Rounding::Nearest;
    else if (identEquals(s.value, "up")) rounding = ColorExpr::Rounding::Up;
    else if (identEquals(s.value, "down")) rounding = ColorExpr::Rounding::Down;
    else if (identEquals(s.value, "to-zero")) rounding = ColorExpr::Rounding::ToZero;
    else strategy = false;   // a channel keyword or constant starts the first operand
    if (strategy) {
      inner.consume();
      inner.consumeWhitespace();
      if (!inner.peek().is(TokenType::Comma)) return nullptr;
      inner.consume();
    }
  }
  std::vector<ExprPtr> args;
  while (true) {
    inner.consumeWhitespace();
    ExprPtr a = parseSum(inner, env, depth + 1);
    if (!a) return nullptr;
    args.push_back(std::move(a));
    inner.consumeWhitespace();
    if (inner.peek().is(TokenType::Comma)) {
      inner.consume();
      if (args.size() > 8) return nullptr;
      continue;
    }
    break;
  }
  if (!inner.atEnd()) return nullptr;
  if (!charge(env)) return nullptr;
  return ColorExpr::call(entry->fn, std::move(args), rounding);
}

ExprPtr parseValue(TokenRange& r, const ExprEnv& env, int depth) {
  r.consumeWhitespace();
  if (depth > kMaxDepth || !charge(env)) return nullptr;
  const Token& t = r.peek();
  switch (t.type) {
    case TokenType::Number: r.consume(); return ColorExpr::number(t.number);
    case TokenType::Percentage: r.consume(); return ColorExpr::percent(t.number);
    case TokenType::Dimension: {
      auto deg = angleToDegrees(t);
      if (!deg) return nullptr;
      r.consume();
      return ColorExpr::angle(*deg);
    }
    case TokenType::Ident: {
      std::string name = asciiLower(t.value);
      ExprPtr e;
      if (name == "e") e = ColorExpr::number(2.718281828459045);
      else if (name == "pi") e = ColorExpr::number(3.141592653589793);
      else if (name == "infinity") e = ColorExpr::number(INFINITY);
      else if (name == "-infinity") e = ColorExpr::number(-INFINITY);
      else if (name == "nan") e = ColorExpr::number(NAN);
      else if (env.info) {
        for (int i = 0; i < 4 && !e; ++i)
          if (name == env.info->names[i]) e = ColorExpr::channel(i);
      }
      if (!e) return nullptr;
      r.consume();
      return e;
    }
    case TokenType::LeftParen: {
      TokenRange inner = r.consumeBlock();
      ExprPtr e = parseSum(inner, env, depth + 1);
      inner.consumeWhitespace();
      return e && inner.atEnd() ? e : nullptr;
    }
    case TokenType::Function: {
      const Token& fn = t;
      TokenRange inner = r.consumeBlock();
      return parseMathFunction(fn, inner, env, depth + 1);
    }
    default: return nullptr;
  }
}

ExprPtr parseProduct(TokenRange& r, const ExprEnv& env, int depth) {
  ExprPtr left = parseValue(r, env, depth);
  while (left) {
    TokenRange probe = r;
    probe.consumeWhitespace();
    const Token& op = probe.peek();
    if (!op.isDelim('*') && !op.isDelim('/')) break;
    probe.consume();
    ExprPtr right = parseValue(probe, env, depth);
    if (!right) return nullptr;
    if (!charge(env)) return nullptr;
    left = ColorExpr::binary(op.isDelim('*') ? ColorExpr::Kind::Mul : ColorExpr::Kind::Div, left, right);
    r = probe;
  }
  return left;
}

// <calc-sum>: `+` and `-` need whitespace on both sides (CSS Values 4 §10.1).
ExprPtr parseSum(TokenRange& r, const ExprEnv& env, int depth) {
  ExprPtr left = parseProduct(r, env, depth);
  while (left) {
    TokenRange probe = r;
    bool before = probe.peek().is(TokenType::Whitespace);
    probe.consumeWhitespace();
    const Token& op = probe.peek();
    if (!before || (!op.isDelim('+') && !op.isDelim('-'))) break;
    probe.consume();
    if (!probe.peek().is(TokenType::Whitespace)) return nullptr;
    ExprPtr right = parseProduct(probe, env, depth);
    if (!right) return nullptr;
    if (!charge(env)) return nullptr;
    left = ColorExpr::binary(op.isDelim('+') ? ColorExpr::Kind::Add : ColorExpr::Kind::Sub, left, right);
    r = probe;
  }
  return left;
}

// One color component: `none`, a channel keyword, a number / percentage / angle, or a math function.
ExprPtr parseComponent(TokenRange& r, const ExprEnv& env, int depth) {
  r.consumeWhitespace();
  const Token& t = r.peek();
  if (t.is(TokenType::Ident) && identEquals(t.value, "none")) {
    r.consume();
    return ColorExpr::none();
  }
  if (t.is(TokenType::Ident) && !env.info) return nullptr;   // channel keywords only in relative colors
  if (t.is(TokenType::Ident)) {
    std::string name = asciiLower(t.value);
    for (int i = 0; i < 4; ++i)
      if (name == env.info->names[i]) {
        r.consume();
        return ColorExpr::channel(i);
      }
    return nullptr;   // bare e / pi / infinity are not component values; they belong inside calc()
  }
  if (t.is(TokenType::Function)) {
    const Token& fn = t;
    TokenRange inner = r.consumeBlock();
    return parseMathFunction(fn, inner, env, depth + 1);
  }
  if (t.is(TokenType::Number) || t.is(TokenType::Percentage) || t.is(TokenType::Dimension)) return parseValue(r, env, depth);
  return nullptr;
}

bool slotAccepts(Type t, bool hue) { return hue ? (t == Type::Number || t == Type::Angle) : (t == Type::Number || t == Type::Percent); }

// ---- Function bodies ---------------------------------------------------------------------------------------------

struct Parser {
  const ParserContext& ctx;
  bool quirky;
  CSSColor::SerializeMode mode;

  std::optional<CSSColor> parseOne(TokenRange& r, int depth);
  std::optional<CSSColor> parseFunction(const Token& fn, TokenRange body, int depth);
  std::optional<CSSColor> parseComponentFunction(const std::string& name, TokenRange body, int depth);
  std::optional<CSSColor> parseLegacyFunction(CssColorSpace space, TokenRange body);
  std::optional<CSSColor> parseColorMix(TokenRange body, int depth);
  std::optional<CSSColor> parseLightDark(TokenRange body, int depth);
  std::optional<CSSColor> parseContrast(TokenRange body, int depth);
};

bool parseList(TokenRange r, const ExprEnv& env, std::array<ExprPtr, 3>& c, ExprPtr& alpha, int depth) {
  for (int i = 0; i < 3; ++i) {
    c[i] = parseComponent(r, env, depth);
    if (!c[i]) return false;
  }
  r.consumeWhitespace();
  if (!r.atEnd()) {
    if (!r.peek().isDelim('/')) return false;
    r.consume();
    alpha = parseComponent(r, env, depth);
    if (!alpha) return false;
    r.consumeWhitespace();
  }
  return r.atEnd();
}

// Builds the absolute color from evaluated components (CSS Color 4 §7-§10). hsl() and hwb() convert to sRGB here;
// legacy-named sRGB functions clamp to the gamut and treat `none` as 0.
std::optional<CSSColor> buildAbsolute(CssColorSpace space, bool colorFn, const std::array<Value, 3>& v, const Value* alpha,
                                      bool chromeClamp) {
  const ColorFunctionInfo& info = colorFunctionInfo(space, colorFn);
  CSSColor c;
  c.space = space;
  uint8_t none = 0;
  std::array<double, 3> comp{};
  for (int i = 0; i < 3; ++i) {
    if (v[i].none) {
      none |= static_cast<uint8_t>(1 << i);
      continue;
    }
    comp[i] = colorSlotComponent(v[i], i, info);
  }
  double a = 1;
  if (alpha) {
    if (alpha->none) none |= 8;
    else a = clamp01(alpha->type == Type::Percent ? alpha->v / 100 : alpha->v);
  }
  bool legacy = !colorFn && (space == CssColorSpace::Srgb || space == CssColorSpace::Hsl || space == CssColorSpace::Hwb);
  if (legacy) {
    if (space == CssColorSpace::Hsl) {
      gfx::Vec3 rgb = gfx::convert(gfx::Vec3{comp[0], clamp01(comp[1]), clamp01(comp[2])}, CssColorSpace::Hsl, CssColorSpace::Srgb);
      comp = {rgb[0], rgb[1], rgb[2]};
    } else if (space == CssColorSpace::Hwb) {
      gfx::Vec3 rgb = gfx::convert(gfx::Vec3{comp[0], clamp01(comp[1]), clamp01(comp[2])}, CssColorSpace::Hwb, CssColorSpace::Srgb);
      comp = {rgb[0], rgb[1], rgb[2]};
    }
    for (double& x : comp) x = clamp01(x);
    c.space = CssColorSpace::Srgb;
    c.legacySyntax = true;
    c.components = comp;
    c.alpha = (none & 8) ? 0 : a;
    return c;   // none components are 0 in legacy colors
  }
  if (chromeClamp && !colorFn) {   // Chrome clamps these when parsing (CSS Color 4 §9.2-§9.4: lightness range, chroma >= 0)
    if (space == CssColorSpace::Lab || space == CssColorSpace::Lch) comp[0] = std::clamp(comp[0], 0.0, 100.0);
    if (space == CssColorSpace::Oklab || space == CssColorSpace::Oklch) comp[0] = std::clamp(comp[0], 0.0, 1.0);
    if (space == CssColorSpace::Lch || space == CssColorSpace::Oklch) comp[1] = std::max(comp[1], 0.0);
  }
  c.legacySyntax = false;
  c.components = comp;
  c.alpha = (none & 8) ? 0 : a;
  c.noneMask = none;
  return c;
}

std::optional<CSSColor> Parser::parseLegacyFunction(CssColorSpace space, TokenRange r) {
  // rgb(r, g, b[, a]) / hsl(h, s%, l%[, a]): commas, no `none`, no calc-free mixing (CSS Color 4 §7.1, §8.1).
  ExprEnv env;
  std::array<Value, 3> vals;
  for (int i = 0; i < 3; ++i) {
    ExprPtr e = parseComponent(r, env, 0);
    if (!e) return std::nullopt;
    vals[i] = e->evaluate(nullptr);
    if (!vals[i].valid || vals[i].none) return std::nullopt;
    r.consumeWhitespace();
    if (i < 2) {
      if (!r.peek().is(TokenType::Comma)) return std::nullopt;
      r.consume();
    }
  }
  Value alphaValue;
  bool hasAlpha = false;
  if (r.peek().is(TokenType::Comma)) {
    r.consume();
    ExprPtr e = parseComponent(r, env, 0);
    if (!e) return std::nullopt;
    alphaValue = e->evaluate(nullptr);
    if (!alphaValue.valid || alphaValue.none || !slotAccepts(alphaValue.type, false)) return std::nullopt;
    hasAlpha = true;
    r.consumeWhitespace();
  }
  if (!r.atEnd()) return std::nullopt;
  if (space == CssColorSpace::Srgb) {   // all numbers or all percentages
    for (const Value& v : vals)
      if (v.type != vals[0].type || !slotAccepts(v.type, false)) return std::nullopt;
  } else {                              // hsl: hue number|angle, saturation and lightness percentages
    if (!slotAccepts(vals[0].type, true) || vals[1].type != Type::Percent || vals[2].type != Type::Percent) return std::nullopt;
  }
  return buildAbsolute(space, false, vals, hasAlpha ? &alphaValue : nullptr, false);
}

std::optional<CSSColor> Parser::parseComponentFunction(const std::string& name, TokenRange body, int depth) {
  CssColorSpace space = CssColorSpace::Srgb;
  bool colorFn = false;
  if (name == "rgb" || name == "rgba") space = CssColorSpace::Srgb;
  else if (name == "hsl" || name == "hsla") space = CssColorSpace::Hsl;
  else if (name == "hwb") space = CssColorSpace::Hwb;
  else if (name == "lab") space = CssColorSpace::Lab;
  else if (name == "lch") space = CssColorSpace::Lch;
  else if (name == "oklab") space = CssColorSpace::Oklab;
  else if (name == "oklch") space = CssColorSpace::Oklch;
  else if (name == "color") colorFn = true;
  else return std::nullopt;
  bool legacyCapable = name == "rgb" || name == "rgba" || name == "hsl" || name == "hsla";

  body.consumeWhitespace();
  // Relative color syntax: `from <color>` (CSS Color 5 §4.1).
  bool relative = false;
  std::optional<CSSColor> origin;
  if (body.peek().is(TokenType::Ident) && identEquals(body.peek().value, "from")) {
    TokenRange probe = body;
    probe.consume();
    if (probe.peek().is(TokenType::Whitespace)) {
      relative = true;
      body = probe;
      origin = parseOne(body, depth + 1);
      if (!origin) return std::nullopt;
      if (!body.peek().is(TokenType::Whitespace)) return std::nullopt;
      body.consumeWhitespace();
    }
  }
  if (colorFn) {
    const Token& s = body.peek();
    if (!s.is(TokenType::Ident)) return std::nullopt;
    auto sp = gfx::predefinedColorSpaceFromName(asciiLower(s.value));
    if (!sp) return std::nullopt;   // color(--custom ...) and unknown spaces are invalid in Chrome
    space = *sp;
    body.consume();
  }
  if (!relative && legacyCapable) {
    // Commas select the legacy grammar; a body with none is modern.
    TokenRange scan = body;
    bool comma = false;
    while (!scan.atEnd()) {
      if (scan.peek().is(TokenType::Comma)) { comma = true; break; }
      scan.consumeComponentValue();
    }
    if (comma) return parseLegacyFunction(space, body);
  }
  if (name == "hwb" || name == "lab" || name == "lch" || name == "oklab" || name == "oklch" || colorFn || legacyCapable) {
    const ColorFunctionInfo& info = colorFunctionInfo(space, colorFn);
    ExprEnv env;
    if (relative) env.info = &info;
    std::array<ExprPtr, 3> c;
    ExprPtr alpha;
    if (!parseList(body, env, c, alpha, 0)) return std::nullopt;
    std::array<Value, 3> vals;
    Value alphaValue;
    const double dummy[4] = {0, 0, 0, 1};
    for (int i = 0; i < 3; ++i) {
      vals[i] = c[i]->evaluate(relative ? dummy : nullptr);
      if (!vals[i].valid || (!vals[i].none && !slotAccepts(vals[i].type, i == info.hueIndex))) return std::nullopt;
    }
    if (alpha) {
      alphaValue = alpha->evaluate(relative ? dummy : nullptr);
      if (!alphaValue.valid || (!alphaValue.none && !slotAccepts(alphaValue.type, false))) return std::nullopt;
    }
    if (!relative) return buildAbsolute(space, colorFn, vals, alpha ? &alphaValue : nullptr, mode == CSSColor::SerializeMode::Chrome);
    CSSColor out;
    out.form = CSSColor::Form::Relative;
    out.space = space;
    out.legacySyntax = false;
    out.relativeColorFunction = colorFn;
    out.operands.push_back(CSSColorValue::create(std::move(*origin)));
    for (int i = 0; i < 3; ++i) out.channels[i] = c[i];
    out.channels[3] = alpha;
    return out;
  }
  return std::nullopt;
}

std::optional<CSSColor> Parser::parseLightDark(TokenRange body, int depth) {
  body.consumeWhitespace();
  auto a = parseOne(body, depth + 1);
  body.consumeWhitespace();
  if (!a || !body.peek().is(TokenType::Comma)) return std::nullopt;
  body.consume();
  auto b = parseOne(body, depth + 1);
  body.consumeWhitespace();
  if (!b || !body.atEnd()) return std::nullopt;
  CSSColor c;
  c.form = CSSColor::Form::LightDark;
  c.legacySyntax = false;
  c.operands = {CSSColorValue::create(std::move(*a)), CSSColorValue::create(std::move(*b))};
  return c;
}

std::optional<CSSColor> Parser::parseContrast(TokenRange body, int depth) {
  body.consumeWhitespace();
  auto a = parseOne(body, depth + 1);
  body.consumeWhitespace();
  if (!a || !body.atEnd()) return std::nullopt;
  CSSColor c;
  c.form = CSSColor::Form::Contrast;
  c.legacySyntax = false;
  c.operands = {CSSColorValue::create(std::move(*a))};
  return c;
}

// color-mix( [in <space> [<hue> hue]?,]? <color> <pct>?, <color> <pct>? ) with the percentage on either side of a color.
std::optional<CSSColor> Parser::parseColorMix(TokenRange body, int depth) {
  CSSColor c;
  c.form = CSSColor::Form::Mix;
  c.legacySyntax = false;
  c.space = CssColorSpace::Oklab;
  body.consumeWhitespace();
  if (body.peek().is(TokenType::Ident) && identEquals(body.peek().value, "in")) {
    body.consume();
    body.consumeWhitespace();
    if (!body.peek().is(TokenType::Ident)) return std::nullopt;
    auto sp = gfx::interpolationSpaceFromName(asciiLower(body.peek().value));
    if (!sp) return std::nullopt;
    c.space = *sp;
    body.consume();
    body.consumeWhitespace();
    if (body.peek().is(TokenType::Ident)) {
      std::string h = asciiLower(body.peek().value);
      if (!gfx::isPolar(c.space)) return std::nullopt;
      if (h == "shorter") c.hueMethod = gfx::HueMethod::Shorter;
      else if (h == "longer") c.hueMethod = gfx::HueMethod::Longer;
      else if (h == "increasing") c.hueMethod = gfx::HueMethod::Increasing;
      else if (h == "decreasing") c.hueMethod = gfx::HueMethod::Decreasing;
      else return std::nullopt;
      body.consume();
      body.consumeWhitespace();
      if (!body.peek().is(TokenType::Ident) || !identEquals(body.peek().value, "hue")) return std::nullopt;
      body.consume();
      body.consumeWhitespace();
    }
    if (!body.peek().is(TokenType::Comma)) return std::nullopt;
    body.consume();
  }
  double pct[2] = {-1, -1};
  for (int i = 0; i < 2; ++i) {
    body.consumeWhitespace();
    auto readPercent = [&]() {
      TokenRange probe = body;
      ExprPtr e = parseComponent(probe, ExprEnv{}, 0);
      if (!e) return false;
      Value v = e->evaluate(nullptr);
      if (!v.valid || v.none || v.type != Type::Percent || !(v.v >= 0 && v.v <= 100)) return false;
      pct[i] = v.v;
      body = probe;
      return true;
    };
    bool leading = body.peek().is(TokenType::Percentage) || body.peek().is(TokenType::Function);
    bool percentFirst = false;
    if (leading) {
      // A percentage first (or calc() giving one), then the color. A function token may instead start the color.
      TokenRange save = body;
      if (readPercent()) {
        percentFirst = true;
      } else {
        body = save;
        pct[i] = -1;
      }
    }
    body.consumeWhitespace();
    std::optional<CSSColor> color = parseOne(body, depth + 1);
    if (!color) return std::nullopt;
    body.consumeWhitespace();
    if (!percentFirst && !body.atEnd() && !body.peek().is(TokenType::Comma)) {
      if (!readPercent()) return std::nullopt;
    }
    c.operands.push_back(CSSColorValue::create(std::move(*color)));
    body.consumeWhitespace();
    if (i == 0) {
      if (!body.peek().is(TokenType::Comma)) return std::nullopt;
      body.consume();
    }
  }
  body.consumeWhitespace();
  if (!body.atEnd()) return std::nullopt;
  // CSS Color 5 §3.1: when only one percentage is given the other is its complement.
  if (pct[0] >= 0 && pct[1] < 0) pct[1] = 100 - pct[0];
  if (pct[1] >= 0 && pct[0] < 0) pct[0] = 100 - pct[1];
  c.mixPercent = {pct[0], pct[1]};
  return c;
}

std::optional<CSSColor> Parser::parseFunction(const Token& fn, TokenRange body, int depth) {
  if (depth > kMaxDepth) return std::nullopt;
  std::string name = asciiLower(fn.value);
  if (name == "color-mix") return parseColorMix(body, depth);
  if (name == "light-dark") return parseLightDark(body, depth);
  if (name == "contrast-color") return parseContrast(body, depth);
  return parseComponentFunction(name, body, depth);
}

std::optional<CSSColor> Parser::parseOne(TokenRange& r, int depth) {
  if (depth > kMaxDepth) return std::nullopt;
  r.consumeWhitespace();
  const Token& t = r.peek();
  std::optional<CSSColor> color;
  if (t.type == TokenType::Hash) {
    if (auto c = parseHex(t.value)) color = hexColor(*c);
    if (color) r.consume();
  } else if (t.type == TokenType::Ident) {
    std::string name = asciiLower(t.value);
    if (name == "transparent") {
      color = CSSColor::fromSrgb(gfx::Color::transparent());
      color->namedColor = CSSColor::kTransparentKeyword;
    } else if (name == "currentcolor") {
      color = CSSColor::currentColor();
    } else if (auto idx = gfx::namedColorIndex(name)) {
      color = hexColor(*gfx::namedColor(name));
      color->namedColor = static_cast<uint8_t>(*idx + 1);
    } else if (gfx::systemColor(name)) {
      CSSColor sys;
      sys.form = CSSColor::Form::System;
      sys.systemKeyword = keywordFromName(std::string_view(name));
      if (sys.systemKeyword != Keyword::Invalid) color = sys;
    } else if (quirky) {
      if (auto c = parseHex(t.value)) color = hexColor(*c);
    }
    if (color) r.consume();
  } else if (quirky && (t.type == TokenType::Number || t.type == TokenType::Dimension) && t.numericKind == NumericKind::Integer &&
             !t.hasSign) {
    // Quirks mode: "ff0000"-like tokens that tokenized as numbers ("123456", "1e3a00"): the digits as written,
    // zero-padded to 3 or 6.
    std::u16string digits = std::u16string(String::number(static_cast<int64_t>(t.number)).view());
    digits += t.unit;
    if (digits.size() < 6 && digits.size() != 3) digits.insert(0, 6 - digits.size(), u'0');
    if (auto c = parseHex(digits)) color = hexColor(*c);
    if (color) r.consume();
  } else if (t.type == TokenType::Function) {
    const Token& fn = t;
    TokenRange body = r.consumeBlock();
    color = parseFunction(fn, body, depth);
  }
  if (color) color->cssTextMode = mode;
  return color;
}

RefPtr<const CSSColorValue> parseColorAs(TokenRange& range, const ParserContext& ctx, bool quirkyHashless, CSSColor::SerializeMode mode) {
  TokenRange r = range;
  Parser p{ctx, quirkyHashless, mode};
  std::optional<CSSColor> color = p.parseOne(r, 0);
  if (!color) return nullptr;
  range = r;
  return CSSColorValue::create(std::move(*color));
}

}  // namespace

RefPtr<const CSSColorValue> parseColor(TokenRange& range, const ParserContext& ctx, bool quirkyHashless) {
  return parseColorAs(range, ctx, quirkyHashless, CSSColor::SerializeMode::Chrome);
}

RefPtr<const CSSColorValue> parseColor(TokenRange& range, const ParserContext& ctx) {
  return parseColorAs(range, ctx, false, CSSColor::SerializeMode::Spec);
}

RefPtr<const CSSColorValue> parseColorText(StringView text, const ParserContext& ctx, bool quirkyHashless) {
  auto tokens = TokenizedText::tokenize(text, TokenizerOptions{});
  TokenRange r = tokens->range();
  auto color = parseColor(r, ctx, quirkyHashless);
  r.consumeWhitespace();
  return color && r.atEnd() ? color : nullptr;
}

}  // namespace web::css
