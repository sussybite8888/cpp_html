// Computed-value serializers of the font/text group (CSS Fonts 4 §2, CSSOM §9). Created by w0-style with the seed
// fields; owned by props-fonts-text.
#include "css/values/color_value.h"
#include "style/computed/computed_value.h"

namespace web::style {

namespace {

bool isGenericFamily(const String& name) {
  static const char* const kGenerics[] = {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui",
                                          "math", "emoji", "fangsong", "ui-serif", "ui-sans-serif", "ui-monospace",
                                          "ui-rounded"};
  for (const char* g : kGenerics) {
    if (name == String(g)) return true;
  }
  return false;
}

// CSSOM §6.7.2 as Blink: generic families and names that are a single identifier serialize bare, others quoted.
bool serializesAsIdent(const String& name) {
  if (name.isEmpty() || (name[0] >= '0' && name[0] <= '9')) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    char16_t c = name[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c >= 0x80;
    if (!ok) return false;
  }
  return true;
}

}  // namespace

RefPtr<const css::CSSValue> computedValueFontFamily(const ComputedStyle& style, const ComputedValueContext&) {
  css::CSSValueVector items;
  for (const String& f : style.fontDescription().families) {
    if (isGenericFamily(f) || serializesAsIdent(f)) {
      items.push_back(css::CSSCustomIdentValue::create(AtomicString(f)));
    } else {
      items.push_back(css::CSSStringValue::create(f));
    }
  }
  return css::CSSValueList::create(css::CSSValueList::Separator::Comma, std::move(items));
}

RefPtr<const css::CSSValue> computedValueFontSize(const ComputedStyle& style, const ComputedValueContext& ctx) {
  return computedPixels(style.fontDescription().computedSize, ctx);
}

RefPtr<const css::CSSValue> computedValueFontWeight(const ComputedStyle& style, const ComputedValueContext&) {
  return computedNumber(static_cast<float>(style.fontDescription().weight));
}

// CSS Fonts 4 §2.4: `oblique` alone for the default 14deg, else `oblique <angle>`.
RefPtr<const css::CSSValue> computedValueFontStyle(const ComputedStyle& style, const ComputedValueContext&) {
  const fonts::FontDescription& d = style.fontDescription();
  switch (d.style) {
    case fonts::FontStyle::Normal: return computedKeyword(css::Keyword::Normal);
    case fonts::FontStyle::Italic: return computedKeyword(css::Keyword::Italic);
    case fonts::FontStyle::Oblique: break;
  }
  if (d.obliqueAngle == 14) return computedKeyword(css::Keyword::Oblique);
  return css::CSSValueList::create(css::CSSValueList::Separator::Space,
                                   {computedKeyword(css::Keyword::Oblique), computedAngle(d.obliqueAngle)});
}

RefPtr<const css::CSSValue> computedValueFontWidth(const ComputedStyle& style, const ComputedValueContext&) {
  return css::CSSNumericValue::create(style.fontDescription().width, css::Unit::Percentage);
}

RefPtr<const css::CSSValue> computedValueColor(const ComputedStyle& style, const ComputedValueContext&) {
  return css::CSSColorValue::create(css::CSSColor::fromSrgb(style.color().resolve(gfx::Color::black())));
}

// CSSOM §9: line-height resolves to px for numbers and lengths (Chrome), `normal` stays.
RefPtr<const css::CSSValue> computedValueLineHeight(const ComputedStyle& style, const ComputedValueContext& ctx) {
  const Length& l = style.lineHeight();
  if (l.isPercent()) return computedPixels(style.fontDescription().computedSize * l.value() / 100, ctx);
  if (l.isFixed()) return computedPixels(l.value(), ctx);
  return computedKeyword(css::Keyword::Normal);
}

}  // namespace web::style
