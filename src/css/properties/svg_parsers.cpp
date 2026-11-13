// Hand-written parsers of the svg property group (css.md §6): the SVG geometry and stroke length properties (which
// take a unitless <number> as user units and keep it unitless in the serialization, as Chrome does), stroke-dasharray,
// stroke-miterlimit, paint-order, the `d` path property and the keyword sets Chrome narrows (stroke-linejoin,
// vector-effect). <paint>, marker references, colors and opacities use the generic grammar. Owned by props-svg;
// tests/probes/props-svg holds Chrome 156's behaviour.
#include <cmath>
#include <limits>
#include <string>

#include "css/om/serialize.h"
#include "css/properties/property_parser.h"
#include "css/values/consume.h"

namespace web::css {

namespace {

using Ref = RefPtr<const CSSValue>;
using Vec = CSSValueVector;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr ValueRange kNonNegative{0, kInf};

// SVG 2 §8.3 (presentation-attribute syntax): a bare <number> is a length in user units. A negative literal is out
// of range when `nonNegative`; -0 is 0. A math function is a <length-percentage> only.
Ref parseNumberOrLengthPercentage(TokenRange& r, const ParserContext& ctx, bool nonNegative, bool zeroIsLength) {
  r.consumeWhitespace();
  if (r.peek().type == TokenType::Number) {
    const double v = r.peek().number;
    if (nonNegative && v < 0) return nullptr;
    if (v == 0 && zeroIsLength) {   // geometry properties: `0` is the zero length (serialized 0px)
      r.consume();
      return CSSNumericValue::create(0, Unit::Px);
    }
    r.consume();
    return CSSNumericValue::create(v == 0 ? 0 : v, Unit::Number);
  }
  return consume::lengthPercentage(r, ctx, nonNegative ? kNonNegative : ValueRange{});
}

// stroke-width, stroke-dashoffset (Fill and Stroke 3 §4.2, §4.3.4): <length-percentage> | <number>.
template <bool NonNegative>
Ref parseStrokeLength(TokenRange& r, const ParserContext& ctx) {
  return parseNumberOrLengthPercentage(r, ctx, NonNegative, false);
}

// cx, cy, x, y, r (SVG 2 §10.2-§10.4, §9.4): <length-percentage>; rx, ry also take `auto`.
template <bool NonNegative>
Ref parseGeometryLength(TokenRange& r, const ParserContext& ctx) {
  return parseNumberOrLengthPercentage(r, ctx, NonNegative, true);
}
Ref parseAutoOrGeometryLength(TokenRange& r, const ParserContext& ctx) {
  if (Ref a = consume::ident(r, {Keyword::Auto})) return a;
  return parseGeometryLength<true>(r, ctx);
}

// stroke-dasharray: none | [<length-percentage> | <number>]+#  (SVG 2 §13.4: commas and/or whitespace separate the
// items; no leading, trailing or doubled comma; negative literals are invalid). Serialized comma-separated.
Ref parseDasharray(TokenRange& r, const ParserContext& ctx) {
  r.consumeWhitespace();
  if (Ref none = consume::ident(r, {Keyword::None})) return none;
  Vec items;
  while (true) {
    r.consumeWhitespace();
    Ref item = parseNumberOrLengthPercentage(r, ctx, true, false);
    if (!item) return nullptr;
    items.push_back(std::move(item));
    if (items.size() > 8192) return nullptr;   // hostile lists are cut off like the grammar engine's step budget
    r.consumeWhitespace();
    if (r.atEnd()) break;
    if (r.peek().type == TokenType::Comma) r.consume();
  }
  return CSSValueList::create(CSSValueList::Separator::Comma, std::move(items));
}

// stroke-miterlimit: <number [1,inf]> in SVG 2; Chrome accepts any non-negative number (0.5 is valid) and clamps at use.
Ref parseMiterlimit(TokenRange& r, const ParserContext& ctx) { return consume::number(r, ctx, kNonNegative); }

// paint-order: normal | [fill || stroke || markers] (SVG 2 §13.5). Chrome's normal form is the shortest list that
// reproduces the order: the first layer, then the second only when the remaining two are not in default order.
Ref parsePaintOrder(TokenRange& r, const ParserContext&) {
  r.consumeWhitespace();
  if (Ref normal = consume::ident(r, {Keyword::Normal})) return normal;
  std::vector<Keyword> listed;
  while (true) {
    r.consumeWhitespace();
    Ref k = consume::ident(r, {Keyword::Fill, Keyword::Stroke, Keyword::Markers});
    if (!k) break;
    Keyword kw = k->to<CSSKeywordValue>().keyword();
    for (Keyword seen : listed)
      if (seen == kw) return nullptr;   // each layer once
    listed.push_back(kw);
  }
  if (listed.empty()) return nullptr;
  Vec out{CSSKeywordValue::get(listed[0])};
  // The default completion after the first layer is fill, stroke, markers without it: its first is the expected second.
  const Keyword expected = listed[0] == Keyword::Fill ? Keyword::Stroke : Keyword::Fill;
  Keyword second = listed.size() > 1 ? listed[1] : expected;
  if (second != expected) out.push_back(CSSKeywordValue::get(second));
  if (out.size() == 1) return out[0];
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(out));
}

Ref parseLinejoin(TokenRange& r, const ParserContext&) {
  return consume::ident(r, {Keyword::Miter, Keyword::Round, Keyword::Bevel});   // not arcs / miter-clip (Chrome 156)
}
Ref parseVectorEffect(TokenRange& r, const ParserContext&) {
  return consume::ident(r, {Keyword::None, Keyword::NonScalingStroke});
}

// --- path data -------------------------------------------------------------------------------------------------

// SVG 2 §9.3.9 grammar of path data: a command letter, then its numbers separated by comma-wsp; further number groups
// repeat the command (after a moveto they are linetos); closepath takes none. A flag is one `0` or `1`. Returns the
// segments written out one per command in Chrome's form (`M 0 0 L 1 1`, relative letters kept, closepath as Z), or
// nothing when the data has an error anywhere (CSS rejects it, unlike the element attribute's render-until-error).
class PathTextNormalizer {
 public:
  explicit PathTextNormalizer(const std::string& d) : d_(d) {}

