// <color> parsing, wave-0 stub owned by css-color: named colors (CSS Color 4
// §6.1), transparent, currentcolor, system colors (§6.2) and hex colors
// (§5.2). Color functions are left to css-color.
#include "css/values/color_parser.h"

#include <string>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/properties/property_registry.h"

namespace web::css {

CSSColor CSSColor::fromSrgb(const gfx::Color& c, bool legacy) {
  CSSColor out;
  out.components = {c.r, c.g, c.b};
  out.alpha = c.a;
  out.legacySyntax = legacy;
  return out;
}

CSSColor CSSColor::currentColor() {
  CSSColor c;
  c.form = Form::CurrentColor;
  return c;
}

bool CSSColor::operator==(const CSSColor& o) const {
  if (form != o.form || space != o.space || components != o.components || alpha != o.alpha ||
      noneMask != o.noneMask || legacySyntax != o.legacySyntax || systemKeyword != o.systemKeyword ||
      operands.size() != o.operands.size())
    return false;
  for (size_t i = 0; i < operands.size(); ++i)
    if (!valuesEqual(operands[i].get(), o.operands[i].get())) return false;
  return true;
}

String CSSColor::serialize() const {
  switch (form) {
    case Form::CurrentColor: return String("currentcolor");
    case Form::System: return String::fromLatin1(keywordName(systemKeyword));
    case Form::Absolute:
      if (space == gfx::ColorSpace::Srgb)
        return String::fromLatin1(gfx::Color(components[0], components[1], components[2], alpha).serialize());
      break;
    default: break;
  }
  return String::emptyString();
}

gfx::Color resolveColor(const CSSColor& c, const ColorResolveContext& ctx) {
  switch (c.form) {
    case CSSColor::Form::CurrentColor: return ctx.currentColor;
    case CSSColor::Form::System: {
      auto v = gfx::systemColor(keywordName(c.systemKeyword));
      return v ? *v : gfx::Color::black();
    }
    case CSSColor::Form::Absolute:
      if (c.space == gfx::ColorSpace::Srgb) return gfx::Color(c.components[0], c.components[1], c.components[2], c.alpha);
      return gfx::gamutMapToSrgb({c.components[0], c.components[1], c.components[2], c.alpha}, c.space);
    default: return gfx::Color::black();
  }
}

namespace {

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

std::string asciiLower(StringView s) {
  std::string out;
  for (char16_t c : s) {
    if (c >= 0x80) return std::string();
    out.push_back(static_cast<char>(toASCIILower(c)));
  }
  return out;
}

}  // namespace

RefPtr<const CSSColorValue> parseColor(TokenRange& range, const ParserContext& ctx, bool quirkyHashless) {
  TokenRange r = range;
  r.consumeWhitespace();
  const Token& t = r.peek();
  std::optional<CSSColor> color;
  if (t.type == TokenType::Hash) {
    if (auto c = parseHex(t.value)) color = CSSColor::fromSrgb(*c);
  } else if (t.type == TokenType::Ident) {
    std::string name = asciiLower(t.value);
    if (name == "transparent") {
      color = CSSColor::fromSrgb(gfx::Color::transparent());
    } else if (name == "currentcolor") {
      color = CSSColor::currentColor();
    } else if (auto c = gfx::namedColor(name)) {
      color = CSSColor::fromSrgb(*c);
    } else if (gfx::systemColor(name)) {
      CSSColor sys;
      sys.form = CSSColor::Form::System;
      sys.systemKeyword = keywordFromName(std::string_view(name));
      if (sys.systemKeyword != Keyword::Invalid) color = sys;
    } else if (quirkyHashless) {
      if (auto c = parseHex(t.value)) color = CSSColor::fromSrgb(*c);
    }
  } else if (quirkyHashless && (t.type == TokenType::Number || t.type == TokenType::Dimension) &&
             t.numericKind == NumericKind::Integer && !t.hasSign) {
    // Quirks mode: "ff0000"-like tokens that tokenized as numbers ("123456",
    // "1e3a00"): the digits as written, zero-padded to 3 or 6.
    std::u16string digits = std::u16string(String::number(static_cast<int64_t>(t.number)).view());
    digits += t.unit;
    if (digits.size() < 6 && digits.size() != 3) digits.insert(0, 6 - digits.size(), u'0');
    if (auto c = parseHex(digits)) color = CSSColor::fromSrgb(*c);
  }
  if (!color) return nullptr;
  r.consume();
  range = r;
  return CSSColorValue::create(std::move(*color));
}

}  // namespace web::css
