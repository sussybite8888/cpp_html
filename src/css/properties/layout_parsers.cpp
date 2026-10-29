// Hand-written parsers and shorthand serializers of the layout property group (css.md §6): flexbox, box alignment,
// gaps, multicol, fragmentation, tables, lists, counters, content, grid, anchor positioning and containers.
//
// Longhands the generic grammar engine already parses and serializes the way Chrome does have no entry here; the
// registrations below fix the Blink normal forms the generic path lacks (clamped integers, `flex`, the grid
// family, counter defaults, `content` item rules, position-area / try-tactic ordering, ...). Each parser cites the
// grammar it implements.
#include <algorithm>
#include <climits>
#include <cmath>
#include <unordered_map>

#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/consume.h"
#include "css/values/value_grammar.h"

namespace web::css {

namespace {

using consume::categoryBit;

// ---------------------------------------------------------------------------------------------------------------
// Shared helpers
// ---------------------------------------------------------------------------------------------------------------

RefPtr<const CSSValue> kw(Keyword k) { return CSSKeywordValue::get(k); }
RefPtr<const CSSValue> wide(CSSWideKeyword k) { return RefPtr<const CSSValue>(&CSSWideKeywordValue::get(k)); }
RefPtr<const CSSValue> spaceList(CSSValueVector items) {
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(items));
}

bool atEnd(TokenRange r) {
  r.consumeWhitespace();
  return r.atEnd();
}
bool peekIdent(TokenRange r, std::string_view name) {
  r.consumeWhitespace();
  return !r.atEnd() && r.peek().type == TokenType::Ident && identEquals(r.peek().value, name);
}
bool peekDelim(TokenRange r, char32_t c) {
  r.consumeWhitespace();
  return !r.atEnd() && r.peek().isDelim(c);
}
// One component value (a token or a whole block), whitespace skipped first.
TokenRange component(TokenRange& r) {
  r.consumeWhitespace();
  return r.consumeComponentValue();
}
// Splits at top-level `/` delimiters.
std::vector<TokenRange> splitSlash(TokenRange r) {
  std::vector<TokenRange> parts;
  r = r.trimmed();
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().isDelim('/')) {
      parts.push_back(TokenRange(r.base(), start, r.begin()).trimmed());
      r.consume();
      start = r.begin();
    } else {
      r.consumeComponentValue();
    }
  }
  parts.push_back(TokenRange(r.base(), start, r.end()).trimmed());
  return parts;
}
// Splits at top-level commas.
std::vector<TokenRange> splitComma(TokenRange r) {
  std::vector<TokenRange> parts;
  r = r.trimmed();
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().type == TokenType::Comma) {
      parts.push_back(TokenRange(r.base(), start, r.begin()).trimmed());
      r.consume();
      start = r.begin();
    } else {
      r.consumeComponentValue();
    }
  }
  parts.push_back(TokenRange(r.base(), start, r.end()).trimmed());
  return parts;
}

// The longhand's generic-grammar value for the whole remaining range (the range is consumed on success).
RefPtr<const CSSValue> viaGrammar(PropertyId id, TokenRange& r, const ParserContext& ctx) {
  const ValueGrammar* g = grammarForProperty(id);
  if (!g || !g->valid()) return nullptr;
  RefPtr<const CSSValue> v = normalizeLonghandValue(id, g->parse(r.trimmed(), ctx, grammarOptionsFor(id)));
  if (v) r = TokenRange(r.base(), r.end(), r.end());
  return v;
}
// Same, for exactly one component value.
RefPtr<const CSSValue> componentViaGrammar(PropertyId id, TokenRange comp, const ParserContext& ctx) {
  return viaGrammar(id, comp, ctx);
}

bool isKeywordValue(const RefPtr<const CSSValue>& v, Keyword k) { return v && v->isKeyword(k); }

// A keyword property: one of `allowed`, nothing else.
template <Keyword... K>
RefPtr<const CSSValue> keywordOnly(TokenRange& r, const ParserContext&) {
  return consume::ident(r, {K...});
}

// <integer> clamped to [lo, hi] when a literal (Blink clamps out-of-range integers in these properties instead of
// rejecting them); math functions keep their node (rounded and clamped at computed-value time).
RefPtr<const CSSValue> clampedInteger(TokenRange& r, const ParserContext& ctx, double lo, double hi) {
  RefPtr<const CSSValue> v = consume::integer(r, ctx, ValueRange{lo, INFINITY, true});
  if (v && v->is<CSSNumericValue>()) {
    double x = v->to<CSSNumericValue>().value();
    x = x == 0 ? 0 : std::clamp(x, std::max(lo, -2147483648.0), std::min(hi, 2147483647.0));
    return CSSNumericValue::create(x, Unit::Integer);
  }
  return v;
}

