// Hand-written parsers and shorthand serializers of the effects property group (css.md §6): transforms, filters,
// shapes, masks, motion path, will-change, transitions, animations, scroll-driven timelines, scroll snapping, UI.
//
// Most longhands use the generic grammar engine (values/value_grammar.h) and add Chrome's normal form of the specified
// value on top (what `el.style.getPropertyValue()` reports, tests/probes/props-effects-animation); the few whose syntax
// the engine cannot express (clip, transform-origin, color-scheme, -webkit-box-reflect, the transition and animation
// shorthands) are parsed here. Owned by props-effects-animation.
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "css/om/property_value_set.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/consume.h"
#include "css/values/image_value.h"
#include "css/values/value_grammar.h"

namespace web::css {

namespace {

using Ref = RefPtr<const CSSValue>;
using Vec = CSSValueVector;
using Sep = CSSValueList::Separator;

Ref kw(Keyword k) { return CSSKeywordValue::get(k); }
Ref num(double d, Unit u = Unit::Number) { return CSSNumericValue::create(d, u); }
Ref spaceList(Vec v) { return v.size() == 1 ? v[0] : CSSValueList::create(Sep::Space, std::move(v)); }
Ref commaList(Vec v) { return CSSValueList::create(Sep::Comma, std::move(v)); }
Keyword kwOf(const CSSValue& v) { return v.is<CSSKeywordValue>() ? v.to<CSSKeywordValue>().keyword() : Keyword::Invalid; }
Keyword kwOf(const Ref& v) { return v ? kwOf(*v) : Keyword::Invalid; }
bool isNumber(const CSSValue& v, double* out = nullptr) {
  if (!v.is<CSSNumericValue>()) return false;
  const auto& n = v.to<CSSNumericValue>();
  if (n.unit() != Unit::Number && n.unit() != Unit::Integer) return false;
  if (out) *out = n.value();
  return true;
}
bool isZeroLength(const CSSValue& v) {
  return v.is<CSSNumericValue>() && v.to<CSSNumericValue>().value() == 0 && categoryOf(v.to<CSSNumericValue>().unit()) == UnitCategory::Length;
}

void flatten(const Ref& v, Vec& out) {
  if (v && v->is<CSSValueList>() && v->to<CSSValueList>().separator() == Sep::Space) {
    for (const auto& i : v->to<CSSValueList>().items()) flatten(i, out);
  } else if (v) {
    out.push_back(v);
  }
}
Vec flat(const Ref& v) {
  Vec out;
  flatten(v, out);
  return out;
}
void flattenAny(const Ref& v, Vec& out) {
  if (v && v->is<CSSValueList>()) {
    for (const auto& i : v->to<CSSValueList>().items()) flattenAny(i, out);
  } else if (v) {
    out.push_back(v);
  }
}

TokenRange consumed(TokenRange& r) {
  TokenRange all = r;
  r = TokenRange(r.base(), r.end(), r.end());
  return all;
}

// The generic grammar of a property followed by a normalizer (the registered parser replaces the generic path, so
// the grammar is called here).
using Normalizer = Ref (*)(Ref);
template <PropertyId ID, Normalizer N>
Ref viaGrammar(TokenRange& r, const ParserContext& ctx) {
  const ValueGrammar* g = grammarForProperty(ID);
  if (!g || !g->valid()) return nullptr;
  Ref v = g->parse(r, ctx, grammarOptionsFor(ID));
  if (!v) return nullptr;
  consumed(r);
  return N(std::move(v));
}

// Each comma item of a list value through `f`; a null result rejects the value.
template <class F>
Ref mapItems(Ref v, F f) {
  if (!v->is<CSSValueList>() || v->to<CSSValueList>().separator() != Sep::Comma) return f(v);
  Vec out;
  for (const auto& i : v->to<CSSValueList>().items()) {
    Ref m = f(i);
    if (!m) return nullptr;
    out.push_back(std::move(m));
  }
  return commaList(std::move(out));
}

Ref keepAll(Ref v) { return v; }

// Hostile lists are cut off like the grammar engine's step budget does (CSS Values 4 has no limit; Blink bounds its parser).
constexpr size_t kMaxListItems = 8192;

// --- transforms --------------------------------------------------------------------------------------------------

// Transforms 2 §3: translate: none | <lp> [<lp> <length>?]? ; Chrome drops a zero z, then a zero y.
Ref normalizeTranslate(Ref v) {
  if (kwOf(v) == Keyword::None) return v;
  Vec it = flat(v);
  if (it.size() == 3 && isZeroLength(*it[2])) it.pop_back();
  if (it.size() == 2 && isZeroLength(*it[1])) it.pop_back();
  return spaceList(std::move(it));
}

// Transforms 2 §4: rotate: none | <angle> | [x | y | z | <number>{3}] && <angle>; the unit axes become keywords and
// the z axis is implied.
Ref normalizeRotate(Ref v) {
  if (kwOf(v) == Keyword::None) return v;
  Vec it = flat(v);
  Ref angle;
  Vec axis;
  for (auto& i : it) {
    if (i->is<CSSNumericValue>() && categoryOf(i->to<CSSNumericValue>().unit()) == UnitCategory::Angle) angle = i;
    else if (i->is<CSSCalcValue>() && i->to<CSSCalcValue>().type().matches(UnitCategory::Angle, false)) angle = i;
    else axis.push_back(i);
  }
  if (!angle) return nullptr;
  if (axis.size() == 1) {
    if (kwOf(axis[0]) == Keyword::Z) axis.clear();
    else if (kwOf(axis[0]) != Keyword::X && kwOf(axis[0]) != Keyword::Y) return nullptr;
  } else if (axis.size() == 3) {
    double a, b, c;
    if (!isNumber(*axis[0], &a) || !isNumber(*axis[1], &b) || !isNumber(*axis[2], &c)) return nullptr;
    if (a == 1 && b == 0 && c == 0) axis = {kw(Keyword::X)};
    else if (a == 0 && b == 1 && c == 0) axis = {kw(Keyword::Y)};
    else if (a == 0 && b == 0 && c == 1) axis.clear();
  } else if (!axis.empty()) {
    return nullptr;
  }
  axis.push_back(angle);
  return spaceList(std::move(axis));
}

// Transforms 2 §5: scale: none | [<number> | <percentage>]{1,3}; percentages are numbers, a repeated y and a unit z
// are dropped (a z other than 1 keeps all three).
Ref normalizeScale(Ref v) {
  if (kwOf(v) == Keyword::None) return v;
  Vec it = flat(v);
  std::vector<double> value(it.size(), 0);
  bool plain = true;
  for (size_t i = 0; i < it.size(); ++i) {
    if (it[i]->is<CSSNumericValue>() && it[i]->to<CSSNumericValue>().unit() == Unit::Percentage) {
      value[i] = it[i]->to<CSSNumericValue>().value() / 100;
      it[i] = num(value[i]);
    } else if (!isNumber(*it[i], &value[i])) {
      plain = false;
    }
  }
  if (!plain) return spaceList(std::move(it));
  if (it.size() == 3 && value[2] == 1) it.pop_back();
  if (it.size() == 2 && value[1] == value[0]) it.pop_back();
  return spaceList(std::move(it));
}

// Transforms 1 §?: transform-origin: [left | center | right | top | bottom | <lp>]
// | [[left | center | right | <lp>] && [top | center | bottom | <lp>]] <length>?; written positions are ordered x then y
// and a missing one is `center` (Blink ConsumeTransformOrigin).
Ref parseTransformOrigin(TokenRange& r, const ParserContext& ctx) {
  auto take = [&]() -> Ref {
    if (Ref k = consume::ident(r, {Keyword::Left, Keyword::Right, Keyword::Top, Keyword::Bottom, Keyword::Center})) return k;
    return consume::lengthPercentage(r, ctx);
  };
  Ref a = take();
  if (!a) return nullptr;
  Ref b = take();
  const Keyword ka = kwOf(a), kb = kwOf(b);
  const bool aVert = ka == Keyword::Top || ka == Keyword::Bottom, aHoriz = ka == Keyword::Left || ka == Keyword::Right;
  const bool bVert = kb == Keyword::Top || kb == Keyword::Bottom, bHoriz = kb == Keyword::Left || kb == Keyword::Right;
  Ref x, y;
  if (!b) {
    x = aVert ? kw(Keyword::Center) : a;
    y = aVert ? a : kw(Keyword::Center);
  } else if (aVert) {   // `top left`: the vertical keyword first needs a horizontal (or center) second
    if (!(bHoriz || kb == Keyword::Center)) return nullptr;
    x = b, y = a;
  } else if (bHoriz) {  // a horizontal keyword second: `center left` swaps, anything else is invalid
    if (ka != Keyword::Center) return nullptr;
    x = b, y = a;
  } else {
    (void)aHoriz;
    x = a, y = b;
  }
  (void)bVert;
  Vec out{x, y};
  if (b) {
    if (Ref z = consume::length(r, ctx)) out.push_back(z);
  }
  return CSSValueList::create(Sep::Space, std::move(out));
}

// --- filters -----------------------------------------------------------------------------------------------------

// Filter Effects 1 §5: blur and drop-shadow blur reject negatives, brightness / contrast / saturate reject negative
// amounts, and grayscale / invert / opacity / sepia clamp amounts over 1 (100%).
Ref fixFilterFunction(const Ref& item) {
  if (!item->is<CSSFunctionValue>()) return item;
  const auto& f = item->to<CSSFunctionValue>();
  auto negative = [](const CSSValue& v) {
    if (v.is<CSSNumericValue>()) return v.to<CSSNumericValue>().value() < 0;
    return false;
  };
  switch (f.name()) {
    case FunctionName::Blur:
      if (!f.items().empty() && negative(*f.items()[0])) return nullptr;
      return item;
    case FunctionName::Brightness: case FunctionName::Contrast: case FunctionName::Saturate:
      if (!f.items().empty() && negative(*f.items()[0])) return nullptr;
      return item;
    case FunctionName::Grayscale: case FunctionName::Invert: case FunctionName::Opacity: case FunctionName::Sepia: {
      if (f.items().empty()) return item;
      const CSSValue& a = *f.items()[0];
      if (negative(a)) return nullptr;
      if (a.is<CSSNumericValue>()) {
        const auto& n = a.to<CSSNumericValue>();
        const double limit = n.unit() == Unit::Percentage ? 100 : 1;
        if ((n.unit() == Unit::Percentage || n.unit() == Unit::Number || n.unit() == Unit::Integer) && n.value() > limit)
          return CSSFunctionValue::create(f.name(), {num(limit, n.unit())}, f.separator());
      }
      return item;
    }
    case FunctionName::DropShadow: {
      Vec parts;
      for (const auto& i : f.items()) flatten(i, parts);
      size_t lengths = 0;
      for (const auto& p : parts) {
        if (p->kind() == CSSValue::Kind::Color) continue;
        if (++lengths == 3 && negative(*p)) return nullptr;
      }
      return item;
    }
    default: return item;
  }
}

Ref normalizeFilter(Ref v) {
  if (kwOf(v) == Keyword::None) return v;
  if (!v->is<CSSValueList>()) return fixFilterFunction(v);
  Vec out;
  for (const auto& i : v->to<CSSValueList>().items()) {
    Ref f = fixFilterFunction(i);
    if (!f) return nullptr;
    out.push_back(std::move(f));
  }
  return CSSValueList::create(Sep::Space, std::move(out));
}

// --- clip, shapes --------------------------------------------------------------------------------------------------

// Masking 1 §6.1: clip: rect(<top>, <right>, <bottom>, <left>) | auto, edges auto or <length>; the arguments may be
// comma- or space-separated and serialize with commas.
Ref parseClip(TokenRange& r, const ParserContext& ctx) {
  if (Ref a = consume::ident(r, {Keyword::Auto})) return a;
  if (r.peek().type != TokenType::Function || !identEquals(r.peek().value, "rect")) return nullptr;
  TokenRange args = r.consumeBlock();
  Vec edges;
  for (int i = 0; i < 4; ++i) {
    args.consumeWhitespace();
    Ref e = consume::ident(args, {Keyword::Auto});
    if (!e) e = consume::length(args, ctx);
    if (!e) return nullptr;
    edges.push_back(e);
    args.consumeWhitespace();
    if (args.peek().type == TokenType::Comma) args.consume();
  }
  args.consumeWhitespace();
  if (!args.atEnd()) return nullptr;
  return CSSFunctionValue::create(FunctionName::Rect, std::move(edges));
}

bool isBox(Keyword k) {
  return k == Keyword::BorderBox || k == Keyword::PaddingBox || k == Keyword::ContentBox || k == Keyword::MarginBox ||
         k == Keyword::FillBox || k == Keyword::StrokeBox || k == Keyword::ViewBox;
}

// inset(): the grammar engine keeps only the first side; rebuild the side list (Box 4 §3 compression) and drop an
// all-zero radius.
Ref fixInset(const CSSFunctionValue& f) {
  const Vec& items = f.items();
  Vec sides;
  Ref radius;
  for (size_t i = 0; i < items.size(); ++i) {
    if (kwOf(items[i]) == Keyword::Round && i + 1 < items.size()) {
      radius = items[i + 1];
      break;
    }
    flatten(items[i], sides);
  }
  if (sides.empty()) return nullptr;
  auto expand = [](Vec& v) {
    if (v.size() == 1) v = {v[0], v[0], v[0], v[0]};
    else if (v.size() == 2) v = {v[0], v[1], v[0], v[1]};
    else if (v.size() == 3) v = {v[0], v[1], v[2], v[1]};
  };
  auto compress = [](Vec v) {
    if (v.size() == 4 && valuesEqual(v[1].get(), v[3].get())) v.pop_back();
    if (v.size() == 3 && valuesEqual(v[0].get(), v[2].get())) v.pop_back();
    if (v.size() == 2 && valuesEqual(v[0].get(), v[1].get())) v.pop_back();
    return v;
  };
  expand(sides);
  Vec out = compress(sides);
  if (radius) {
    Vec h, v;
    if (radius->is<CSSValueList>() && radius->to<CSSValueList>().separator() == Sep::Slash && radius->to<CSSValueList>().size() == 2) {
      h = flat(radius->to<CSSValueList>().items()[0]);
      v = flat(radius->to<CSSValueList>().items()[1]);
    } else {
      h = flat(radius);
    }
    if (h.empty() || h.size() > 4) return nullptr;
    if (v.empty()) v = h;
    expand(h), expand(v);
    bool zero = true;
    for (size_t i = 0; i < 4; ++i) zero = zero && isZeroLength(*h[i]) && isZeroLength(*v[i]);
    if (!zero) {
      bool same = true;
      for (size_t i = 0; i < 4; ++i) same = same && valuesEqual(h[i].get(), v[i].get());
      out.push_back(kw(Keyword::Round));
      Ref hv = spaceList(compress(h));
      out.push_back(same ? hv : CSSValueList::create(Sep::Slash, {hv, spaceList(compress(v))}));
    }
  }
  return CSSFunctionValue::create(FunctionName::Inset, std::move(out), Sep::Space);
}

// inset(<lp>{1,4} [round <'border-radius'>]?) parsed from its own tokens (the grammar engine keeps only the first
// side of the written list).
Ref parseInsetTokens(TokenRange args, const ParserContext& ctx) {
  Vec parts;
  while (true) {
    args.consumeWhitespace();
    if (args.atEnd()) break;
    if (args.peek().type == TokenType::Ident && identEquals(args.peek().value, "round")) {
      args.consume();
      Vec h, v;
      Vec* cur = &h;
      while (true) {
        args.consumeWhitespace();
        if (args.atEnd()) break;
        if (args.peek().isDelim('/')) {
          if (cur == &v) return nullptr;
          args.consume();
          cur = &v;
          continue;
        }
        Ref l = consume::lengthPercentage(args, ctx, ValueRange{0, std::numeric_limits<double>::infinity()});
        if (!l) return nullptr;
        cur->push_back(l);
      }
      if (h.empty() || h.size() > 4 || (cur == &v && v.empty()) || v.size() > 4) return nullptr;
      Ref radius = v.empty() ? spaceList(h) : CSSValueList::create(Sep::Slash, {spaceList(h), spaceList(v)});
      parts.push_back(kw(Keyword::Round));
      parts.push_back(radius);
      break;
    }
    Ref side = consume::lengthPercentage(args, ctx);
    if (!side) return nullptr;
    parts.push_back(side);
  }
  size_t sides = 0;
  while (sides < parts.size() && kwOf(parts[sides]) != Keyword::Round) ++sides;
  if (sides == 0 || sides > 4) return nullptr;
  return CSSFunctionValue::create(FunctionName::Inset, std::move(parts), Sep::Space);
}

// ray(): angle, size (closest-side is the default), contain, at <position>.
Ref fixRay(const CSSFunctionValue& f) {
  Vec parts = flat(CSSValueList::create(Sep::Space, f.items()));
  Ref angle, size, position;
  bool contain = false, at = false;
  for (const auto& p : parts) {
    if (at) { position = p; at = false; continue; }
    switch (kwOf(p)) {
      case Keyword::At: at = true; break;
      case Keyword::Contain: contain = true; break;
      case Keyword::ClosestSide: break;
      case Keyword::ClosestCorner: case Keyword::FarthestSide: case Keyword::FarthestCorner: case Keyword::Sides: size = p; break;
      default: angle = p;
    }
  }
  if (!angle) return nullptr;
  Vec out{angle};
  if (size) out.push_back(size);
  if (contain) out.push_back(kw(Keyword::Contain));
  if (position) out.push_back(kw(Keyword::At)), out.push_back(position);
  return CSSFunctionValue::create(FunctionName::Ray, std::move(out), Sep::Space);
}

// clip-path / shape-outside / offset-path: a basic shape and a reference box; the box that is the default of the
// property is dropped from a combined value (Chrome: `inset(10px) border-box` serializes as `inset(10px)`).
template <Keyword DefaultBox>
Ref normalizeShapeSource(Ref v, const Vec* insets = nullptr) {
  if (!v->is<CSSValueList>() && !v->is<CSSFunctionValue>()) return v;
  Vec parts = v->is<CSSValueList>() ? v->to<CSSValueList>().items() : Vec{v};
  Ref shape, box;
  for (auto& p : parts) {
    if (p->is<CSSFunctionValue>()) {
      const auto& f = p->to<CSSFunctionValue>();
      if (f.name() == FunctionName::Inset) p = insets && !insets->empty() ? (*insets)[0] : fixInset(f);
      else if (f.name() == FunctionName::Ray) p = fixRay(f);
      if (!p) return nullptr;
      shape = p;
    } else if (isBox(kwOf(p))) {
      box = p;
    }
  }
  if (!shape) return v;
  if (box && kwOf(box) == DefaultBox) box = nullptr;
  return box ? CSSValueList::create(Sep::Space, {shape, box}) : shape;
}

// The shape sources reparse an inset() from the property's own tokens.
template <PropertyId ID, Keyword DefaultBox>
Ref parseShapeSource(TokenRange& r, const ParserContext& ctx) {
  const TokenRange original = r;
  Ref v = viaGrammar<ID, keepAll>(r, ctx);
  if (!v) return nullptr;
  Vec insets;
  for (TokenRange scan = original; !scan.atEnd();) {
    const Token& t = scan.peek();
    if (t.type == TokenType::Function && identEquals(t.value, "inset")) {
      TokenRange block = scan.consumeBlock();
      Ref inset = parseInsetTokens(block, ctx);
      if (inset) inset = fixInset(inset->to<CSSFunctionValue>());
      if (!inset) return nullptr;
      insets.push_back(inset);
    } else {
      scan.consumeComponentValue();
    }
  }
  return normalizeShapeSource<DefaultBox>(std::move(v), &insets);
}

// view-timeline-inset items: a repeated value collapses.
Ref normalizeViewInset(Ref v) {
  return mapItems(v, [](const Ref& item) -> Ref {
    Vec it = flat(item);
    if (it.size() == 2 && valuesEqual(it[0].get(), it[1].get())) return it[0];
    return item;
  });
}

// --- masks -------------------------------------------------------------------------------------------------------

// Masking 1 §6.3 mask-repeat: [repeat-x | repeat-y | [repeat | space | round | no-repeat]{1,2}]#; a pair of the same
// keyword collapses and repeat / no-repeat pairs become repeat-x / repeat-y.
Ref normalizeMaskRepeat(Ref v) {
  return mapItems(v, [](const Ref& item) -> Ref {
    Vec it = flat(item);
    if (it.size() != 2) return item;
    const Keyword a = kwOf(it[0]), b = kwOf(it[1]);
    if (a == b) return it[0];
    if (a == Keyword::Repeat && b == Keyword::NoRepeat) return kw(Keyword::RepeatX);
    if (a == Keyword::NoRepeat && b == Keyword::Repeat) return kw(Keyword::RepeatY);
    return item;
  });
}

// mask-size: [<lp> | auto]{1,2} | cover | contain: a lone length gains `auto`, `auto auto` is `auto`.
Ref normalizeMaskSize(Ref v) {
  return mapItems(v, [](const Ref& item) -> Ref {
    Vec it = flat(item);
    if (it.size() == 1 && kwOf(it[0]) == Keyword::Invalid) return CSSValueList::create(Sep::Space, {it[0], kw(Keyword::Auto)});
    if (it.size() == 2 && kwOf(it[0]) == Keyword::Auto && kwOf(it[1]) == Keyword::Auto) return kw(Keyword::Auto);
    return item;
  });
}

// --- will-change, transitions, animations ---------------------------------------------------------------------------

AtomicString lowerName(StringView s) {
  std::u16string out(s.begin(), s.end());
  for (char16_t& c : out)
    if (c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c + 32);
  return AtomicString(StringView(out));
}

// Will Change 1 §2: auto | <animateable-feature>#, <animateable-feature> = scroll-position | contents | <custom-ident>
// (not will-change, none, all, auto, default or a CSS-wide keyword); known property names are lowercased.
Ref parseWillChange(TokenRange& r, const ParserContext&) {
  if (Ref a = consume::ident(r, {Keyword::Auto})) return a;
  Vec out;
  while (true) {
    r.consumeWhitespace();
    const Token& t = r.peek();
    if (t.type != TokenType::Ident || out.size() >= kMaxListItems) return nullptr;
    StringView n = t.value;
    for (const char* bad : {"will-change", "none", "all", "auto", "default", "initial", "inherit", "unset", "revert", "revert-layer"})
      if (identEquals(n, bad)) return nullptr;
    r.consume();
    if (identEquals(n, "scroll-position")) out.push_back(kw(Keyword::ScrollPosition));
    else if (identEquals(n, "contents")) out.push_back(kw(Keyword::Contents));
    else {
      out.push_back(CSSCustomIdentValue::create(AtomicString(n)));   // kept as written (Chrome does not lowercase)
    }
    r.consumeWhitespace();
    if (r.peek().type != TokenType::Comma) break;
    r.consume();
  }
  return out.empty() ? nullptr : (out.size() == 1 ? out[0] : commaList(std::move(out)));
}

// Transitions 1 §2.1: none | <single-transition-property>#; `none` only stands alone, known names are lowercased.
Ref parseTransitionProperty(TokenRange& r, const ParserContext&) {
  Vec out;
  bool none = false;
  while (true) {
    r.consumeWhitespace();
    const Token& t = r.peek();
    if (t.type != TokenType::Ident || out.size() >= kMaxListItems) return nullptr;
    StringView n = t.value;
    r.consume();
    if (identEquals(n, "none")) { none = true; out.push_back(kw(Keyword::None)); }
    else if (identEquals(n, "all")) out.push_back(kw(Keyword::All));
    else if (cssWideKeywordFromName(n) || identEquals(n, "default")) return nullptr;
    else {
      AtomicString lower = lowerName(n);
      out.push_back(CSSCustomIdentValue::create(n.size() > 2 && n[0] == u'-' && n[1] == u'-' ? AtomicString(n)
                                                : propertyIdFromName(lower.string().view()) != PropertyId::Invalid ? lower : AtomicString(n)));
    }
    r.consumeWhitespace();
    if (r.peek().type != TokenType::Comma) break;
    r.consume();
  }
  if (none && out.size() > 1) return nullptr;
  return out.size() == 1 ? out[0] : commaList(std::move(out));
}

// Animations 1 §3.2: [none | <keyframes-name>]#, a <string> naming the animation serializes as an identifier
// unless it spells `none`.
Ref normalizeAnimationName(Ref v) {
  return mapItems(v, [](const Ref& item) -> Ref {
    if (item->is<CSSStringValue>() && !(item->to<CSSStringValue>().value() == String("none")))
      return CSSCustomIdentValue::create(AtomicString(item->to<CSSStringValue>().value()));
    return item;
  });
}

// Scroll-driven Animations 1 §4.2 animation-timeline / §5.2: scroll([<scroller> || <axis>]?) and
// view([<axis> || <'view-timeline-inset'>]?) serialize without their default arguments.
Ref normalizeTimelineFunction(const Ref& item) {
  if (!item->is<CSSFunctionValue>()) return item;
  const auto& f = item->to<CSSFunctionValue>();
  Vec args;
  for (const auto& a : f.items()) flattenAny(a, args);
  Vec out;
  if (f.name() == FunctionName::Scroll) {
    Ref axis;
    for (const auto& a : args) {
      Keyword k = kwOf(a);
      if (k == Keyword::Root || k == Keyword::Self) out.push_back(a);
      else if (k == Keyword::X || k == Keyword::Y || k == Keyword::Inline) axis = a;
    }
    if (axis) out.push_back(axis);
    return CSSFunctionValue::create(FunctionName::Scroll, std::move(out), Sep::Space);
  }
  if (f.name() == FunctionName::View) {
    Ref axis;
    Vec insets;
    for (const auto& a : args) {
      Keyword k = kwOf(a);
      if (k == Keyword::X || k == Keyword::Y || k == Keyword::Inline) axis = a;
      else if (k != Keyword::Block) insets.push_back(a);
    }
    if (axis) out.push_back(axis);
    if (insets.size() == 2 && valuesEqual(insets[0].get(), insets[1].get())) insets.pop_back();
    if (insets.size() == 2 && kwOf(insets[0]) == Keyword::Auto && kwOf(insets[1]) == Keyword::Auto) insets.clear();
    if (insets.size() == 1 && kwOf(insets[0]) == Keyword::Auto) insets.clear();
    for (auto& i : insets) out.push_back(i);
    return CSSFunctionValue::create(FunctionName::View, std::move(out), Sep::Space);
  }
  return item;
}
Ref normalizeAnimationTimeline(Ref v) { return mapItems(v, [](const Ref& i) { return normalizeTimelineFunction(i); }); }

// animation-range-start / -end items: `normal | <lp> | <range-name> <lp>?`; the default offset of a named range
// (0% for the start, 100% for the end) is dropped.
template <int DefaultPercent>
Ref normalizeRangeOffset(Ref v) {
  return mapItems(v, [](const Ref& item) -> Ref {
    Vec it = flat(item);
    if (it.size() == 2 && it[1]->is<CSSNumericValue>() && it[1]->to<CSSNumericValue>().unit() == Unit::Percentage &&
        it[1]->to<CSSNumericValue>().value() == DefaultPercent)
      return it[0];
    return item;
  });
}

// Scroll Snap 1 §3.1 scroll-snap-type: `proximity` (the default strictness) is dropped; §6.1 scroll-snap-align: a
// repeated keyword collapses.
Ref normalizeSnapType(Ref v) {
  Vec it = flat(v);
  if (it.size() == 2 && kwOf(it[1]) == Keyword::Proximity) return it[0];
  if (it.size() == 2 && kwOf(it[0]) == Keyword::Mandatory) return CSSValueList::create(Sep::Space, {it[1], it[0]});
  return v;
}
Ref normalizeSnapAlign(Ref v) {
  Vec it = flat(v);
  if (it.size() == 2 && kwOf(it[0]) == kwOf(it[1])) return it[0];
  return v;
}

// Scroll Snap / Pointer Events: touch-action: auto | none | [pan-x | pan-left | pan-right] || [pan-y | pan-up | pan-down]
// || pinch-zoom | manipulation; canonical order is x pans, y pans, pinch-zoom.
Ref parseTouchAction(TokenRange& r, const ParserContext&) {
  unsigned bits = 0;
  Keyword single = Keyword::Invalid;
  int count = 0;
  while (!r.atEnd()) {
    r.consumeWhitespace();
    if (r.atEnd()) break;
    Ref k = consume::ident(r, {Keyword::Auto, Keyword::None, Keyword::Manipulation, Keyword::PanX, Keyword::PanY, Keyword::PanLeft,
                               Keyword::PanRight, Keyword::PanUp, Keyword::PanDown, Keyword::PinchZoom});
    if (!k) return nullptr;
    ++count;
    switch (kwOf(k)) {
      case Keyword::Auto: case Keyword::None: case Keyword::Manipulation: single = kwOf(k); break;
      case Keyword::PanX: if (bits & 3) return nullptr; bits |= 3; break;
      case Keyword::PanLeft: if (bits & 3) return nullptr; bits |= 1; break;
      case Keyword::PanRight: if (bits & 3) return nullptr; bits |= 2; break;
      case Keyword::PanY: if (bits & 12) return nullptr; bits |= 12; break;
      case Keyword::PanUp: if (bits & 12) return nullptr; bits |= 4; break;
      case Keyword::PanDown: if (bits & 12) return nullptr; bits |= 8; break;
      default: if (bits & 16) return nullptr; bits |= 16; break;
    }
  }
  if (single != Keyword::Invalid) return count == 1 ? kw(single) : nullptr;
  if (!bits) return nullptr;
  Vec out;
  if ((bits & 3) == 3) out.push_back(kw(Keyword::PanX));
  else if (bits & 1) out.push_back(kw(Keyword::PanLeft));
  else if (bits & 2) out.push_back(kw(Keyword::PanRight));
  if ((bits & 12) == 12) out.push_back(kw(Keyword::PanY));
  else if (bits & 4) out.push_back(kw(Keyword::PanUp));
  else if (bits & 8) out.push_back(kw(Keyword::PanDown));
  if (bits & 16) out.push_back(kw(Keyword::PinchZoom));
  return spaceList(std::move(out));
}

// Scroll Snap / Pop-up: scroll-marker-group: none | [before | after] [links | tabs]? (Chrome 156).
Ref parseScrollMarkerGroup(TokenRange& r, const ParserContext&) {
  if (Ref n = consume::ident(r, {Keyword::None})) return n;
  Ref pos = consume::ident(r, {Keyword::Before, Keyword::After});
  if (!pos) return nullptr;
  Ref type = consume::ident(r, {Keyword::Links, Keyword::Tabs});
  return type ? CSSValueList::create(Sep::Space, {pos, type}) : pos;
}

// timeline-scope: none | <dashed-ident>#  (Chrome 156 has no `all`).
Ref parseTimelineScope(TokenRange& r, const ParserContext&) {
  if (Ref n = consume::ident(r, {Keyword::None})) return n;
  return consume::commaList(r, [](TokenRange& t) { return consume::dashedIdent(t); });
}

// --- UI -----------------------------------------------------------------------------------------------------------

// Basic UI 4 §6.1: cursor: [<image> [<x> <y>]?,]* <keyword>; hotspots are integers (Chrome truncates), the legacy
// -webkit-grab / -webkit-zoom-* spellings are keywords, strings in image-set() become url()s.
Ref urlifyImageSet(const Ref& image, const ParserContext& ctx);
Ref urlify(const Ref& v, const ParserContext& ctx) {
  if (v && v->is<CSSStringValue>()) return CSSImageValue::create(CSSURLValue::create(v->to<CSSStringValue>().value(), ctx.baseURL));
  return v;
}
Ref urlifyImageSet(const Ref& image, const ParserContext& ctx) {
  if (!image || !image->is<CSSImageSetValue>()) return image;
  auto options = image->to<CSSImageSetValue>().options();
  for (auto& o : options) o.image = urlify(o.image, ctx);
  return CSSImageSetValue::create(std::move(options), image->to<CSSImageSetValue>().webkitPrefixed());
}

Ref parseCursor(TokenRange& r, const ParserContext& ctx) {
  Vec items;
  while (true) {
    r.consumeWhitespace();
    const Token& t = r.peek();
    if (t.type == TokenType::Ident) {
      StringView n = t.value;
      static const struct { const char* name; Keyword k; } kLegacy[] = {{"-webkit-grab", Keyword::Grab}, {"-webkit-grabbing", Keyword::Grabbing},
                                                                          {"-webkit-zoom-in", Keyword::ZoomIn}, {"-webkit-zoom-out", Keyword::ZoomOut}};
      for (const auto& l : kLegacy) {
        if (identEquals(n, l.name)) {
          r.consume();
          items.push_back(CSSCustomIdentValue::create(AtomicString(n)));
          return items.size() == 1 ? items[0] : commaList(std::move(items));   // keyword last
        }
      }
      Ref k = consume::ident(r);
      static const Keyword kAllowed[] = {Keyword::Auto, Keyword::Default, Keyword::None, Keyword::ContextMenu, Keyword::Help, Keyword::Pointer,
                                         Keyword::Progress, Keyword::Wait, Keyword::Cell, Keyword::Crosshair, Keyword::Text, Keyword::VerticalText,
                                         Keyword::Alias, Keyword::Copy, Keyword::Move, Keyword::NoDrop, Keyword::NotAllowed, Keyword::Grab,
                                         Keyword::Grabbing, Keyword::EResize, Keyword::NResize, Keyword::NeResize, Keyword::NwResize,
                                         Keyword::SResize, Keyword::SeResize, Keyword::SwResize, Keyword::WResize, Keyword::EwResize,
                                         Keyword::NsResize, Keyword::NeswResize, Keyword::NwseResize, Keyword::ColResize, Keyword::RowResize,
                                         Keyword::AllScroll, Keyword::ZoomIn, Keyword::ZoomOut};
      if (!k || std::find(std::begin(kAllowed), std::end(kAllowed), kwOf(k)) == std::end(kAllowed)) return nullptr;
      items.push_back(k);
      return items.size() == 1 ? items[0] : commaList(std::move(items));
    }
    Ref image = consume::image(r, ctx);
    if (!image) return nullptr;
    image = urlifyImageSet(image, ctx);
    r.consumeWhitespace();
    Ref x = consume::number(r, ctx);
    if (x) {
      Ref y = consume::number(r, ctx);
      if (!y) return nullptr;
      double dx = x->to<CSSNumericValue>().value(), dy = y->to<CSSNumericValue>().value();
      image = CSSValueList::create(Sep::Space, {image, num(std::trunc(dx)), num(std::trunc(dy))});
    }
    items.push_back(image);
    r.consumeWhitespace();
    if (r.peek().type != TokenType::Comma) return nullptr;
    r.consume();
  }
}

// Color Adjust 1 §2: color-scheme: normal | [light | dark | <custom-ident>]+ && only?; `only` goes last.
Ref parseColorScheme(TokenRange& r, const ParserContext&) {
  if (Ref n = consume::ident(r, {Keyword::Normal})) return n;
  Vec out;
  bool only = false, onlyLast = false;
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd() || r.peek().type != TokenType::Ident) break;
    StringView n = r.peek().value;
    if (onlyLast) return nullptr;   // `only` in the middle is invalid: it comes first or last
    if (identEquals(n, "only")) {
      if (only) return nullptr;
      only = true, onlyLast = !out.empty();
      r.consume();
      continue;
    }
    if (identEquals(n, "normal") || cssWideKeywordFromName(n) || identEquals(n, "default")) return nullptr;
    r.consume();
    if (identEquals(n, "light")) out.push_back(kw(Keyword::Light));
    else if (identEquals(n, "dark")) out.push_back(kw(Keyword::Dark));
    else out.push_back(CSSCustomIdentValue::create(AtomicString(n)));
  }
  if (out.empty()) return nullptr;
  if (only) out.push_back(kw(Keyword::Only));
  return spaceList(std::move(out));
}

