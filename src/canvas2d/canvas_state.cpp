// Canvas colour parsing/serialization and the state stack (HTML §4.12.5.1.1, §4.12.5.1.5).
#include "canvas2d/canvas_state.h"

#include <cmath>
#include <string>

#include "css/values/color_parser.h"

namespace web::canvas2d {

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
  double alpha = std::round(static_cast<double>(c.a) * 100) / 100;
  if (static_cast<int>(std::lround(alpha * 255)) != c.a8()) alpha = std::round(static_cast<double>(c.a) * 1000) / 1000;
  return "rgba(" + String::number(static_cast<int>(c.r8())) + ", " + String::number(static_cast<int>(c.g8())) + ", " +
         String::number(static_cast<int>(c.b8())) + ", " + String::number(alpha) + ")";
}

std::optional<ParsedCanvasColor> parseCanvasColor(const String& text, gfx::Color currentColor) {
  // The grammar is one <color>; css::parseColorText accepts surrounding whitespace, as the CSS parser does for
  // `fillStyle = " blue "` (Chrome: #0000ff).
  RefPtr<const css::CSSColorValue> value = css::parseColorText(text.view());
  // light-dark() needs a colour scheme the canvas does not have: Chrome refuses it (state.chrome.json).
  if (!value || value->color().form == css::CSSColor::Form::LightDark) return std::nullopt;
  css::ColorResolveContext context;
  context.currentColor = currentColor;
  css::CSSColor computed = css::computeColor(value->color(), context);  // currentcolor, system colours, color-mix(), relative colours
  ParsedCanvasColor out;
  out.color = css::resolveColor(computed, context);
  // Legacy sRGB syntaxes (hex, rgb(), hsl(), hwb(), named) serialize as #rrggbb / rgba(); every other colour as its CSS
  // computed value (Chrome: lab(50 40 59), color(srgb 0.5 0 0.5), oklch(0.7 0.1 120)).
  if (computed.space == gfx::CssColorSpace::Srgb && computed.legacySyntax)
    out.serialized = serializeCanvasColor(out.color);
  else
    out.serialized = computed.serialize();
  return out;
}

CanvasState::Entry::Entry() {
  fontDescription.families = {String("sans-serif")};
  fontDescription.specifiedSize = fontDescription.computedSize = 10;
}

bool CanvasState::restore() {
  if (stack_.size() <= 1) return false;
  stack_.pop_back();
  return true;
}

}  // namespace web::canvas2d
