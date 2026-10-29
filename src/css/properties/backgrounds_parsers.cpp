// Hand-written parsers and shorthand serializers of the backgrounds property group (css.md §6): the background layer
// longhands and the `background` / `background-position` shorthands (CSS Backgrounds 3 §2), the border-radius corners (§5.1),
// border-image and -webkit-mask-box-image (§6), the border side shorthands' serialization (§4), and the Chrome-specific value
// sets of outline-color, object-fit, image-rendering and image-orientation. Everything else uses the generic grammar path.
//
// Normal forms are Blink's: a layer list is a bare value for one layer, else a comma list; <bg-size> `10px` is `10px auto` and
// `auto auto` is `auto`; <repeat-style> pairs collapse to one keyword or to repeat-x / repeat-y; border-image side lists collapse
// like margins; a shorthand's omitted components are `initial` items (implicit longhands) that its serializer skips.
#include <algorithm>
#include <functional>

#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "css/values/consume.h"
#include "css/values/image_value.h"

namespace web::css {

namespace {

using K = Keyword;
using Items = CSSValueVector;

RefPtr<const CSSValue> kw(K k) { return CSSKeywordValue::get(k); }
RefPtr<const CSSValue> initialItem() { return RefPtr<const CSSValue>(&CSSWideKeywordValue::get(CSSWideKeyword::Initial)); }
bool isInitialItem(const CSSValue* v) { return v && v->is<CSSWideKeywordValue>(); }
bool isKw(const CSSValue* v, K k) { return v && v->isKeyword(k); }

std::vector<TokenRange> splitCommas(TokenRange r) {
  std::vector<TokenRange> parts;
  r = r.trimmed();
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().type == TokenType::Comma) {
      parts.push_back(TokenRange(r.base(), start, r.begin()).trimmed());
      r.consume();
      start = r.begin();
      continue;
    }
    r.consumeComponentValue();
  }
  parts.push_back(TokenRange(r.base(), start, r.end()).trimmed());
  return parts;
}

RefPtr<const CSSValue> listOf(Items items) {
  if (items.size() == 1) return items[0];
  return CSSValueList::create(CSSValueList::Separator::Comma, std::move(items));
}

// item (',' item)*: the whole range, a bare value for one item.
template <class F>
RefPtr<const CSSValue> parseList(TokenRange& range, F item) {
  Items items;
  for (TokenRange part : splitCommas(range)) {
    if (part.atEnd()) return nullptr;
    RefPtr<const CSSValue> v = item(part);
    part.consumeWhitespace();
    if (!v || !part.atEnd()) return nullptr;
    items.push_back(std::move(v));
  }
  range = TokenRange(range.base(), range.end(), range.end());
  return listOf(std::move(items));
}

consume::UnitlessQuirk quirk() { return consume::UnitlessQuirk::Allow; }
const ValueRange kNonNegative{0, INFINITY, false};

bool isDelimSlash(TokenRange& r) {
  r.consumeWhitespace();
  if (!r.peek().isDelim('/')) return false;
  r.consume();
  return true;
}

// --- <bg-image>, <bg-position>, <bg-size>, <repeat-style>, keyword layers (Backgrounds 3 §2) -------------------------------

RefPtr<const CSSValue> imageOrNone(TokenRange& r, const ParserContext& ctx) {
  if (auto n = consume::ident(r, {K::None})) return n;
  return consume::image(r, ctx);
}

// One axis of a longhand position (background-position-x/y): `center | [ left | right ]? <length-percentage>?` (the edge
// keywords of the other axis are rejected; a keyword plus offset is a pair).
RefPtr<const CSSValue> positionAxis(TokenRange& r, const ParserContext& ctx, bool xAxis) {
  const K lo = xAxis ? K::Left : K::Top, hi = xAxis ? K::Right : K::Bottom;
  if (auto c = consume::ident(r, {K::Center})) return c;
  TokenRange t = r;
  RefPtr<const CSSValue> edge = consume::ident(t, {lo, hi});
  RefPtr<const CSSValue> off = consume::lengthPercentage(t, ctx, {}, quirk());
  if (!edge && !off) return nullptr;
  r = t;
  return edge && off ? RefPtr<const CSSValue>(CSSPairValue::create(edge, off, false)) : edge ? edge : off;
}

RefPtr<const CSSValue> bgSize(TokenRange& r, const ParserContext& ctx) {
  if (auto k = consume::ident(r, {K::Cover, K::Contain})) return k;
  auto one = [&](TokenRange& t) -> RefPtr<const CSSValue> {
    if (auto a = consume::ident(t, {K::Auto})) return a;
    return consume::lengthPercentage(t, ctx, kNonNegative, quirk());
  };
  RefPtr<const CSSValue> w = one(r);
  if (!w) return nullptr;
  TokenRange t = r;
  RefPtr<const CSSValue> h = one(t);
  if (h) r = t;
  else h = kw(K::Auto);
  if (isKw(w.get(), K::Auto) && isKw(h.get(), K::Auto)) return kw(K::Auto);
  return CSSPairValue::create(w, h, false);
}

