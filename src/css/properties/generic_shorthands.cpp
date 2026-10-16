// Pattern-based shorthand expansion and serialization (css.md §6), the wave-0
// subset owned later by css-values: 1-4 value box sides, 1-2 value axis
// pairs, and "||"-style combinations where each component goes to the first
// longhand that accepts it (side variants of that longhand get the same
// value, so `border: 1px solid` sets all four widths and styles). Omitted
// longhands reset to `initial` (implicit). Values with top-level ',' or '/'
// need a registered ShorthandParser.
#include <string>

#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"

namespace web::css {

namespace {

// "border-top-width" -> "border--width": longhands that differ only by side.
std::string sideless(PropertyId id) {
  std::string n(propertyName(id));
  static const char* const kSides[] = {"block-start", "block-end", "inline-start", "inline-end", "top", "right",
                                       "bottom", "left"};
  for (const char* s : kSides) {
    size_t p = n.find(s);
    if (p != std::string::npos && p > 0 && n[p - 1] == '-') return n.erase(p, std::string(s).size());
  }
  return n;
}

RefPtr<const CSSValue> typedValue(PropertyId id, TokenRange r, const ParserContext& ctx) {
  RefPtr<const CSSValue> v = parseLonghandValue(id, r, ctx);
  return v && v->kind() != CSSValue::Kind::Unparsed ? v : nullptr;
}

}  // namespace

bool expandShorthandGeneric(PropertyId shorthand, TokenRange value, const ParserContext& ctx, bool important,
                            std::vector<CSSPropertyValue>& out) {
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  if (longhands.empty()) return false;
  std::vector<TokenRange> parts;
  for (TokenRange r = value.trimmed(); !r.atEnd(); r.consumeWhitespace()) {
    const Token& t = r.peek();
    if (t.type == TokenType::Comma || t.isDelim('/')) return false;
    parts.push_back(r.consumeComponentValue());
  }
  size_t n = longhands.size(), m = parts.size();
  if (m == 0) return false;
  std::vector<RefPtr<const CSSValue>> values(n);
  bool sides = (n == 4 || n == 2) && m <= n;
  if (sides) {
    // CSS Box 4 §3 and friends: top right bottom left (or both axes) with the usual 1-4 value fill.
    static const size_t kFour[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
    for (size_t i = 0; i < n && sides; ++i) {
      size_t src = n == 4 ? kFour[m - 1][i] : (m == 1 ? 0 : i);
      sides = (values[i] = typedValue(longhands[i], parts[src], ctx)) != nullptr;
    }
    if (!sides) values.assign(n, nullptr);
  }
  if (!sides) {
    for (const TokenRange& part : parts) {
      size_t i = 0;
      for (; i < n; ++i)
        if (!values[i] && (values[i] = typedValue(longhands[i], part, ctx))) break;
      if (i == n) return false;
      std::string group = sideless(longhands[i]);
      for (size_t j = i + 1; j < n; ++j)
        if (!values[j] && sideless(longhands[j]) == group) values[j] = typedValue(longhands[j], part, ctx);
    }
  }
  for (size_t i = 0; i < n; ++i) {
    bool implicit = !values[i];
    RefPtr<const CSSValue> v = implicit ? RefPtr<const CSSValue>(&CSSWideKeywordValue::get(CSSWideKeyword::Initial))
                                        : values[i];
    out.push_back({longhands[i], AtomicString(), std::move(v), important, implicit});
  }
  return true;
}

// CSSOM §6.7.2 "serialize a CSS value" for shorthands, folding the patterns above.
String serializeShorthandValue(PropertyId shorthand, const CSSPropertyValueSet& set) {
  if (ShorthandSerializer s = PropertyParserRegistry::instance().serializer(shorthand)) return s(shorthand, set);
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  if (longhands.empty()) return String::emptyString();
  std::vector<const CSSPropertyValue*> v;
  size_t wide = 0, pending = 0;
  for (PropertyId l : longhands) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    wide += p->value->kind() == CSSValue::Kind::CSSWide && !p->implicit;
    pending += p->value->kind() == CSSValue::Kind::PendingSubstitution;
    v.push_back(p);
  }
  if (wide || pending) {
    // All longhands must share the CSS-wide keyword, or come from one var()-containing shorthand value.
    for (const CSSPropertyValue* p : v)
      if (!p->value->equals(*v[0]->value)) return String::emptyString();
    if (pending) {
      const auto& ps = v[0]->value->to<CSSPendingSubstitutionValue>();
      return ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String::emptyString();
    }
    return v[0]->value->cssText();
  }
  std::vector<String> text;
  for (const CSSPropertyValue* p : v) text.push_back(p->value->cssText());
  StringBuilder b;
  if (v.size() == 4 || v.size() == 2) {
    size_t count = v.size();
    if (count == 4 && text[1] == text[3]) {
      count = 3;
      if (text[0] == text[2]) count = text[0] == text[1] ? 1 : 2;
    } else if (count == 2 && text[0] == text[1]) {
      count = 1;
    }
    for (size_t i = 0; i < count; ++i) {
      if (i) b.append(u' ');
      b.append(text[i]);
    }
    return b.releaseString();
  }
  for (size_t i = 0; i < v.size(); ++i) {
    if (v[i]->implicit) continue;
    bool repeated = false;
    for (size_t j = 0; j < i && !repeated; ++j)
      repeated = !v[j]->implicit && text[j] == text[i] && sideless(longhands[j]) == sideless(longhands[i]);
    if (repeated) continue;
    if (!b.isEmpty()) b.append(u' ');
    b.append(text[i]);
  }
  if (b.isEmpty()) return String("initial");
  return b.releaseString();
}

}  // namespace web::css