  bool run(std::string& out) {
    skipWs();
    if (i_ >= d_.size()) return true;   // empty data: `none`
    bool first = true;
    char cmd = 0;
    while (true) {
      skipWs();
      if (i_ >= d_.size()) break;
      const char c = d_[i_];
      int arity = arityOf(c);
      if (arity >= 0) {
        if (first && c != 'M' && c != 'm') return false;
        cmd = c;
        ++i_;
        arity = arityOf(cmd);
        if (arity == 0) {   // closepath: no numbers
          append(out, 'Z', nullptr, 0);
          first = false;
          continue;
        }
      } else {
        // Implicit repetition of the previous command's numbers; none after closepath or at the start.
        if (cmd == 0 || arityOf(cmd) == 0) return false;
        if (cmd == 'M') cmd = 'L';
        else if (cmd == 'm') cmd = 'l';
        arity = arityOf(cmd);
      }
      first = false;
      double v[7];
      for (int k = 0; k < arity; ++k) {
        skipWs();
        const bool flag = (cmd == 'A' || cmd == 'a') && (k == 3 || k == 4);
        if (!(flag ? readFlag(v[k]) : readNumber(v[k]))) return false;
        skipCommaWs(k + 1 < arity ? false : true);
      }
      append(out, cmd, v, arity);
      if (out.size() > (1u << 24)) return false;
    }
    return true;
  }