RefPtr<const CSSValue> repeatStyle(TokenRange& r) {
  if (auto x = consume::ident(r, {K::RepeatX, K::RepeatY})) return x;
  RefPtr<const CSSValue> a = consume::ident(r, {K::Repeat, K::NoRepeat, K::Space, K::Round});
  if (!a) return nullptr;
  RefPtr<const CSSValue> b = consume::ident(r, {K::Repeat, K::NoRepeat, K::Space, K::Round});
  if (!b || b->equals(*a)) return a;
  if (isKw(a.get(), K::Repeat) && isKw(b.get(), K::NoRepeat)) return kw(K::RepeatX);
  if (isKw(a.get(), K::NoRepeat) && isKw(b.get(), K::Repeat)) return kw(K::RepeatY);
  return CSSPairValue::create(a, b, false);
}

RefPtr<const CSSValue> blendMode(TokenRange& r) {
  return consume::ident(r, {K::Normal, K::Multiply, K::Screen, K::Overlay, K::Darken, K::Lighten, K::ColorDodge,
                            K::ColorBurn, K::HardLight, K::SoftLight, K::Difference, K::Exclusion, K::Hue,
                            K::Saturation, K::Color, K::Luminosity});
}

RefPtr<const CSSValue> parseBackgroundImage(TokenRange& r, const ParserContext& ctx) {
  return parseList(r, [&](TokenRange& t) { return imageOrNone(t, ctx); });
}
RefPtr<const CSSValue> parseBackgroundPositionX(TokenRange& r, const ParserContext& ctx) {
  return parseList(r, [&](TokenRange& t) { return positionAxis(t, ctx, true); });
}
RefPtr<const CSSValue> parseBackgroundPositionY(TokenRange& r, const ParserContext& ctx) {
  return parseList(r, [&](TokenRange& t) { return positionAxis(t, ctx, false); });
}
RefPtr<const CSSValue> parseBackgroundSize(TokenRange& r, const ParserContext& ctx) {
  return parseList(r, [&](TokenRange& t) { return bgSize(t, ctx); });
}
RefPtr<const CSSValue> parseBackgroundRepeat(TokenRange& r, const ParserContext&) {
  return parseList(r, [&](TokenRange& t) { return repeatStyle(t); });
}
RefPtr<const CSSValue> parseBackgroundAttachment(TokenRange& r, const ParserContext&) {
  return parseList(r, [&](TokenRange& t) { return consume::ident(t, {K::Scroll, K::Fixed, K::Local}); });
}
RefPtr<const CSSValue> parseBackgroundOrigin(TokenRange& r, const ParserContext&) {
  return parseList(r, [&](TokenRange& t) { return consume::ident(t, {K::BorderBox, K::PaddingBox, K::ContentBox}); });
}
RefPtr<const CSSValue> parseBackgroundClip(TokenRange& r, const ParserContext&) {
  return parseList(r, [&](TokenRange& t) {
    return consume::ident(t, {K::BorderBox, K::PaddingBox, K::ContentBox, K::Text, K::BorderArea});
  });
}
RefPtr<const CSSValue> parseBackgroundBlendMode(TokenRange& r, const ParserContext&) {
  return parseList(r, [&](TokenRange& t) { return blendMode(t); });
}

// --- the `background` shorthand (Backgrounds 3 §2.10) ----------------------------------------------------------------------

struct BgLayer {
  RefPtr<const CSSValue> image, x, y, size, repeat, attachment, origin, clip, color;
};