// View Transitions 1 §2.1: view-transition-name: none | <custom-ident> | match-element (`auto` is not an identifier).
Ref parseViewTransitionName(TokenRange& r, const ParserContext&) {
  if (Ref n = consume::ident(r, {Keyword::None})) return n;
  const Token& t = r.peek();
  if (t.type == TokenType::Ident && identEquals(t.value, "auto")) return nullptr;
  return consume::customIdent(r, {Keyword::None, Keyword::Auto});
}

// view-transition-class: none | <custom-ident>+ (none excluded from the identifiers).
Ref parseViewTransitionClass(TokenRange& r, const ParserContext&) {
  if (Ref n = consume::ident(r, {Keyword::None})) return n;
  Vec out;
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd()) break;
    Ref i = consume::customIdent(r, {Keyword::None});
    if (!i || out.size() >= kMaxListItems) return nullptr;
    out.push_back(i);
  }
  return out.empty() ? nullptr : spaceList(std::move(out));
}

// Color HDR 1: dynamic-range-limit-mix() needs at least one non-zero percentage.
Ref normalizeDynamicRangeLimit(Ref v) {
  if (!v->is<CSSFunctionValue>()) return v;
  double total = 0;
  bool dynamic = false;
  for (const auto& arg : v->to<CSSFunctionValue>().items()) {
    Vec lp = flat(arg);
    if (lp.size() == 2 && lp[1]->is<CSSNumericValue>()) total += lp[1]->to<CSSNumericValue>().value();
    else dynamic = true;
  }
  return total > 0 || dynamic ? v : nullptr;
}