 private:
  static int arityOf(char c) {
    switch (c) {
      case 'M': case 'm': case 'L': case 'l': case 'T': case 't': return 2;
      case 'H': case 'h': case 'V': case 'v': return 1;
      case 'C': case 'c': return 6;
      case 'S': case 's': case 'Q': case 'q': return 4;
      case 'A': case 'a': return 7;
      case 'Z': case 'z': return 0;
      default: return -1;
    }
  }
  static bool isWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
  static bool isDigit(char c) { return c >= '0' && c <= '9'; }
  void skipWs() { while (i_ < d_.size() && isWs(d_[i_])) ++i_; }
  // comma-wsp = (wsp+ comma? wsp*) | (comma wsp*); after the last number of a segment a comma is still allowed.
  void skipCommaWs(bool) {
    skipWs();
    if (i_ < d_.size() && d_[i_] == ',') {
      ++i_;
      skipWs();
    }
  }
  bool readFlag(double& out) {
    if (i_ < d_.size() && (d_[i_] == '0' || d_[i_] == '1')) {
      out = d_[i_++] - '0';
      return true;
    }
    return false;
  }
  // number: [+-]? (digits [. digits*]? | . digits) ([eE] [+-]? digits)?  (SVG 2 §9.3.9 / CSS Syntax <number>).
  bool readNumber(double& out) {
    const size_t start = i_;
    size_t j = i_;
    if (j < d_.size() && (d_[j] == '+' || d_[j] == '-')) ++j;
    size_t digits = 0;
    while (j < d_.size() && isDigit(d_[j])) ++j, ++digits;
    if (j < d_.size() && d_[j] == '.') {
      ++j;
      while (j < d_.size() && isDigit(d_[j])) ++j, ++digits;
    }
    if (digits == 0) return false;
    if (j < d_.size() && (d_[j] == 'e' || d_[j] == 'E')) {
      size_t k = j + 1;
      if (k < d_.size() && (d_[k] == '+' || d_[k] == '-')) ++k;
      if (k < d_.size() && isDigit(d_[k])) {
        while (k < d_.size() && isDigit(d_[k])) ++k;
        j = k;
      }
    }
    const std::string text = d_.substr(start, j - start);
    out = std::strtod(text.c_str(), nullptr);
    if (!std::isfinite(out)) return false;
    i_ = j;
    return true;
  }
  static void append(std::string& out, char cmd, const double* v, int arity) {
    if (!out.empty()) out += ' ';
    out += cmd;
    for (int k = 0; k < arity; ++k) {
      out += ' ';
      out += serializeNumber(v[k] == 0 ? 0 : v[k]).toUtf8();
    }
  }

  const std::string& d_;
  size_t i_ = 0;
};

// d: none | path(<string>) (SVG 2 §9.2; Chrome has no fill-rule argument here). Empty data is `none`.
Ref parsePathProperty(TokenRange& r, const ParserContext&) {
  r.consumeWhitespace();
  if (Ref none = consume::ident(r, {Keyword::None})) return none;
  if (r.peek().type != TokenType::Function || !identEquals(r.peek().value, "path")) return nullptr;
  TokenRange args = r.consumeBlock();
  args.consumeWhitespace();
  if (args.peek().type != TokenType::String) return nullptr;
  const std::string data = String(args.consume().value).toUtf8();
  args.consumeWhitespace();
  if (!args.atEnd()) return nullptr;
  std::string normalized;
  if (!PathTextNormalizer(data).run(normalized)) return nullptr;
  if (normalized.empty()) return CSSKeywordValue::get(Keyword::None);
  return CSSFunctionValue::create(FunctionName::Path, {CSSStringValue::create(String::fromUtf8(normalized))});
}

}  // namespace

void registerSVGPropertyParsers(PropertyParserRegistry& reg) {
  using P = PropertyId;
  reg.setLonghand(P::StrokeWidth, parseStrokeLength<true>);
  reg.setLonghand(P::StrokeDashoffset, parseStrokeLength<false>);
  reg.setLonghand(P::StrokeDasharray, parseDasharray);
  reg.setLonghand(P::StrokeMiterlimit, parseMiterlimit);
  reg.setLonghand(P::StrokeLinejoin, parseLinejoin);
  reg.setLonghand(P::PaintOrder, parsePaintOrder);
  reg.setLonghand(P::VectorEffect, parseVectorEffect);
  reg.setLonghand(P::Cx, parseGeometryLength<false>);
  reg.setLonghand(P::Cy, parseGeometryLength<false>);
  reg.setLonghand(P::X, parseGeometryLength<false>);
  reg.setLonghand(P::Y, parseGeometryLength<false>);
  reg.setLonghand(P::R, parseGeometryLength<true>);
  reg.setLonghand(P::Rx, parseAutoOrGeometryLength);
  reg.setLonghand(P::Ry, parseAutoOrGeometryLength);
  reg.setLonghand(P::D, parsePathProperty);
}

}  // namespace web::css