// Emits the longhands of `shorthand` in registry order from `vals` (missing ones are implicit `initial`).
struct Slot {
  PropertyId id;
  RefPtr<const CSSValue> value;
  bool implicit = false;
};
void emit(std::vector<CSSPropertyValue>& out, PropertyId shorthand, bool important, const std::vector<Slot>& vals) {
  for (PropertyId l : longhandsOf(shorthand)) {
    const Slot* s = nullptr;
    for (const Slot& v : vals)
      if (v.id == l && v.value) s = &v;
    if (s) {
      out.push_back({l, AtomicString(), s->value, important, s->implicit});
    } else {
      RefPtr<const CSSValue> init = initialValueOf(l);
      out.push_back({l, AtomicString(), init ? init : wide(CSSWideKeyword::Initial), important, true});
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Shorthand serialization support
// ---------------------------------------------------------------------------------------------------------------

struct Longhands {
  std::vector<const CSSPropertyValue*> v;
  bool anyImplicit = false;
  bool allExplicit() const { return !anyImplicit; }
  const CSSValue& at(size_t i) const { return *v[i]->value; }
  bool implicit(size_t i) const { return v[i]->implicit; }
  String text(size_t i) const { return v[i]->value->cssText(); }
};

// Looks up the longhands and answers the cases every shorthand serializer shares (CSSOM §6.7.2): a missing longhand,
// mixed importance, a shared CSS-wide keyword or a var()-containing value. Returns true when `result` is final.
bool commonSerialization(PropertyId shorthand, const CSSPropertyValueSet& set, Longhands& l, String& result) {
  for (PropertyId id : longhandsOf(shorthand)) {
    const CSSPropertyValue* p = set.find(id);
    if (!p || !p->value || (!l.v.empty() && p->important != l.v[0]->important)) {
      result = String::emptyString();
      return true;
    }
    l.anyImplicit |= p->implicit;
    l.v.push_back(p);
  }
  bool special = false;
  for (const CSSPropertyValue* p : l.v) {
    auto k = p->value->kind();
    special |= (k == CSSValue::Kind::CSSWide && !p->implicit) || k == CSSValue::Kind::PendingSubstitution ||
               k == CSSValue::Kind::Unparsed;
  }
  if (!special) return false;
  for (const CSSPropertyValue* p : l.v) {
    if (!p->value->equals(*l.v[0]->value)) {
      result = String::emptyString();
      return true;
    }
  }
  const CSSValue& first = *l.v[0]->value;
  if (first.kind() == CSSValue::Kind::PendingSubstitution) {
    const auto& ps = first.to<CSSPendingSubstitutionValue>();
    result = ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String::emptyString();
  } else {
    result = first.kind() == CSSValue::Kind::Unparsed ? String::emptyString() : first.cssText();
  }
  return true;
}

String joinParts(const std::vector<String>& parts, const char* sep = " ") {
  StringBuilder b;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) b.append(sep);
    b.append(parts[i]);
  }
  return b.releaseString();
}

// Value-or-initial comparison for the serializers that omit initial values.
bool equalsInitial(PropertyId id, const CSSValue& v) {
  RefPtr<const CSSValue> init = initialValueOf(id);
  return init && (init->equals(v) || init->cssText() == v.cssText());
}

// ---------------------------------------------------------------------------------------------------------------
// Flexbox (CSS Flexbox 1 §7), -webkit-box
// ---------------------------------------------------------------------------------------------------------------

// flex-basis: content | <'width'>, but Chrome refuses fit-content() and -webkit-fill-available here (Flexbox 1 §7.2.3).
bool validFlexBasis(const RefPtr<const CSSValue>& v) {
  if (!v) return false;
  if (v->is<CSSFunctionValue>() && v->to<CSSFunctionValue>().name() == FunctionName::FitContent) return false;
  if (isKeywordValue(v, Keyword::WebkitFillAvailable)) return false;
  return true;
}
RefPtr<const CSSValue> parseFlexBasis(TokenRange& r, const ParserContext& ctx) {
  RefPtr<const CSSValue> v = viaGrammar(PropertyId::FlexBasis, r, ctx);
  return validFlexBasis(v) ? v : nullptr;
}

// Flexbox 1 §7.1 / Blink Flex::ParseShorthand: `none`, or up to three components: grow, shrink (numbers), and a
// basis; a third unitless 0 is the basis 0px. Omitted grow / shrink are 1, an omitted basis is 0%.
bool parseFlex(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> grow, shrink, basis;
  if (peekIdent(r, "none")) {
    r.consumeWhitespace();
    r.consume();
    grow = CSSNumericValue::create(0, Unit::Number);
    shrink = CSSNumericValue::create(0, Unit::Number);
    basis = kw(Keyword::Auto);
  } else {
    bool previousWasGrow = false;
    for (int index = 0; index < 3 && !atEnd(r); ++index) {
      bool wasGrow = previousWasGrow;
      previousWasGrow = false;
      if (RefPtr<const CSSValue> n = consume::number(r, ctx, ValueRange{0, INFINITY, false})) {
        if (!grow) {
          grow = n;
          previousWasGrow = true;
        } else if (!shrink && wasGrow) {
          shrink = n;
        } else if (n->is<CSSNumericValue>() && n->to<CSSNumericValue>().value() == 0 && !basis && shrink) {
          basis = CSSNumericValue::create(0, Unit::Px);   // a basis of 0 is only allowed after grow and shrink
        } else {
          return false;
        }
        continue;
      }
      if (basis) return false;
      TokenRange comp = component(r);
      basis = componentViaGrammar(PropertyId::FlexBasis, comp, ctx);
      if (!validFlexBasis(basis)) return false;
    }
    if (!atEnd(r) || (!grow && !basis)) return false;
    if (!grow) grow = CSSNumericValue::create(1, Unit::Number);
    if (!shrink) shrink = CSSNumericValue::create(1, Unit::Number);
    if (!basis) basis = CSSNumericValue::create(0, Unit::Percentage);
  }
  emit(out, PropertyId::Flex, important,
       {{PropertyId::FlexGrow, grow}, {PropertyId::FlexShrink, shrink}, {PropertyId::FlexBasis, basis}});
  return true;
}

// Blink serializes `flex` as grow shrink basis, always.
String serializeFlex(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  return joinParts({l.text(0), l.text(1), l.text(2)});
}

// Flexbox 1 §5.3: flex-flow: <'flex-direction'> || <'flex-wrap'>. A component equal to its initial value is marked
// implicit so the declaration-block serializer omits it while the computed (all explicit) form prints both.
bool parseFlexFlow(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> dir, wrap;
  for (int i = 0; i < 2 && !atEnd(r); ++i) {
    if (!dir) {
      if (auto v = consume::ident(r, {Keyword::Row, Keyword::RowReverse, Keyword::Column, Keyword::ColumnReverse})) {
        dir = v;
        continue;
      }
    }
    if (!wrap) {
      if (auto v = consume::ident(r, {Keyword::Nowrap, Keyword::Wrap, Keyword::WrapReverse})) {
        wrap = v;
        continue;
      }
    }
    return false;
  }
  if (!atEnd(r) || (!dir && !wrap)) return false;
  emit(out, PropertyId::FlexFlow, important,
       {{PropertyId::FlexDirection, dir, !dir || isKeywordValue(dir, Keyword::Row)},
        {PropertyId::FlexWrap, wrap, !wrap || isKeywordValue(wrap, Keyword::Nowrap)}});
  return true;
}
String serializeFlexFlow(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  std::vector<String> parts;
  for (size_t i = 0; i < 2; ++i)
    if (!l.implicit(i)) parts.push_back(l.text(i));
  return parts.empty() ? l.text(0) : joinParts(parts);
}

// ---------------------------------------------------------------------------------------------------------------
// Box alignment (CSS Box Alignment 3), gaps, multicol, fragmentation
// ---------------------------------------------------------------------------------------------------------------

// align-content takes `first baseline` but not `last baseline` in Chrome 156.
RefPtr<const CSSValue> parseAlignContent(TokenRange& r, const ParserContext& ctx) {
  RefPtr<const CSSValue> v = viaGrammar(PropertyId::AlignContent, r, ctx);
  if (v && v->is<CSSValueList>() && v->to<CSSValueList>().size() == 2 && v->to<CSSValueList>().items()[0] &&
      v->to<CSSValueList>().items()[0]->isKeyword(Keyword::Last))
    return nullptr;
  return v;
}

// place-content: a lone <baseline-position> gives justify-content `start` (Align 3 §5: the fallback alignment of
// baseline content alignment), as Chrome serializes `place-content: baseline` as `baseline start`.
bool parsePlaceContent(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  size_t mark = out.size();
  if (!expandShorthandGeneric(PropertyId::PlaceContent, r, ctx, important, out)) return false;
  r = TokenRange(r.base(), r.end(), r.end());
  CSSPropertyValue *align = nullptr, *justify = nullptr;
  for (size_t i = mark; i < out.size(); ++i) {
    if (out[i].id == PropertyId::AlignContent) align = &out[i];
    if (out[i].id == PropertyId::JustifyContent) justify = &out[i];
  }
  if (!align || !justify) return true;
  if (align->value->isKeyword(Keyword::Baseline) && justify->implicit) {
    justify->value = kw(Keyword::Start);
    justify->implicit = false;
  }
  if (align->value->is<CSSValueList>() && align->value->to<CSSValueList>().items()[0]->isKeyword(Keyword::Last)) {
    out.resize(mark);
    return false;   // `last baseline` is not a valid align-content in Chrome
  }
  return true;
}

// row-gap / column-gap: normal | <length-percentage [0,∞]> (Align 3 §8.1).
RefPtr<const CSSValue> parseGap(TokenRange& r, const ParserContext& ctx) {
  if (auto n = consume::ident(r, {Keyword::Normal})) return n;
  return consume::lengthPercentage(r, ctx, ValueRange{0, INFINITY, false});
}

// column-width: auto | <length [0,∞]> (Multicol 1 §3.1).
RefPtr<const CSSValue> parseColumnWidth(TokenRange& r, const ParserContext& ctx) {
  if (auto a = consume::ident(r, {Keyword::Auto})) return a;
  return consume::length(r, ctx, ValueRange{0, INFINITY, false});
}

// columns: <'column-width'> || <'column-count'> (Multicol 1 §4); `auto` fills whichever longhand is still free.
bool parseColumns(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> width, count;
  bool widthAuto = false, countAuto = false;
  for (int i = 0; i < 2 && !atEnd(r); ++i) {
    if (peekIdent(r, "auto")) {
      r.consumeWhitespace();
      r.consume();
      if (!widthAuto && !width) widthAuto = true;
      else if (!countAuto && !count) countAuto = true;
      else return false;
      continue;
    }
    if (!count) {
      TokenRange save = r;
      if (auto c = consume::integer(r, ctx, ValueRange{1, INFINITY, true})) {
        count = c;
        continue;
      }
      r = save;
    }
    if (!width) {
      if (auto w = consume::length(r, ctx, ValueRange{0, INFINITY, false})) {
        width = w;
        continue;
      }
    }
    return false;
  }
  if (!atEnd(r) || (!width && !count && !widthAuto && !countAuto)) return false;
  emit(out, PropertyId::Columns, important,
       {{PropertyId::ColumnWidth, width ? width : kw(Keyword::Auto), !width},
        {PropertyId::ColumnCount, count ? count : kw(Keyword::Auto), !count}});
  return true;
}
String serializeColumns(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  std::vector<String> parts;
  if (!l.at(0).isKeyword(Keyword::Auto)) parts.push_back(l.text(0));
  if (!l.at(1).isKeyword(Keyword::Auto)) parts.push_back(l.text(1));
  return parts.empty() ? String("auto") : joinParts(parts);
}

// column-rule: <'column-rule-width'> || <'column-rule-style'> || <'column-rule-color'> (Multicol 1 §5.4). The longhands
// are list-valued in Chrome 156 (CSS Gaps), so the generic expansion cannot place the components; this keeps the
// single-value forms.
bool parseColumnRule(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> width, style, color;
  for (int i = 0; i < 3 && !atEnd(r); ++i) {
    TokenRange save = r;
    if (!width) {
      if ((width = consume::ident(r, {Keyword::Thin, Keyword::Medium, Keyword::Thick}))) continue;
      if ((width = consume::length(r, ctx, ValueRange{0, INFINITY, false}))) continue;
      r = save;
    }
    if (!style && (style = consume::ident(r, {Keyword::None, Keyword::Hidden, Keyword::Dotted, Keyword::Dashed,
                                              Keyword::Solid, Keyword::Double, Keyword::Groove, Keyword::Ridge,
                                              Keyword::Inset, Keyword::Outset})))
      continue;
    if (!color && (color = consume::color(r, ctx, ctx.quirks()))) continue;
    return false;
  }
  if (!atEnd(r) || (!width && !style && !color)) return false;
  emit(out, PropertyId::ColumnRule, important,
       {{PropertyId::ColumnRuleWidth, width, !width}, {PropertyId::ColumnRuleStyle, style, !style},
        {PropertyId::ColumnRuleColor, color, !color}});
  return true;
}

// Blink serializes the column-rule shorthand in width, style, color order and omits initial values (`none` alone is
// `medium`).
String serializeColumnRule(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  const PropertyId ids[3] = {PropertyId::ColumnRuleWidth, PropertyId::ColumnRuleStyle, PropertyId::ColumnRuleColor};
  std::vector<String> parts;
  String first;
  for (PropertyId id : ids) {
    for (size_t i = 0; i < l.v.size(); ++i) {
      if (l.v[i]->id != id) continue;
      if (first.isNull()) first = l.text(i);
      if (!l.implicit(i) && !equalsInitial(id, l.at(i))) parts.push_back(l.text(i));
    }
  }
  return parts.empty() ? (first.isNull() ? String::emptyString() : first) : joinParts(parts);
}

// ---------------------------------------------------------------------------------------------------------------
// Lists, counters (CSS Lists 3, CSS Counter Styles 3)
// ---------------------------------------------------------------------------------------------------------------

// symbols() (Counter Styles 3 §3.1.4): symbols( <symbols-type>? [ <string> | <image> ]+ ); Chrome supports string
// symbols only, needs two or more for alphabetic and numeric, and drops the default type `symbolic`.
RefPtr<const CSSValue> parseSymbols(TokenRange& r) {
  TokenRange save = r;
  r.consumeWhitespace();
  if (r.atEnd() || r.peek().type != TokenType::Function || !identEquals(r.peek().value, "symbols")) return nullptr;
  TokenRange args = r.consumeBlock();
  Keyword type = Keyword::Symbolic;
  bool typeWritten = false;
  if (auto t = consume::ident(args, {Keyword::Cyclic, Keyword::Numeric, Keyword::Alphabetic, Keyword::Symbolic,
                                     Keyword::Fixed})) {
    type = t->to<CSSKeywordValue>().keyword();
    typeWritten = true;
  }
  CSSValueVector items;
  if (typeWritten && type != Keyword::Symbolic) items.push_back(kw(type));
  size_t symbols = 0;
  while (!atEnd(args)) {
    RefPtr<const CSSValue> s = consume::string(args);
    if (!s) {
      r = save;
      return nullptr;
    }
    items.push_back(s);
    ++symbols;
  }
  size_t minimum = type == Keyword::Alphabetic || type == Keyword::Numeric ? 2 : 1;
  if (symbols < minimum) {
    r = save;
    return nullptr;
  }
  return CSSFunctionValue::create(FunctionName::Symbols, std::move(items), CSSValueList::Separator::Space);
}

// <counter-style> = <counter-style-name> | symbols(); `decimal` handled by callers that drop it.
RefPtr<const CSSValue> parseCounterStyle(TokenRange& r) {
  if (RefPtr<const CSSValue> s = parseSymbols(r)) return s;
  if (peekIdent(r, "default")) return nullptr;   // reserved for @counter-style descriptors
  return consume::counterStyleName(r);
}

// list-style-type: <counter-style> | <string> | none (Lists 3 §3.1).
RefPtr<const CSSValue> parseListStyleType(TokenRange& r, const ParserContext&) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  if (auto s = consume::string(r)) return s;
  return parseCounterStyle(r);
}