// Chrome: -webkit-box-reflect: <direction> <length-percentage>? <image>? <number>{1,4}? ; serialized with the offset
// always present and, when slice numbers are given, a trailing `fill`.
Ref parseBoxReflect(TokenRange& r, const ParserContext& ctx) {
  // (Chrome's CSS.supports rejects `none`, yet it is the property's computed initial value; accepted here.)
  if (Ref none = consume::ident(r, {Keyword::None})) return none;
  Ref dir = consume::ident(r, {Keyword::Above, Keyword::Below, Keyword::Left, Keyword::Right});
  if (!dir) return nullptr;
  Ref offset = consume::lengthPercentage(r, ctx);
  if (!offset) offset = num(0, Unit::Px);
  Vec out{dir, offset};
  r.consumeWhitespace();
  if (!r.atEnd()) {
    Ref image = consume::image(r, ctx);
    if (!image) return nullptr;
    out.push_back(image);
    Vec slice;
    for (int i = 0; i < 4; ++i) {
      Ref n = consume::number(r, ctx);
      if (!n) break;
      slice.push_back(n);
    }
    if (!slice.empty()) {
      for (auto& s : slice) out.push_back(s);
      out.push_back(kw(Keyword::Fill));
    }
  }
  return CSSValueList::create(Sep::Space, std::move(out));
}

