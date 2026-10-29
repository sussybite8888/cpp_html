// Hand-written parsers for the box property group (css.md §6): the places where Chrome 156's accepted grammar and
// normal forms differ from the webref grammar the generic path in property_parser.cpp runs. Everything else of the
// group (margin, padding, inset, border-*, contain, aspect-ratio, ...) takes the generic path, which already matches
// Chrome (tests/probes/props-box-display).
//
//   display            CSS Display 3 §2 multi-keyword syntax folded to the legacy keywords, `-webkit-flex`, ruby/math
//   float, clear       Chrome ships the physical and inline-start/end values only
//   width & friends    no fit-content()/stretch()/contain, `-webkit-min-content` family, calc-size() rules
//   overflow-x/y/...   `overlay` (a legacy alias of auto, serialized as written)
//   overflow-clip-margin, overflow-anchor, z-index, reading-order (clamped integers), zoom, writing-mode,
//   unicode-bidi, text-orientation (legacy keywords), margin-trim, contain-intrinsic-* are generic.
#include <cmath>
#include <span>
#include <string>
#include <vector>

#include "css/om/property_value_set.h"
#include "css/parser/token.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/consume.h"
#include "css/values/calc.h"
#include "css/values/value_grammar.h"
#include "style/types/box.h"

namespace web::css {

namespace {

// --- helpers --------------------------------------------------------------------------------------------------------

// Leaves the cursor at the end: the registered-parser contract is "the whole range was consumed" (parseLonghandValue).
void consumeAll(TokenRange& r) {
  while (!r.atEnd()) r.consumeComponentValue();
}

// One of `names` (ASCII case-insensitive): the interned keyword, or a <custom-ident> value for Chrome's legacy
// spellings css::Keyword has no entry for (`lr-tb`, `-webkit-plaintext`, ...) so they serialize as written.
RefPtr<const CSSValue> identFrom(TokenRange& r, std::initializer_list<std::string_view> names) {
  r.consumeWhitespace();
  const Token& t = r.peek();
  if (t.type != TokenType::Ident) return nullptr;
  for (std::string_view name : names) {
    if (!identEquals(t.value, name)) continue;
    r.consume();
    Keyword k = keywordFromName(name);
    if (k != Keyword::Invalid) return CSSKeywordValue::get(k);
    return CSSCustomIdentValue::create(AtomicString::fromUtf8(name));
  }
  return nullptr;
}

// A value definition compiled once.
class Syntax {
 public:
  explicit Syntax(std::string_view text) : grammar_(ValueGrammar::compile(text)) {}
  RefPtr<const CSSValue> parse(TokenRange& r, const ParserContext& ctx, PropertyId id) const {
    if (!grammar_ || !grammar_->valid()) return nullptr;
    RefPtr<const CSSValue> v = grammar_->parse(r.trimmed(), ctx, grammarOptionsFor(id));
    if (v) consumeAll(r);
    return v;
  }