// list-style: <'list-style-position'> || <'list-style-image'> || <'list-style-type'> (Lists 3 §3.4), following
// Blink: a first `none` fills image or type, a second one fills the other; a lone `none` is type `none` with the
// image implicitly none. Omitted components are implicit; explicit ones (even initial) are serialized.
bool parseListStyle(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> position, image, type;
  int nones = 0;
  while (!atEnd(r)) {
    if (peekIdent(r, "none")) {
      r.consumeWhitespace();
      r.consume();
      if (++nones > 2) return false;
      continue;
    }
    if (!position) {
      if (auto p = consume::ident(r, {Keyword::Inside, Keyword::Outside})) {
        position = p;
        continue;
      }
    }
    if (!image) {
      TokenRange save = r;
      if (auto i = consume::image(r, ctx)) {
        image = i;
        continue;
      }
      r = save;
    }
    if (!type) {
      TokenRange save = r;
      if (auto t = consume::string(r)) { type = t; continue; }
      r = save;
      if (auto t = parseCounterStyle(r)) { type = t; continue; }
      r = save;
    }
    return false;
  }
  bool imageImplicit = false;
  if (nones) {
    if (image && type) return false;
    if (nones == 2 && (image || type)) return false;
    if (nones == 2) {
      image = type = kw(Keyword::None);
    } else if (image) {
      type = kw(Keyword::None);
    } else if (type) {
      image = kw(Keyword::None);
    } else {
      type = kw(Keyword::None);
      image = kw(Keyword::None);
      imageImplicit = true;
    }
  }
  emit(out, PropertyId::ListStyle, important,
       {{PropertyId::ListStylePosition, position, !position},
        {PropertyId::ListStyleImage, image, !image || imageImplicit},
        {PropertyId::ListStyleType, type, !type}});
  return true;
}
String serializeListStyle(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  std::vector<String> parts;
  for (size_t i = 0; i < 3; ++i)
    if (!l.implicit(i)) parts.push_back(l.text(i));
  return parts.empty() ? String("outside") : joinParts(parts);
}

// counter-reset / counter-increment / counter-set: [ <counter-name> <integer>? ]+ | none (Lists 3 §4.3). The value
// is made explicit (`a` -> `a 0`, `a` -> `a 1` for counter-increment) as Chrome serializes it; integers clamp to int32.
RefPtr<const CSSValue> parseCounterDirectives(TokenRange& r, const ParserContext& ctx, int defaultValue) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  CSSValueVector items;
  while (!atEnd(r)) {
    RefPtr<const CSSValue> name = consume::customIdent(r, {Keyword::None});
    if (!name) return nullptr;
    items.push_back(name);
    TokenRange save = r;
    RefPtr<const CSSValue> v = clampedInteger(r, ctx, -INFINITY, INFINITY);
    if (!v) r = save;
    items.push_back(v ? v : RefPtr<const CSSValue>(CSSNumericValue::create(defaultValue, Unit::Integer)));
  }
  if (items.empty()) return nullptr;
  return spaceList(std::move(items));
}
RefPtr<const CSSValue> parseCounterReset(TokenRange& r, const ParserContext& c) { return parseCounterDirectives(r, c, 0); }
RefPtr<const CSSValue> parseCounterIncrement(TokenRange& r, const ParserContext& c) { return parseCounterDirectives(r, c, 1); }

// ---------------------------------------------------------------------------------------------------------------
// content (CSS Content 3 §2)
// ---------------------------------------------------------------------------------------------------------------

// counter( <custom-ident>, <counter-style>? ) and counters( <custom-ident>, <string>, <counter-style>? ); a style of
// `decimal` is dropped as Chrome does.
RefPtr<const CSSValue> parseCounterFunction(TokenRange& r) {
  r.consumeWhitespace();
  if (r.atEnd() || r.peek().type != TokenType::Function) return nullptr;
  bool counters = identEquals(r.peek().value, "counters");
  if (!counters && !identEquals(r.peek().value, "counter")) return nullptr;
  TokenRange args = r.consumeBlock();
  CSSValueVector items;
  RefPtr<const CSSValue> name = consume::customIdent(args);
  if (!name) return nullptr;
  items.push_back(name);
  auto comma = [&] {
    args.consumeWhitespace();
    if (args.atEnd() || args.peek().type != TokenType::Comma) return false;
    args.consume();
    return true;
  };
  if (counters) {
    if (!comma()) return nullptr;
    RefPtr<const CSSValue> sep = consume::string(args);
    if (!sep) return nullptr;
    items.push_back(sep);
  }
  if (comma()) {
    RefPtr<const CSSValue> style = consume::ident(args, {Keyword::None});
    if (!style) style = parseCounterStyle(args);
    if (!style) return nullptr;
    if (!isKeywordValue(style, Keyword::Decimal)) items.push_back(style);
  }
  if (!atEnd(args)) return nullptr;
  return CSSFunctionValue::create(counters ? FunctionName::Counters : FunctionName::Counter, std::move(items));
}

// One <content-list> item Chrome supports: <string> | <image> | <counter> | <quote>.
RefPtr<const CSSValue> parseContentItem(TokenRange& r, const ParserContext& ctx, bool altOnly) {
  TokenRange save = r;
  if (auto s = consume::string(r)) return s;
  if (auto c = parseCounterFunction(r)) return c;
  r = save;
  if (altOnly) return nullptr;
  if (auto q = consume::ident(r, {Keyword::OpenQuote, Keyword::CloseQuote, Keyword::NoOpenQuote, Keyword::NoCloseQuote}))
    return q;
  if (auto i = consume::image(r, ctx)) return i;
  r = save;
  return nullptr;
}

// content: normal | none | [ <content-replacement> | <content-list> ] [ / <alt-text> ]? .
RefPtr<const CSSValue> parseContent(TokenRange& r, const ParserContext& ctx) {
  r.consumeWhitespace();
  if (ctx.isUA() && !r.atEnd() && r.peek().type == TokenType::Function && identEquals(r.peek().value, "-internal-auto-base")) {
    // UA sheets: -internal-auto-base(<base-appearance value>, <auto-appearance value>) (css.md §6).
    TokenRange args = r.consumeBlock();
    std::vector<TokenRange> parts = splitComma(args);
    if (parts.size() != 2) return nullptr;
    RefPtr<const CSSValue> a = parseLonghandValue(PropertyId::Content, parts[0], ctx);   // CSS-wide keywords allowed
    RefPtr<const CSSValue> b = parseLonghandValue(PropertyId::Content, parts[1], ctx);
    if (!a || !b) return nullptr;
    r = TokenRange(r.base(), r.end(), r.end());
    return CSSFunctionValue::create(FunctionName::InternalAutoBase, {a, b});
  }
  if (auto n = consume::ident(r, {Keyword::Normal, Keyword::None})) return n;
  CSSValueVector items, alt;
  while (!atEnd(r) && !peekDelim(r, '/')) {
    RefPtr<const CSSValue> v = parseContentItem(r, ctx, false);
    if (!v) return nullptr;
    items.push_back(v);
  }
  if (items.empty()) return nullptr;
  RefPtr<const CSSValue> list = items.size() == 1 ? items[0] : spaceList(std::move(items));
  if (!peekDelim(r, '/')) return list;
  r.consumeWhitespace();
  r.consume();
  while (!atEnd(r)) {
    RefPtr<const CSSValue> v = parseContentItem(r, ctx, true);
    if (!v) return nullptr;
    alt.push_back(v);
  }
  if (alt.empty()) return nullptr;
  return CSSValueList::create(CSSValueList::Separator::Slash,
                              {list, alt.size() == 1 ? alt[0] : spaceList(std::move(alt))});
}

// ---------------------------------------------------------------------------------------------------------------
// Grid (CSS Grid 2 §7-§8)
// ---------------------------------------------------------------------------------------------------------------

bool isLengthPercentage(const CSSValue& v) {
  if (v.is<CSSCalcValue>()) return true;
  if (!v.is<CSSNumericValue>()) return false;
  Unit u = v.to<CSSNumericValue>().unit();
  return u != Unit::Fr && u != Unit::Number && u != Unit::Integer;
}
bool isFlex(const CSSValue& v) { return v.is<CSSNumericValue>() && v.to<CSSNumericValue>().unit() == Unit::Fr; }

// <track-breadth> (or <inflexible-breadth> without <flex>).
RefPtr<const CSSValue> parseBreadth(TokenRange& r, const ParserContext& ctx, bool allowFlex) {
  r.consumeWhitespace();
  if (!r.atEnd() && r.peek().type == TokenType::Dimension && identEquals(r.peek().unit, "fr")) {
    if (!allowFlex || r.peek().number < 0) return nullptr;
    RefPtr<const CSSValue> v = CSSNumericValue::create(r.peek().number, Unit::Fr);
    r.consume();
    return v;
  }
  if (auto k = consume::ident(r, {Keyword::Auto, Keyword::MinContent, Keyword::MaxContent})) return k;
  return consume::lengthPercentage(r, ctx, ValueRange{0, INFINITY, false});
}

// <track-size> = <track-breadth> | minmax( <inflexible-breadth>, <track-breadth> ) | fit-content( <length-percentage> ).
RefPtr<const CSSValue> parseTrackSize(TokenRange& r, const ParserContext& ctx) {
  r.consumeWhitespace();
  if (!r.atEnd() && r.peek().type == TokenType::Function) {
    bool isMinmax = identEquals(r.peek().value, "minmax");
    bool isFit = identEquals(r.peek().value, "fit-content");
    if (isMinmax || isFit) {
      TokenRange args = r.consumeBlock();
      if (isFit) {
        RefPtr<const CSSValue> lp = consume::lengthPercentage(args, ctx, ValueRange{0, INFINITY, false});
        if (!lp || !atEnd(args)) return nullptr;
        return CSSFunctionValue::create(FunctionName::FitContent, {lp});
      }
      RefPtr<const CSSValue> min = parseBreadth(args, ctx, false);
      args.consumeWhitespace();
      if (!min || args.atEnd() || args.peek().type != TokenType::Comma) return nullptr;
      args.consume();
      RefPtr<const CSSValue> max = parseBreadth(args, ctx, true);
      if (!max || !atEnd(args)) return nullptr;
      return CSSFunctionValue::create(FunctionName::Minmax, {min, max});
    }
  }
  return parseBreadth(r, ctx, true);
}