// UA sheets: -internal-auto-base(<auto value>, <base-appearance value>) as the whole value of a property with a parser
// of its own (property_parser.cpp handles the properties without one); each argument is a value of the property.
template <PropertyId ID, LonghandParser P>
Ref parseWithAutoBase(TokenRange& r, const ParserContext& ctx) {
  if (ctx.isUA() && r.peek().type == TokenType::Function && identEquals(r.peek().value, "-internal-auto-base")) {
    TokenRange args = r.consumeBlock();
    Vec items;
    while (!args.atEnd()) {
      const Token* start = args.begin();
      while (!args.atEnd() && args.peek().type != TokenType::Comma) args.consumeComponentValue();
      TokenRange item = TokenRange(args.base(), start, args.begin()).trimmed();
      if (!args.atEnd()) args.consume();
      Ref v = item.atEnd() ? nullptr : parseLonghandValue(ID, item, ctx);
      if (!v) return nullptr;
      items.push_back(std::move(v));
    }
    return items.size() == 2 ? CSSFunctionValue::create(FunctionName::InternalAutoBase, std::move(items)) : nullptr;
  }
  return P(r, ctx);
}

// Values Chrome 156 rejects although the property grammar lists them (not yet enabled).
template <PropertyId ID, Keyword Bad>
Ref viaGrammarRejecting(TokenRange& r, const ParserContext& ctx) {
  Ref v = viaGrammar<ID, keepAll>(r, ctx);
  return v && kwOf(v) == Bad ? nullptr : v;
}

