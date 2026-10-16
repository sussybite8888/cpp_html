// Canvas colour parsing/serialization and the state stack (HTML §4.12.5.1.1, §4.12.5.1.5).
#include "canvas2d/canvas_state.h"

#include <cmath>
#include <string>

namespace web::canvas2d {
namespace {
int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

std::optional<gfx::Color> parseCanvasColor(const String& text, gfx::Color currentColor) {
  std::string s = text.stripWhitespace().toLowerASCII().toUtf8();
  if (s.empty()) return std::nullopt;
  if (s == "transparent") return gfx::Color::transparent();
  if (s == "currentcolor") return currentColor;
  if (s[0] != '#') return gfx::namedColor(s);
  // CSS Color 4 §5.2: 3, 4, 6 or 8 hex digits; short forms repeat each digit.
  std::string digits = s.substr(1);
  if (digits.size() != 3 && digits.size() != 4 && digits.size() != 6 && digits.size() != 8) return std::nullopt;
  int v[8];
  for (size_t i = 0; i < digits.size(); ++i)
    if ((v[i] = hexValue(digits[i])) < 0) return std::nullopt;
  bool shortForm = digits.size() <= 4;
  auto channel = [&](size_t i) { return shortForm ? v[i] * 17 : v[2 * i] * 16 + v[2 * i + 1]; };
  size_t count = shortForm ? digits.size() : digits.size() / 2;
  return gfx::Color::fromRGBA8(static_cast<uint8_t>(channel(0)), static_cast<uint8_t>(channel(1)), static_cast<uint8_t>(channel(2)),
                               count == 4 ? static_cast<uint8_t>(channel(3)) : 255);
}

String serializeCanvasColor(gfx::Color c) {
  if (c.isOpaque()) {
    static const char kHex[] = "0123456789abcdef";
    std::string out = "#";
    for (uint8_t b : {c.r8(), c.g8(), c.b8()}) {
      out += kHex[b >> 4];
      out += kHex[b & 15];
    }
    return String(out.c_str());
  }
  // HTML: the alpha is the shortest decimal that round-trips to the same 8-bit value, rounded to 2 places if so.
  double alpha = std::round(c.a * 100) / 100;
  if (static_cast<int>(std::lround(alpha * 255)) != c.a8()) alpha = std::round(c.a * 1000) / 1000;
  return "rgba(" + String::number(static_cast<int>(c.r8())) + ", " + String::number(static_cast<int>(c.g8())) + ", " +
         String::number(static_cast<int>(c.b8())) + ", " + String::number(alpha) + ")";
}

std::optional<gfx::AffineTransform> toAffineTransform(const dom::DOMMatrix2DInit& m) {
  auto pick = [](const std::optional<double>& primary, const std::optional<double>& alias, double dflt) {
    return primary ? *primary : alias ? *alias : dflt;
  };
  double v[6] = {pick(m.a, m.m11, 1), pick(m.b, m.m12, 0), pick(m.c, m.m21, 0), pick(m.d, m.m22, 1), pick(m.e, m.m41, 0), pick(m.f, m.m42, 0)};
  for (double d : v)
    if (!std::isfinite(d)) return std::nullopt;
  return gfx::AffineTransform(v[0], v[1], v[2], v[3], v[4], v[5]);
}

bool CanvasState::restore() {
  if (stack_.size() <= 1) return false;
  stack_.pop_back();
  return true;
}

}  // namespace web::canvas2d