// <fixed-size> (Grid 2 §7.2.3.2): the only sizes allowed beside an auto repeat.
bool isFixedSize(const CSSValue& v) {
  if (isLengthPercentage(v)) return true;
  if (!v.is<CSSFunctionValue>() || v.to<CSSFunctionValue>().name() != FunctionName::Minmax) return false;
  const auto& a = v.to<CSSFunctionValue>().items();
  return a.size() == 2 && (isLengthPercentage(*a[0]) || (!isFlex(*a[0]) && isLengthPercentage(*a[1])));
}

struct TrackListOptions {
  bool allowAutoRepeat = true;
  bool allowSubgridAndNone = true;
};

// Parses the items of a track list into `items`; `repeatDepth` > 0 inside repeat(). Sets `sawAuto` for an auto repeat
// and `allFixed` to whether every track (including repeated ones) is a <fixed-size>.
bool parseTrackItems(TokenRange& r, const ParserContext& ctx, bool insideRepeat, CSSValueVector& items, bool& sawAuto,
                     bool& allFixed, bool stopAtSlash, bool noRepeat = false) {
  bool lastWasNames = false;
  size_t tracks = 0;
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd() || (stopAtSlash && r.peek().isDelim('/'))) break;
    const Token& t = r.peek();
    if (t.type == TokenType::LeftBracket) {
      if (lastWasNames) return false;   // two adjacent <line-names> are not a <track-list>
      RefPtr<const CSSValue> names = consume::lineNames(r);
      if (!names) return false;
      if (!names->to<CSSGridLineNamesValue>().names().empty()) {   // `[]` carries nothing (Chrome drops it)
        items.push_back(names);
        lastWasNames = true;
      }
      continue;
    }
    if (t.type == TokenType::Function && identEquals(t.value, "repeat")) {
      if (insideRepeat || noRepeat) return false;
      TokenRange args = r.consumeBlock();
      args.consumeWhitespace();
      CSSGridRepeatValue::Mode mode = CSSGridRepeatValue::Mode::Count;
      int count = 1;
      if (peekIdent(args, "auto-fill") || peekIdent(args, "auto-fit")) {
        mode = identEquals(args.peek().value, "auto-fill") ? CSSGridRepeatValue::Mode::AutoFill
                                                            : CSSGridRepeatValue::Mode::AutoFit;
        args.consume();
      } else {
        RefPtr<const CSSValue> n = consume::integer(args, ctx, ValueRange{1, INFINITY, true});
        if (!n) return false;
        double c = 1;
        if (n->is<CSSNumericValue>()) c = n->to<CSSNumericValue>().value();
        else if (n->is<CSSCalcValue>()) c = std::round(evaluateContextFree(n->to<CSSCalcValue>().root()).value_or(1));
        count = static_cast<int>(std::clamp(c, 1.0, 10000.0));
      }
      args.consumeWhitespace();
      if (args.atEnd() || args.peek().type != TokenType::Comma) return false;
      args.consume();
      CSSValueVector inner;
      bool innerAuto = false, innerFixed = true;
      if (!parseTrackItems(args, ctx, true, inner, innerAuto, innerFixed, false)) return false;
      size_t innerTracks = 0;
      for (const auto& i : inner) innerTracks += !i->is<CSSGridLineNamesValue>();
      if (!innerTracks) return false;
      if (mode != CSSGridRepeatValue::Mode::Count) {
        if (sawAuto || !innerFixed) return false;   // one auto repeat; only fixed sizes inside it
        sawAuto = true;
      }
      allFixed = allFixed && innerFixed;
      items.push_back(CSSGridRepeatValue::create(
          mode, count, CSSValueList::create(CSSValueList::Separator::Space, std::move(inner))));
      lastWasNames = false;
      ++tracks;
      continue;
    }
    RefPtr<const CSSValue> size = parseTrackSize(r, ctx);
    if (!size) return false;
    allFixed = allFixed && isFixedSize(*size);
    items.push_back(size);
    lastWasNames = false;
    ++tracks;
  }
  return tracks > 0;
}

