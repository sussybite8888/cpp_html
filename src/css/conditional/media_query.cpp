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

// <mf-value> = <number> | <dimension> | <ident> | <ratio>.
bool parseValue(TokenRange r, String& text, double& number, Unit& unit) {
  r = r.trimmed();
  const Token& t = r.consumeIncludingWhitespace();
  StringBuilder b;
  if (t.type == TokenType::Ident) {
    if (!r.atEnd()) return false;
    text = String(t.value).toLowerASCII();
    return true;
  }
  if (t.type == TokenType::Number && r.peek().isDelim('/')) {   // <ratio>
    r.consumeIncludingWhitespace();
    const Token& d = r.consumeIncludingWhitespace();
    if (d.type != TokenType::Number || !r.atEnd() || t.number < 0 || d.number < 0) return false;
    number = d.number == 0 ? INFINITY : t.number / d.number;
    b.append(serializeNumber(t.number));
    b.append(" / ");
    b.append(serializeNumber(d.number));
  } else if (t.type == TokenType::Number || t.type == TokenType::Dimension) {
    if (!r.atEnd()) return false;
    number = t.number;
    b.append(serializeNumber(t.number));
    if (t.type == TokenType::Dimension) {
      auto u = unitFromName(t.unit);
      if (!u || *u == Unit::QuirkyEm) return false;
      unit = *u;
      b.appendLatin1(unitName(*u));
    }
  } else {
    return false;
  }
  text = b.releaseString();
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

// <media-feature> = ( <mf-plain> | <mf-boolean> | <mf-range> ), given the inside of the parentheses.
bool parseFeature(TokenRange r, Node& n) {
  r = r.trimmed();
  n.kind = Node::Kind::Feature;
  if (r.peek().type == TokenType::Ident && (r.size() == 1 || r.peek(1).type == TokenType::Colon ||
                                            (r.peek(1).type == TokenType::Whitespace && r.peek(2).type == TokenType::Colon))) {
    n.feature = AtomicString(String(r.consumeIncludingWhitespace().value).toLowerASCII());
    if (r.atEnd()) return true;
    r.consumeIncludingWhitespace();   // ':'
    n.op = Op::Colon;
    return parseValue(r, n.value, n.number, n.unit);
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
    return parseValue(second, n.value, n.number, n.unit);
  }
  if (second.size() != 1 || second.peek().type != TokenType::Ident) return false;
  n.feature = AtomicString(String(second.peek().value).toLowerASCII());
  n.valueFirst = true;
  n.op = *op1;
  if (!parseValue(first, n.value, n.number, n.unit)) return false;
  if (!op2) return true;
  // Both comparisons must point the same way (§3.2 <mf-range>).
  bool lt1 = *op1 == Op::Lt || *op1 == Op::Le, lt2 = *op2 == Op::Lt || *op2 == Op::Le;
  if (*op1 == Op::Eq || *op2 == Op::Eq || lt1 != lt2) return false;
  n.op2 = *op2;
  return parseValue(r, n.value2, n.number2, n.unit2);
}

// ARCHITECTURE.md §2.4: <media-in-parens> nests at most this deep (the CSS block-nesting cap); a deeper one is
// kept as <general-enclosed> (false, serialized as written) instead of recursing. Deliberate deviation: Chrome 155
// has no limit (tests/probes/w0-css/deep_nesting.chrome.json). Container queries share this parser.
constexpr int kMaxConditionNesting = 256;

bool parseCondition(TokenRange r, Node& out, bool allowOr, int depth);

// <media-in-parens> = ( <media-condition> ) | <media-feature> | <general-enclosed>.
bool parseInParens(TokenRange& r, Node& n, int depth) {
  const Token& t = r.peek();
  if (t.type == TokenType::Function) {   // <general-enclosed>
    TokenRange whole = r.consumeComponentValue();
    n.kind = Node::Kind::Unknown;
    n.text = whole.serialize();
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
    if (parseCondition(inside, n, true, depth + 1)) {
      return true;
    }
  } else if (parseFeature(inside, n)) {
    return true;
  }
  n = Node();
  n.kind = Node::Kind::Unknown;
  n.text = whole.until(r.begin()).serialize();
  return true;
}

// <media-condition> (allowOr) or <media-condition-without-or>.
bool parseCondition(TokenRange r, Node& out, bool allowOr, int depth) {
  r = r.trimmed();
  if (isIdent(r.peek(), "not")) {
    r.consumeIncludingWhitespace();
    out = Node();
    out.kind = Node::Kind::Not;
    out.children.emplace_back();
    if (!parseInParens(r, out.children[0], depth)) return false;
    r.consumeWhitespace();
    return r.atEnd();
  }
  Node first;
  if (!parseInParens(r, first, depth)) return false;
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
    if (!parseInParens(r, out.children.back(), depth)) return false;
    r.consumeWhitespace();
  }
  return true;
}