 private:
  RefPtr<const ValueGrammar> grammar_;
};

constexpr const char* kInf = "\xE2\x88\x9E";  // U+221E

// --- display (CSS Display 3 §2) ----------------------------------------------------------------------------------

// The single keywords Chrome 156 accepts. `flow` stands for `block` and is folded; `-webkit-flex` and
// `-webkit-inline-flex` are kept as written (computed: flex / inline-flex).
bool isSingleDisplayKeyword(Keyword k) {
  switch (k) {
    case Keyword::Inline: case Keyword::Block: case Keyword::ListItem: case Keyword::InlineBlock:
    case Keyword::Table: case Keyword::InlineTable: case Keyword::TableRowGroup: case Keyword::TableHeaderGroup:
    case Keyword::TableFooterGroup: case Keyword::TableRow: case Keyword::TableColumnGroup: case Keyword::TableColumn:
    case Keyword::TableCell: case Keyword::TableCaption: case Keyword::WebkitBox: case Keyword::WebkitInlineBox:
    case Keyword::Flex: case Keyword::InlineFlex: case Keyword::Grid: case Keyword::InlineGrid: case Keyword::Contents:
    case Keyword::FlowRoot: case Keyword::None: case Keyword::Math: case Keyword::Ruby: case Keyword::RubyText:
    case Keyword::WebkitFlex: case Keyword::WebkitInlineFlex:
      return true;
    default:
      return false;
  }
}

RefPtr<const CSSValue> keywordList(std::initializer_list<Keyword> ks) {
  CSSValueVector items;
  for (Keyword k : ks) items.push_back(CSSKeywordValue::get(k));
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(items));
}

// `[ <display-outside> || <display-inside> ] | <display-listitem> | <display-internal> | <display-box> |
// <display-legacy>` (Display 3 §2.1-§2.6) with Chrome's normalization: two- and three-keyword forms serialize as the
// legacy keyword they equal (`inline flow-root` -> inline-block); the combinations without a legacy keyword stay
// lists (`block ruby`, `inline list-item`, `flow-root list-item`, `inline flow-root list-item`, `block math`).
RefPtr<const CSSValue> parseDisplay(TokenRange& r, const ParserContext&) {
  std::vector<Keyword> ks;
  TokenRange c = r;
  for (;;) {
    c.consumeWhitespace();
    if (c.atEnd()) break;
    const Token& t = c.peek();
    if (t.type != TokenType::Ident || ks.size() == 3) return nullptr;
    Keyword k = keywordFromName(t.value);
    if (k == Keyword::Invalid) return nullptr;
    ks.push_back(k);
    c.consume();
  }
  if (ks.empty()) return nullptr;
  consumeAll(r);
  if (ks.size() == 1) {
    if (ks[0] == Keyword::Flow) return CSSKeywordValue::get(Keyword::Block);
    return isSingleDisplayKeyword(ks[0]) ? RefPtr<const CSSValue>(CSSKeywordValue::get(ks[0])) : nullptr;
  }
  bool hasOutside = false, hasInside = false, hasListItem = false;
  bool inlineOutside = false;
  Keyword inside = Keyword::Flow;
  for (Keyword k : ks) {
    switch (k) {
      case Keyword::Block: case Keyword::Inline:
        if (hasOutside) return nullptr;
        hasOutside = true;
        inlineOutside = k == Keyword::Inline;
        break;
      case Keyword::Flow: case Keyword::FlowRoot: case Keyword::Table: case Keyword::Flex: case Keyword::Grid:
      case Keyword::Ruby: case Keyword::Math:
        if (hasInside) return nullptr;
        hasInside = true;
        inside = k;
        break;
      case Keyword::ListItem:
        if (hasListItem) return nullptr;
        hasListItem = true;
        break;
      default:
        return nullptr;  // table-cell block, contents block, run-in flow, ...
    }
  }
  if (hasListItem) {  // Display 3 §2.4: only flow and flow-root insides generate a list item
    if (inside != Keyword::Flow && inside != Keyword::FlowRoot) return nullptr;
    const bool root = inside == Keyword::FlowRoot;
    if (!inlineOutside && !root) return CSSKeywordValue::get(Keyword::ListItem);
    if (!inlineOutside) return keywordList({Keyword::FlowRoot, Keyword::ListItem});
    if (!root) return keywordList({Keyword::Inline, Keyword::ListItem});
    return keywordList({Keyword::Inline, Keyword::FlowRoot, Keyword::ListItem});
  }
  if (ks.size() == 3 || !hasInside) return nullptr;
  auto pick = [&](Keyword block, Keyword inl) { return CSSKeywordValue::get(inlineOutside ? inl : block); };
  switch (inside) {
    case Keyword::Flow: return pick(Keyword::Block, Keyword::Inline);
    case Keyword::FlowRoot: return pick(Keyword::FlowRoot, Keyword::InlineBlock);
    case Keyword::Table: return pick(Keyword::Table, Keyword::InlineTable);
    case Keyword::Flex: return pick(Keyword::Flex, Keyword::InlineFlex);
    case Keyword::Grid: return pick(Keyword::Grid, Keyword::InlineGrid);
    case Keyword::Ruby: return inlineOutside ? RefPtr<const CSSValue>(CSSKeywordValue::get(Keyword::Ruby)) : keywordList({Keyword::Block, Keyword::Ruby});
    default: return inlineOutside ? RefPtr<const CSSValue>(CSSKeywordValue::get(Keyword::Math)) : keywordList({Keyword::Block, Keyword::Math});
  }
}

// --- float, clear (Chrome ships no page-float values) -------------------------------------------------------------

RefPtr<const CSSValue> parseFloatProperty(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"none", "left", "right", "inline-start", "inline-end"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

RefPtr<const CSSValue> parseClear(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"none", "left", "right", "both", "inline-start", "inline-end"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

// --- sizes (Sizing 3 §2.1, Sizing 4) ---------------------------------------------------------------------------------

enum class SizeKind { Size, Min, Max };

// `auto | <length-percentage [0,inf]> | stretch | min-content | max-content | fit-content | -webkit-fill-available |
// <calc-size()> | <anchor-size()>`; max-* has `none` instead of `auto`. Chrome 156 rejects fit-content(), stretch(),
// contain and `-moz-available`, accepts `-webkit-min-content`, `-webkit-max-content` and `-webkit-fit-content`
// (computed: the unprefixed keyword) and rejects calc-size(auto, ...) in max-*.
template <SizeKind K, PropertyId Id>
RefPtr<const CSSValue> parseSize(TokenRange& r, const ParserContext& ctx) {
  static const Syntax sizeSyntax(std::string("auto | <length-percentage [0,") + kInf +
                                 "]> | stretch | min-content | max-content | fit-content | -webkit-fill-available | "
                                 "<calc-size()> | <anchor-size()>");
  static const Syntax maxSyntax(std::string("none | <length-percentage [0,") + kInf +
                                "]> | stretch | min-content | max-content | fit-content | -webkit-fill-available | "
                                "<calc-size()> | <anchor-size()>");
  TokenRange c = r.trimmed();
  if (c.atEnd()) return nullptr;
  const Token& first = c.peek();
  if (first.type == TokenType::Ident) {
    TokenRange probe = c;
    if (RefPtr<const CSSValue> v = identFrom(probe, {"-webkit-min-content", "-webkit-max-content", "-webkit-fit-content"})) {
      if (!probe.trimmed().atEnd()) return nullptr;
      consumeAll(r);
      return v;
    }
  } else if (first.type == TokenType::Function && K == SizeKind::Max && identEquals(first.value, "calc-size")) {
    TokenRange args = c.blockContents(first);
    args.consumeWhitespace();
    if (args.peek().type == TokenType::Ident && identEquals(args.peek().value, "auto")) return nullptr;
  }
  return (K == SizeKind::Max ? maxSyntax : sizeSyntax).parse(r, ctx, Id);
}

// --- overflow (CSS Overflow 3 §3.1) --------------------------------------------------------------------------------------

RefPtr<const CSSValue> parseOverflowAxis(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"visible", "hidden", "clip", "scroll", "auto", "overlay"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

// overflow-anchor (CSS Scroll Anchoring 1 §2.2): Chrome also takes the internal-looking `visible`.
RefPtr<const CSSValue> parseOverflowAnchor(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"auto", "none", "visible"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

// overflow-clip-margin (CSS Overflow 4 §3.4): `<visual-box> || <length [0,inf]>`. Chrome accepts negative lengths,
// a math function only next to a box keyword, no margin-box, and drops the default `padding-box` and a zero length
// next to another box: the value is a space list of [box?, length?] (a lone `padding-box` is `0px`).
RefPtr<const CSSValue> parseOverflowClipMargin(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r.trimmed();
  RefPtr<const CSSValue> box, length;
  bool mathLength = false;
  while (!c.atEnd()) {
    if (c.peek().type == TokenType::Ident) {
      if (box) return nullptr;
      box = identFrom(c, {"content-box", "padding-box", "border-box"});
      if (!box) return nullptr;
    } else {
      if (length) return nullptr;
      mathLength = c.peek().type == TokenType::Function;
      length = consume::length(c, ctx, {});
      if (!length) return nullptr;
    }
    c.consumeWhitespace();
  }
  if ((!box && !length) || (mathLength && !box)) return nullptr;
  consumeAll(r);
  const bool paddingBox = !box || box->isKeyword(Keyword::PaddingBox);
  CSSValueVector items;
  if (!paddingBox) items.push_back(box);
  const bool zeroLength = length && length->kind() == CSSValue::Kind::Numeric && length->to<CSSNumericValue>().value() == 0;
  if (length && !(zeroLength && !paddingBox)) items.push_back(length);
  if (items.empty()) items.push_back(CSSNumericValue::create(0, Unit::Px));
  if (items.size() == 1) return items[0];
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(items));
}

// --- aspect-ratio (CSS Sizing 4 §4.1): `auto || <ratio>` -----------------------------------------------------------------
//
// Unlike the generic <ratio> consumer this keeps math functions in the specified value as Chrome does (`calc(2) / 2`):
// a ratio of two plain numbers is a CSSRatioValue, one with a math-function term a slash list of its terms. `auto`
// comes first in the serialization whatever its position (a space list [auto, ratio]).
RefPtr<const CSSValue> parseAspectRatio(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r.trimmed();
  bool hasAuto = false;
  RefPtr<const CSSValue> ratio;
  for (int i = 0; i < 2 && !c.atEnd(); ++i) {
    if (c.peek().type == TokenType::Ident) {
      if (hasAuto || !identEquals(c.peek().value, "auto")) return nullptr;
      c.consume();
      hasAuto = true;
    } else {
      if (ratio) return nullptr;
      const ValueRange nonNegative{0, INFINITY, false};
      RefPtr<const CSSValue> numerator = consume::number(c, ctx, nonNegative);
      if (!numerator) return nullptr;
      c.consumeWhitespace();
      RefPtr<const CSSValue> denominator = CSSNumericValue::create(1, Unit::Number);
      if (c.peek().isDelim('/')) {
        c.consume();
        c.consumeWhitespace();
        denominator = consume::number(c, ctx, nonNegative);
        if (!denominator) return nullptr;
      }
      if (numerator->kind() == CSSValue::Kind::Numeric && denominator->kind() == CSSValue::Kind::Numeric) {
        ratio = CSSRatioValue::create(numerator->to<CSSNumericValue>().value(), denominator->to<CSSNumericValue>().value());
      } else {
        ratio = CSSValueList::create(CSSValueList::Separator::Slash, {numerator, denominator});
      }
    }
    c.consumeWhitespace();
  }
  if (!c.atEnd() || (!hasAuto && !ratio)) return nullptr;
  consumeAll(r);
  if (!ratio) return CSSKeywordValue::get(Keyword::Auto);
  if (!hasAuto) return ratio;
  return CSSValueList::create(CSSValueList::Separator::Space, {CSSKeywordValue::get(Keyword::Auto), ratio});
}

// --- integers: z-index, reading-order (clamped like Blink's ClampTo<int>) ------------------------------------------------

RefPtr<const CSSValue> parseIntegerClamped(TokenRange& r, bool allowAuto, const ParserContext& ctx) {
  TokenRange c = r.trimmed();
  if (allowAuto && c.peek().type == TokenType::Ident && identEquals(c.peek().value, "auto")) {
    c.consume();
    if (!c.trimmed().atEnd()) return nullptr;
    consumeAll(r);
    return CSSKeywordValue::get(Keyword::Auto);
  }
  RefPtr<const CSSValue> v = consume::integer(c, ctx, {});
  if (!v || !c.trimmed().atEnd()) return nullptr;
  consumeAll(r);
  if (v->kind() == CSSValue::Kind::Numeric) {
    double n = v->to<CSSNumericValue>().value();
    n = n > 2147483647.0 ? 2147483647.0 : n < -2147483648.0 ? -2147483648.0 : n;
    return style::CSSIntegerValue::create(static_cast<int64_t>(n));
  }
  return v;
}

RefPtr<const CSSValue> parseZIndex(TokenRange& r, const ParserContext& ctx) { return parseIntegerClamped(r, true, ctx); }
RefPtr<const CSSValue> parseReadingOrder(TokenRange& r, const ParserContext& ctx) { return parseIntegerClamped(r, false, ctx); }

// --- zoom (CSS Viewport / Chrome): `normal | <number [0,inf]> | <percentage [0,inf]>`, no `reset` ------------------------

RefPtr<const CSSValue> parseZoom(TokenRange& r, const ParserContext& ctx) {
  static const Syntax syntax(std::string("normal | <number [0,") + kInf + "]> | <percentage [0," + kInf + "]>");
  return syntax.parse(r, ctx, PropertyId::Zoom);
}

// --- writing modes (CSS Writing Modes 4) -------------------------------------------------------------------------------

// The legacy SVG 1.1 values (`lr`, `lr-tb`, `rl`, `rl-tb`, `tb`, `tb-rl`) are accepted and serialize as written.
RefPtr<const CSSValue> parseWritingMode(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"horizontal-tb", "vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr",
                                           "lr", "lr-tb", "rl", "rl-tb", "tb", "tb-rl"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

RefPtr<const CSSValue> parseUnicodeBidi(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"normal", "embed", "isolate", "bidi-override", "isolate-override", "plaintext",
                                           "-webkit-isolate", "-webkit-isolate-override", "-webkit-plaintext"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

RefPtr<const CSSValue> parseTextOrientation(TokenRange& r, const ParserContext&) {
  RefPtr<const CSSValue> v = identFrom(r, {"mixed", "upright", "sideways", "sideways-right"});
  return v && r.trimmed().atEnd() ? v : nullptr;
}

// --- margin-trim (CSS Box 4 §3.2): Chrome ships the block axis: none | block | block-start || block-end -----------------

RefPtr<const CSSValue> parseMarginTrim(TokenRange& r, const ParserContext&) {
  TokenRange c = r.trimmed();
  bool start = false, end = false;
  for (int i = 0; i < 2; ++i) {
    c.consumeWhitespace();
    if (c.atEnd()) break;
    const Token& t = c.peek();
    if (t.type != TokenType::Ident) return nullptr;
    if (i == 0 && identEquals(t.value, "none")) { c.consume(); c.consumeWhitespace(); if (!c.atEnd()) return nullptr; consumeAll(r); return CSSKeywordValue::get(Keyword::None); }
    if (i == 0 && identEquals(t.value, "block")) { c.consume(); c.consumeWhitespace(); if (!c.atEnd()) return nullptr; consumeAll(r); return CSSKeywordValue::get(Keyword::Block); }
    if (identEquals(t.value, "block-start") && !start) start = true;
    else if (identEquals(t.value, "block-end") && !end) end = true;
    else return nullptr;
    c.consume();
  }
  c.consumeWhitespace();
  if (!c.atEnd() || (!start && !end)) return nullptr;
  consumeAll(r);
  if (start && end) return CSSKeywordValue::get(Keyword::Block);
  return CSSKeywordValue::get(start ? Keyword::BlockStart : Keyword::BlockEnd);
}

}  // namespace

// --- overflow shorthand (CSS Overflow 3 §3.2): `<'overflow-block'>{1,2}`, first value x, second y ------------------------

bool parseOverflowShorthand(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  TokenRange c = r.trimmed();
  static constexpr std::initializer_list<std::string_view> kAxis = {"visible", "hidden", "clip", "scroll", "auto", "overlay"};
  RefPtr<const CSSValue> first = identFrom(c, kAxis);
  if (!first) return false;
  RefPtr<const CSSValue> second = first;
  c.consumeWhitespace();
  if (!c.atEnd()) {
    second = identFrom(c, kAxis);
    c.consumeWhitespace();
    if (!second || !c.atEnd()) return false;
  }
  consumeAll(r);
  out.push_back({PropertyId::OverflowX, AtomicString(), first, important, false});
  out.push_back({PropertyId::OverflowY, AtomicString(), second, important, false});
  return true;
}

// --- border shorthands (CSS Backgrounds 3 §4.4, Chrome 156 StylePropertySerializer) -------------------------------------
//
// `border`, `border-top` ..., `border-block`, `border-inline`: the width, style and color components that equal their
// initial value are omitted, and a value whose components are all initial serializes as the empty string (the
// declaration block then lists the longhands). The logical side shorthands (`border-block-start` ...) instead print
// every component that was specified, initial or not (`medium none transparent`, `none red`). A shorthand serializes only
// when its sides agree and border-image is reset.

enum class BorderComponent { Width, Style, Color, Image };

BorderComponent borderComponentOf(PropertyId id) {
  std::string_view n = propertyName(id);
  if (n.starts_with("border-image")) return BorderComponent::Image;
  if (n.ends_with("-width")) return BorderComponent::Width;
  if (n.ends_with("-style")) return BorderComponent::Style;
  return BorderComponent::Color;
}

String serializeBorderShorthand(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  std::vector<const CSSPropertyValue*> v;
  size_t wide = 0, pending = 0;
  for (PropertyId l : longhands) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    wide += p->value->kind() == CSSValue::Kind::CSSWide && !p->implicit;
    pending += p->value->kind() == CSSValue::Kind::PendingSubstitution || p->value->kind() == CSSValue::Kind::Unparsed;
    v.push_back(p);
  }
  if (v.empty()) return String::emptyString();
  if (wide || pending) {  // one CSS-wide keyword for all longhands, or one var()-containing shorthand value
    for (const CSSPropertyValue* p : v)
      if (!p->value->equals(*v[0]->value)) return String::emptyString();
    if (v[0]->value->kind() == CSSValue::Kind::PendingSubstitution) {
      const auto& ps = v[0]->value->to<CSSPendingSubstitutionValue>();
      return ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String::emptyString();
    }
    return v[0]->value->kind() == CSSValue::Kind::Unparsed ? String::emptyString() : v[0]->value->cssText();
  }
  const bool logicalSide = propertyName(shorthand).ends_with("-start") || propertyName(shorthand).ends_with("-end");
  String text[3];
  bool present[3] = {false, false, false}, initial[3] = {true, true, true};
  for (size_t i = 0; i < longhands.size(); ++i) {
    const BorderComponent c = borderComponentOf(longhands[i]);
    RefPtr<const CSSValue> init = initialValueOf(longhands[i]);
    const bool isInitial = v[i]->implicit || (init && init->cssText() == v[i]->value->cssText());
    if (c == BorderComponent::Image) {
      if (!isInitial) return String::emptyString();
      continue;
    }
    const size_t k = static_cast<size_t>(c);
    const String t = v[i]->implicit ? String::emptyString() : v[i]->value->cssText();
    if (present[k] && (text[k] != t || initial[k] != isInitial)) return String::emptyString();  // the sides differ
    present[k] = true;
    text[k] = t;
    initial[k] = isInitial;
  }
  StringBuilder b;
  for (size_t k = 0; k < 3; ++k) {
    if (!present[k] || text[k].isEmpty()) continue;
    if (initial[k] && !logicalSide) continue;
    if (b.length()) b.append(u' ');
    b.append(text[k]);
  }
  return b.releaseString();
}

// UA sheets write `-internal-auto-base(<auto value>, <base-appearance value>)` for these properties (property_parser.cpp
// handles it for properties without a registered parser, but the registered parser runs first): each argument is a
// value of the property.
template <PropertyId Id, LonghandParser Parse>
RefPtr<const CSSValue> autoBaseAware(TokenRange& r, const ParserContext& ctx) {
  TokenRange t = r.trimmed();
  if (ctx.isUA() && t.peek().type == TokenType::Function && identEquals(t.peek().value, "-internal-auto-base")) {
    TokenRange args = t.consumeBlock();
    t.consumeWhitespace();
    if (!t.atEnd()) return nullptr;
    CSSValueVector items;
    while (!args.atEnd()) {
      const Token* start = args.begin();
      while (!args.atEnd() && args.peek().type != TokenType::Comma) args.consumeComponentValue();
      TokenRange item = TokenRange(args.base(), start, args.begin()).trimmed();
      if (!args.atEnd()) args.consume();
      RefPtr<const CSSValue> v = item.atEnd() ? nullptr : parseLonghandValue(Id, item, ctx);
      if (!v) return nullptr;
      items.push_back(std::move(v));
    }
    if (items.size() != 2) return nullptr;
    consumeAll(r);
    return CSSFunctionValue::create(FunctionName::InternalAutoBase, std::move(items));
  }
  return Parse(r, ctx);
}

void registerBoxParsers(PropertyParserRegistry& registry) {
  using P = PropertyId;
  registry.setLonghand(P::Display, autoBaseAware<P::Display, parseDisplay>);
  registry.setLonghand(P::Float, autoBaseAware<P::Float, parseFloatProperty>);
  registry.setLonghand(P::Clear, autoBaseAware<P::Clear, parseClear>);
  registry.setLonghand(P::Width, autoBaseAware<P::Width, parseSize<SizeKind::Size, P::Width>>);
  registry.setLonghand(P::Height, autoBaseAware<P::Height, parseSize<SizeKind::Size, P::Height>>);
  registry.setLonghand(P::InlineSize, autoBaseAware<P::InlineSize, parseSize<SizeKind::Size, P::InlineSize>>);
  registry.setLonghand(P::BlockSize, autoBaseAware<P::BlockSize, parseSize<SizeKind::Size, P::BlockSize>>);
  registry.setLonghand(P::MinWidth, autoBaseAware<P::MinWidth, parseSize<SizeKind::Min, P::MinWidth>>);
  registry.setLonghand(P::MinHeight, autoBaseAware<P::MinHeight, parseSize<SizeKind::Min, P::MinHeight>>);
  registry.setLonghand(P::MinInlineSize, autoBaseAware<P::MinInlineSize, parseSize<SizeKind::Min, P::MinInlineSize>>);
  registry.setLonghand(P::MinBlockSize, autoBaseAware<P::MinBlockSize, parseSize<SizeKind::Min, P::MinBlockSize>>);
  registry.setLonghand(P::MaxWidth, autoBaseAware<P::MaxWidth, parseSize<SizeKind::Max, P::MaxWidth>>);
  registry.setLonghand(P::MaxHeight, autoBaseAware<P::MaxHeight, parseSize<SizeKind::Max, P::MaxHeight>>);
  registry.setLonghand(P::MaxInlineSize, autoBaseAware<P::MaxInlineSize, parseSize<SizeKind::Max, P::MaxInlineSize>>);
  registry.setLonghand(P::MaxBlockSize, autoBaseAware<P::MaxBlockSize, parseSize<SizeKind::Max, P::MaxBlockSize>>);
  for (P axis : {P::OverflowX, P::OverflowY, P::OverflowInline, P::OverflowBlock})
    registry.setLonghand(axis, autoBaseAware<P::OverflowX, parseOverflowAxis>);
  registry.setLonghand(P::OverflowAnchor, autoBaseAware<P::OverflowAnchor, parseOverflowAnchor>);
  registry.setLonghand(P::OverflowClipMargin, autoBaseAware<P::OverflowClipMargin, parseOverflowClipMargin>);
  registry.setLonghand(P::AspectRatio, autoBaseAware<P::AspectRatio, parseAspectRatio>);
  registry.setLonghand(P::ZIndex, autoBaseAware<P::ZIndex, parseZIndex>);
  registry.setLonghand(P::ReadingOrder, autoBaseAware<P::ReadingOrder, parseReadingOrder>);
  registry.setLonghand(P::Zoom, autoBaseAware<P::Zoom, parseZoom>);
  registry.setLonghand(P::WritingMode, autoBaseAware<P::WritingMode, parseWritingMode>);
  registry.setLonghand(P::UnicodeBidi, autoBaseAware<P::UnicodeBidi, parseUnicodeBidi>);
  registry.setLonghand(P::TextOrientation, autoBaseAware<P::TextOrientation, parseTextOrientation>);
  registry.setLonghand(P::MarginTrim, autoBaseAware<P::MarginTrim, parseMarginTrim>);
  registry.setShorthand(P::Overflow, parseOverflowShorthand);
  for (P border : {P::Border, P::BorderTop, P::BorderRight, P::BorderBottom, P::BorderLeft, P::BorderBlock, P::BorderInline,
                   P::BorderBlockStart, P::BorderBlockEnd, P::BorderInlineStart, P::BorderInlineEnd})
    registry.setShorthand(border, nullptr, serializeBorderShorthand);
}

}  // namespace web::css