// <bg-layer> components in any order; `<position> [ / <bg-size> ]?` is one component. `final` layers also take the color.
bool parseBgLayer(TokenRange r, const ParserContext& ctx, bool final, BgLayer& out) {
  std::vector<RefPtr<const CSSValue>> boxes;
  bool havePosition = false;
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd()) break;
    TokenRange t = r;
    if (!havePosition) {
      if (RefPtr<const CSSValue> pos = consume::position(t, ctx, consume::PositionSyntax::BgPosition, quirk())) {
        TokenRange s = t;
        if (isDelimSlash(s)) {
          s.consumeWhitespace();
          RefPtr<const CSSValue> size = bgSize(s, ctx);
          if (!size) return false;
          out.size = size;
          t = s;
        }
        out.x = RefPtr<const CSSValue>(&pos->to<CSSPairValue>().first());
        out.y = RefPtr<const CSSValue>(&pos->to<CSSPairValue>().second());
        havePosition = true;
        r = t;
        continue;
      }
    }
    if (!out.image) {
      if (RefPtr<const CSSValue> img = imageOrNone(t, ctx)) { out.image = img; r = t; continue; }
    }
    if (!out.repeat) {
      if (RefPtr<const CSSValue> rep = repeatStyle(t)) { out.repeat = rep; r = t; continue; }
    }
    if (!out.attachment) {
      if (RefPtr<const CSSValue> a = consume::ident(t, {K::Scroll, K::Fixed, K::Local})) { out.attachment = a; r = t; continue; }
    }
    if (boxes.size() < 2) {
      if (RefPtr<const CSSValue> b = consume::ident(t, {K::BorderBox, K::PaddingBox, K::ContentBox, K::Text})) {
        boxes.push_back(b);
        r = t;
        continue;
      }
    }
    if (final && !out.color) {
      if (RefPtr<const CSSValue> c = consume::color(t, ctx, ctx.quirks())) { out.color = c; r = t; continue; }
    }
    return false;
  }
  // §2.10: one <box> sets both origin and clip; two set origin then clip. Chrome lets `text` stand for the clip either way.
  if (boxes.size() == 1) {
    if (isKw(boxes[0].get(), K::Text)) out.clip = boxes[0];
    else out.origin = out.clip = boxes[0];
  } else if (boxes.size() == 2) {
    bool t0 = isKw(boxes[0].get(), K::Text), t1 = isKw(boxes[1].get(), K::Text);
    if (t0 && t1) return false;
    out.origin = t0 ? boxes[1] : boxes[0];
    out.clip = t0 ? boxes[0] : boxes[1];
  }
  return true;
}

// The longhand value from the per-layer components: all omitted gives the implicit `initial`.
RefPtr<const CSSValue> layerLonghand(const std::vector<BgLayer>& layers, RefPtr<const CSSValue> BgLayer::*member, bool& implicit) {
  implicit = true;
  Items items;
  for (const BgLayer& l : layers) {
    implicit = implicit && !(l.*member);
    items.push_back((l.*member) ? (l.*member) : initialItem());
  }
  // One omitted component is the implicit `initial`; with several layers the longhand keeps one `initial` item per layer (Blink),
  // so the layer count survives (`background: padding-box, content-box` has two layers).
  if (layers.size() > 1) implicit = false;
  return implicit ? initialItem() : listOf(std::move(items));
}

bool parseBackgroundShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  std::vector<TokenRange> parts = splitCommas(range);
  std::vector<BgLayer> layers(parts.size());
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts[i].atEnd() || !parseBgLayer(parts[i], ctx, i + 1 == parts.size(), layers[i])) return false;
  }
  range = TokenRange(range.base(), range.end(), range.end());
  for (PropertyId id : longhandsOf(PropertyId::Background)) {
    bool implicit = false;
    RefPtr<const CSSValue> v;
    switch (id) {
      case PropertyId::BackgroundImage: v = layerLonghand(layers, &BgLayer::image, implicit); break;
      case PropertyId::BackgroundPositionX: v = layerLonghand(layers, &BgLayer::x, implicit); break;
      case PropertyId::BackgroundPositionY: v = layerLonghand(layers, &BgLayer::y, implicit); break;
      case PropertyId::BackgroundSize: v = layerLonghand(layers, &BgLayer::size, implicit); break;
      case PropertyId::BackgroundRepeat: v = layerLonghand(layers, &BgLayer::repeat, implicit); break;
      case PropertyId::BackgroundAttachment: v = layerLonghand(layers, &BgLayer::attachment, implicit); break;
      case PropertyId::BackgroundOrigin: v = layerLonghand(layers, &BgLayer::origin, implicit); break;
      case PropertyId::BackgroundClip: v = layerLonghand(layers, &BgLayer::clip, implicit); break;
      default:  // background-color: only the last layer carries it
        implicit = !layers.back().color;
        v = implicit ? initialItem() : layers.back().color;
        break;
    }
    out.push_back({id, AtomicString(), v, important, implicit});
  }
  return true;
}

// background-position (Backgrounds 3 §2.6): `<bg-position>#`, x and y longhands per layer; a missing y is `center`.
bool parseBackgroundPositionShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  Items xs, ys;
  for (TokenRange part : splitCommas(range)) {
    RefPtr<const CSSValue> pos = part.atEnd() ? nullptr : consume::position(part, ctx, consume::PositionSyntax::BgPosition, quirk());
    part.consumeWhitespace();
    if (!pos || !part.atEnd()) return false;
    xs.push_back(RefPtr<const CSSValue>(&pos->to<CSSPairValue>().first()));
    ys.push_back(RefPtr<const CSSValue>(&pos->to<CSSPairValue>().second()));
  }
  range = TokenRange(range.base(), range.end(), range.end());
  out.push_back({PropertyId::BackgroundPositionX, AtomicString(), listOf(std::move(xs)), important, false});
  out.push_back({PropertyId::BackgroundPositionY, AtomicString(), listOf(std::move(ys)), important, false});
  return true;
}