// --- shorthands: transition, animation ---------------------------------------------------------------------------

// Splits `r` at top-level commas into non-empty layers.
bool splitLayers(TokenRange r, std::vector<TokenRange>& layers) {
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().type == TokenType::Comma) {
      TokenRange layer = TokenRange(r.base(), start, r.begin()).trimmed();
      if (layer.atEnd()) return false;
      layers.push_back(layer);
      r.consume();
      start = r.begin();
    } else {
      r.consumeComponentValue();
    }
  }
  TokenRange last = TokenRange(r.base(), start, r.end()).trimmed();
  if (last.atEnd()) return false;
  layers.push_back(last);
  return true;
}

// Per-layer component values of a shorthand, one row per slot; a slot no layer wrote becomes an implicit `initial`
// longhand, a slot some layers wrote takes the longhand's initial value in the others.
struct LayerTable {
  std::vector<PropertyId> slots;
  std::vector<std::vector<Ref>> value;   // [slot][layer]
  explicit LayerTable(std::vector<PropertyId> s, size_t layers) : slots(std::move(s)), value(slots.size(), std::vector<Ref>(layers)) {}
  size_t index(PropertyId id) const { return static_cast<size_t>(std::find(slots.begin(), slots.end(), id) - slots.begin()); }
  Ref& at(PropertyId id, size_t layer) { return value[index(id)][layer]; }
  void emit(PropertyId shorthand, bool important, std::vector<CSSPropertyValue>& out) const {
    static const Ref initial(&CSSWideKeywordValue::get(CSSWideKeyword::Initial));
    for (PropertyId longhand : longhandsOf(shorthand)) {
      const size_t s = index(longhand);
      bool written = false;
      if (s < slots.size())
        for (const Ref& v : value[s]) written = written || v;
      if (!written) {
        out.push_back({longhand, AtomicString(), initial, important, true});
        continue;
      }
      Vec items;
      for (const Ref& v : value[s]) {
        Ref item = v;
        if (!item) {
          item = initialValueOf(longhand);
          if (item && item->is<CSSValueList>() && item->to<CSSValueList>().separator() == Sep::Comma) item = item->to<CSSValueList>().items()[0];
        }
        items.push_back(item ? item : kw(Keyword::None));
      }
      out.push_back({longhand, AtomicString(), items.size() == 1 ? items[0] : commaList(std::move(items)), important, false});
    }
  }
};

bool nonNegativeTime(const Ref& t) { return t->is<CSSNumericValue>() ? t->to<CSSNumericValue>().value() >= 0 : true; }

// Transitions 1 §2: <single-transition> = [none | <single-transition-property>] || <time> || <easing-function> || <time>
// || <transition-behavior-value>; `none` only in a single transition.
bool parseTransitionShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> layers;
  if (!splitLayers(range, layers)) return false;
  consumed(range);
  LayerTable table({PropertyId::TransitionProperty, PropertyId::TransitionDuration, PropertyId::TransitionTimingFunction,
                    PropertyId::TransitionDelay, PropertyId::TransitionBehavior}, layers.size());
  for (size_t l = 0; l < layers.size(); ++l) {
    TokenRange t = layers[l];
    while (true) {
      t.consumeWhitespace();
      if (t.atEnd()) break;
      Ref v;
      if ((v = consume::time(t, ctx))) {
        if (!table.at(PropertyId::TransitionDuration, l) && nonNegativeTime(v)) table.at(PropertyId::TransitionDuration, l) = v;
        else if (!table.at(PropertyId::TransitionDelay, l)) table.at(PropertyId::TransitionDelay, l) = v;
        else return false;
      } else if ((v = consume::easingFunction(t, ctx))) {
        if (table.at(PropertyId::TransitionTimingFunction, l)) return false;
        table.at(PropertyId::TransitionTimingFunction, l) = v;
      } else if ((v = consume::ident(t, {Keyword::Normal, Keyword::AllowDiscrete}))) {
        if (table.at(PropertyId::TransitionBehavior, l)) return false;
        table.at(PropertyId::TransitionBehavior, l) = v;
      } else if (t.peek().type == TokenType::Ident) {
        if (table.at(PropertyId::TransitionProperty, l)) return false;
        TokenRange one(t.base(), t.begin(), t.begin() + 1);
        Ref p = parseTransitionProperty(one, ctx);
        if (!p || (kwOf(p) == Keyword::None && layers.size() > 1)) return false;
        table.at(PropertyId::TransitionProperty, l) = p;
        t.consume();
      } else {
        return false;
      }
    }
  }
  table.emit(PropertyId::Transition, important, out);
  return true;
}