// [ not | only ]? <media-type> [ and <media-condition-without-or> ]? | <media-condition>.
MediaQuerySet::Query parseQuery(TokenRange r) {
  MediaQuerySet::Query q;
  r = r.trimmed();
  if (r.peek().type == TokenType::LeftParen || r.peek().type == TokenType::Function ||
      (isIdent(r.peek(), "not") && r.peek(1).type == TokenType::Whitespace && r.peek(2).type == TokenType::LeftParen)) {
    q.hasCondition = true;
    q.invalid = !parseCondition(r, q.condition, true, 0);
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
  q.invalid = !parseCondition(r, q.condition, false, 0);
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

void serializeNode(const Node& n, StringBuilder& b, bool nested) {
  switch (n.kind) {
    case Node::Kind::Unknown: b.append(n.text); return;
    case Node::Kind::Feature:
      b.append(u'(');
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
      b.append(u')');
      return;
    default: break;
  }
  if (nested) b.append(u'(');
  if (n.kind == Node::Kind::Not) b.append("not ");
  for (size_t i = 0; i < n.children.size(); ++i) {
    if (i) b.append(n.kind == Node::Kind::Or ? " or " : " and ");
    serializeNode(n.children[i], b, true);
  }
  if (nested) b.append(u')');
}

// --- evaluation (Media Queries 4 §4-§7, Media Queries 5 §6-§12) ---------------------------

double toPx(double v, Unit u, const MediaEnvironment& env) {
  switch (u) {
    case Unit::Em: case Unit::Rem: case Unit::Lh: case Unit::Rlh: case Unit::Ic: case Unit::Ric: return v * env.initialFontSizePx;
    case Unit::Ex: case Unit::Rex: case Unit::Ch: case Unit::Rch: case Unit::Cap: case Unit::Rcap: return v * env.initialFontSizePx / 2;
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
  if (f == "inverted-colors") return e.invertedColors ? "inverted" : "none";
  if (f == "scripting") return e.scripting ? "enabled" : "none";
  if (f == "update") return e.print ? "none" : "fast";
  if (f == "overflow-block") return e.print ? "paged" : "scroll";
  if (f == "overflow-inline") return e.print ? "none" : "scroll";
  falsy = "";
  if (f == "scan") return e.scan == MediaEnvironment::Scan::Progressive ? "progressive" : "interlace";
  if (f == "display-mode") {
    static const char* const k[] = {"browser", "standalone", "minimal-ui", "fullscreen", "picture-in-picture"};
    return k[static_cast<int>(e.displayMode)];
  }
  if (f == "dynamic-range" || f == "video-dynamic-range") return falsy = "standard", e.highDynamicRange ? "high" : "standard";
  if (f == "prefers-color-scheme") return e.colorScheme == MediaEnvironment::ColorScheme::Dark ? "dark" : "light";
  falsy = "no-preference";
  if (f == "prefers-reduced-motion") return e.reducedMotion ? "reduce" : "no-preference";
  if (f == "prefers-reduced-transparency") return e.reducedTransparency ? "reduce" : "no-preference";
  if (f == "prefers-reduced-data") return e.reducedData ? "reduce" : "no-preference";
  if (f == "prefers-contrast") {
    static const char* const k[] = {"no-preference", "more", "less", "custom"};
    return k[static_cast<int>(e.contrast)];
  }
  return "";
}

bool evalFeature(const Node& n, const Ctx& c) {
  std::string name = n.feature.toUtf8();
  bool minMax = name.rfind("min-", 0) == 0 || name.rfind("max-", 0) == 0;
  UnitCategory cat;
  if (auto actual = rangeFeature(minMax ? std::string_view(name).substr(4) : std::string_view(name), c, cat)) {
    if (minMax && name == "-webkit-transform-3d") return false;
    return matchRangeFeature(n, *actual, cat, c.env);
  }
  if (minMax || (n.op != Op::Boolean && n.op != Op::Colon)) return false;
  std::string_view falsy;
  std::string_view current = discreteFeature(name, c, falsy);
  if (current.empty()) return false;   // unknown feature (§3.1: false, not invalid)
  if (n.op == Op::Boolean) return current != falsy;
  return n.value == String::fromLatin1(current);
}

}  // namespace

bool parseMediaCondition(TokenRange r, Node& out, bool allowOr) { return parseCondition(r, out, allowOr, 0); }

String serializeMediaCondition(const Node& n) {
  StringBuilder b;
  serializeNode(n, b, false);
  return b.releaseString();
}

bool evaluateMediaCondition(const Node& n, const std::function<bool(const Node&)>& feature) {
  switch (n.kind) {
    case Node::Kind::And:
      for (const Node& k : n.children)
        if (!evaluateMediaCondition(k, feature)) return false;
      return true;
    case Node::Kind::Or:
      for (const Node& k : n.children)
        if (evaluateMediaCondition(k, feature)) return true;
      return false;
    case Node::Kind::Not: return !n.children.empty() && !evaluateMediaCondition(n.children[0], feature);
    case Node::Kind::Feature: return feature(n);
    case Node::Kind::Unknown: return false;
  }
  return false;
}

bool matchRangeFeature(const Node& n, double actual, UnitCategory cat, const MediaEnvironment& env) {
  int minMax = n.feature.string().startsWith(u"min-") ? 1 : n.feature.string().startsWith(u"max-") ? 2 : 0;
  if (n.op == Op::Boolean) return !minMax && actual != 0;
  auto operand = [&](double v, Unit u, const String& text) -> std::optional<double> {
    if (text.isEmpty() || isASCIIAlpha(text[0])) return std::nullopt;   // idents are not range values
    if (cat == UnitCategory::Number) return u == Unit::Number ? std::optional<double>(v) : std::nullopt;
    if (categoryOf(u) != cat && !(u == Unit::Number && v == 0 && cat == UnitCategory::Length)) return std::nullopt;
    return cat == UnitCategory::Length ? toPx(v, u, env) : toCanonical(v, u);
  };
  auto v = operand(n.number, n.unit, n.value);
  if (!v) return false;
  if (n.op == Op::Colon) return compare(actual, minMax == 1 ? Op::Ge : minMax == 2 ? Op::Le : Op::Eq, *v, false);
  if (minMax || !compare(actual, n.op, *v, n.valueFirst)) return false;
  if (n.op2 == Op::Boolean) return true;
  auto v2 = operand(n.number2, n.unit2, n.value2);
  return v2 && compare(actual, n.op2, *v2, false);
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
    bool result = typeMatches &&
                  (!q.hasCondition || evaluateMediaCondition(q.condition, [&](const Node& n) { return evalFeature(n, c); }));
    if (result != q.negated) return true;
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
    if (!q.mediaType.isNull()) {
      b.append(q.mediaType.string());
      if (q.hasCondition) b.append(" and ");
    }
    if (q.hasCondition) serializeNode(q.condition, b, false);
  }
  return b.releaseString();
}

}  // namespace web::css