// grid-template-rows/-columns: none | <track-list> | <auto-track-list> | subgrid <line-name-list>? (Grid 2 §7.2, §9).
// `explicitOnly` is the <explicit-track-list> of the grid-template shorthand: no none, subgrid or auto repeat.
RefPtr<const CSSValue> parseTrackList(TokenRange& r, const ParserContext& ctx, bool stopAtSlash, bool explicitOnly) {
  r.consumeWhitespace();
  if (!explicitOnly) {
    if (peekIdent(r, "none")) {
      r.consume();
      return kw(Keyword::None);
    }
    if (peekIdent(r, "subgrid")) {
      r.consume();
      CSSValueVector items{kw(Keyword::Subgrid)};
      bool sawAutoRepeat = false;
      while (true) {
        r.consumeWhitespace();
        if (r.atEnd() || (stopAtSlash && r.peek().isDelim('/'))) break;
        if (r.peek().type == TokenType::LeftBracket) {
          RefPtr<const CSSValue> names = consume::lineNames(r);
          if (!names) return nullptr;
          items.push_back(names);
        } else if (r.peek().type == TokenType::Function && identEquals(r.peek().value, "repeat")) {
          TokenRange args = r.consumeBlock();
          CSSGridRepeatValue::Mode mode = CSSGridRepeatValue::Mode::Count;
          int count = 1;
          args.consumeWhitespace();
          if (peekIdent(args, "auto-fill")) {
            if (sawAutoRepeat) return nullptr;
            sawAutoRepeat = true;
            mode = CSSGridRepeatValue::Mode::AutoFill;
            args.consume();
          } else {
            RefPtr<const CSSValue> n = consume::integer(args, ctx, ValueRange{1, INFINITY, true});
            if (!n || !n->is<CSSNumericValue>()) return nullptr;
            count = static_cast<int>(std::clamp(n->to<CSSNumericValue>().value(), 1.0, 10000.0));
          }
          args.consumeWhitespace();
          if (args.atEnd() || args.peek().type != TokenType::Comma) return nullptr;
          args.consume();
          CSSValueVector inner;
          while (!atEnd(args)) {
            RefPtr<const CSSValue> names = consume::lineNames(args);
            if (!names) return nullptr;
            inner.push_back(names);
          }
          if (inner.empty()) return nullptr;
          items.push_back(CSSGridRepeatValue::create(
              mode, count, CSSValueList::create(CSSValueList::Separator::Space, std::move(inner))));
        } else {
          return nullptr;
        }
      }
      return spaceList(std::move(items));
    }
  }
  CSSValueVector items;
  bool sawAuto = false, allFixed = true;
  if (!parseTrackItems(r, ctx, false, items, sawAuto, allFixed, stopAtSlash, explicitOnly)) return nullptr;
  if (sawAuto && (explicitOnly || !allFixed)) return nullptr;
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

RefPtr<const CSSValue> parseGridTemplateTracks(TokenRange& r, const ParserContext& ctx) {
  return parseTrackList(r, ctx, false, false);
}

// grid-auto-columns / grid-auto-rows: <track-size>+ (Grid 2 §7.6).
RefPtr<const CSSValue> parseGridAutoTracks(TokenRange& r, const ParserContext& ctx) {
  CSSValueVector items;
  while (!atEnd(r)) {
    RefPtr<const CSSValue> s = parseTrackSize(r, ctx);
    if (!s) return nullptr;
    items.push_back(s);
  }
  if (items.empty()) return nullptr;
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

// grid-auto-flow: [ row | column ] || dense (Grid 2 §7.7); `row` is the default direction and is omitted.
RefPtr<const CSSValue> parseGridAutoFlow(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> dir, dense;
  for (int i = 0; i < 2 && !atEnd(r); ++i) {
    if (!dir) {
      if (auto d = consume::ident(r, {Keyword::Row, Keyword::Column})) {
        dir = d;
        continue;
      }
    }
    if (!dense) {
      if (auto d = consume::ident(r, {Keyword::Dense})) {
        dense = d;
        continue;
      }
    }
    return nullptr;
  }
  if (!dir && !dense) return nullptr;
  if (dir && dense) return dir->isKeyword(Keyword::Row) ? kw(Keyword::Dense) : spaceList({dir, kw(Keyword::Dense)});
  if (dense) return kw(Keyword::Dense);
  return dir;
}

// grid-template-areas: none | <string>+ (Grid 2 §7.3). Each string is a row of cell tokens: names (ident code points)
// and runs of `.` (null cells). Every row has the same number of cells and each named area is a rectangle.
RefPtr<const CSSValue> buildAreas(const std::vector<std::vector<AtomicString>>& rows) {
  if (rows.empty() || rows[0].empty()) return nullptr;
  for (const auto& row : rows)
    if (row.size() != rows[0].size()) return nullptr;
  // One pass: each name's bounding box and cell count; the area is a rectangle iff the box holds exactly that many
  // cells (linear in the number of cells, whatever the number of names).
  struct Box { size_t y0, y1, x0, x1, cells; };
  std::unordered_map<AtomicString, Box> boxes;
  std::vector<AtomicString> order;
  for (size_t y = 0; y < rows.size(); ++y) {
    for (size_t x = 0; x < rows[y].size(); ++x) {
      const AtomicString& name = rows[y][x];
      if (name.isNull()) continue;
      auto [it, fresh] = boxes.try_emplace(name, Box{y, y, x, x, 0});
      if (fresh) order.push_back(name);
      Box& b = it->second;
      b.y1 = y;                                   // rows grow downward
      b.x0 = std::min(b.x0, x);
      b.x1 = std::max(b.x1, x);
      ++b.cells;
    }
  }
  std::vector<CSSGridTemplateAreasValue::Area> areas;
  for (const AtomicString& name : order) {
    const Box& b = boxes[name];
    if ((b.y1 - b.y0 + 1) * (b.x1 - b.x0 + 1) != b.cells) return nullptr;
    areas.push_back({name, uint32_t(b.y0 + 1), uint32_t(b.y1 + 2), uint32_t(b.x0 + 1), uint32_t(b.x1 + 2)});
  }
  return CSSGridTemplateAreasValue::create(rows, std::move(areas));
}

bool isNameCodePoint(char16_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c >= 0x80;
}
bool splitAreaRow(StringView s, std::vector<AtomicString>& cells) {
  size_t i = 0;
  while (i < s.size()) {
    char16_t c = s[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
      ++i;
    } else if (c == '.') {
      while (i < s.size() && s[i] == '.') ++i;
      cells.push_back(AtomicString());
    } else if (isNameCodePoint(c)) {
      size_t j = i;
      while (j < s.size() && isNameCodePoint(s[j])) ++j;
      cells.push_back(AtomicString(s.substr(i, j - i)));
      i = j;
    } else {
      return false;
    }
  }
  return true;
}
// Consumes consecutive <string>s as area rows; null when there is none or one is malformed.
bool consumeAreaRows(TokenRange& r, std::vector<std::vector<AtomicString>>& rows) {
  r.consumeWhitespace();
  if (r.atEnd() || r.peek().type != TokenType::String) return false;
  while (!r.atEnd() && r.peek().type == TokenType::String) {
    std::vector<AtomicString> cells;
    if (!splitAreaRow(r.peek().value, cells) || cells.empty()) return false;
    rows.push_back(std::move(cells));
    r.consume();
    r.consumeWhitespace();
  }
  return true;
}
RefPtr<const CSSValue> parseGridTemplateAreas(TokenRange& r, const ParserContext&) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  std::vector<std::vector<AtomicString>> rows;
  if (!consumeAreaRows(r, rows) || !atEnd(r)) return nullptr;
  return buildAreas(rows);
}

// <grid-line> (Grid 2 §8.3): auto | <custom-ident> | [ <integer> && <custom-ident>? ] | [ span && [ <integer> ||
// <custom-ident> ] ], components in any order; serialized as Blink does: `2 a`, `span 2 a`. Integers are non-zero
// (spans positive) and clamped to int32.
RefPtr<const CSSValue> parseGridLine(TokenRange& r, const ParserContext& ctx) {
  if (auto a = consume::ident(r, {Keyword::Auto})) return a;
  bool span = false;
  RefPtr<const CSSValue> n, name;
  for (int i = 0; i < 3 && !atEnd(r); ++i) {
    if (!span && peekIdent(r, "span")) {
      r.consumeWhitespace();
      r.consume();
      span = true;
      continue;
    }
    if (!n) {
      TokenRange save = r;
      if ((n = consume::integer(r, ctx, ValueRange{}))) {
        if (n->is<CSSNumericValue>()) {
          double v = n->to<CSSNumericValue>().value();
          if (v == 0) return nullptr;
          n = CSSNumericValue::create(std::clamp(v, -2147483648.0, 2147483647.0), Unit::Integer);
        }
        continue;
      }
      r = save;
    }
    if (!name && (name = consume::customIdent(r, {Keyword::Span, Keyword::Auto}))) continue;
    return nullptr;
  }
  if (!atEnd(r)) return nullptr;
  if (span) {
    if (!n && !name) return nullptr;
    if (n && n->is<CSSNumericValue>() && n->to<CSSNumericValue>().value() < 1) return nullptr;
    CSSValueVector items{kw(Keyword::Span)};
    if (n) items.push_back(n);
    if (name) items.push_back(name);
    return spaceList(std::move(items));
  }
  if (n && name) return spaceList({n, name});
  return n ? n : name;
}
RefPtr<const CSSValue> parseGridLineLonghand(TokenRange& r, const ParserContext& ctx) { return parseGridLine(r, ctx); }

bool isNamedOnly(const CSSValue& v) { return v.is<CSSCustomIdentValue>(); }

// grid-row / grid-column / grid-area (Grid 2 §8.4): `/`-separated <grid-line>s; an omitted end takes the start's
// ident, else `auto`; an omitted grid-column-start takes grid-row-start's ident, else `auto`.
bool parseGridPlacement(PropertyId shorthand, TokenRange& r, const ParserContext& ctx, bool important,
                        std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> parts = splitSlash(r);
  size_t maxParts = shorthand == PropertyId::GridArea ? 4 : 2;
  if (parts.size() > maxParts) return false;
  std::vector<RefPtr<const CSSValue>> lines;
  for (TokenRange p : parts) {
    if (p.atEnd()) return false;
    RefPtr<const CSSValue> v = parseGridLine(p, ctx);
    if (!v || !atEnd(p)) return false;
    lines.push_back(v);
  }
  r = TokenRange(r.base(), r.end(), r.end());
  auto fallback = [&](const RefPtr<const CSSValue>& of) { return of && isNamedOnly(*of) ? of : kw(Keyword::Auto); };
  if (shorthand == PropertyId::GridArea) {
    RefPtr<const CSSValue> rs = lines[0];
    RefPtr<const CSSValue> cs = lines.size() > 1 ? lines[1] : fallback(rs);
    RefPtr<const CSSValue> re = lines.size() > 2 ? lines[2] : fallback(rs);
    RefPtr<const CSSValue> ce = lines.size() > 3 ? lines[3] : fallback(cs);
    emit(out, shorthand, important,
         {{PropertyId::GridRowStart, rs}, {PropertyId::GridColumnStart, cs, lines.size() < 2},
          {PropertyId::GridRowEnd, re, lines.size() < 3}, {PropertyId::GridColumnEnd, ce, lines.size() < 4}});
    return true;
  }
  bool row = shorthand == PropertyId::GridRow;
  RefPtr<const CSSValue> end = lines.size() > 1 ? lines[1] : fallback(lines[0]);
  emit(out, shorthand, important,
       {{row ? PropertyId::GridRowStart : PropertyId::GridColumnStart, lines[0]},
        {row ? PropertyId::GridRowEnd : PropertyId::GridColumnEnd, end, lines.size() < 2}});
  return true;
}
bool parseGridRow(TokenRange& r, const ParserContext& c, bool i, std::vector<CSSPropertyValue>& o) {
  return parseGridPlacement(PropertyId::GridRow, r, c, i, o);
}
bool parseGridColumn(TokenRange& r, const ParserContext& c, bool i, std::vector<CSSPropertyValue>& o) {
  return parseGridPlacement(PropertyId::GridColumn, r, c, i, o);
}
bool parseGridArea(TokenRange& r, const ParserContext& c, bool i, std::vector<CSSPropertyValue>& o) {
  return parseGridPlacement(PropertyId::GridArea, r, c, i, o);
}

// Serialization: trailing components equal to the default derived from the first are dropped, in order (Grid 2 §8.4).
String serializeGridPlacement(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  auto defaultFor = [&](size_t of, size_t i) -> String {
    return isNamedOnly(l.at(of)) ? l.text(of) : String("auto");
  };
  std::vector<String> parts;
  if (shorthand == PropertyId::GridArea) {
    // longhands: row-start, column-start, row-end, column-end
    parts = {l.text(0), l.text(1), l.text(2), l.text(3)};
    if (parts[3] == defaultFor(1, 3)) {
      parts.pop_back();
      if (parts[2] == defaultFor(0, 2)) {
        parts.pop_back();
        if (parts[1] == defaultFor(0, 1)) parts.pop_back();
      }
    }
  } else {
    parts = {l.text(0), l.text(1)};
    if (parts[1] == defaultFor(0, 1)) parts.pop_back();
  }
  return joinParts(parts, " / ");
}

// Rows of a grid-template area form: [ <line-names>? <string> <track-size>? <line-names>? ]+ (Grid 2 §7.4).
struct TemplateRows {
  CSSValueVector rowItems;                 // the grid-template-rows value items (names merged between rows)
  std::vector<std::vector<AtomicString>> cells;
};
bool parseTemplateRows(TokenRange& r, const ParserContext& ctx, TemplateRows& out) {
  std::vector<AtomicString> pendingNames;
  auto flushNames = [&]() {
    if (!pendingNames.empty()) out.rowItems.push_back(CSSGridLineNamesValue::create(pendingNames));
    pendingNames.clear();
  };
  // At most one <line-names> group at each position (two adjacent ones are not a valid <track-list>).
  auto takeNames = [&]() -> bool {
    r.consumeWhitespace();
    if (!r.atEnd() && r.peek().type == TokenType::LeftBracket) {
      RefPtr<const CSSValue> n = consume::lineNames(r);
      if (!n) return false;
      for (const auto& a : n->to<CSSGridLineNamesValue>().names()) pendingNames.push_back(a);
      r.consumeWhitespace();
    }
    return true;
  };
  size_t rows = 0;
  while (true) {
    if (!takeNames()) return false;
    if (r.atEnd() || r.peek().type != TokenType::String) break;
    std::vector<AtomicString> cells;
    if (!splitAreaRow(r.peek().value, cells) || cells.empty()) return false;
    r.consume();
    out.cells.push_back(std::move(cells));
    ++rows;
    flushNames();
    r.consumeWhitespace();
    RefPtr<const CSSValue> size;
    if (!r.atEnd() && r.peek().type != TokenType::LeftBracket && r.peek().type != TokenType::String &&
        !r.peek().isDelim('/')) {
      size = parseTrackSize(r, ctx);
      if (!size) return false;
    }
    out.rowItems.push_back(size ? size : kw(Keyword::Auto));
    if (!takeNames()) return false;   // names after the row's size
  }
  flushNames();
  return rows > 0;
}

// grid-template: none | [ <'grid-template-rows'> / <'grid-template-columns'> ] | [ <line-names>? <string>
// <track-size>? <line-names>? ]+ [ / <explicit-track-list> ]? (Grid 2 §7.4). `slashEnd` accepts a `grid` shorthand
// prefix: the parsing stops at a `/` that does not start the columns (used by parseGrid).
bool parseGridTemplateInto(TokenRange& r, const ParserContext& ctx, RefPtr<const CSSValue>& rows,
                           RefPtr<const CSSValue>& cols, RefPtr<const CSSValue>& areas) {
  r.consumeWhitespace();
  if (peekIdent(r, "none") && atEnd([&] { TokenRange c = r; c.consume(); return c; }())) {
    r.consume();
    rows = cols = kw(Keyword::None);
    areas = kw(Keyword::None);
    return true;
  }
  // The area form has a <string> before the `/`.
  bool hasString = false;
  for (const Token* t = r.begin(); t < r.end(); ++t) {
    if (t->isDelim('/') ) break;
    hasString |= t->type == TokenType::String;
    if (t->opensBlock()) t = r.base() + t->blockEnd;
  }
  if (!hasString) {
    std::vector<TokenRange> parts = splitSlash(r);
    if (parts.size() != 2) return false;
    rows = parseTrackList(parts[0], ctx, false, false);
    cols = rows ? parseTrackList(parts[1], ctx, false, false) : nullptr;
    if (!rows || !cols || !atEnd(parts[0]) || !atEnd(parts[1])) return false;
    areas = kw(Keyword::None);
    r = TokenRange(r.base(), r.end(), r.end());
    return true;
  }
  TemplateRows tr;
  if (!parseTemplateRows(r, ctx, tr)) return false;
  areas = buildAreas(tr.cells);
  if (!areas) return false;
  rows = tr.rowItems.size() == 1 ? tr.rowItems[0] : spaceList(std::move(tr.rowItems));
  r.consumeWhitespace();
  if (r.atEnd()) {
    cols = kw(Keyword::None);
    return true;
  }
  if (!r.peek().isDelim('/')) return false;
  r.consume();
  cols = parseTrackList(r, ctx, false, true);
  return cols && atEnd(r);
}

bool parseGridTemplate(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> rows, cols, areas;
  if (!parseGridTemplateInto(r, ctx, rows, cols, areas) || !atEnd(r)) return false;
  emit(out, PropertyId::GridTemplate, important,
       {{PropertyId::GridTemplateRows, rows}, {PropertyId::GridTemplateColumns, cols},
        {PropertyId::GridTemplateAreas, areas}});
  return true;
}

// The rows of a track list value as the (size-or-null, names) pairs a template-areas serialization needs. Returns
// false when the list is not a plain explicit list of exactly `rowCount` tracks (no repeat(), subgrid, none).
bool explicitTracks(const CSSValue& v, size_t rowCount, std::vector<std::vector<String>>& lineNames,
                    std::vector<String>& sizes) {
  if (v.isKeyword(Keyword::None)) return false;
  CSSValueVector one;
  const CSSValueVector* items = &one;
  if (v.is<CSSValueList>()) items = &v.to<CSSValueList>().items();
  else one.push_back(RefPtr<const CSSValue>(&v));
  lineNames.assign(1, {});
  for (const auto& item : *items) {
    if (item->is<CSSGridRepeatValue>() || item->isKeyword(Keyword::Subgrid)) return false;
    if (item->is<CSSGridLineNamesValue>()) {
      lineNames.back().push_back(item->cssText());
    } else {
      sizes.push_back(item->cssText());
      lineNames.emplace_back();
    }
  }
  return sizes.size() == rowCount;
}

// `grid-template` serialization (Grid 2 §7.4): `<rows> / <columns>`, or with areas the row strings interleaved with
// their sizes (`auto` omitted) and line names (merged between rows), then ` / <columns>`.
String serializeGridTemplateParts(const CSSValue& rows, const CSSValue& cols, const CSSValue& areas) {
  if (areas.isKeyword(Keyword::None)) {
    if (rows.isKeyword(Keyword::None) && cols.isKeyword(Keyword::None)) return "none";
    return rows.cssText() + " / " + cols.cssText();
  }
  const auto& a = areas.to<CSSGridTemplateAreasValue>();
  std::vector<std::vector<String>> names;
  std::vector<String> sizes;
  if (!explicitTracks(rows, a.rows().size(), names, sizes)) return String::emptyString();
  if (!cols.isKeyword(Keyword::None) && cols.is<CSSValueList>()) {
    for (const auto& i : cols.to<CSSValueList>().items())
      if (i->is<CSSGridRepeatValue>() && i->to<CSSGridRepeatValue>().mode() != CSSGridRepeatValue::Mode::Count)
        return String::emptyString();
  }
  StringBuilder b;
  auto emitNames = [&](size_t line) {
    if (names[line].empty()) return;
    // Names of one line merge into a single bracket group: `[b] [c]` -> `[b c]`.
    StringBuilder g;
    for (const String& n : names[line]) {
      if (g.length()) g.append(u' ');
      g.append(n.substring(1, n.length() - 2));
    }
    if (b.length()) b.append(u' ');
    b.append(u'[');
    b.append(g.releaseString());
    b.append(u']');
  };
  StringBuilder rowText;
  std::vector<String> rowStrings;
  {
    String all = a.cssText();   // "a b" "c d": split the quoted strings back out
    size_t i = 0;
    while (i < all.length()) {
      if (all[i] != '"') { ++i; continue; }
      size_t j = i + 1;
      while (j < all.length() && all[j] != '"') ++j;
      rowStrings.push_back(all.substring(i, j - i + 1));
      i = j + 1;
    }
  }
  if (rowStrings.size() != sizes.size()) return String::emptyString();
  for (size_t i = 0; i < sizes.size(); ++i) {
    emitNames(i);
    if (b.length()) b.append(u' ');
    b.append(rowStrings[i]);
    if (sizes[i] != "auto") {
      b.append(u' ');
      b.append(sizes[i]);
    }
  }
  emitNames(sizes.size());
  String text = b.releaseString();
  if (!cols.isKeyword(Keyword::None)) text = text + " / " + cols.cssText();
  return text;
}

String serializeGridTemplate(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  return serializeGridTemplateParts(l.at(0), l.at(1), l.at(2));
}

// grid: <'grid-template'> | <'grid-template-rows'> / [ auto-flow && dense? ] <'grid-auto-columns'>? |
//       [ auto-flow && dense? ] <'grid-auto-rows'>? / <'grid-template-columns'> (Grid 2 §7.8).
bool consumeAutoFlow(TokenRange& r, bool& dense) {
  bool sawFlow = false;
  dense = false;
  for (int i = 0; i < 2; ++i) {
    r.consumeWhitespace();
    if (!sawFlow && peekIdent(r, "auto-flow")) {
      sawFlow = true;
      r.consume();
    } else if (!dense && peekIdent(r, "dense")) {
      dense = true;
      r.consume();
    } else {
      break;
    }
  }
  return sawFlow;
}

bool parseGrid(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> parts = splitSlash(r);
  RefPtr<const CSSValue> none = kw(Keyword::None);
  // Auto-flow forms have exactly one `/`, with `auto-flow` on one side.
  if (parts.size() == 2) {
    TokenRange left = parts[0], right = parts[1];
    bool dense = false;
    TokenRange probe = left;
    if (consumeAutoFlow(probe, dense)) {   // [ auto-flow && dense? ] <'grid-auto-rows'>? / <'grid-template-columns'>
      left = probe;
      RefPtr<const CSSValue> autoRows;
      if (!atEnd(left)) {
        autoRows = parseGridAutoTracks(left, ctx);
        if (!autoRows || !atEnd(left)) return false;
      }
      RefPtr<const CSSValue> cols = parseTrackList(right, ctx, false, false);
      if (!cols || !atEnd(right)) return false;
      r = TokenRange(r.base(), r.end(), r.end());
      emit(out, PropertyId::Grid, important,
           {{PropertyId::GridTemplateRows, none, true}, {PropertyId::GridTemplateColumns, cols},
            {PropertyId::GridTemplateAreas, none, true},
            {PropertyId::GridAutoFlow, dense ? kw(Keyword::Dense) : kw(Keyword::Row), !dense},
            {PropertyId::GridAutoRows, autoRows, !autoRows}, {PropertyId::GridAutoColumns, nullptr}});
      return true;
    }
    probe = right;
    if (consumeAutoFlow(probe, dense)) {   // <'grid-template-rows'> / [ auto-flow && dense? ] <'grid-auto-columns'>?
      right = probe;
      RefPtr<const CSSValue> autoCols;
      if (!atEnd(right)) {
        autoCols = parseGridAutoTracks(right, ctx);
        if (!autoCols || !atEnd(right)) return false;
      }
      RefPtr<const CSSValue> rows = parseTrackList(left, ctx, false, false);
      if (!rows || !atEnd(left)) return false;
      r = TokenRange(r.base(), r.end(), r.end());
      RefPtr<const CSSValue> flow = dense ? spaceList({kw(Keyword::Column), kw(Keyword::Dense)}) : kw(Keyword::Column);
      emit(out, PropertyId::Grid, important,
           {{PropertyId::GridTemplateRows, rows}, {PropertyId::GridTemplateColumns, none, true},
            {PropertyId::GridTemplateAreas, none, true}, {PropertyId::GridAutoFlow, flow},
            {PropertyId::GridAutoRows, nullptr}, {PropertyId::GridAutoColumns, autoCols, !autoCols}});
      return true;
    }
  }
  if (parts.size() == 6) {
    // The six longhand values joined by ` / `: what getComputedStyle prints for `grid`. Chrome cannot parse it back;
    // accepting it lets any serialization round-trip (css-values ShorthandSerializationRoundTrips). Deliberate deviation.
    RefPtr<const CSSValue> v[6];
    v[0] = parseTrackList(parts[0], ctx, false, false);
    v[1] = parseTrackList(parts[1], ctx, false, false);
    v[2] = parseGridTemplateAreas(parts[2], ctx);
    v[3] = parseGridAutoFlow(parts[3], ctx);
    v[4] = parseGridAutoTracks(parts[4], ctx);
    v[5] = parseGridAutoTracks(parts[5], ctx);
    for (int i = 0; i < 6; ++i)
      if (!v[i] || !atEnd(parts[i])) return false;
    r = TokenRange(r.base(), r.end(), r.end());
    emit(out, PropertyId::Grid, important,
         {{PropertyId::GridTemplateRows, v[0]}, {PropertyId::GridTemplateColumns, v[1]}, {PropertyId::GridTemplateAreas, v[2]},
          {PropertyId::GridAutoFlow, v[3]}, {PropertyId::GridAutoRows, v[4]}, {PropertyId::GridAutoColumns, v[5]}});
    return true;
  }
  RefPtr<const CSSValue> rows, cols, areas;
  if (!parseGridTemplateInto(r, ctx, rows, cols, areas) || !atEnd(r)) return false;
  emit(out, PropertyId::Grid, important,
       {{PropertyId::GridTemplateRows, rows}, {PropertyId::GridTemplateColumns, cols},
        {PropertyId::GridTemplateAreas, areas}, {PropertyId::GridAutoFlow, nullptr},
        {PropertyId::GridAutoRows, nullptr}, {PropertyId::GridAutoColumns, nullptr}});
  return true;
}

// The grid shorthand in Blink: a declaration block serializes the shortest form its longhands allow; getComputedStyle
// (every longhand explicit) joins all six longhand values with ` / `.
String serializeGrid(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  // longhands: rows, columns, areas, auto-flow, auto-rows, auto-columns
  if (l.allExplicit()) {
    std::vector<String> parts;
    for (size_t i = 0; i < l.v.size(); ++i) parts.push_back(l.text(i));
    return joinParts(parts, " / ");
  }
  const CSSValue &rows = l.at(0), &cols = l.at(1), &areas = l.at(2), &flow = l.at(3);
  String autoRows = l.text(4), autoCols = l.text(5);   // omitted longhands carry their initial values (emit())
  bool autoRowsInitial = autoRows == "auto", autoColsInitial = autoCols == "auto";
  String flowText = flow.cssText();
  bool column = flowText.startsWith(u"column");
  bool dense = flowText.contains(u"dense");
  if (!column && !dense && autoRowsInitial && autoColsInitial) return serializeGridTemplateParts(rows, cols, areas);
  if (!areas.isKeyword(Keyword::None)) return String::emptyString();
  if (column) {
    if (!cols.isKeyword(Keyword::None) || !autoRowsInitial) return String::emptyString();
    String tail = String("auto-flow") + (dense ? " dense" : "") + (autoColsInitial ? "" : " " + autoCols);
    return rows.cssText() + " / " + tail;
  }
  if (!rows.isKeyword(Keyword::None) || !autoColsInitial) return String::emptyString();
  String head = String("auto-flow") + (dense ? " dense" : "") + (autoRowsInitial ? "" : " " + autoRows);
  return head + " / " + cols.cssText();
}

// ---------------------------------------------------------------------------------------------------------------
// Anchor positioning (CSS Anchor Positioning 1), containers (CSS Conditional 5)
// ---------------------------------------------------------------------------------------------------------------

// <dashed-ident>: any identifier starting with `--`, including a bare `--` (Chrome 156).
RefPtr<const CSSValue> consumeDashedIdent(TokenRange& r) {
  r.consumeWhitespace();
  if (r.atEnd() || r.peek().type != TokenType::Ident) return nullptr;
  StringView v = r.peek().value;
  if (v.size() < 2 || v[0] != '-' || v[1] != '-') return nullptr;
  RefPtr<const CSSValue> id = CSSCustomIdentValue::create(AtomicString(v));
  r.consume();
  return id;
}

RefPtr<const CSSValue> dashedIdentList(TokenRange& r, std::initializer_list<Keyword> keywords) {
  if (auto k = consume::ident(r, keywords)) return k;
  CSSValueVector items;
  for (TokenRange part : splitComma(r)) {
    RefPtr<const CSSValue> id = consumeDashedIdent(part);
    if (!id || !atEnd(part)) return nullptr;
    items.push_back(id);
  }
  r = TokenRange(r.base(), r.end(), r.end());
  return CSSValueList::create(CSSValueList::Separator::Comma, std::move(items));
}
RefPtr<const CSSValue> parseAnchorName(TokenRange& r, const ParserContext&) { return dashedIdentList(r, {Keyword::None}); }
RefPtr<const CSSValue> parseAnchorScope(TokenRange& r, const ParserContext&) {
  return dashedIdentList(r, {Keyword::None, Keyword::All});
}

// The classes of position-area keywords (Anchor 1 §3.2).
enum class AreaAxis { Horizontal, Vertical, Block, Inline, SelfBlock, SelfInline, Logical /* start end span-start span-end */, Self, Center, SpanAll, None };
AreaAxis areaAxis(Keyword k) {
  switch (k) {
    case Keyword::Left: case Keyword::Right: case Keyword::XStart: case Keyword::XEnd: case Keyword::SpanLeft:
    case Keyword::SpanRight: case Keyword::SpanXStart: case Keyword::SpanXEnd: return AreaAxis::Horizontal;
    case Keyword::Top: case Keyword::Bottom: case Keyword::YStart: case Keyword::YEnd: case Keyword::SpanTop:
    case Keyword::SpanBottom: case Keyword::SpanYStart: case Keyword::SpanYEnd: return AreaAxis::Vertical;
    case Keyword::BlockStart: case Keyword::BlockEnd: case Keyword::SpanBlockStart: case Keyword::SpanBlockEnd:
      return AreaAxis::Block;
    case Keyword::InlineStart: case Keyword::InlineEnd: case Keyword::SpanInlineStart: case Keyword::SpanInlineEnd:
      return AreaAxis::Inline;
    case Keyword::SelfBlockStart: case Keyword::SelfBlockEnd: case Keyword::SpanSelfBlockStart: case Keyword::SpanSelfBlockEnd:
      return AreaAxis::SelfBlock;
    case Keyword::SelfInlineStart: case Keyword::SelfInlineEnd: case Keyword::SpanSelfInlineStart: case Keyword::SpanSelfInlineEnd:
      return AreaAxis::SelfInline;
    case Keyword::Start: case Keyword::End: case Keyword::SpanStart: case Keyword::SpanEnd: return AreaAxis::Logical;
    case Keyword::SelfStart: case Keyword::SelfEnd: case Keyword::SpanSelfStart: case Keyword::SpanSelfEnd:
      return AreaAxis::Self;
    case Keyword::Center: return AreaAxis::Center;
    case Keyword::SpanAll: return AreaAxis::SpanAll;
    default: return AreaAxis::None;
  }
}

// position-area: none | <position-area> (Anchor 1 §3.2). One or two keywords; the value is canonicalized to the order
// the grammar defines (horizontal then vertical, block then inline) with a defaulted `span-all` omitted, a repeated
// keyword collapsed, as Chrome serializes it.
RefPtr<const CSSValue> parsePositionArea(TokenRange& r, const ParserContext&) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  std::vector<Keyword> ks;
  while (!atEnd(r) && ks.size() < 3) {
    RefPtr<const CSSValue> v = consume::ident(r);
    if (!v || areaAxis(v->to<CSSKeywordValue>().keyword()) == AreaAxis::None) return nullptr;
    ks.push_back(v->to<CSSKeywordValue>().keyword());
  }
  if (ks.empty() || ks.size() > 2 || !atEnd(r)) return nullptr;
  if (ks.size() == 1) return kw(ks[0]);
  AreaAxis a = areaAxis(ks[0]), b = areaAxis(ks[1]);
  auto neutral = [](AreaAxis x) { return x == AreaAxis::Center || x == AreaAxis::SpanAll; };
  auto isH = [](AreaAxis x) { return x == AreaAxis::Horizontal; };
  auto isV = [](AreaAxis x) { return x == AreaAxis::Vertical; };
  auto isB = [](AreaAxis x) { return x == AreaAxis::Block; };
  auto isI = [](AreaAxis x) { return x == AreaAxis::Inline; };
  if (neutral(a) && neutral(b)) return ks[0] == ks[1] ? kw(ks[0]) : spaceList({kw(ks[0]), kw(ks[1])});
  // Slot assignment for a physical or logical pair; the other keyword (center / span-all) fills the free slot.
  auto pair = [&](bool (*first)(AreaAxis), bool (*second)(AreaAxis)) -> RefPtr<const CSSValue> {
    Keyword s1, s2;
    if (first(a) && (second(b) || neutral(b))) { s1 = ks[0]; s2 = ks[1]; }
    else if (first(b) && (second(a) || neutral(a))) { s1 = ks[1]; s2 = ks[0]; }
    else if (second(a) && neutral(b)) { s1 = ks[1]; s2 = ks[0]; }
    else if (second(b) && neutral(a)) { s1 = ks[0]; s2 = ks[1]; }
    else return nullptr;
    if (first(a) == first(b) && !neutral(a) && !neutral(b)) return nullptr;
    bool s1Span = s1 == Keyword::SpanAll, s2Span = s2 == Keyword::SpanAll;
    if (s1Span) return kw(s2);
    if (s2Span) return kw(s1);
    return spaceList({kw(s1), kw(s2)});
  };
  auto isSB = [](AreaAxis x) { return x == AreaAxis::SelfBlock; };
  auto isSI = [](AreaAxis x) { return x == AreaAxis::SelfInline; };
  auto isSelfAxis = [&](AreaAxis x) { return isSB(x) || isSI(x); };
  if (isH(a) || isH(b) || isV(a) || isV(b)) {
    if ((isB(a) || isI(a) || isB(b) || isI(b) || isSelfAxis(a) || isSelfAxis(b) || a == AreaAxis::Logical ||
         b == AreaAxis::Logical || a == AreaAxis::Self || b == AreaAxis::Self) ||
        (isH(a) && isH(b)) || (isV(a) && isV(b)))
      return nullptr;
    return pair(isH, isV);
  }
  if (isB(a) || isI(a) || isB(b) || isI(b)) {
    if (a == AreaAxis::Logical || b == AreaAxis::Logical || a == AreaAxis::Self || b == AreaAxis::Self ||
        isSelfAxis(a) || isSelfAxis(b) || (isB(a) && isB(b)) || (isI(a) && isI(b)))
      return nullptr;
    return pair(isB, isI);
  }
  if (isSelfAxis(a) || isSelfAxis(b)) {   // self-block-* / self-inline-* with each other or center / span-all
    if (a == AreaAxis::Logical || b == AreaAxis::Logical || a == AreaAxis::Self || b == AreaAxis::Self ||
        (isSB(a) && isSB(b)) || (isSI(a) && isSI(b)))
      return nullptr;
    return pair(isSB, isSI);
  }
  // start/end forms ([start|end|span-start|span-end]{1,2} or the self- forms) with center / span-all.
  if ((a == AreaAxis::Logical || neutral(a)) && (b == AreaAxis::Logical || neutral(b)))
    return ks[0] == ks[1] ? kw(ks[0]) : spaceList({kw(ks[0]), kw(ks[1])});
  if ((a == AreaAxis::Self || neutral(a)) && (b == AreaAxis::Self || neutral(b)))
    return ks[0] == ks[1] ? kw(ks[0]) : spaceList({kw(ks[0]), kw(ks[1])});
  return nullptr;
}