// Animations 1 §3: <single-animation> = <time> || <easing-function> || <time> || <iteration-count> || <direction> ||
// <fill-mode> || <play-state> || [none | <keyframes-name>] (Chrome 156's shorthand has no timeline component; a
// negative first time is the delay).
bool parseAnimationShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> layers;
  if (!splitLayers(range, layers)) return false;
  consumed(range);
  using P = PropertyId;
  LayerTable table({P::AnimationName, P::AnimationDuration, P::AnimationTimingFunction, P::AnimationDelay, P::AnimationIterationCount,
                    P::AnimationDirection, P::AnimationFillMode, P::AnimationPlayState}, layers.size());
  for (size_t l = 0; l < layers.size(); ++l) {
    TokenRange t = layers[l];
    while (true) {
      t.consumeWhitespace();
      if (t.atEnd()) break;
      Ref v;
      auto slot = [&](P id) -> Ref& { return table.at(id, l); };
      if ((v = consume::time(t, ctx))) {
        if (!slot(P::AnimationDuration) && nonNegativeTime(v)) slot(P::AnimationDuration) = v;
        else if (!slot(P::AnimationDelay)) slot(P::AnimationDelay) = v;
        else return false;
      } else if (!slot(P::AnimationTimingFunction) && (v = consume::easingFunction(t, ctx))) {
        slot(P::AnimationTimingFunction) = v;
      } else if (!slot(P::AnimationIterationCount) && (v = consume::ident(t, {Keyword::Infinite}))) {
        slot(P::AnimationIterationCount) = v;
      } else if (!slot(P::AnimationIterationCount) && (v = consume::number(t, ctx, ValueRange{0, INFINITY}))) {
        slot(P::AnimationIterationCount) = v;
      } else if (!slot(P::AnimationDirection) && (v = consume::ident(t, {Keyword::Normal, Keyword::Reverse, Keyword::Alternate, Keyword::AlternateReverse}))) {
        slot(P::AnimationDirection) = v;
      } else if (!slot(P::AnimationFillMode) && (v = consume::ident(t, {Keyword::None, Keyword::Forwards, Keyword::Backwards, Keyword::Both}))) {
        slot(P::AnimationFillMode) = v;
      } else if (!slot(P::AnimationPlayState) && (v = consume::ident(t, {Keyword::Running, Keyword::Paused}))) {
        slot(P::AnimationPlayState) = v;
      } else if (!slot(P::AnimationName)) {
        if ((v = consume::ident(t, {Keyword::None}))) slot(P::AnimationName) = v;
        else if ((v = consume::string(t))) slot(P::AnimationName) = normalizeAnimationName(v);
        else if ((v = consume::customIdent(t))) slot(P::AnimationName) = v;
        else return false;
      } else {
        return false;
      }
    }
  }
  table.emit(PropertyId::Animation, important, out);
  return true;
}

// Masking 1 §6.3: mask: <mask-layer>#, <mask-layer> = <mask-reference> || <position> [/ <bg-size>]? || <repeat-style> ||
// <geometry-box> || [<geometry-box> | no-clip] || <compositing-operator> || <masking-mode>. The first box sets both
// the origin and the clip (Backgrounds 3 §2.2 "if one <box> value is present then it sets both").
bool parseMaskShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> layers;
  if (!splitLayers(range, layers)) return false;
  consumed(range);
  using P = PropertyId;
  LayerTable table({P::MaskImage, P::MaskPosition, P::MaskSize, P::MaskRepeat, P::MaskOrigin, P::MaskClip, P::MaskComposite, P::MaskMode},
                   layers.size());
  for (size_t l = 0; l < layers.size(); ++l) {
    TokenRange t = layers[l];
    bool boxSeen = false;
    while (true) {
      t.consumeWhitespace();
      if (t.atEnd()) break;
      Ref v;
      auto slot = [&](P id) -> Ref& { return table.at(id, l); };
      if (!slot(P::MaskImage) && (v = consume::ident(t, {Keyword::None}))) {
        slot(P::MaskImage) = v;
      } else if (!slot(P::MaskComposite) && (v = consume::ident(t, {Keyword::Add, Keyword::Subtract, Keyword::Intersect, Keyword::Exclude}))) {
        slot(P::MaskComposite) = v;
      } else if (!slot(P::MaskMode) && (v = consume::ident(t, {Keyword::Alpha, Keyword::Luminance, Keyword::MatchSource}))) {
        slot(P::MaskMode) = v;
      } else if (!slot(P::MaskRepeat) && (v = consume::ident(t, {Keyword::RepeatX, Keyword::RepeatY, Keyword::Repeat, Keyword::Space,
                                                                  Keyword::Round, Keyword::NoRepeat}))) {
        Keyword k = kwOf(v);
        if (k != Keyword::RepeatX && k != Keyword::RepeatY) {
          if (Ref second = consume::ident(t, {Keyword::Repeat, Keyword::Space, Keyword::Round, Keyword::NoRepeat}))
            v = CSSValueList::create(Sep::Space, {v, second});
        }
        slot(P::MaskRepeat) = normalizeMaskRepeat(v);
      } else if ((v = consume::ident(t, {Keyword::BorderBox, Keyword::PaddingBox, Keyword::ContentBox, Keyword::FillBox, Keyword::StrokeBox,
                                         Keyword::ViewBox, Keyword::NoClip}))) {
        if (kwOf(v) == Keyword::NoClip) {
          if (slot(P::MaskClip)) return false;
          slot(P::MaskClip) = v;
          if (!slot(P::MaskOrigin)) boxSeen = false;
        } else if (!boxSeen) {
          slot(P::MaskOrigin) = v;
          if (!slot(P::MaskClip)) slot(P::MaskClip) = v;
          boxSeen = true;
        } else {
          if (slot(P::MaskClip) && kwOf(slot(P::MaskClip)) != kwOf(slot(P::MaskOrigin))) return false;
          slot(P::MaskClip) = v;
        }
      } else if (!slot(P::MaskPosition) && (v = consume::position(t, ctx, consume::PositionSyntax::Position))) {
        slot(P::MaskPosition) = v;
        t.consumeWhitespace();
        if (t.peek().isDelim('/')) {
          t.consume();
          t.consumeWhitespace();
          Ref w = consume::ident(t, {Keyword::Cover, Keyword::Contain, Keyword::Auto});
          if (!w) w = consume::lengthPercentage(t, ctx, ValueRange{0, INFINITY});
          if (!w) return false;
          Ref h;
          if (kwOf(w) != Keyword::Cover && kwOf(w) != Keyword::Contain) {
            h = consume::ident(t, {Keyword::Auto});
            if (!h) h = consume::lengthPercentage(t, ctx, ValueRange{0, INFINITY});
          }
          slot(P::MaskSize) = normalizeMaskSize(h ? CSSValueList::create(Sep::Space, {w, h}) : w);
        }
      } else if (!slot(P::MaskImage) && (v = consume::image(t, ctx))) {
        slot(P::MaskImage) = v;
      } else {
        return false;
      }
    }
  }
  table.emit(PropertyId::Mask, important, out);
  return true;
}

// Scroll-driven Animations 1 §5.3: view-timeline: [<'view-timeline-name'> [<'view-timeline-axis'> || <'view-timeline-inset'>]?]#.
bool parseViewTimelineShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> layers;
  if (!splitLayers(range, layers)) return false;
  consumed(range);
  using P = PropertyId;
  LayerTable table({P::ViewTimelineName, P::ViewTimelineAxis, P::ViewTimelineInset}, layers.size());
  for (size_t l = 0; l < layers.size(); ++l) {
    TokenRange t = layers[l];
    t.consumeWhitespace();
    Ref name = consume::ident(t, {Keyword::None});
    if (!name) name = consume::dashedIdent(t);
    if (!name) return false;
    table.at(P::ViewTimelineName, l) = name;
    while (true) {
      t.consumeWhitespace();
      if (t.atEnd()) break;
      Ref v;
      if (!table.at(P::ViewTimelineAxis, l) && (v = consume::ident(t, {Keyword::Block, Keyword::Inline, Keyword::X, Keyword::Y}))) {
        table.at(P::ViewTimelineAxis, l) = v;
      } else if (!table.at(P::ViewTimelineInset, l)) {
        Vec insets;
        for (int n = 0; n < 2; ++n) {
          t.consumeWhitespace();
          Ref e = consume::ident(t, {Keyword::Auto});
          if (!e) e = consume::lengthPercentage(t, ctx);
          if (!e) break;
          insets.push_back(e);
        }
        if (insets.empty()) return false;
        table.at(P::ViewTimelineInset, l) = normalizeViewInset(spaceList(std::move(insets)));
      } else {
        return false;
      }
    }
  }
  table.emit(PropertyId::ViewTimeline, important, out);
  return true;
}

