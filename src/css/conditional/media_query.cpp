// Media Queries 4/5: <media-query-list> parsing (§3), serialization (CSSOM
// §4.2) and evaluation (§4-§12). Unknown features and <general-enclosed>
// evaluate to false; a malformed query becomes "not all" (§3.2).
#include "css/conditional/media_query.h"

#include <cmath>
#include <string>

#include "base/string_utils.h"

#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"

namespace web::css {

using Node = MediaQuerySet::Node;
using Op = Node::Op;

namespace {

bool isIdent(const Token& t, std::string_view lower) { return t.type == TokenType::Ident && identEquals(t.value, lower); }

// <mf-value> = <number> | <dimension> | <ident> | <ratio>, and Media Queries 4 §2.5 math functions in place of a
// <number> or <dimension> (Chrome simplifies them: `calc(100px + 100px)` serializes as `calc(200px)`).
bool parseValue(TokenRange r, MediaValue& v) {
  r = r.trimmed();
  if (r.peek().type == TokenType::Function && isMathFunctionName(r.peek().value)) {
    CalcParseOptions options{(1u << static_cast<unsigned>(UnitCategory::Length)) | (1u << static_cast<unsigned>(UnitCategory::Number)) |
                                 (1u << static_cast<unsigned>(UnitCategory::Resolution)),
                             ValueRange(), false};
    RefPtr<const CSSCalcValue> calc = parseMathFunction(r, options, ParserContext());
    r.consumeWhitespace();
    if (!calc || !r.atEnd()) return false;
    v.text = calc->cssText();
    v.unit = calc->type().matches(UnitCategory::Length, false) ? Unit::Px
             : calc->type().matches(UnitCategory::Resolution, false) ? Unit::Dppx : Unit::Number;
    v.calc = std::move(calc);
    return true;
  }
  const Token& t = r.consumeIncludingWhitespace();
  StringBuilder b;
  if (t.type == TokenType::Ident) {
    if (!r.atEnd()) return false;
    v.text = String(t.value).toLowerASCII();
    return true;
  }
  if (t.type == TokenType::Number && r.peek().isDelim('/')) {   // <ratio>
    r.consumeIncludingWhitespace();
    const Token& d = r.consumeIncludingWhitespace();
    if (d.type != TokenType::Number || !r.atEnd() || t.number < 0 || d.number < 0) return false;
    bool degenerate = t.number == 0 && d.number == 0;   // Blink: 0 / 0 is stored (and serialized) as 1 / 0
    double num = degenerate ? 1 : t.number;
    v.number = d.number == 0 ? INFINITY : num / d.number;
    b.append(serializeNumber(num));
    b.append(" / ");
    b.append(serializeNumber(d.number));
  } else if (t.type == TokenType::Number || t.type == TokenType::Dimension) {
    if (!r.atEnd()) return false;
    v.number = t.number;
    b.append(serializeNumber(t.number));
    if (t.type == TokenType::Dimension) {
      auto u = unitFromName(t.unit);
      if (!u || *u == Unit::QuirkyEm) return false;
      v.unit = *u;
      b.appendLatin1(unitName(*u));
    }
  } else {
    return false;
  }
  v.text = b.releaseString();
  return true;
}

// '<' | '<=' | '>' | '>=' | '=' at the cursor.
std::optional<Op> parseComparison(TokenRange& r) {
  const Token& t = r.peek();
  if (t.type != TokenType::Delim) return std::nullopt;
  const Token& n = r.peek(1);
  bool eq = n.isDelim('=') && n.offset == t.offset + 1;
  Op op;
  if (t.delim == '<') op = eq ? Op::Le : Op::Lt;
  else if (t.delim == '>') op = eq ? Op::Ge : Op::Gt;
  else if (t.delim == '=') return r.consumeIncludingWhitespace(), Op::Eq;
  else return std::nullopt;
  r.consume();
  if (eq) r.consume();
  r.consumeWhitespace();
  return op;
}

TokenRange untilComparison(TokenRange& r) {
  const Token* start = r.begin();
  while (!r.atEnd() && !(r.peek().isDelim('<') || r.peek().isDelim('>') || r.peek().isDelim('='))) r.consumeComponentValue();
  return TokenRange(r.base(), start, r.begin());
}

bool isRatioFeature(const AtomicString& name) {
  String f = name.string();
  if (f.startsWith(u"min-") || f.startsWith(u"max-")) f = f.substring(4);
  return f == "aspect-ratio" || f == "device-aspect-ratio";
}

// A plain number given to a ratio feature is a ratio with denominator 1 (Blink serializes `1.5` as `1.5 / 1`).
void normalizeRatio(Node& n) {
  if (!isRatioFeature(n.feature)) return;
  auto fix = [](String& text, Unit u, const RefPtr<const CSSCalcValue>& calc) {
    if (calc || u != Unit::Number || text.isEmpty() || isASCIIAlpha(text[0]) || text.contains(u'/')) return;
    text = text + " / 1";
  };
  fix(n.value, n.unit, n.calc);
  if (n.op2 != Op::Boolean) fix(n.value2, n.unit2, n.calc2);
}

bool parseFeatureValue(TokenRange r, String& text, double& number, Unit& unit, RefPtr<const CSSCalcValue>& calc) {
  MediaValue v;
  if (!parseValue(r, v)) return false;
  text = std::move(v.text);
  number = v.number;
  unit = v.unit;
  calc = std::move(v.calc);
  return true;
}

bool parseFeatureImpl(TokenRange r, Node& n) {
  r = r.trimmed();
  n.kind = Node::Kind::Feature;
  if (r.peek().type == TokenType::Ident && (r.size() == 1 || r.peek(1).type == TokenType::Colon ||
                                            (r.peek(1).type == TokenType::Whitespace && r.peek(2).type == TokenType::Colon))) {
    n.feature = AtomicString(String(r.consumeIncludingWhitespace().value).toLowerASCII());
    if (r.atEnd()) return true;
    r.consumeIncludingWhitespace();   // ':'
    n.op = Op::Colon;
    return parseFeatureValue(r, n.value, n.number, n.unit, n.calc);
  }
  // <mf-range>: name op value | value op name | value op name op value.
  TokenRange first = untilComparison(r).trimmed();
  auto op1 = parseComparison(r);
  if (!op1) return false;
  TokenRange second = untilComparison(r).trimmed();
  auto op2 = parseComparison(r);
  if (first.size() == 1 && first.peek().type == TokenType::Ident && !op2) {
    n.feature = AtomicString(String(first.peek().value).toLowerASCII());
    n.op = *op1;
    return parseFeatureValue(second, n.value, n.number, n.unit, n.calc);
  }
  if (second.size() != 1 || second.peek().type != TokenType::Ident) return false;
  n.feature = AtomicString(String(second.peek().value).toLowerASCII());
  n.valueFirst = true;
  n.op = *op1;
  if (!parseFeatureValue(first, n.value, n.number, n.unit, n.calc)) return false;
  if (!op2) return true;
  // Both comparisons must point the same way (§3.2 <mf-range>).
  bool lt1 = *op1 == Op::Lt || *op1 == Op::Le, lt2 = *op2 == Op::Lt || *op2 == Op::Le;
  if (*op1 == Op::Eq || *op2 == Op::Eq || lt1 != lt2) return false;
  n.op2 = *op2;
  return parseFeatureValue(r, n.value2, n.number2, n.unit2, n.calc2);
}

// <media-feature> = ( <mf-plain> | <mf-boolean> | <mf-range> ), given the inside of the parentheses.
bool parseFeature(TokenRange r, Node& n) {
  if (!parseFeatureImpl(r, n)) return false;
  normalizeRatio(n);
  return true;
}

// --- known media features (Media Queries 5 §4-§14, Blink) ---------------------------------------------------------

enum class FeatureType : uint8_t { Unknown, Length, Number, Ratio, Resolution, Discrete };
struct FeatureInfo { FeatureType type = FeatureType::Unknown; bool minMax = false, range = false; };

FeatureInfo featureInfo(std::string_view base) {
  struct Row { const char* name; FeatureType type; bool minMax, range; };
  static const Row kRows[] = {
      {"width", FeatureType::Length, true, true}, {"height", FeatureType::Length, true, true},
      {"device-width", FeatureType::Length, true, true}, {"device-height", FeatureType::Length, true, true},
      {"aspect-ratio", FeatureType::Ratio, true, true}, {"device-aspect-ratio", FeatureType::Ratio, true, true},
      {"resolution", FeatureType::Resolution, true, true}, {"color", FeatureType::Number, true, true},
      {"color-index", FeatureType::Number, true, true}, {"monochrome", FeatureType::Number, true, true},
      {"-webkit-device-pixel-ratio", FeatureType::Number, true, false}, {"-webkit-transform-3d", FeatureType::Number, false, false},
      {"grid", FeatureType::Number, false, false},
      {"orientation", FeatureType::Discrete, false, false}, {"hover", FeatureType::Discrete, false, false},
      {"any-hover", FeatureType::Discrete, false, false}, {"pointer", FeatureType::Discrete, false, false},
      {"any-pointer", FeatureType::Discrete, false, false}, {"scan", FeatureType::Discrete, false, false},
      {"update", FeatureType::Discrete, false, false}, {"overflow-block", FeatureType::Discrete, false, false},
      {"overflow-inline", FeatureType::Discrete, false, false}, {"display-mode", FeatureType::Discrete, false, false},
      {"forced-colors", FeatureType::Discrete, false, false}, {"inverted-colors", FeatureType::Discrete, false, false},
      {"color-gamut", FeatureType::Discrete, false, false}, {"dynamic-range", FeatureType::Discrete, false, false},
      {"video-dynamic-range", FeatureType::Discrete, false, false}, {"scripting", FeatureType::Discrete, false, false},
      {"prefers-color-scheme", FeatureType::Discrete, false, false}, {"prefers-contrast", FeatureType::Discrete, false, false},
      {"prefers-reduced-motion", FeatureType::Discrete, false, false}, {"prefers-reduced-transparency", FeatureType::Discrete, false, false},
      {"prefers-reduced-data", FeatureType::Discrete, false, false}};
  for (const Row& r : kRows)
    if (base == r.name) return {r.type, r.minMax, r.range};
  return {};
}

// Splits `min-`/`max-` (and Blink's `-webkit-min-device-pixel-ratio`) off a feature name.
std::string_view baseFeatureName(const std::string& name, int& minMax) {
  minMax = 0;
  if (name.rfind("-webkit-min-device-pixel-ratio", 0) == 0) { minMax = 1; return "-webkit-device-pixel-ratio"; }
  if (name.rfind("-webkit-max-device-pixel-ratio", 0) == 0) { minMax = 2; return "-webkit-device-pixel-ratio"; }
  bool prefixed = name.rfind("min-", 0) == 0 || name.rfind("max-", 0) == 0;
  if (prefixed && name.compare(4, 8, "-webkit-") != 0) {   // `min--webkit-device-pixel-ratio` is not a feature
    minMax = name[1] == 'i' ? 1 : 2;
    return std::string_view(name).substr(4);
  }
  return name;
}

bool operandMatches(FeatureType type, const String& text, Unit unit, const RefPtr<const CSSCalcValue>& calc) {
  if (text.isEmpty()) return false;
  bool ident = !calc && (isASCIIAlpha(text[0]) || (text[0] == u'-' && text.length() > 1 && isASCIIAlpha(text[1])));
  switch (type) {
    case FeatureType::Discrete: return ident;
    case FeatureType::Length: return !ident && !text.contains(u'/') && (calc ? unit == Unit::Px : categoryOf(unit) == UnitCategory::Length || (unit == Unit::Number && text == "0"));
    case FeatureType::Number: return !ident && !text.contains(u'/') && unit == Unit::Number;
    case FeatureType::Ratio: return !ident && unit == Unit::Number;
    case FeatureType::Resolution: return !ident && (calc ? unit == Unit::Dppx : categoryOf(unit) == UnitCategory::Resolution);
    case FeatureType::Unknown: break;
  }
  return false;
}

// A parsed `(feature ...)` is a <media-feature> only when Blink knows the feature and the operands fit it; anything
// else is <general-enclosed> (unknown, serialized as written).
bool fits(const Node& n, FeatureType type, bool allowMinMax, bool allowRange) {
  int minMax;
  baseFeatureName(n.feature.toUtf8(), minMax);
  if (minMax && !allowMinMax) return false;
  if (n.op == Op::Boolean) return true;
  bool rangeOp = n.op != Op::Colon;
  if (rangeOp && (!allowRange || minMax)) return false;
  if (n.op == Op::Colon && type == FeatureType::Discrete && minMax) return false;
  if (!operandMatches(type, n.value, n.unit, n.calc)) return false;
  return n.op2 == Op::Boolean || operandMatches(type, n.value2, n.unit2, n.calc2);
}

bool knownMediaFeature(const Node& n) {
  int minMax;
  FeatureInfo info = featureInfo(baseFeatureName(n.feature.toUtf8(), minMax));
  return info.type != FeatureType::Unknown && fits(n, info.type, info.minMax, info.range);
}

// The input text spanning `r`, as written (comments and whitespace kept).
String rawText(TokenRange r) {
  if (r.atEnd()) return String();
  RefPtr<const TokenizedText> text = TokenizedText::owning(r);
  return text ? String(text->sourceText(*r.begin(), *(r.end() - 1))) : r.serialize();
}

// ARCHITECTURE.md §2.4: <media-in-parens> nests at most this deep (the CSS block-nesting cap); a deeper one is
// kept as <general-enclosed> (false, serialized as written) instead of recursing. Deliberate deviation: Chrome 155
// has no limit (tests/probes/w0-css/deep_nesting.chrome.json). Container queries share this parser.
constexpr int kMaxConditionNesting = 256;

bool parseCondition(TokenRange r, Node& out, bool allowOr, int depth, const ConditionLeaves& leaves);

// <media-in-parens> = ( <media-condition> ) | <media-feature> | <general-enclosed>.
bool parseInParens(TokenRange& r, Node& n, int depth, const ConditionLeaves& leaves) {
  const Token& t = r.peek();
  if (t.type == TokenType::Function) {   // a container-query function, else <general-enclosed>
    TokenRange whole = r.consumeComponentValue();
    if (leaves.function && leaves.function(whole, n)) return true;
    n = Node();
    n.kind = Node::Kind::Unknown;
    n.text = rawText(whole);
    return true;
  }
  if (t.type != TokenType::LeftParen) return false;
  TokenRange whole = r;
  TokenRange inside = r.consumeBlock();
  TokenRange probe = inside.trimmed();
  if (depth >= kMaxConditionNesting) {
    // Too deep: <general-enclosed> (below).
  } else if (probe.peek().type == TokenType::LeftParen || probe.peek().type == TokenType::Function ||
             isIdent(probe.peek(), "not")) {
    if (parseCondition(inside, n, true, depth + 1, leaves)) {
      n.parens = n.kind != Node::Kind::Feature && n.kind != Node::Kind::Unknown && n.kind != Node::Kind::Function;
      return true;
    }
  } else if (leaves.feature) {
    if (leaves.feature(inside, n)) return true;
  } else if (parseFeature(inside, n) && knownMediaFeature(n)) {
    return true;
  }
  n = Node();
  n.kind = Node::Kind::Unknown;
  n.text = rawText(whole.until(r.begin()));   // as written: an unterminated block has no closing parenthesis
  return true;
}

// <media-condition> (allowOr) or <media-condition-without-or>.
bool parseCondition(TokenRange r, Node& out, bool allowOr, int depth, const ConditionLeaves& leaves) {
  r = r.trimmed();
  if (isIdent(r.peek(), "not")) {
    r.consumeIncludingWhitespace();
    out = Node();
    out.kind = Node::Kind::Not;
    out.children.emplace_back();
    if (!parseInParens(r, out.children[0], depth, leaves)) return false;
    r.consumeWhitespace();
    return r.atEnd();
  }
  Node first;
  if (!parseInParens(r, first, depth, leaves)) return false;
  r.consumeWhitespace();
  if (r.atEnd()) {
    out = std::move(first);
    return true;
  }
  out = Node();
  bool isOr = isIdent(r.peek(), "or");
  if (isOr && !allowOr) return false;
  out.kind = isOr ? Node::Kind::Or : Node::Kind::And;
  out.children.push_back(std::move(first));
  while (!r.atEnd()) {
    if (!isIdent(r.peek(), isOr ? "or" : "and")) return false;
    r.consumeIncludingWhitespace();
    out.children.emplace_back();
    if (!parseInParens(r, out.children.back(), depth, leaves)) return false;
    r.consumeWhitespace();
  }
  return true;
}

// [ not | only ]? <media-type> [ and <media-condition-without-or> ]? | <media-condition>.
MediaQuerySet::Query parseQuery(TokenRange r) {
  MediaQuerySet::Query q;
  r = r.trimmed();
  if (r.peek().type == TokenType::LeftParen || r.peek().type == TokenType::Function ||
      (isIdent(r.peek(), "not") && r.peek(1).type == TokenType::Whitespace &&
       (r.peek(2).type == TokenType::LeftParen || r.peek(2).type == TokenType::Function))) {
    q.hasCondition = true;
    q.invalid = !parseCondition(r, q.condition, true, 0, ConditionLeaves());
    return q;
  }
  if (isIdent(r.peek(), "not") || isIdent(r.peek(), "only")) {
    (isIdent(r.peek(), "not") ? q.negated : q.only) = true;
    r.consumeIncludingWhitespace();
  }
  const Token& type = r.consumeIncludingWhitespace();
  static const char* const kReserved[] = {"only", "not", "and", "or", "layer"};
  q.invalid = type.type != TokenType::Ident;
  for (const char* k : kReserved) q.invalid |= isIdent(type, k);
  if (q.invalid) return q;
  q.mediaType = AtomicString(String(type.value).toLowerASCII());
  if (r.atEnd()) return q;
  if (!isIdent(r.peek(), "and")) return q.invalid = true, q;
  r.consumeIncludingWhitespace();
  q.hasCondition = true;
  q.invalid = !parseCondition(r, q.condition, false, 0, ConditionLeaves());
  return q;
}

const char* opText(Op op) {
  switch (op) {
    case Op::Lt: return " < ";
    case Op::Le: return " <= ";
    case Op::Gt: return " > ";
    case Op::Ge: return " >= ";
    case Op::Eq: return " = ";
    default: return ": ";
  }
}

void serializeFeature(const Node& n, StringBuilder& b, bool parens) {
  if (parens) b.append(u'(');
  if (n.valueFirst) {
    b.append(n.value);
    b.appendLatin1(opText(n.op));
    b.append(n.feature.string());
    if (n.op2 != Op::Boolean) {
      b.appendLatin1(opText(n.op2));
      b.append(n.value2);
    }
  } else {
    b.append(n.feature.string());
    if (n.op != Op::Boolean) {
      b.appendLatin1(opText(n.op));
      b.append(n.value);
    }
  }
  if (parens) b.append(u')');
}

void serializeNode(const Node& n, StringBuilder& b) {
  switch (n.kind) {
    case Node::Kind::Unknown: b.append(n.text); return;
    case Node::Kind::Feature: serializeFeature(n, b, true); return;
    case Node::Kind::Function:   // style(--x: 1), scroll-state(stuck: top)
      b.append(n.feature.string());
      b.append(u'(');
      if (!n.children.empty()) {
        if (n.children[0].kind == Node::Kind::Feature) serializeFeature(n.children[0], b, false);
        else serializeNode(n.children[0], b);
      }
      b.append(u')');
      return;
    default: break;
  }
  if (n.parens) b.append(u'(');
  if (n.kind == Node::Kind::Not) b.append("not ");
  for (size_t i = 0; i < n.children.size(); ++i) {
    if (i) b.append(n.kind == Node::Kind::Or ? " or " : " and ");
    serializeNode(n.children[i], b);
  }
  if (n.parens) b.append(u')');
}

// --- evaluation (Media Queries 4 §4-§7, Media Queries 5 §6-§12) ---------------------------

double toPx(double v, Unit u, const MediaEnvironment& env) {
  switch (u) {
    case Unit::Em: case Unit::Lh: case Unit::Ic: return v * env.initialFontSizePx;
    case Unit::Rem: case Unit::Rlh: case Unit::Ric: return v * env.rootFontSizePx;
    case Unit::Ex: case Unit::Ch: case Unit::Cap: return v * env.initialFontSizePx / 2;
    case Unit::Rex: case Unit::Rch: case Unit::Rcap: return v * env.rootFontSizePx / 2;
    default: break;
  }
  if (u >= Unit::Vw && u <= Unit::Dvmax) {
    static const double kSel[] = {0, 1, 0, 1, 2, 3};   // w h i b min max
    int k = static_cast<int>(kSel[(static_cast<int>(u) - static_cast<int>(Unit::Vw)) % 6]);
    double w = env.viewportWidth, h = env.viewportHeight;
    double base = k == 0 ? w : k == 1 ? h : k == 2 ? std::min(w, h) : std::max(w, h);
    return v * base / 100;
  }
  return toCanonical(v, u);
}

// Media Queries 4 §2.5: relative lengths in a media query resolve against the initial values.
class EnvResolver final : public CalcResolver {
 public:
  explicit EnvResolver(const MediaEnvironment& e) : env_(e) {}
  double lengthToPx(double value, Unit unit) const override { return toPx(value, unit, env_); }
  std::optional<double> percentageBase() const override { return std::nullopt; }

