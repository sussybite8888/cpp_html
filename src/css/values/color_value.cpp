// CSSColor construction, comparison, CSS Color 4 §15 serialization and
// resolution to sRGB. Wave-0 subset owned by css-color: absolute sRGB colors,
// currentcolor and system colors; other forms resolve to black.
#include "css/values/color_value.h"

#include "css/properties/property_registry.h"
#include "gfx/color_space.h"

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
    case CSSColor::Form::System: {   // CSS Color 4 §6.2
      if (ctx.systemColor) {
        if (auto v = ctx.systemColor(c.systemKeyword, ctx.darkColorScheme)) return *v;
      }
      auto v = gfx::systemColor(keywordName(c.systemKeyword));
      return v ? *v : gfx::Color::black();
    }
    case CSSColor::Form::Absolute:
      if (c.space == gfx::ColorSpace::Srgb) return gfx::Color(c.components[0], c.components[1], c.components[2], c.alpha);
      return gfx::gamutMapToSrgb({c.components[0], c.components[1], c.components[2], c.alpha}, c.space);
    default: return gfx::Color::black();
  }
}

}  // namespace web::css
