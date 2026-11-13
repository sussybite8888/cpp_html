// SVG attribute micro-syntaxes (SVG 2 §4.3, §7.6, §8.5, §9.3). Each parser works on an ASCII copy of the attribute
// (any other code unit becomes '?' and fails the syntax check, which all of these grammars treat as an error).
#include "svg/parsing/svg_parsing.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "svg/dom_types/svg_length_context.h"

namespace web::svg {
namespace {

std::string toAscii(StringView s) {
  std::string out;
  out.reserve(s.size());
  for (char16_t c : s) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
  return out;
}

struct Scanner {
  explicit Scanner(StringView text) : s(toAscii(text)) {}
  std::string s;
  size_t i = 0;
  bool atEnd() const { return i >= s.size(); }
  bool isSpace(char c) const { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
  void skipSpace() { while (!atEnd() && isSpace(s[i])) ++i; }
  // wsp* [,] wsp* between list items (SVG 2 §4.3.1 comma-wsp).
  void skipCommaSpace() {
    skipSpace();
    if (!atEnd() && s[i] == ',') ++i;
    skipSpace();
  }
  bool peek(char c) const { return !atEnd() && s[i] == c; }
  // <number> = sign? (digits [. digits] | . digits) ([eE] sign? digits)?; "1e" is the number 1 followed by "e".
  bool number(double& out) {
    size_t start = i, j = i;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
    size_t digits = 0;
    while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j, ++digits;
    if (j < s.size() && s[j] == '.') {
      ++j;
      while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j, ++digits;
    }
    if (!digits) return false;
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
      size_t k = j + 1;
      if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
      if (k < s.size() && std::isdigit(static_cast<unsigned char>(s[k]))) {
        while (k < s.size() && std::isdigit(static_cast<unsigned char>(s[k]))) ++k;
        j = k;
      }
    }
    out = std::strtod(s.substr(start, j - start).c_str(), nullptr);
    i = j;
    return std::isfinite(out);
  }
  bool word(const char* w) {
    size_t n = std::char_traits<char>::length(w);
    if (s.compare(i, n, w) != 0) return false;
    i += n;
    return true;
  }
};

// <length> unit suffixes (SVG 2 §4.3.2, CSS Values 3 §5).
bool scanLength(Scanner& sc, SVGLengthValue& out) {
  if (!sc.number(out.number)) return false;
  out.unit = SVGLengthType::Number;
  if (sc.word("%")) out.unit = SVGLengthType::Percentage;
  else if (sc.word("em")) out.unit = SVGLengthType::Ems;
  else if (sc.word("ex")) out.unit = SVGLengthType::Exs;
  else if (sc.word("px")) out.unit = SVGLengthType::Px;
  else if (sc.word("cm")) out.unit = SVGLengthType::Cm;
  else if (sc.word("mm")) out.unit = SVGLengthType::Mm;
  else if (sc.word("in")) out.unit = SVGLengthType::In;
  else if (sc.word("pt")) out.unit = SVGLengthType::Pt;
  else if (sc.word("pc")) out.unit = SVGLengthType::Pc;
  return true;
}

}  // namespace

bool parseNumber(StringView text, double& out) {
  Scanner sc(text);
  sc.skipSpace();
  if (!sc.number(out)) return false;
  sc.skipSpace();
  return sc.atEnd();
}

bool parseNumberList(StringView text, std::vector<double>& out) {
  out.clear();
  Scanner sc(text);
  sc.skipSpace();
  while (!sc.atEnd()) {
    double v;
    if (!sc.number(v)) return false;
    out.push_back(v);
    sc.skipCommaSpace();
  }
  return true;
}

bool parseLength(StringView text, SVGLengthValue& out) {
  Scanner sc(text);
  sc.skipSpace();
  if (!scanLength(sc, out)) return false;
  sc.skipSpace();
  return sc.atEnd();
}

bool parseLengthList(StringView text, std::vector<SVGLengthValue>& out) {
  out.clear();
  Scanner sc(text);
  sc.skipSpace();
  while (!sc.atEnd()) {
    SVGLengthValue v;
    if (!scanLength(sc, v)) return false;
    out.push_back(v);
    sc.skipCommaSpace();
  }
  return true;
}

bool parseAngle(StringView text, double& number, SVGAngleType& unit) {
  Scanner sc(text);
  sc.skipSpace();
  if (!sc.number(number)) return false;
  unit = SVGAngleType::Unspecified;
  if (sc.word("deg")) unit = SVGAngleType::Deg;
  else if (sc.word("grad")) unit = SVGAngleType::Grad;
  else if (sc.word("rad")) unit = SVGAngleType::Rad;
  sc.skipSpace();
  return sc.atEnd();
}

bool parsePoints(StringView text, std::vector<gfx::DoublePoint>& out) {
  out.clear();
  std::vector<double> numbers;
  bool ok = parseNumberList(text, numbers);  // numbers parsed before an error are kept
  for (size_t i = 0; i + 1 < numbers.size(); i += 2) out.push_back({numbers[i], numbers[i + 1]});
  return ok && numbers.size() % 2 == 0;
}

bool parseViewBox(StringView text, gfx::DoubleRect& out) {
  std::vector<double> n;
  if (!parseNumberList(text, n) || n.size() != 4 || n[2] < 0 || n[3] < 0) return false;
  out = gfx::DoubleRect(n[0], n[1], n[2], n[3]);
  return true;
}

bool parsePreserveAspectRatio(StringView text, SVGPreserveAspectRatioValue& out) {
  Scanner sc(text);
  out = {};
  sc.skipSpace();
  sc.word("defer");  // legacy keyword, ignored (SVG 2 §8.9)
  sc.skipSpace();
  static const struct { const char* name; SVGAlign align; } kAligns[] = {
      {"none", SVGAlign::None},         {"xMinYMin", SVGAlign::XMinYMin}, {"xMidYMin", SVGAlign::XMidYMin},
      {"xMaxYMin", SVGAlign::XMaxYMin}, {"xMinYMid", SVGAlign::XMinYMid}, {"xMidYMid", SVGAlign::XMidYMid},
      {"xMaxYMid", SVGAlign::XMaxYMid}, {"xMinYMax", SVGAlign::XMinYMax}, {"xMidYMax", SVGAlign::XMidYMax},
      {"xMaxYMax", SVGAlign::XMaxYMax}};
  bool found = false;
  for (const auto& a : kAligns)
    if (sc.word(a.name)) {
      out.align = a.align;
      found = true;
      break;
    }
  if (!found) return false;
  sc.skipSpace();
  if (sc.word("meet")) out.meetOrSlice = SVGMeetOrSlice::Meet;
  else if (sc.word("slice")) out.meetOrSlice = SVGMeetOrSlice::Slice;
  sc.skipSpace();
  return sc.atEnd();
}

bool parseTransformList(StringView text, std::vector<ParsedTransform>& out) {
  out.clear();
  Scanner sc(text);
  using gfx::AffineTransform;
  constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
  sc.skipSpace();
  while (!sc.atEnd()) {
    struct Fn { const char* name; SVGTransformType type; size_t min, max; };
    static const Fn kFns[] = {{"matrix", SVGTransformType::Matrix, 6, 6},     {"translate", SVGTransformType::Translate, 1, 2},
                              {"scale", SVGTransformType::Scale, 1, 2},       {"rotate", SVGTransformType::Rotate, 1, 3},
                              {"skewX", SVGTransformType::SkewX, 1, 1},       {"skewY", SVGTransformType::SkewY, 1, 1}};
    const Fn* fn = nullptr;
    for (const Fn& f : kFns)
      if (sc.word(f.name)) {
        fn = &f;
        break;
      }
    if (!fn) return false;
    sc.skipSpace();
    if (!sc.peek('(')) return false;
    ++sc.i;
    std::vector<double> a;
    sc.skipSpace();
    while (!sc.atEnd() && !sc.peek(')')) {
      double v;
      if (!sc.number(v)) return false;
      a.push_back(v);
      sc.skipCommaSpace();
    }
    if (!sc.peek(')') || a.size() < fn->min || a.size() > fn->max) return false;
    ++sc.i;
    ParsedTransform t;
    t.type = fn->type;
    switch (fn->type) {
      case SVGTransformType::Matrix: t.matrix = AffineTransform(a[0], a[1], a[2], a[3], a[4], a[5]); break;
      case SVGTransformType::Translate: t.matrix = AffineTransform::translation(a[0], a.size() > 1 ? a[1] : 0); break;
      case SVGTransformType::Scale: t.matrix = AffineTransform::scaling(a[0], a.size() > 1 ? a[1] : a[0]); break;
      case SVGTransformType::Rotate: {
        t.angle = a[0];
        t.matrix = AffineTransform::rotation(a[0] * kDegToRad);
        // rotate(a cx cy) = translate(cx cy) rotate(a) translate(-cx -cy); two arguments are a syntax error (§8.5).
        if (a.size() == 2) return false;
        if (a.size() == 3) {
          t.cx = a[1];
          t.cy = a[2];
          t.matrix = AffineTransform::translation(a[1], a[2]) * t.matrix * AffineTransform::translation(-a[1], -a[2]);
        }
        break;
      }
      case SVGTransformType::SkewX: t.angle = a[0]; t.matrix = AffineTransform(1, 0, std::tan(a[0] * kDegToRad), 1, 0, 0); break;
      case SVGTransformType::SkewY: t.angle = a[0]; t.matrix = AffineTransform(1, std::tan(a[0] * kDegToRad), 0, 1, 0, 0); break;
      default: return false;
    }
    out.push_back(t);
    sc.skipCommaSpace();
  }
  return true;
}

bool parsePathData(StringView text, gfx::Path& out) {
  out.clear();
  return out.parseSvgPathData(toAscii(text));
}

bool parseNumberOptionalNumber(StringView text, double& a, double& b) {
  std::vector<double> n;
  if (!parseNumberList(text, n) || n.empty() || n.size() > 2) return false;
  a = n[0];
  b = n.size() == 2 ? n[1] : n[0];
  return true;
}

bool parseNumberOrPercentage(StringView text, double& out) {
  Scanner sc(text);
  sc.skipSpace();
  if (!sc.number(out)) return false;
  if (sc.word("%")) out /= 100;
  sc.skipSpace();
  return sc.atEnd();
}

std::vector<String> splitTokens(StringView text, bool commaSeparated) {
  std::vector<String> out;
  size_t start = 0;
  auto isSep = [&](char16_t c) { return commaSeparated ? c == ',' : (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'); };
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i < text.size() && !isSep(text[i])) continue;
    String token(text.substr(start, i - start));
    if (commaSeparated) token = token.stripWhitespace();
    if (!token.isEmpty()) out.push_back(token);
    start = i + 1;
  }
  return out;
}

String formatSVGNumber(double v) {
  // Blink writes numbers with six significant digits (WTF::String::Number): 1/3 is "0.333333", 100 is "100".
  if (!std::isfinite(v) || v == 0) return "0";
  int exponent = static_cast<int>(std::floor(std::log10(std::fabs(v))));
  int decimals = std::clamp(5 - exponent, 0, 30);
  char buf[96];
  std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
  std::string s = buf;
  if (s.find('.') != std::string::npos) {
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
  }
  if (s == "-0" || s.empty()) s = "0";
  return String(s.c_str());
}

String serializeLength(const SVGLengthValue& v) { return formatSVGNumber(v.number) + svgLengthSuffix(v.unit); }

String serializeNumberList(const std::vector<double>& numbers) {
  StringBuilder b;
  for (size_t i = 0; i < numbers.size(); ++i) {
    if (i) b.append(u' ');
    b.append(formatSVGNumber(numbers[i]).view());
  }
  return b.releaseString();
}

String serializePoints(const std::vector<gfx::DoublePoint>& points) {
  StringBuilder b;
  for (size_t i = 0; i < points.size(); ++i) {
    if (i) b.append(u' ');
    b.append(formatSVGNumber(points[i].x).view());
    b.append(u',');
    b.append(formatSVGNumber(points[i].y).view());
  }
  return b.releaseString();
}

String serializeViewBox(const gfx::DoubleRect& box) {
  return serializeNumberList({box.x, box.y, box.width, box.height});
}

String serializePreserveAspectRatio(const SVGPreserveAspectRatioValue& v) {
  static const char* kAligns[] = {"", "none", "xMinYMin", "xMidYMin", "xMaxYMin", "xMinYMid", "xMidYMid", "xMaxYMid", "xMinYMax", "xMidYMax", "xMaxYMax"};
  String s(kAligns[static_cast<size_t>(v.align)]);
  if (v.meetOrSlice == SVGMeetOrSlice::Slice) s = s + " slice";
  return s;
}

}  // namespace web::svg