 private:
  const MediaEnvironment& env_;
};

bool compare(double actual, Op op, double v, bool valueFirst) {
  if (valueFirst) {   // "v op actual"
    switch (op) {
      case Op::Lt: return v < actual;
      case Op::Le: return v <= actual;
      case Op::Gt: return v > actual;
      case Op::Ge: return v >= actual;
      default: return std::fabs(v - actual) < 1e-9;
    }
  }
  switch (op) {
    case Op::Lt: return actual < v;
    case Op::Le: return actual <= v;
    case Op::Gt: return actual > v;
    case Op::Ge: return actual >= v;
    default: return std::fabs(v - actual) < 1e-9;
  }
}

struct Ctx {
  const MediaEnvironment& env;
  MediaQueryResultFlags* flags;
};

// Range features: the current value in canonical units, or nullopt for discrete features.
std::optional<double> rangeFeature(std::string_view f, const Ctx& c, UnitCategory& cat) {
  const MediaEnvironment& e = c.env;
  cat = UnitCategory::Length;
  auto viewport = [&](double v) { if (c.flags) c.flags->viewport = true; return v; };
  auto device = [&](double v) { if (c.flags) c.flags->device = true; return v; };
  if (f == "width") return viewport(e.viewportWidth);
  if (f == "height") return viewport(e.viewportHeight);
  if (f == "device-width") return device(e.deviceWidth);
  if (f == "device-height") return device(e.deviceHeight);
  cat = UnitCategory::Number;
  if (f == "aspect-ratio") return viewport(e.viewportWidth / e.viewportHeight);
  if (f == "device-aspect-ratio") return device(e.deviceWidth / e.deviceHeight);
  if (f == "-webkit-device-pixel-ratio") return device(e.devicePixelRatio);
  if (f == "color") return device(e.colorBits);
  if (f == "monochrome") return device(e.monochromeBits);
  if (f == "color-index" || f == "grid") return device(0);
  if (f == "-webkit-transform-3d") return device(1);
  cat = UnitCategory::Resolution;
  if (f == "resolution") return device(e.devicePixelRatio);
  return std::nullopt;
}

// Discrete features: the current keyword ("" = unknown feature) and the keyword that is false in a boolean context.
std::string_view discreteFeature(std::string_view f, const Ctx& c, std::string_view& falsy) {
  const MediaEnvironment& e = c.env;
  if (c.flags) c.flags->preferences = true;
  falsy = "none";
  if (f == "orientation") return falsy = "", e.viewportHeight >= e.viewportWidth ? "portrait" : "landscape";
  if (f == "hover" || f == "any-hover") return (f == "hover" ? e.hover : e.anyHover) == MediaEnvironment::Hover::Hover ? "hover" : "none";
  if (f == "pointer" || f == "any-pointer") {
    auto p = f == "pointer" ? e.pointer : e.anyPointer;
    return p == MediaEnvironment::Pointer::Fine ? "fine" : p == MediaEnvironment::Pointer::Coarse ? "coarse" : "none";
  }
  if (f == "forced-colors") return e.forcedColors ? "active" : "none";
  if (f == "scripting") return e.scripting ? "enabled" : "none";
  if (f == "update") return e.print ? "none" : "fast";
  if (f == "overflow-block") return e.print ? "paged" : "scroll";
  if (f == "overflow-inline") return e.print ? "none" : "scroll";
  // Media Queries 5 features Chrome 155 does not ship are unknown unless the environment opts in.
  if (e.unshippedFeatures) {
    if (f == "inverted-colors") return e.invertedColors ? "inverted" : "none";
    if (f == "scan") return falsy = "", e.scan == MediaEnvironment::Scan::Progressive ? "progressive" : "interlace";
    if (f == "prefers-reduced-data") return falsy = "no-preference", e.reducedData ? "reduce" : "no-preference";
    if (f == "video-dynamic-range") return falsy = "standard", e.highDynamicRange ? "high" : "standard";
  }
  falsy = "";
  if (f == "display-mode") {
    static const char* const k[] = {"browser", "standalone", "minimal-ui", "fullscreen", "picture-in-picture"};
    return k[static_cast<int>(e.displayMode)];
  }
  if (f == "dynamic-range") return falsy = "standard", e.highDynamicRange ? "high" : "standard";
  if (f == "prefers-color-scheme") return e.colorScheme == MediaEnvironment::ColorScheme::Dark ? "dark" : "light";
  falsy = "no-preference";
  if (f == "prefers-reduced-motion") return e.reducedMotion ? "reduce" : "no-preference";
  if (f == "prefers-reduced-transparency") return e.reducedTransparency ? "reduce" : "no-preference";
  if (f == "prefers-contrast") {
    static const char* const k[] = {"no-preference", "more", "less", "custom"};
    return k[static_cast<int>(e.contrast)];
  }
  return "";
}

constexpr Tri toTri(bool b) { return b ? Tri::True : Tri::False; }

// Media Queries 4 §6.1 color-gamut: a display matches every gamut it contains (sRGB < P3 < Rec. 2020).
Tri evalColorGamut(const Node& n, const Ctx& c) {
  if (c.flags) c.flags->device = true;
  int have = static_cast<int>(c.env.gamut);
  if (n.op == Op::Boolean) return Tri::True;
  if (n.op != Op::Colon) return Tri::Unknown;
  if (n.value == "srgb") return toTri(have >= 0);
  if (n.value == "p3") return toTri(have >= 1);
  if (n.value == "rec2020") return toTri(have >= 2);
  return Tri::Unknown;
}

Tri evalFeature(const Node& n, const Ctx& c) {
  std::string name = n.feature.toUtf8();
  int minMaxKind;
  std::string_view baseName = baseFeatureName(name, minMaxKind);
  bool minMax = minMaxKind != 0;
  UnitCategory cat;
  if (auto actual = rangeFeature(baseName, c, cat)) {
    if (minMax && baseName == "-webkit-transform-3d") return Tri::False;
    return matchRangeFeature(n, *actual, cat, c.env);
  }
  if (minMax) return Tri::Unknown;
  if (name == "color-gamut") return evalColorGamut(n, c);
  if (n.op != Op::Boolean && n.op != Op::Colon) return Tri::Unknown;
  std::string_view falsy;
  std::string_view current = discreteFeature(name, c, falsy);
  if (current.empty()) return Tri::Unknown;   // unknown feature (MQ4 §3.1: neither true nor false)
  if (n.op == Op::Boolean) return toTri(current != falsy);
  return toTri(n.value == String::fromLatin1(current));
}

}  // namespace

bool parseMediaCondition(TokenRange r, Node& out, bool allowOr, const ConditionLeaves& leaves) {
  return parseCondition(r, out, allowOr, 0, leaves);
}

bool parseMediaFeature(TokenRange inside, Node& out) { return parseFeature(inside, out); }

bool mediaFeatureFits(const Node& n, MediaFeatureKind kind, bool allowMinMax, bool allowRange) {
  static const FeatureType kMap[] = {FeatureType::Length, FeatureType::Number, FeatureType::Ratio, FeatureType::Resolution, FeatureType::Discrete};
  return fits(n, kMap[static_cast<int>(kind)], allowMinMax, allowRange);
}

bool parseMediaValue(TokenRange r, MediaValue& out) { return parseValue(r, out); }

String serializeMediaCondition(const Node& n) {
  StringBuilder b;
  serializeNode(n, b);
  return b.releaseString();
}

Tri evaluateMediaCondition(const Node& n, const std::function<Tri(const Node&)>& feature) {
  switch (n.kind) {
    case Node::Kind::And: {
      Tri result = Tri::True;
      for (const Node& k : n.children) {
        Tri v = evaluateMediaCondition(k, feature);
        if (v == Tri::False) return Tri::False;
        if (v == Tri::Unknown) result = Tri::Unknown;
      }
      return result;
    }
    case Node::Kind::Or: {
      Tri result = Tri::False;
      for (const Node& k : n.children) {
        Tri v = evaluateMediaCondition(k, feature);
        if (v == Tri::True) return Tri::True;
        if (v == Tri::Unknown) result = Tri::Unknown;
      }
      return result;
    }
    case Node::Kind::Not: {
      if (n.children.empty()) return Tri::Unknown;
      Tri v = evaluateMediaCondition(n.children[0], feature);
      return v == Tri::Unknown ? Tri::Unknown : toTri(v == Tri::False);
    }
    case Node::Kind::Feature: return feature(n);
    case Node::Kind::Function: return feature(n);
    case Node::Kind::Unknown: return Tri::Unknown;
  }
  return Tri::Unknown;
}

Tri matchRangeFeature(const Node& n, double actual, UnitCategory cat, const MediaEnvironment& env) {
  int minMax;
  baseFeatureName(n.feature.toUtf8(), minMax);
  if (n.op == Op::Boolean) return minMax ? Tri::Unknown : toTri(actual != 0);
  auto operand = [&](double v, Unit u, const String& text, const RefPtr<const CSSCalcValue>& calc) -> std::optional<double> {
    if (calc) {   // a math function: its canonical value (px, dppx or a number) must have the feature's type
      EnvResolver resolver(env);
      double value = evaluateCalc(calc->root(), resolver);
      UnitCategory calcCat = u == Unit::Px ? UnitCategory::Length : u == Unit::Dppx ? UnitCategory::Resolution : UnitCategory::Number;
      if (calcCat != cat) return std::nullopt;
      return value;
    }
    if (text.isEmpty() || isASCIIAlpha(text[0])) return std::nullopt;   // idents are not range values
    if (cat == UnitCategory::Number) return u == Unit::Number ? std::optional<double>(v) : std::nullopt;
    if (categoryOf(u) != cat && !(u == Unit::Number && v == 0 && cat == UnitCategory::Length)) return std::nullopt;
    return cat == UnitCategory::Length ? toPx(v, u, env) : toCanonical(v, u);
  };
  auto v = operand(n.number, n.unit, n.value, n.calc);
  if (!v) return Tri::Unknown;
  if (n.op == Op::Colon) return toTri(compare(actual, minMax == 1 ? Op::Ge : minMax == 2 ? Op::Le : Op::Eq, *v, false));
  if (minMax) return Tri::Unknown;
  if (!compare(actual, n.op, *v, n.valueFirst)) return Tri::False;
  if (n.op2 == Op::Boolean) return Tri::True;
  auto v2 = operand(n.number2, n.unit2, n.value2, n.calc2);
  return v2 ? toTri(compare(actual, n.op2, *v2, false)) : Tri::Unknown;
}

RefPtr<const MediaQuerySet> MediaQuerySet::create(std::vector<Query> q) {
  RefPtr<MediaQuerySet> set = adoptRef(new MediaQuerySet());
  set->queries_ = std::move(q);
  return set;
}

RefPtr<const MediaQuerySet> MediaQuerySet::parse(TokenRange range, const ParserContext&) {
  std::vector<Query> queries;
  range = range.trimmed();
  while (!range.atEnd()) {
    const Token* start = range.begin();
    while (!range.atEnd() && range.peek().type != TokenType::Comma) range.consumeComponentValue();
    queries.push_back(parseQuery(TokenRange(range.base(), start, range.begin())));
    if (!range.atEnd()) {
      range.consume();
      if (range.trimmed().atEnd()) queries.push_back(Query{.invalid = true});   // trailing comma
    }
  }
  return create(std::move(queries));
}

RefPtr<const MediaQuerySet> MediaQuerySet::parse(StringView text) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text);
  return parse(tokens->range(), ParserContext{});
}