// --- shorthand serializers --------------------------------------------------------------------------------------------------

using Found = std::vector<const CSSPropertyValue*>;

// CSS-wide keywords and var() on every longhand (CSSOM §6.7.2): the shorthand serializes to that keyword / text, else the
// longhands are collected in `v` (empty string: the caller serializes). Returns false (and `result`) when decided.
bool commonPrelude(PropertyId shorthand, const CSSPropertyValueSet& set, Found& v, String& result) {
  for (PropertyId l : longhandsOf(shorthand)) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) { result = String(); return false; }
    v.push_back(p);
  }
  bool wide = false, pending = false;
  for (const CSSPropertyValue* p : v) {
    wide = wide || (p->value->kind() == CSSValue::Kind::CSSWide && !p->implicit);
    pending = pending || p->value->kind() == CSSValue::Kind::PendingSubstitution || p->value->kind() == CSSValue::Kind::Unparsed;
  }
  if (!wide && !pending) return true;
  for (const CSSPropertyValue* p : v) {
    if (!p->value->equals(*v[0]->value)) { result = String(); return false; }
  }
  if (v[0]->value->kind() == CSSValue::Kind::PendingSubstitution) {
    const auto& ps = v[0]->value->to<CSSPendingSubstitutionValue>();
    result = ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String();
  } else {
    result = v[0]->value->kind() == CSSValue::Kind::Unparsed ? String() : v[0]->value->cssText();
  }
  return false;
}

String joinParts(const std::vector<String>& parts, const char* sep) {
  StringBuilder b;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) b.append(sep);
    b.append(parts[i]);
  }
  return b.releaseString();
}

// The comma items of a layered longhand (a bare value is one item).
CSSValueVector itemsOf(const CSSValue& v) {
  if (v.is<CSSValueList>() && v.to<CSSValueList>().separator() == CSSValueList::Separator::Comma) return v.to<CSSValueList>().items();
  return {RefPtr<const CSSValue>(&v)};
}

String serializeBackground(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Found v;
  String result;
  if (!commonPrelude(shorthand, set, v, result)) return result;
  enum { Image, X, Y, Size, Repeat, Attach, Origin, Clip, Color };
  std::vector<CSSValueVector> items(Color);
  size_t count = 1;
  bool allExplicit = true;
  for (size_t i = 0; i < Color; ++i) {
    allExplicit = allExplicit && !v[i]->implicit;
    items[i] = v[i]->implicit ? CSSValueVector{initialItem()} : itemsOf(*v[i]->value);
    if (!v[i]->implicit) count = std::max(count, items[i].size());
  }
  for (size_t i = 0; i < Color; ++i) {
    if (v[i]->implicit) { items[i].assign(count, initialItem()); continue; }
    if (items[i].size() != count) return String();
    for (const auto& it : items[i]) allExplicit = allExplicit && !isInitialItem(it.get());
  }
  const CSSPropertyValue* color = v[Color];
  allExplicit = allExplicit && !color->implicit;
  std::vector<String> layers;
  for (size_t l = 0; l < count; ++l) {
    auto text = [&](size_t i) -> String { return isInitialItem(items[i][l].get()) ? String() : items[i][l]->cssText(); };
    std::vector<String> parts;
    auto add = [&](const String& s) { if (!s.isEmpty()) parts.push_back(s); };
    String colorText = l + 1 == count && !color->implicit ? color->value->cssText() : String();
    String pos = text(X).isEmpty() && text(Y).isEmpty() ? String() : (text(X).isEmpty() ? String("0% ") : text(X) + " ") + (text(Y).isEmpty() ? String("0%") : text(Y));
    String posSize = pos.isEmpty() && text(Size).isEmpty() ? String() : (pos.isEmpty() ? String("0% 0%") : pos) + (text(Size).isEmpty() ? String() : String(" / ") + text(Size));
    if (allExplicit) {  // getComputedStyle's order (Blink ValuesForBackgroundShorthand)
      add(colorText); add(text(Image)); add(text(Repeat)); add(text(Attach)); add(posSize); add(text(Origin)); add(text(Clip));
    } else {
      add(text(Image)); add(posSize); add(text(Repeat)); add(text(Attach)); add(text(Origin)); add(text(Clip)); add(colorText);
    }
    layers.push_back(joinParts(parts, " "));
  }
  return joinParts(layers, ", ");
}