// position-try-fallbacks: none | [ [<dashed-ident> || <try-tactic>] | <position-area> ]# (Anchor 1 §5.1). Tactics keep
// their written order (Chrome does not canonicalize them).
bool isTactic(Keyword k) {
  return k == Keyword::FlipBlock || k == Keyword::FlipInline || k == Keyword::FlipStart || k == Keyword::FlipX ||
         k == Keyword::FlipY;
}
RefPtr<const CSSValue> parseTryItem(TokenRange item, const ParserContext& ctx) {
  RefPtr<const CSSValue> ident;
  std::vector<Keyword> tactics;
  size_t identAt = 0;
  TokenRange probe = item;
  RefPtr<const CSSValue> area = parsePositionArea(probe, ctx);
  if (area && atEnd(probe) && !area->isKeyword(Keyword::None)) return area;
  while (!atEnd(item)) {
    if (!ident) {
      if (RefPtr<const CSSValue> id = consumeDashedIdent(item)) {
        ident = id;
        identAt = tactics.size();
        continue;
      }
    }
    RefPtr<const CSSValue> k = consume::ident(item);
    if (!k || !isTactic(k->to<CSSKeywordValue>().keyword()) || tactics.size() >= 3) return nullptr;
    Keyword kk = k->to<CSSKeywordValue>().keyword();
    if (std::find(tactics.begin(), tactics.end(), kk) != tactics.end()) return nullptr;
    tactics.push_back(kk);
  }
  if (!ident && tactics.empty()) return nullptr;
  if (ident && identAt > 0 && identAt < tactics.size()) return nullptr;   // the ident may not split the tactics
  CSSValueVector parts;
  if (ident) parts.push_back(ident);   // Blink serializes the rule name first
  for (Keyword t : tactics) parts.push_back(kw(t));
  return parts.size() == 1 ? parts[0] : spaceList(std::move(parts));
}
RefPtr<const CSSValue> parsePositionTryFallbacks(TokenRange& r, const ParserContext& ctx) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  CSSValueVector items;
  for (TokenRange part : splitComma(r)) {
    RefPtr<const CSSValue> v = part.atEnd() ? nullptr : parseTryItem(part, ctx);
    if (!v) return nullptr;
    items.push_back(v);
  }
  r = TokenRange(r.base(), r.end(), r.end());
  if (items.size() == 1) return items[0];
  return CSSValueList::create(CSSValueList::Separator::Comma, std::move(items));
}

