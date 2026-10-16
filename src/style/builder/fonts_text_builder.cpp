// Custom appliers of the font/text group (CSS Fonts 4 §2-§3, CSS Color 4 §4.4, CSS Inline 3 §4). Created by w0-style
// with the seed fields; owned by props-fonts-text (font-variant-*, font-feature-settings, text-*, ...).
#include "css/values/calc.h"
#include "style/builder/converters.h"
#include "style/style_resolver.h"

namespace web::style::builder {

namespace {

const fonts::FontDescription& parentFont(StyleResolverState& s) {
  return s.parentStyle() ? s.parentStyle()->fontDescription() : ComputedStyle::initialStyle()->fontDescription();
}

void appendFamily(const css::CSSValue& v, std::vector<String>& out) {
  switch (v.kind()) {
    case css::CSSValue::Kind::String: out.push_back(v.to<css::CSSStringValue>().value()); break;
    case css::CSSValue::Kind::CustomIdent: out.push_back(v.to<css::CSSCustomIdentValue>().value().string()); break;
    case css::CSSValue::Kind::Keyword: out.push_back(String::fromUtf8(css::keywordName(keywordOf(v)))); break;
    case css::CSSValue::Kind::List: {
      const auto& list = v.to<css::CSSValueList>();
      if (list.separator() == css::CSSValueList::Separator::Comma) {
        for (const auto& item : list.items()) {
          if (item) appendFamily(*item, out);
        }
        break;
      }
      // CSS Fonts 4 §2.1: an unquoted family name is a sequence of identifiers joined by single spaces.
      std::vector<String> parts;
      for (const auto& item : list.items()) {
        if (item) appendFamily(*item, parts);
      }
      StringBuilder b;
      for (size_t i = 0; i < parts.size(); ++i) {
        if (i) b.append(u' ');
        b.append(parts[i]);
      }
      out.push_back(b.toString());
      break;
    }
    default: break;
  }
}

}  // namespace

void applyValueFontFamily(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<String> families;
  appendFamily(v, families);
  if (families.empty()) return applyInitialFontFamily(s);
  s.fontBuilder().setFamilies(std::move(families));
}
void applyInitialFontFamily(StyleResolverState& s) { s.fontBuilder().setFamilies(initialFontDescription().families); }
void applyInheritFontFamily(StyleResolverState& s) { s.fontBuilder().setFamilies(parentFont(s).families); }

// CSS Fonts 4 §2.5: absolute-size keywords, relative sizes, lengths and percentages of the parent's size (em in
// font-size refers to the parent font, which the conversion data still holds while font-* apply).
void applyValueFontSize(StyleResolverState& s, const css::CSSValue& v) {
  FontSizeSpec spec;
  css::Keyword k = keywordOf(v);
  if (k == css::Keyword::Larger || k == css::Keyword::Smaller || k == css::Keyword::Math) {
    spec.kind = k == css::Keyword::Larger ? FontSizeSpec::Kind::Larger
                : k == css::Keyword::Smaller ? FontSizeSpec::Kind::Smaller : FontSizeSpec::Kind::Math;
  } else if (k != css::Keyword::Invalid) {
    spec.kind = FontSizeSpec::Kind::Keyword;
    spec.keyword = k;
  } else if (v.kind() == css::CSSValue::Kind::Numeric &&
             v.to<css::CSSNumericValue>().unit() == css::Unit::Percentage) {
    spec.kind = FontSizeSpec::Kind::Percentage;
    spec.value = static_cast<float>(v.to<css::CSSNumericValue>().value());
  } else if (auto px = lengthToPx(s, v)) {
    spec.kind = FontSizeSpec::Kind::Length;
    spec.value = static_cast<float>(*px);
    spec.isQuirky = v.kind() == css::CSSValue::Kind::Numeric && v.to<css::CSSNumericValue>().unit() == css::Unit::QuirkyEm;
  } else if (v.kind() == css::CSSValue::Kind::Calc) {
    // calc() mixing lengths and percentages: the percentage base is the parent's computed size.
    Length l = convertLength(s, v);
    spec.kind = FontSizeSpec::Kind::Length;
    spec.value = l.resolveFloat(parentFont(s).computedSize);
  } else {
    return applyInheritFontSize(s);  // invalid at computed-value time: font-size is inherited (unset)
  }
  s.fontBuilder().setSize(spec);
}
void applyInitialFontSize(StyleResolverState& s) { s.fontBuilder().setInitialSize(); }
void applyInheritFontSize(StyleResolverState& s) {
  s.fontBuilder().setSize({FontSizeSpec::Kind::Length, css::Keyword::Invalid, parentFont(s).computedSize});
}

// CSS Fonts 4 §2.2: bolder/lighter relative to the inherited weight (table in §2.2.1).
void applyValueFontWeight(StyleResolverState& s, const css::CSSValue& v) {
  const int parent = parentFont(s).weight;
  switch (keywordOf(v)) {
    case css::Keyword::Normal: return s.fontBuilder().setWeight(400);
    case css::Keyword::Bold: return s.fontBuilder().setWeight(700);
    case css::Keyword::Bolder: return s.fontBuilder().setWeight(parent < 350 ? 400 : parent < 550 ? 700 : std::max(parent, 900));
    case css::Keyword::Lighter: return s.fontBuilder().setWeight(parent < 550 ? std::min(parent, 100) : parent < 750 ? 400 : 700);
    default: break;
  }
  float w = convertNumber(s, v);
  if (s.takeComputedValueInvalid()) return applyInheritFontWeight(s);
  s.fontBuilder().setWeight(static_cast<int>(std::lround(w)));
}
void applyInitialFontWeight(StyleResolverState& s) { s.fontBuilder().setWeight(400); }
void applyInheritFontWeight(StyleResolverState& s) { s.fontBuilder().setWeight(parentFont(s).weight); }

// CSS Fonts 4 §2.4: normal | italic | oblique <angle>? (default 14deg).
void applyValueFontStyle(StyleResolverState& s, const css::CSSValue& v) {
  css::Keyword k = keywordOf(v);
  if (k == css::Keyword::Normal) return s.fontBuilder().setStyle(fonts::FontStyle::Normal, 0);
  if (k == css::Keyword::Italic) return s.fontBuilder().setStyle(fonts::FontStyle::Italic, 14);
  if (k == css::Keyword::Oblique) return s.fontBuilder().setStyle(fonts::FontStyle::Oblique, 14);
  if (v.kind() == css::CSSValue::Kind::List) {
    const auto& items = v.to<css::CSSValueList>().items();
    if (items.size() == 2 && items[0] && items[1] && keywordOf(*items[0]) == css::Keyword::Oblique) {
      double angle = convertAngle(s, *items[1]);
      if (!s.takeComputedValueInvalid()) {
        return s.fontBuilder().setStyle(fonts::FontStyle::Oblique, static_cast<float>(std::clamp(angle, -90.0, 90.0)));
      }
    }
  }
  applyInheritFontStyle(s);
}
void applyInitialFontStyle(StyleResolverState& s) { s.fontBuilder().setStyle(fonts::FontStyle::Normal, 14); }
void applyInheritFontStyle(StyleResolverState& s) {
  s.fontBuilder().setStyle(parentFont(s).style, parentFont(s).obliqueAngle);
}

// CSS Fonts 4 §2.3: normal | <percentage> | width keywords (50% ... 200%).
void applyValueFontWidth(StyleResolverState& s, const css::CSSValue& v) {
  float width;
  switch (keywordOf(v)) {
    case css::Keyword::Normal: width = 100; break;
    case css::Keyword::UltraCondensed: width = 50; break;
    case css::Keyword::ExtraCondensed: width = 62.5f; break;
    case css::Keyword::Condensed: width = 75; break;
    case css::Keyword::SemiCondensed: width = 87.5f; break;
    case css::Keyword::SemiExpanded: width = 112.5f; break;
    case css::Keyword::Expanded: width = 125; break;
    case css::Keyword::ExtraExpanded: width = 150; break;
    case css::Keyword::UltraExpanded: width = 200; break;
    default:
      width = convertNumber(s, v) * 100;
      if (s.takeComputedValueInvalid()) return applyInheritFontWidth(s);
  }
  s.fontBuilder().setWidth(width);
}
void applyInitialFontWidth(StyleResolverState& s) { s.fontBuilder().setWidth(100); }
void applyInheritFontWidth(StyleResolverState& s) { s.fontBuilder().setWidth(parentFont(s).width); }

// CSS Color 4 §4.4: currentcolor as the value of `color` means the inherited color; computed colors are absolute.
void applyValueColor(StyleResolverState& s, const css::CSSValue& v) {
  const StyleColor inherited = s.parentStyle() ? s.parentStyle()->color() : ComputedStyle::initialStyle()->color();
  StyleColor c = convertColor(s, v);
  if (s.takeComputedValueInvalid()) c = inherited;  // unset: color is inherited
  s.style().setColor(StyleColor::absolute(c.resolve(inherited.resolve(gfx::Color::black()))));
}

// CSS Inline 3 §4.3 line-height: normal | <number> | <length-percentage>. Following Blink, a <number> is stored as a
// Percent-typed Length (number x 100, inherited as the number) and percentages compute to px against font-size.
void applyValueLineHeight(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) == css::Keyword::Normal) return s.style().setLineHeight(Length::keyword(Length::Type::Normal));
  if (v.kind() == css::CSSValue::Kind::Numeric) {
    const auto& n = v.to<css::CSSNumericValue>();
    if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) {
      return s.style().setLineHeight(Length::percent(static_cast<float>(n.value() * 100)));
    }
  }
  Length l = convertLength(s, v);
  if (s.takeComputedValueInvalid() || !l.isSpecified()) {
    return s.style().setLineHeight(s.parentStyle() ? s.parentStyle()->lineHeight() : Length::keyword(Length::Type::Normal));
  }
  s.style().setLineHeight(Length::fixed(l.resolveFloat(s.style().fontDescription().computedSize)));
}

}  // namespace web::style::builder