String serializeBackgroundPosition(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Found v;
  String result;
  if (!commonPrelude(shorthand, set, v, result)) return result;
  CSSValueVector xs = v[0]->implicit ? CSSValueVector{} : itemsOf(*v[0]->value), ys = v[1]->implicit ? CSSValueVector{} : itemsOf(*v[1]->value);
  if (xs.empty() && ys.empty()) return String("0% 0%");
  if (xs.size() != ys.size()) return String();
  std::vector<String> layers;
  for (size_t i = 0; i < xs.size(); ++i) layers.push_back(xs[i]->cssText() + " " + ys[i]->cssText());
  return joinParts(layers, ", ");
}

// border / border-top / ... (Backgrounds 3 §4.4): width style color per side, every side equal. `physical` shorthands omit what a
// shorthand leaves implicit and the `medium` / `currentcolor` keywords (and `none` once nothing else is left), and are empty
// when nothing remains; the flow-relative single sides print the components that were written.
String serializeBorderSides(PropertyId shorthand, const CSSPropertyValueSet& set, bool physical, bool withImage) {
  Found v;
  String result;
  if (!commonPrelude(shorthand, set, v, result)) return result;
  size_t sideLonghands = v.size() - (withImage ? 5 : 0);
  if (withImage) {  // `border` resets border-image: serializable only while those are initial
    for (size_t i = sideLonghands; i < v.size(); ++i) {
      RefPtr<const CSSValue> init = initialValueOf(longhandsOf(shorthand)[i]);
      if (!v[i]->implicit && !(init && init->cssText() == v[i]->value->cssText())) return String();
    }
  }
  // Side groups in the registry order of the shorthand: width x n, style x n, color x n (border) or w s c per side.
  std::span<const PropertyId> l = longhandsOf(shorthand);
  const CSSPropertyValue* comp[3] = {nullptr, nullptr, nullptr};
  for (size_t i = 0; i < sideLonghands; ++i) {
    std::string_view name = propertyName(l[i]);
    int kind = name.ends_with("-width") ? 0 : name.ends_with("-style") ? 1 : 2;
    if (comp[kind]) {
      bool same = comp[kind]->implicit == v[i]->implicit && (v[i]->implicit || comp[kind]->value->cssText() == v[i]->value->cssText());
      if (!same) return String();
    } else {
      comp[kind] = v[i];
    }
  }
  String text[3];
  bool skip[3] = {false, false, false};
  for (int k = 0; k < 3; ++k) {
    if (!comp[k]) { skip[k] = true; continue; }
    text[k] = comp[k]->implicit ? String() : comp[k]->value->cssText();
    skip[k] = comp[k]->implicit;
    if (physical && !skip[k]) skip[k] = (k == 0 && text[k] == "medium") || (k == 2 && text[k] == "currentcolor");
  }
  if (physical && !skip[1] && text[1] == "none" && skip[0] && skip[2]) skip[1] = true;
  std::vector<String> parts;
  for (int k = 0; k < 3; ++k)
    if (!skip[k]) parts.push_back(text[k]);
  return joinParts(parts, " ");
}

String serializeBorder(PropertyId s, const CSSPropertyValueSet& set) { return serializeBorderSides(s, set, true, true); }
String serializeBorderPhysicalSide(PropertyId s, const CSSPropertyValueSet& set) { return serializeBorderSides(s, set, true, false); }
String serializeBorderLogicalSide(PropertyId s, const CSSPropertyValueSet& set) { return serializeBorderSides(s, set, false, false); }

// border-image / -webkit-mask-box-image (Backgrounds 3 §6): the source alone while slice, width, outset and repeat are initial,
// else all five (`source slice / width / outset repeat`). Deliberate deviation: Chrome's getComputedStyle reports `none` for a
// `none` source whatever the other components are (Blink ValueForNinePieceImage), which cannot be told from an explicit set and
// would not round-trip, so the five components are written.
String serializeImageShorthand(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Found v;
  String result;
  if (!commonPrelude(shorthand, set, v, result)) return result;
  std::span<const PropertyId> l = longhandsOf(shorthand);
  bool restInitial = true, anyImplicit = false, sourceInitial = true;
  String t[5];
  for (size_t i = 0; i < 5; ++i) {
    RefPtr<const CSSValue> init = initialValueOf(l[i]);
    t[i] = v[i]->implicit ? (init ? init->cssText() : String()) : v[i]->value->cssText();
    anyImplicit = anyImplicit || v[i]->implicit;
    const bool initial = v[i]->implicit || (init && init->cssText() == t[i]);
    if (i > 0) restInitial = restInitial && initial;
    else sourceInitial = initial;
  }
  if (restInitial && sourceInitial) return String("none");
  // The mask shorthand implies `fill`: a slice without it has no shorthand spelling (Chrome serializes it as empty).
  if (shorthand == PropertyId::WebkitMaskBoxImage && !v[1]->implicit && !t[1].contains(u"fill")) return String();
  if (restInitial && anyImplicit) return t[0].isEmpty() ? String("none") : t[0];
  return t[0] + " " + t[1] + " / " + t[2] + " / " + t[3] + " " + t[4];
}