// Scroll-driven Animations 1 §6.2: animation-range: [<'animation-range-start'> <'animation-range-end'>?]#; an omitted end
// is the start's own range name (with the default 100% offset) when it has one, else `normal`.
bool parseAnimationRangeShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> layers;
  if (!splitLayers(range, layers)) return false;
  consumed(range);
  LayerTable table({PropertyId::AnimationRangeStart, PropertyId::AnimationRangeEnd}, layers.size());
  auto one = [&](TokenRange& t) -> Ref {
    t.consumeWhitespace();
    if (Ref n = consume::ident(t, {Keyword::Normal})) return n;
    Ref name = consume::ident(t, {Keyword::Cover, Keyword::Contain, Keyword::Entry, Keyword::Exit, Keyword::EntryCrossing, Keyword::ExitCrossing});
    t.consumeWhitespace();
    Ref offset = consume::lengthPercentage(t, ctx);
    if (!name && !offset) return nullptr;
    return name && offset ? CSSValueList::create(Sep::Space, {name, offset}) : (name ? name : offset);
  };
  for (size_t l = 0; l < layers.size(); ++l) {
    TokenRange t = layers[l];
    Ref start = one(t);
    if (!start) return false;
    t.consumeWhitespace();
    Ref end;
    if (!t.atEnd()) {
      end = one(t);
      t.consumeWhitespace();
      if (!end || !t.atEnd()) return false;
    } else {
      Vec parts = flat(start);
      end = kwOf(parts[0]) != Keyword::Invalid && kwOf(parts[0]) != Keyword::Normal ? parts[0] : kw(Keyword::Normal);
    }
    table.at(PropertyId::AnimationRangeStart, l) = normalizeRangeOffset<0>(start);
    table.at(PropertyId::AnimationRangeEnd, l) = normalizeRangeOffset<100>(end);
  }
  table.emit(PropertyId::AnimationRange, important, out);
  return true;
}

// --- shorthand serialization (Chrome's StylePropertySerializer) ---------------------------------------------------------

struct Gathered {
  std::vector<const CSSPropertyValue*> v;   // in the shorthand's longhand order
  bool anyImplicit = false;
  String early;                              // a CSS-wide keyword shared by all longhands
  bool failed = false;
};

Gathered gather(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Gathered g;
  size_t wide = 0;
  for (PropertyId l : longhandsOf(shorthand)) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!g.v.empty() && p->important != g.v[0]->important)) { g.failed = true; return g; }
    g.anyImplicit = g.anyImplicit || p->implicit;
    if (p->value->kind() == CSSValue::Kind::PendingSubstitution || p->value->kind() == CSSValue::Kind::Unparsed) { g.failed = true; return g; }
    if (p->value->kind() == CSSValue::Kind::CSSWide && !p->implicit) ++wide;
    g.v.push_back(p);
  }
  if (wide) {
    // All longhands must carry the same CSS-wide keyword; otherwise the shorthand has no serialization.
    const String first = g.v[0]->value->cssText();
    if (wide != g.v.size()) g.failed = true;
    for (const auto* p : g.v)
      if (!(p->value->cssText() == first)) g.failed = true;
    g.early = first;
  }
  return g;
}

// The value an implicit longhand stands for: its initial value (the first layer of a list).
Ref implicitValue(PropertyId id) {
  Ref v = initialValueOf(id);
  if (v && v->is<CSSValueList>() && v->to<CSSValueList>().separator() == Sep::Comma) return v->to<CSSValueList>().items()[0];
  return v ? v : kw(Keyword::None);
}
const CSSValue* valueOf(const CSSPropertyValue* e) {
  static thread_local std::vector<Ref> keep;   // keeps the substituted initial values alive for the serializer's duration
  if (!e->implicit) return e->value.get();
  keep.push_back(implicitValue(e->id));
  if (keep.size() > 64) keep.erase(keep.begin(), keep.begin() + 32);
  return keep.back().get();
}
String layerText(const CSSValue* v, size_t i) {
  if (v->is<CSSValueList>() && v->to<CSSValueList>().separator() == Sep::Comma) {
    const auto& items = v->to<CSSValueList>().items();
    return items[i % items.size()]->cssText();
  }
  return v->cssText();
}
size_t layerCount(const CSSValue* v) {
  return v->is<CSSValueList>() && v->to<CSSValueList>().separator() == Sep::Comma ? v->to<CSSValueList>().size() : 1;
}

String joinLayers(const std::vector<std::string>& layers) {
  std::string out;
  for (size_t i = 0; i < layers.size(); ++i) out += (i ? ", " : "") + layers[i];
  return String::fromUtf8(out);
}
void append(std::string& s, const String& part) {
  if (!s.empty()) s += ' ';
  s += part.toUtf8();
}

#define EFFECTS_GATHER(SHORTHAND)                                                  \
  Gathered g = gather(SHORTHAND, set);                                             \
  if (g.failed) return String::emptyString();                                      \
  if (!g.early.isEmpty()) return g.early;                                          \
  auto entry = [&](PropertyId id) -> const CSSPropertyValue* {                     \
    std::span<const PropertyId> l = longhandsOf(SHORTHAND);                        \
    size_t i = static_cast<size_t>(std::find(l.begin(), l.end(), id) - l.begin()); \
    return i < g.v.size() ? g.v[i] : nullptr;                                      \
  };                                                                               \
  auto at = [&](PropertyId id) -> const CSSValue* { return valueOf(entry(id)); };

// transition: per transition [property] [duration] [timing] [delay] [behavior]; defaults are omitted, the property is
// printed when it is not `all` or nothing else is, the duration when it is not 0s or a delay follows (Blink).
String serializeTransition(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  using P = PropertyId;
  const CSSValue* prop = at(P::TransitionProperty);
  std::vector<std::string> layers;
  for (size_t i = 0; i < layerCount(prop); ++i) {
    String property = layerText(prop, i), duration = layerText(at(P::TransitionDuration), i), timing = layerText(at(P::TransitionTimingFunction), i),
           delay = layerText(at(P::TransitionDelay), i), behavior = layerText(at(P::TransitionBehavior), i);
    const bool implicitDuration = entry(P::TransitionDuration)->implicit;
    const bool showDelay = !(delay == String("0s"));
    std::string s;
    // A property named like another component (`normal`, `ease`, ...) would read back as that component.
    for (const char* clash : {"normal", "allow-discrete", "ease", "ease-in", "ease-out", "ease-in-out", "linear", "step-start", "step-end"})
      if (property == String(clash)) return String::emptyString();
    if (!(property == String("all"))) append(s, property);
    if (!implicitDuration && (!(duration == String("0s")) || showDelay)) append(s, duration);
    if (!(timing == String("ease"))) append(s, timing);
    if (showDelay) append(s, delay);
    if (!(behavior == String("normal"))) append(s, behavior);
    if (s.empty()) s = property.toUtf8();
    layers.push_back(s);
  }
  return joinLayers(layers);
}

// animation: the specified shorthand lists every component ("1s ease 0s 1 normal none running foo"); the computed one
// (all longhands explicit) omits defaults, with the name last.
String serializeAnimation(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  using P = PropertyId;
  // The reset-only longhands must be initial for the shorthand to represent the declaration.
  for (auto [id, initial] : {std::pair{P::AnimationTimeline, "auto"}, std::pair{P::AnimationRangeStart, "normal"},
                             std::pair{P::AnimationRangeEnd, "normal"}}) {
    if (!(layerText(at(id), 0) == String(initial))) return String::emptyString();
  }
  const CSSValue* name = at(P::AnimationName);
  std::vector<std::string> layers;
  for (size_t i = 0; i < layerCount(name); ++i) {
    String n = layerText(name, i), duration = layerText(at(P::AnimationDuration), i), timing = layerText(at(P::AnimationTimingFunction), i),
           delay = layerText(at(P::AnimationDelay), i), count = layerText(at(P::AnimationIterationCount), i),
           direction = layerText(at(P::AnimationDirection), i), fill = layerText(at(P::AnimationFillMode), i),
           play = layerText(at(P::AnimationPlayState), i);
    std::string s;
    if (g.anyImplicit) {
      for (const String* part : {&duration, &timing, &delay, &count, &direction, &fill, &play, &n}) append(s, *part);
    } else {
      const bool showDelay = !(delay == String("0s"));
      if (!(duration == String("0s")) || showDelay) append(s, duration);
      if (!(timing == String("ease"))) append(s, timing);
      if (showDelay) append(s, delay);
      if (!(count == String("1"))) append(s, count);
      if (!(direction == String("normal"))) append(s, direction);
      if (!(fill == String("none"))) append(s, fill);
      if (!(play == String("running"))) append(s, play);
      if (!(n == String("none")) || s.empty()) append(s, n);
    }
    layers.push_back(s);
  }
  return joinLayers(layers);
}