// position-try: <'position-try-order'>? <'position-try-fallbacks'> (Anchor 1 §5.4). The order keyword leads.
bool parsePositionTry(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> order = consume::ident(r, {Keyword::Normal, Keyword::MostWidth, Keyword::MostHeight,
                                                    Keyword::MostBlockSize, Keyword::MostInlineSize});
  TokenRange rest = r;
  RefPtr<const CSSValue> fallbacks = parsePositionTryFallbacks(rest, ctx);
  if (!fallbacks) return false;
  r = TokenRange(r.base(), r.end(), r.end());
  emit(out, PropertyId::PositionTry, important,
       {{PropertyId::PositionTryOrder, order, !order || isKeywordValue(order, Keyword::Normal)},
        {PropertyId::PositionTryFallbacks, fallbacks}});
  return true;
}
String serializePositionTry(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Longhands l;
  String result;
  if (commonSerialization(shorthand, set, l, result)) return result;
  // longhands: position-try-order, position-try-fallbacks
  if (l.implicit(0) || l.at(0).isKeyword(Keyword::Normal)) return l.text(1);
  return l.text(0) + " " + l.text(1);
}

// container-name: none | <custom-ident>+ (Conditional 5 §4.2); `and`, `or`, `not` are reserved for the query syntax.
RefPtr<const CSSValue> parseContainerName(TokenRange& r, const ParserContext&) {
  if (auto n = consume::ident(r, {Keyword::None})) return n;
  CSSValueVector items;
  while (!atEnd(r)) {
    r.consumeWhitespace();
    if (r.peek().type == TokenType::Ident &&
        (identEquals(r.peek().value, "and") || identEquals(r.peek().value, "or") || identEquals(r.peek().value, "not") ||
         identEquals(r.peek().value, "none")))
      return nullptr;
    RefPtr<const CSSValue> id = consume::customIdent(r);
    if (!id) return nullptr;
    items.push_back(id);
  }
  if (items.empty()) return nullptr;
  return items.size() == 1 ? items[0] : spaceList(std::move(items));
}