// outline (CSS UI 4 §3): color, style and width in that order, the components the declaration left implicit omitted.
String serializeOutline(PropertyId shorthand, const CSSPropertyValueSet& set) {
  Found v;
  String result;
  if (!commonPrelude(shorthand, set, v, result)) return result;
  std::vector<String> parts;
  for (const CSSPropertyValue* p : v)
    if (!p->implicit) parts.push_back(p->value->cssText());
  return joinParts(parts, " ");
}

// --- border-radius corners (Backgrounds 3 §5.1) -----------------------------------------------------------------------------

RefPtr<const CSSValue> parseCornerRadius(TokenRange& r, const ParserContext& ctx) {
  RefPtr<const CSSValue> h = consume::lengthPercentage(r, ctx, kNonNegative, quirk());
  if (!h) return nullptr;
  RefPtr<const CSSValue> v = consume::lengthPercentage(r, ctx, kNonNegative, quirk());
  return CSSPairValue::create(h, v ? v : h, true);
}

// --- border-image and -webkit-mask-box-image (Backgrounds 3 §6) ------------------------------------------------------------

// 1-4 values collapsed like margins (Blink's border-image normal form).
RefPtr<const CSSValue> collapseSides(Items v, bool allowFill, bool fill) {
  if (v.size() == 4 && v[1]->equals(*v[3])) v.pop_back();
  if (v.size() == 3 && v[0]->equals(*v[2])) v.pop_back();
  if (v.size() == 2 && v[0]->equals(*v[1])) v.pop_back();
  if (allowFill && fill) v.push_back(kw(K::Fill));
  if (v.size() == 1) return v[0];
  return CSSValueList::create(CSSValueList::Separator::Space, std::move(v));
}

// <number [0,∞]> | <percentage [0,∞]> {1,4} && fill?
RefPtr<const CSSValue> parseSlice(TokenRange& r, const ParserContext& ctx) {
  Items v;
  bool fill = false;
  while (true) {
    TokenRange t = r;
    if (!fill && consume::ident(t, {K::Fill})) { fill = true; r = t; continue; }
    if (v.size() >= 4) break;
    RefPtr<const CSSValue> n = consume::number(t, ctx, kNonNegative);
    if (!n) { t = r; n = consume::percentage(t, ctx, kNonNegative); }
    if (!n) break;
    v.push_back(n);
    r = t;
  }
  return v.empty() ? nullptr : collapseSides(std::move(v), true, fill);
}

// <length-percentage [0,∞]> | <number [0,∞]> | auto {1,4} (width), <length [0,∞]> | <number [0,∞]> {1,4} (outset).
RefPtr<const CSSValue> parseEdges(TokenRange& r, const ParserContext& ctx, bool width) {
  Items v;
  while (v.size() < 4) {
    TokenRange t = r;
    RefPtr<const CSSValue> x = consume::number(t, ctx, kNonNegative);
    if (!x && width) x = consume::ident(t, {K::Auto});
    if (!x) x = width ? consume::lengthPercentage(t, ctx, kNonNegative) : consume::length(t, ctx, kNonNegative);
    if (!x) break;
    v.push_back(x);
    r = t;
  }
  return v.empty() ? nullptr : collapseSides(std::move(v), false, false);
}

RefPtr<const CSSValue> parseBorderImageRepeatValue(TokenRange& r) {
  auto one = [&] { return consume::ident(r, {K::Stretch, K::Repeat, K::Round, K::Space}); };
  RefPtr<const CSSValue> a = one();
  if (!a) return nullptr;
  RefPtr<const CSSValue> b = one();
  if (!b || b->equals(*a)) return a;
  return CSSPairValue::create(a, b, false);
}

RefPtr<const CSSValue> parseBorderImageSource(TokenRange& r, const ParserContext& ctx) { return imageOrNone(r, ctx); }
RefPtr<const CSSValue> parseBorderImageSlice(TokenRange& r, const ParserContext& ctx) { return parseSlice(r, ctx); }
RefPtr<const CSSValue> parseBorderImageWidth(TokenRange& r, const ParserContext& ctx) { return parseEdges(r, ctx, true); }
RefPtr<const CSSValue> parseBorderImageOutset(TokenRange& r, const ParserContext& ctx) { return parseEdges(r, ctx, false); }
RefPtr<const CSSValue> parseBorderImageRepeat(TokenRange& r, const ParserContext&) { return parseBorderImageRepeatValue(r); }