bool MediaQuerySet::evaluate(const MediaEnvironment& env, MediaQueryResultFlags* flags) const {
  if (queries_.empty()) return true;
  Ctx c{env, flags};
  for (const Query& q : queries_) {
    if (q.invalid) continue;
    bool typeMatches = q.mediaType.isNull() || q.mediaType == "all" || (q.mediaType == "screen" && !env.print) ||
                       (q.mediaType == "print" && env.print);
    // MQ4 §3.2: a query whose condition is Unknown does not match, even when negated.
    Tri condition = !typeMatches ? Tri::False : !q.hasCondition ? Tri::True
        : evaluateMediaCondition(q.condition, [&](const Node& n) { return evalFeature(n, c); });
    if (condition == Tri::Unknown) continue;
    if ((condition == Tri::True) != q.negated) return true;
  }
  return false;
}

// CSSOM §4.2 "serialize a media query list".
String MediaQuerySet::serialize() const {
  StringBuilder b;
  for (size_t i = 0; i < queries_.size(); ++i) {
    const Query& q = queries_[i];
    if (i) b.append(", ");
    if (q.invalid) {
      b.append("not all");
      continue;
    }
    if (q.negated) b.append("not ");
    if (q.only) b.append("only ");
    // Blink omits an unrestricted `all` in front of a condition: `all and (color)` is `(color)`.
    bool dropType = q.mediaType == "all" && !q.negated && !q.only && q.hasCondition;
    if (!q.mediaType.isNull() && !dropType) {
      b.append(q.mediaType.string());
      if (q.hasCondition) b.append(" and ");
    }
    if (q.hasCondition) serializeNode(q.condition, b);
  }
  return b.releaseString();
}

}  // namespace web::css