// container: <'container-name'> [ / <'container-type'> ]? (Conditional 5 §4.3). `normal` as the type is the initial.
bool parseContainer(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> parts = splitSlash(r);
  if (parts.size() > 2) return false;
  RefPtr<const CSSValue> name = parseContainerName(parts[0], ctx);
  if (!name || !atEnd(parts[0])) return false;
  RefPtr<const CSSValue> type;
  if (parts.size() == 2) {
    type = componentViaGrammar(PropertyId::ContainerType, parts[1], ctx);
    if (!type) return false;
  }
  r = TokenRange(r.base(), r.end(), r.end());
  emit(out, PropertyId::Container, important,
       {{PropertyId::ContainerName, name}, {PropertyId::ContainerType, type, !type}});
  return true;
}

// border-spacing: <length>{1,2} (CSS 2.1 §17.6.1); equal halves coalesce when serialized.
RefPtr<const CSSValue> parseBorderSpacing(TokenRange& r, const ParserContext& ctx) {
  RefPtr<const CSSValue> a = consume::length(r, ctx, ValueRange{0, INFINITY, false});
  if (!a) return nullptr;
  RefPtr<const CSSValue> b;
  if (!atEnd(r)) {
    b = consume::length(r, ctx, ValueRange{0, INFINITY, false});
    if (!b) return nullptr;
  }
  return CSSPairValue::create(a, b ? b : a, true);
}

}  // namespace

void registerLayoutParsers(PropertyParserRegistry& reg) {
  // Flexbox and -webkit-box.
  reg.setLonghand(PropertyId::FlexBasis, parseFlexBasis);
  reg.setLonghand(PropertyId::Order, [](TokenRange& r, const ParserContext& c) { return clampedInteger(r, c, -INFINITY, INFINITY); });
  reg.setLonghand(PropertyId::WebkitBoxOrdinalGroup, [](TokenRange& r, const ParserContext& c) { return clampedInteger(r, c, 1, INFINITY); });
  reg.setShorthand(PropertyId::Flex, parseFlex, serializeFlex);
  reg.setShorthand(PropertyId::FlexFlow, parseFlexFlow, serializeFlexFlow);
  // Alignment, gaps, multicol, fragmentation.
  reg.setLonghand(PropertyId::AlignContent, parseAlignContent);
  reg.setShorthand(PropertyId::PlaceContent, parsePlaceContent);
  reg.setLonghand(PropertyId::RowGap, parseGap);
  reg.setLonghand(PropertyId::ColumnGap, parseGap);
  reg.setLonghand(PropertyId::ColumnWidth, parseColumnWidth);
  reg.setLonghand(PropertyId::ColumnSpan, keywordOnly<Keyword::None, Keyword::All>);
  reg.setLonghand(PropertyId::ColumnFill, keywordOnly<Keyword::Balance, Keyword::Auto>);
  reg.setShorthand(PropertyId::Columns, parseColumns, serializeColumns);
  reg.setShorthand(PropertyId::ColumnRule, parseColumnRule, serializeColumnRule);
  reg.setLonghand(PropertyId::BreakBefore, keywordOnly<Keyword::Auto, Keyword::Avoid, Keyword::AvoidPage, Keyword::Page, Keyword::Left,
                                                       Keyword::Right, Keyword::Recto, Keyword::Verso, Keyword::AvoidColumn, Keyword::Column>);
  reg.setLonghand(PropertyId::BreakAfter, keywordOnly<Keyword::Auto, Keyword::Avoid, Keyword::AvoidPage, Keyword::Page, Keyword::Left,
                                                      Keyword::Right, Keyword::Recto, Keyword::Verso, Keyword::AvoidColumn, Keyword::Column>);
  reg.setLonghand(PropertyId::BreakInside, keywordOnly<Keyword::Auto, Keyword::Avoid, Keyword::AvoidPage, Keyword::AvoidColumn>);
  reg.setLonghand(PropertyId::Orphans, [](TokenRange& r, const ParserContext& c) { return clampedInteger(r, c, 1, INFINITY); });
  reg.setLonghand(PropertyId::Widows, [](TokenRange& r, const ParserContext& c) { return clampedInteger(r, c, 1, INFINITY); });
  // Tables, lists, counters, content.
  reg.setLonghand(PropertyId::BorderSpacing, parseBorderSpacing);
  reg.setLonghand(PropertyId::ListStyleType, parseListStyleType);
  reg.setShorthand(PropertyId::ListStyle, parseListStyle, serializeListStyle);
  reg.setLonghand(PropertyId::CounterReset, parseCounterReset);
  reg.setLonghand(PropertyId::CounterSet, parseCounterReset);
  reg.setLonghand(PropertyId::CounterIncrement, parseCounterIncrement);
  reg.setLonghand(PropertyId::Content, parseContent);
  // Grid.
  reg.setLonghand(PropertyId::GridTemplateColumns, parseGridTemplateTracks);
  reg.setLonghand(PropertyId::GridTemplateRows, parseGridTemplateTracks);
  reg.setLonghand(PropertyId::GridAutoColumns, parseGridAutoTracks);
  reg.setLonghand(PropertyId::GridAutoRows, parseGridAutoTracks);
  reg.setLonghand(PropertyId::GridAutoFlow, parseGridAutoFlow);
  reg.setLonghand(PropertyId::GridTemplateAreas, parseGridTemplateAreas);
  for (PropertyId p : {PropertyId::GridRowStart, PropertyId::GridRowEnd, PropertyId::GridColumnStart, PropertyId::GridColumnEnd})
    reg.setLonghand(p, parseGridLineLonghand);
  reg.setShorthand(PropertyId::GridRow, parseGridRow, serializeGridPlacement);
  reg.setShorthand(PropertyId::GridColumn, parseGridColumn, serializeGridPlacement);
  reg.setShorthand(PropertyId::GridArea, parseGridArea, serializeGridPlacement);
  reg.setShorthand(PropertyId::GridTemplate, parseGridTemplate, serializeGridTemplate);
  reg.setShorthand(PropertyId::Grid, parseGrid, serializeGrid);
  // Anchors and containers.
  reg.setLonghand(PropertyId::AnchorName, parseAnchorName);
  reg.setLonghand(PropertyId::AnchorScope, parseAnchorScope);
  reg.setLonghand(PropertyId::PositionArea, parsePositionArea);
  reg.setLonghand(PropertyId::PositionTryFallbacks, parsePositionTryFallbacks);
  reg.setLonghand(PropertyId::ContainerName, parseContainerName);
  reg.setShorthand(PropertyId::Container, parseContainer);
  reg.setShorthand(PropertyId::PositionTry, parsePositionTry, serializePositionTry);
}

}  // namespace web::css