// `<source> || <slice> [ / <width>? [ / <outset> ]? ]? || <repeat>`; the five longhands of `shorthand` in the usual order.
bool parseImageShorthand(PropertyId shorthand, TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> source, slice, width, outset, repeat;
  bool any = false;
  while (true) {
    r.consumeWhitespace();
    if (r.atEnd()) break;
    TokenRange t = r;
    if (!source) {
      if ((source = imageOrNone(t, ctx))) { r = t; any = true; continue; }
    }
    if (!slice) {
      if ((slice = parseSlice(t, ctx))) {
        if (isDelimSlash(t)) {
          t.consumeWhitespace();
          TokenRange w = t;
          width = parseEdges(w, ctx, true);
          if (width) t = w;
          if (isDelimSlash(t)) {
            t.consumeWhitespace();
            if (!(outset = parseEdges(t, ctx, false))) return false;
          } else if (!width) {
            return false;
          }
        }
        r = t;
        any = true;
        continue;
      }
    }
    if (!repeat) {
      if ((repeat = parseBorderImageRepeatValue(t))) { r = t; any = true; continue; }
    }
    return false;
  }
  if (!any) return false;
  std::span<const PropertyId> l = longhandsOf(shorthand);
  const bool mask = shorthand == PropertyId::WebkitMaskBoxImage;
  // -webkit-mask-box-image: an omitted `fill` is implied (Blink's DefaultFill::kFill for the shorthand only).
  if (mask && slice && !(slice->is<CSSValueList>() && isKw(slice->to<CSSValueList>().items().back().get(), K::Fill)) && !isKw(slice.get(), K::Fill)) {
    Items parts = slice->is<CSSValueList>() ? slice->to<CSSValueList>().items() : Items{slice};
    parts.push_back(kw(K::Fill));
    slice = CSSValueList::create(CSSValueList::Separator::Space, std::move(parts));
  }
  RefPtr<const CSSValue> vals[5] = {source, slice, width, outset, repeat};
  for (size_t i = 0; i < 5; ++i) {
    // border-image resets omitted longhands to their initial values; the mask shorthand leaves the `initial` keyword.
    RefPtr<const CSSValue> init = mask ? nullptr : initialValueOf(l[i]);
    out.push_back({l[i], AtomicString(), vals[i] ? vals[i] : init ? init : initialItem(), important, !vals[i]});
  }
  return true;
}

bool parseBorderImageShorthand(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  return parseImageShorthand(PropertyId::BorderImage, r, ctx, important, out);
}
bool parseMaskBoxImageShorthand(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  return parseImageShorthand(PropertyId::WebkitMaskBoxImage, r, ctx, important, out);
}

// The border shorthands reset an omitted longhand to its initial value (`border: none` has border-top-width: medium, not
// `initial`; border resets border-image-* the same way), still flagged implicit so the serializers skip it.
template <PropertyId id>
bool parseBorderShorthand(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  const size_t mark = out.size();
  if (!expandShorthandGeneric(id, r, ctx, important, out)) return false;
  r = TokenRange(r.base(), r.end(), r.end());
  for (size_t i = mark; i < out.size(); ++i) {
    if (!out[i].implicit) continue;
    if (RefPtr<const CSSValue> init = initialValueOf(out[i].id)) out[i].value = init;
  }
  return true;
}

// --- Chrome's value sets for a few properties --------------------------------------------------------------------------------

// The generic grammar, minus keywords Chrome does not accept for the property.
template <PropertyId id, K rejected>
RefPtr<const CSSValue> grammarWithout(TokenRange& r, const ParserContext& ctx) {
  const ValueGrammar* g = grammarForProperty(id);
  if (!g || !g->valid()) return nullptr;
  for (const Token* t = r.begin(); t < r.end(); ++t) {
    if (t->type != TokenType::Ident) continue;
    K k = keywordFromName(t->value);
    if (k == rejected) return nullptr;
  }
  RefPtr<const CSSValue> v = g->parse(r, ctx, grammarOptionsFor(id));
  r = TokenRange(r.base(), r.end(), r.end());
  return v;
}

// object-fit: one keyword (Chrome has no `contain scale-down`).
RefPtr<const CSSValue> parseObjectFit(TokenRange& r, const ParserContext&) {
  return consume::ident(r, {K::Fill, K::Contain, K::Cover, K::None, K::ScaleDown});
}
// image-orientation: `from-image | none` (Chrome 156 has neither `flip` nor an angle).
RefPtr<const CSSValue> parseImageOrientation(TokenRange& r, const ParserContext&) {
  return consume::ident(r, {K::FromImage, K::None});
}
// image-rendering: auto | crisp-edges | pixelated | -webkit-optimize-contrast (kept as a custom identifier: the keyword table has no
// entry for the prefixed value). `smooth` and `high-quality` are not shipped.
RefPtr<const CSSValue> parseImageRendering(TokenRange& r, const ParserContext&) {
  if (auto k = consume::ident(r, {K::Auto, K::CrispEdges, K::Pixelated})) return k;
  TokenRange t = r;
  t.consumeWhitespace();
  if (t.peek().type == TokenType::Ident && identEquals(t.peek().value, "-webkit-optimize-contrast")) {
    t.consume();
    r = t;
    return CSSCustomIdentValue::create(AtomicString("-webkit-optimize-contrast"));
  }
  return nullptr;
}

}  // namespace