// scroll-timeline: <'scroll-timeline-name'> <'scroll-timeline-axis'>? ; view-timeline adds <'view-timeline-inset'>.
String serializeTimeline(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  const bool view = shorthand == PropertyId::ViewTimeline;
  const CSSValue* name = at(view ? PropertyId::ViewTimelineName : PropertyId::ScrollTimelineName);
  const CSSValue* axis = at(view ? PropertyId::ViewTimelineAxis : PropertyId::ScrollTimelineAxis);
  const CSSValue* inset = view ? at(PropertyId::ViewTimelineInset) : nullptr;
  std::vector<std::string> layers;
  for (size_t i = 0; i < layerCount(name); ++i) {
    std::string s;
    append(s, layerText(name, i));
    String a = layerText(axis, i);
    String in = inset ? layerText(inset, i) : String("auto");
    if (!(a == String("block"))) append(s, a);
    if (!(in == String("auto"))) append(s, in);
    layers.push_back(s);
  }
  return joinLayers(layers);
}

// animation-range: <'animation-range-start'> <'animation-range-end'>? ; the end is dropped when it is `normal` or the
// start's own default (the same range name, or 100% after a plain offset).
String serializeAnimationRange(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  // The shorthand's own expansion keeps the written offsets; normalize them like the longhands do.
  Ref start = normalizeRangeOffset<0>(Ref(at(PropertyId::AnimationRangeStart))), end = normalizeRangeOffset<100>(Ref(at(PropertyId::AnimationRangeEnd)));
  if (!start || !end) return String::emptyString();
  std::vector<std::string> layers;
  for (size_t i = 0; i < std::max(layerCount(start.get()), layerCount(end.get())); ++i) {
    String s = layerText(start.get(), i), e = layerText(end.get(), i);
    Vec parts = flat(start->is<CSSValueList>() && start->to<CSSValueList>().separator() == Sep::Comma
                         ? start->to<CSSValueList>().items()[i % layerCount(start.get())] : start);
    const bool named = !parts.empty() && kwOf(parts[0]) != Keyword::Invalid && kwOf(parts[0]) != Keyword::Normal;
    const bool omit = named ? e == String::fromUtf8(std::string(css::keywordName(kwOf(parts[0])))) : (e == String("normal") || e == String("100%"));
    layers.push_back(s.toUtf8() + (omit ? "" : " " + e.toUtf8()));
  }
  return joinLayers(layers);
}

// offset: [<'offset-position'>]? [<'offset-path'> [<'offset-distance'> || <'offset-rotate'>]?]? [/ <'offset-anchor'>]?.
// A specified value omits the components equal to their initial value (nothing at all is `normal`); a computed one
// (every longhand explicit) always lists path, distance and rotate.
String serializeOffset(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  using P = PropertyId;
  const String position = at(P::OffsetPosition)->cssText(), path = at(P::OffsetPath)->cssText(), distance = at(P::OffsetDistance)->cssText(),
               rotate = at(P::OffsetRotate)->cssText(), anchor = at(P::OffsetAnchor)->cssText();
  // Computed values have no implicit longhand and their rotate always carries an angle (`auto 0deg`).
  const bool computed = !g.anyImplicit && rotate.find(StringView(u"deg")) != static_cast<size_t>(-1);
  std::string s;
  const bool showDistance = computed || !(distance == String("0px") || distance == String("0"));
  const bool showRotate = computed || !(rotate == String("auto"));
  if (!(position == String("normal"))) append(s, position);
  if (computed || !(path == String("none")) || showDistance || showRotate) append(s, path);
  if (showDistance) append(s, distance);
  if (showRotate) append(s, rotate);
  if (s.empty()) s = "normal";
  if (!(anchor == String("auto"))) s += " / " + anchor.toUtf8();
  return String::fromUtf8(s);
}

// mask / -webkit-mask: per layer <image> [<position> [/ <size>]]? <repeat> [<origin> [<clip>]] <composite> <mode>;
// components equal to their initial value are omitted, origin and clip collapse to one box when equal.
String serializeMask(PropertyId shorthand, const CSSPropertyValueSet& set) {
  EFFECTS_GATHER(shorthand)
  using P = PropertyId;
  const CSSValue* image = at(P::MaskImage);
  std::vector<std::string> layers;
  for (size_t i = 0; i < layerCount(image); ++i) {
    String img = layerText(image, i), position = layerText(at(P::MaskPosition), i),
           size = layerText(at(P::MaskSize), i), repeat = layerText(at(P::MaskRepeat), i), origin = layerText(at(P::MaskOrigin), i),
           clip = layerText(at(P::MaskClip), i), composite = layerText(at(P::MaskComposite), i), mode = layerText(at(P::MaskMode), i);
    std::string s;
    if (!(img == String("none"))) append(s, img);
    const bool showSize = !(size == String("auto"));
    if (showSize || !(position == String("0% 0%"))) {
      append(s, position);
      if (showSize) s += " / " + size.toUtf8();
    }
    if (!(repeat == String("repeat"))) append(s, repeat);
    if (clip == String("no-clip")) append(s, clip);
    else if (origin == clip) {
      if (!(origin == String("border-box"))) append(s, origin);
    } else {
      append(s, origin);
      append(s, clip);
    }
    if (!(composite == String("add"))) append(s, composite);
    if (!(mode == String("match-source"))) append(s, mode);
    if (s.empty()) s = "none";
    layers.push_back(s);
  }
  return joinLayers(layers);
}

}  // namespace

void registerEffectsParsers(PropertyParserRegistry& reg) {
  using P = PropertyId;
  reg.setLonghand(P::Translate, viaGrammar<P::Translate, normalizeTranslate>);
  reg.setLonghand(P::Rotate, viaGrammar<P::Rotate, normalizeRotate>);
  reg.setLonghand(P::Scale, viaGrammar<P::Scale, normalizeScale>);
  reg.setLonghand(P::TransformOrigin, parseTransformOrigin);
  reg.setLonghand(P::Filter, viaGrammar<P::Filter, normalizeFilter>);
  reg.setLonghand(P::BackdropFilter, viaGrammar<P::BackdropFilter, normalizeFilter>);
  reg.setLonghand(P::Clip, parseClip);
  reg.setLonghand(P::ClipPath, parseShapeSource<P::ClipPath, Keyword::BorderBox>);
  reg.setLonghand(P::ViewTimelineInset, viaGrammar<P::ViewTimelineInset, normalizeViewInset>);
  reg.setLonghand(P::ShapeOutside, parseShapeSource<P::ShapeOutside, Keyword::MarginBox>);
  reg.setLonghand(P::OffsetPath, parseShapeSource<P::OffsetPath, Keyword::BorderBox>);
  reg.setLonghand(P::MaskRepeat, viaGrammar<P::MaskRepeat, normalizeMaskRepeat>);
  reg.setLonghand(P::MaskSize, viaGrammar<P::MaskSize, normalizeMaskSize>);
  reg.setLonghand(P::WillChange, parseWillChange);
  reg.setLonghand(P::TransitionProperty, parseTransitionProperty);
  reg.setLonghand(P::AnimationName, viaGrammar<P::AnimationName, normalizeAnimationName>);
  reg.setLonghand(P::AnimationTimeline, viaGrammar<P::AnimationTimeline, normalizeAnimationTimeline>);
  reg.setLonghand(P::AnimationRangeStart, viaGrammar<P::AnimationRangeStart, normalizeRangeOffset<0>>);
  reg.setLonghand(P::AnimationRangeEnd, viaGrammar<P::AnimationRangeEnd, normalizeRangeOffset<100>>);
  reg.setLonghand(P::ScrollSnapType, viaGrammar<P::ScrollSnapType, normalizeSnapType>);
  reg.setLonghand(P::ScrollSnapAlign, viaGrammar<P::ScrollSnapAlign, normalizeSnapAlign>);
  reg.setLonghand(P::ScrollMarkerGroup, parseScrollMarkerGroup);
  reg.setLonghand(P::TimelineScope, parseTimelineScope);
  reg.setLonghand(P::TouchAction, parseTouchAction);
  reg.setLonghand(P::Cursor, parseWithAutoBase<P::Cursor, parseCursor>);
  reg.setLonghand(P::ColorScheme, parseColorScheme);
  reg.setLonghand(P::ViewTransitionName, parseViewTransitionName);
  reg.setLonghand(P::ViewTransitionClass, parseViewTransitionClass);
  reg.setLonghand(P::DynamicRangeLimit, viaGrammar<P::DynamicRangeLimit, normalizeDynamicRangeLimit>);
  reg.setLonghand(P::WebkitBoxReflect, parseBoxReflect);
  reg.setShorthand(P::Transition, parseTransitionShorthand, serializeTransition);
  reg.setShorthand(P::Animation, parseAnimationShorthand, serializeAnimation);
  reg.setShorthand(P::ScrollTimeline, nullptr, serializeTimeline);
  reg.setShorthand(P::ViewTimeline, parseViewTimelineShorthand, serializeTimeline);
  reg.setShorthand(P::AnimationRange, parseAnimationRangeShorthand, serializeAnimationRange);
  reg.setShorthand(P::Offset, nullptr, serializeOffset);
  reg.setShorthand(P::Mask, parseMaskShorthand, serializeMask);
  reg.setLonghand(P::Appearance, viaGrammarRejecting<P::Appearance, Keyword::Base>);
  reg.setLonghand(P::UserSelect, parseWithAutoBase<P::UserSelect, viaGrammarRejecting<P::UserSelect, Keyword::Contain>>);
}

}  // namespace web::css