void registerBackgroundBorderParsers(PropertyParserRegistry& r) {
  r.setLonghand(PropertyId::BackgroundImage, parseBackgroundImage);
  r.setLonghand(PropertyId::BackgroundPositionX, parseBackgroundPositionX);
  r.setLonghand(PropertyId::BackgroundPositionY, parseBackgroundPositionY);
  r.setLonghand(PropertyId::BackgroundSize, parseBackgroundSize);
  r.setLonghand(PropertyId::BackgroundRepeat, parseBackgroundRepeat);
  r.setLonghand(PropertyId::BackgroundAttachment, parseBackgroundAttachment);
  r.setLonghand(PropertyId::BackgroundOrigin, parseBackgroundOrigin);
  r.setLonghand(PropertyId::BackgroundClip, parseBackgroundClip);
  r.setLonghand(PropertyId::BackgroundBlendMode, parseBackgroundBlendMode);
  r.setShorthand(PropertyId::Background, parseBackgroundShorthand, serializeBackground);
  r.setShorthand(PropertyId::BackgroundPosition, parseBackgroundPositionShorthand, serializeBackgroundPosition);
  for (PropertyId id : {PropertyId::BorderTopLeftRadius, PropertyId::BorderTopRightRadius, PropertyId::BorderBottomRightRadius,
                        PropertyId::BorderBottomLeftRadius, PropertyId::BorderStartStartRadius, PropertyId::BorderStartEndRadius,
                        PropertyId::BorderEndStartRadius, PropertyId::BorderEndEndRadius})
    r.setLonghand(id, parseCornerRadius);
  for (PropertyId prefix : {PropertyId::BorderImageSource, PropertyId::WebkitMaskBoxImageSource}) r.setLonghand(prefix, parseBorderImageSource);
  r.setLonghand(PropertyId::BorderImageSlice, parseBorderImageSlice);
  r.setLonghand(PropertyId::WebkitMaskBoxImageSlice, parseBorderImageSlice);
  r.setLonghand(PropertyId::BorderImageWidth, parseBorderImageWidth);
  r.setLonghand(PropertyId::WebkitMaskBoxImageWidth, parseBorderImageWidth);
  r.setLonghand(PropertyId::BorderImageOutset, parseBorderImageOutset);
  r.setLonghand(PropertyId::WebkitMaskBoxImageOutset, parseBorderImageOutset);
  r.setLonghand(PropertyId::BorderImageRepeat, parseBorderImageRepeat);
  r.setLonghand(PropertyId::WebkitMaskBoxImageRepeat, parseBorderImageRepeat);
  r.setShorthand(PropertyId::BorderImage, parseBorderImageShorthand, serializeImageShorthand);
  r.setShorthand(PropertyId::WebkitMaskBoxImage, parseMaskBoxImageShorthand, serializeImageShorthand);
  // Serialization only: the generic expansion parses these.
  r.setShorthand(PropertyId::Border, parseBorderShorthand<PropertyId::Border>, serializeBorder);
  r.setShorthand(PropertyId::BorderTop, parseBorderShorthand<PropertyId::BorderTop>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderRight, parseBorderShorthand<PropertyId::BorderRight>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderBottom, parseBorderShorthand<PropertyId::BorderBottom>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderLeft, parseBorderShorthand<PropertyId::BorderLeft>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderBlock, parseBorderShorthand<PropertyId::BorderBlock>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderInline, parseBorderShorthand<PropertyId::BorderInline>, serializeBorderPhysicalSide);
  r.setShorthand(PropertyId::BorderBlockStart, nullptr, serializeBorderLogicalSide);  // omitted longhands stay `initial`
  r.setShorthand(PropertyId::BorderBlockEnd, nullptr, serializeBorderLogicalSide);  // omitted longhands stay `initial`
  r.setShorthand(PropertyId::BorderInlineStart, nullptr, serializeBorderLogicalSide);  // omitted longhands stay `initial`
  r.setShorthand(PropertyId::BorderInlineEnd, nullptr, serializeBorderLogicalSide);  // omitted longhands stay `initial`
  r.setShorthand(PropertyId::Outline, nullptr, serializeOutline);
  r.setLonghand(PropertyId::OutlineColor, grammarWithout<PropertyId::OutlineColor, K::Auto>);
  r.setLonghand(PropertyId::ObjectFit, parseObjectFit);
  r.setLonghand(PropertyId::ImageOrientation, parseImageOrientation);
  r.setLonghand(PropertyId::ImageRendering, parseImageRendering);
}

}  // namespace web::css
