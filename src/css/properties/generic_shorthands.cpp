// Pattern-based shorthand expansion and serialization (css.md §6) for shorthands with no registered parser.
//
// Expansion parses the shorthand's own grammar (values/value_grammar.h) and assigns its components to longhands:
//  * a <'longhand'> reference goes to that longhand (a <'sub-shorthand'> is expanded recursively);
//  * any other component goes to the first unassigned longhand whose grammar accepts it, and side variants of
//    that longhand get the same value (`border: 1px solid` sets all four widths and styles);
//  * 1-4 values of a box-side group follow CSS Box 4 §3 (top, right, bottom, left), border-radius corners pair
//    their horizontal and vertical radii (Backgrounds 3 §5.1);
//  * a two-longhand shorthand whose second longhand also accepts the first value copies it when omitted
//    (`gap: 10px`, `overflow: hidden`, `place-items: center`), as Chrome does;
//  * comma lists of layers (`<single-transition>#`, `<bg-layer>#? , <final-bg-layer>`) map item-wise to the
//    list-valued longhands, an omitted component taking that longhand's initial value for the layer;
//  * omitted longhands reset to `initial` (implicit).
// A value the grammar accepts but whose components cannot all be placed (until a props-* parser is registered)
// is kept unparsed on every longhand, so it still round-trips through the shorthand.
//
// Serialization (CSSOM §6.7.2 "serialize a CSS value" for shorthands) folds the same patterns; `||`-style
// shorthands omit components equal to their initial value, as Blink's StylePropertySerializer does.
#include <functional>
#include <string>

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/value_grammar.h"

namespace web::css {

namespace {

// "border-top-width" -> "border--width": longhands that differ only by side.
std::string sideless(PropertyId id) {
  std::string n(propertyName(id));
  static const char* const kSides[] = {"top-left", "top-right", "bottom-right", "bottom-left", "start-start",
                                       "start-end", "end-start", "end-end", "block-start", "block-end",
                                       "inline-start", "inline-end", "top", "right", "bottom", "left"};
  for (const char* s : kSides) {
    size_t p = n.find(s);
    size_t len = std::char_traits<char>::length(s);
    if (p != std::string::npos && p > 0 && n[p - 1] == '-' && (p + len == n.size() || n[p + len] == '-'))
      return n.erase(p, len);
  }
  return n;
}

bool isSideGroup(std::span<const PropertyId> l) {
  if (l.size() != 4 && l.size() != 2) return false;
  if (l.size() == 4 && l[0] == PropertyId::Top && l[1] == PropertyId::Right && l[2] == PropertyId::Bottom &&
      l[3] == PropertyId::Left)
    return true;   // inset
  std::string g = sideless(l[0]);
  if (g == std::string(propertyName(l[0]))) return false;
  for (PropertyId p : l)
    if (sideless(p) != g) return false;
  return true;
}

bool isCornerGroup(std::span<const PropertyId> l) {
  if (l.size() != 4 || !isSideGroup(l)) return false;
  for (PropertyId p : l)
    if (std::string(propertyName(p)).find("radius") == std::string::npos) return false;
  return true;
}

RefPtr<const CSSValue> reparse(PropertyId id, const CSSValue& v, const ParserContext& ctx) {
  String text = v.cssText();
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(text.view());
  RefPtr<const CSSValue> p = parseLonghandValue(id, t->range(), ctx);
  return p && !p->is<CSSUnparsedValue>() && !p->is<CSSWideKeywordValue>() ? p : nullptr;
}

const RefPtr<const CSSValue>& initialKeyword() {
  static const RefPtr<const CSSValue> v(&CSSWideKeywordValue::get(CSSWideKeyword::Initial));
  return v;
}

CSSValueVector spaceItems(const RefPtr<const CSSValue>& v) {
  if (v && v->is<CSSValueList>() && v->to<CSSValueList>().separator() == CSSValueList::Separator::Space)
    return v->to<CSSValueList>().items();
  return v ? CSSValueVector{v} : CSSValueVector{};
}

CSSValueVector expandSides(const CSSValueVector& v) {
  if (v.empty()) return v;
  return {v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0], v.size() > 3 ? v[3] : (v.size() > 1 ? v[1] : v[0])};
}

class Expander {
 public:
  Expander(const ParserContext& ctx) : ctx_(ctx) {}
  // Fills `values` (indexed like longhandsOf(shorthand)); false when the value is invalid.
  bool expand(PropertyId shorthand, TokenRange tokens, std::vector<RefPtr<const CSSValue>>& values, bool& unplaced);

 private:
  bool assign(std::span<const PropertyId> longhands, std::vector<RefPtr<const CSSValue>>& values,
              const RefPtr<const CSSValue>& component, bool sideCopies);
  bool layers(PropertyId shorthand, TokenRange tokens, std::vector<RefPtr<const CSSValue>>& values, bool& unplaced);
  const ParserContext& ctx_;
  int depth_ = 0;
};

bool Expander::assign(std::span<const PropertyId> longhands, std::vector<RefPtr<const CSSValue>>& values,
                      const RefPtr<const CSSValue>& component, bool sideCopies) {
  for (size_t i = 0; i < longhands.size(); ++i) {
    if (values[i]) continue;
    auto v = reparse(longhands[i], *component, ctx_);
    if (!v) continue;
    values[i] = v;
    if (sideCopies) {
      std::string g = sideless(longhands[i]);
      for (size_t j = i + 1; j < longhands.size(); ++j)
        if (!values[j] && sideless(longhands[j]) == g) values[j] = v;
    }
    return true;
  }
  // A <position> (CSSPairValue) whose halves are longhands of their own (background-position-x / -y).
  if (component->is<CSSPairValue>()) {
    const auto& pair = component->to<CSSPairValue>();
    std::vector<RefPtr<const CSSValue>> trial = values;
    if (assign(longhands, trial, RefPtr<const CSSValue>(&pair.first()), false) &&
        assign(longhands, trial, RefPtr<const CSSValue>(&pair.second()), false)) {
      values = std::move(trial);
      return true;
    }
  }
  // A component of nested groups ([ a b ] || c): place each part.
  if (component->is<CSSValueList>() && component->to<CSSValueList>().separator() == CSSValueList::Separator::Space) {
    for (const auto& part : component->to<CSSValueList>().items())
      if (!assign(longhands, values, part, sideCopies)) return false;
    return true;
  }
  return false;
}

bool Expander::expand(PropertyId shorthand, TokenRange tokens, std::vector<RefPtr<const CSSValue>>& values,
                      bool& unplaced) {
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  const ValueGrammar* g = grammarForProperty(shorthand);
  if (longhands.empty() || !g || !g->valid() || depth_ > 8) return false;
  values.assign(longhands.size(), nullptr);
  const std::string& syntax = g->syntax();
  bool layered = syntax.size() > 1 && (syntax.back() == '#' || syntax.find("#? ,") != std::string::npos ||
                                       syntax.find(", ]*") != std::string::npos);
  if (layered) return layers(shorthand, tokens, values, unplaced);
  std::vector<GrammarCapture> captures;
  RefPtr<const CSSValue> v = g->parseCaptures(tokens, ctx_, grammarOptionsFor(shorthand), captures);
  if (!v) return false;
  if (isCornerGroup(longhands)) {
    // Backgrounds 3 §5.1 border-radius: [h]{1,4} [ / [v]{1,4} ]?.
    CSSValueVector h = spaceItems(v), vv;
    if (v->is<CSSValueList>() && v->to<CSSValueList>().separator() == CSSValueList::Separator::Slash) {
      h = spaceItems(v->to<CSSValueList>().items()[0]);
      vv = spaceItems(v->to<CSSValueList>().items()[1]);
    }
    h = expandSides(h);
    vv = vv.empty() ? h : expandSides(vv);
    if (h.size() != 4 || vv.size() != 4) return false;
    for (size_t i = 0; i < 4; ++i) values[i] = CSSPairValue::create(h[i], vv[i], true);
    return true;
  }
  std::vector<const CSSValue*> captured;
  for (const GrammarCapture& c : captures) {
    captured.push_back(c.value.get());
    size_t idx = 0;
    while (idx < longhands.size() && longhands[idx] != c.property) ++idx;
    if (idx < longhands.size()) {
      if (!values[idx]) values[idx] = c.value;
      continue;
    }
    if (isShorthand(c.property)) {
      // <'sub-shorthand'>: expand it and place its longhands (and, by side, their siblings).
      std::vector<RefPtr<const CSSValue>> sub;
      bool subUnplaced = false;
      ++depth_;
      bool ok = expand(c.property, c.tokens, sub, subUnplaced);
      --depth_;
      if (!ok) return false;
      unplaced = unplaced || subUnplaced;
      std::span<const PropertyId> subLonghands = longhandsOf(c.property);
      for (size_t s = 0; s < subLonghands.size(); ++s) {
        for (size_t i = 0; i < longhands.size(); ++i) {
          if (values[i] || !sub[s]) continue;
          if (longhands[i] == subLonghands[s] || sideless(longhands[i]) == sideless(subLonghands[s])) values[i] = sub[s];
        }
      }
      continue;
    }
    captured.pop_back();   // a reference to an unrelated property: an ordinary component
  }
  auto isCaptured = [&](const CSSValue* x) {
    for (const CSSValue* c : captured)
      if (c == x) return true;
    return false;
  };
  CSSValueVector components;
  std::function<void(const RefPtr<const CSSValue>&)> collect = [&](const RefPtr<const CSSValue>& x) {
    if (!x || isCaptured(x.get())) return;
    if (x->is<CSSValueList>() && x->to<CSSValueList>().separator() == CSSValueList::Separator::Space) {
      bool nested = false;
      std::function<bool(const CSSValue&)> hasCapture = [&](const CSSValue& y) {
        if (isCaptured(&y)) return true;
        if (!y.is<CSSValueList>()) return false;
        for (const auto& i : y.to<CSSValueList>().items())
          if (i && hasCapture(*i)) return true;
        return false;
      };
      nested = hasCapture(*x);
      if (nested || isSideGroup(longhands)) {
        for (const auto& i : x->to<CSSValueList>().items()) collect(i);
        return;
      }
    }
    components.push_back(x);
  };
  collect(v);
  if (isSideGroup(longhands)) components = spaceItems(v);   // <'margin-top'>{1,4}: the values, not captures
  if (isSideGroup(longhands) && !components.empty() && components.size() <= longhands.size()) {
    CSSValueVector four = longhands.size() == 4 ? expandSides(components)
                                                : CSSValueVector{components[0], components.size() > 1 ? components[1] : components[0]};
    for (size_t i = 0; i < longhands.size(); ++i) {
      values[i] = reparse(longhands[i], *four[i], ctx_);
      if (!values[i]) return false;
    }
    return true;
  }
  for (const auto& c : components)
    if (!assign(longhands, values, c, true)) unplaced = true;
  // Chrome copies the first value into an omitted second longhand that accepts it (gap, place-*, overflow, ...).
  if (longhands.size() == 2 && values[0] && !values[1] && !unplaced) values[1] = reparse(longhands[1], *values[0], ctx_);
  return true;
}

// Values 4 §2.4 comma-separated layers: each layer's components go to that layer of the list-valued longhands.
bool Expander::layers(PropertyId shorthand, TokenRange tokens, std::vector<RefPtr<const CSSValue>>& values,
                      bool& unplaced) {
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  const std::string& syntax = grammarForProperty(shorthand)->syntax();
  std::string layerSyntax, finalSyntax;
  size_t hashComma = syntax.find("#? ,");
  if (hashComma != std::string::npos) {
    layerSyntax = syntax.substr(0, hashComma);
    finalSyntax = syntax.substr(hashComma + 4);
  } else if (syntax.find(", ]*") != std::string::npos) {
    size_t open = syntax.find('[');
    layerSyntax = syntax.substr(open + 1, syntax.find(", ]*") - open - 1);
    finalSyntax = syntax.substr(syntax.find(", ]*") + 4);
  } else {
    layerSyntax = finalSyntax = syntax.substr(0, syntax.size() - 1);
  }
  RefPtr<const ValueGrammar> layerGrammar = ValueGrammar::compile(layerSyntax);
  RefPtr<const ValueGrammar> finalGrammar = ValueGrammar::compile(finalSyntax);
  if (!layerGrammar->valid() || !finalGrammar->valid()) return false;
  // Split at top-level commas.
  std::vector<TokenRange> parts;
  TokenRange r = tokens.trimmed();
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
  std::vector<bool> listValued(longhands.size());
  for (size_t i = 0; i < longhands.size(); ++i) {
    const ValueGrammar* lg = grammarForProperty(longhands[i]);
    listValued[i] = lg && !lg->syntax().empty() && lg->syntax().back() == '#';
  }
  std::vector<CSSValueVector> lists(longhands.size());
  GrammarParseOptions opts = grammarOptionsFor(shorthand);
  for (size_t p = 0; p < parts.size(); ++p) {
    bool last = p + 1 == parts.size();
    if (parts[p].atEnd()) return false;
    std::vector<GrammarCapture> captures;
    RefPtr<const CSSValue> v = (last ? finalGrammar : layerGrammar)->parseCaptures(parts[p], ctx_, opts, captures);
    if (!v) return false;
    std::vector<RefPtr<const CSSValue>> layer(longhands.size());
    std::vector<const CSSValue*> captured;
    for (const GrammarCapture& c : captures) {
      for (size_t i = 0; i < longhands.size(); ++i) {
        if (longhands[i] == c.property && !layer[i]) {
          layer[i] = c.value;
          captured.push_back(c.value.get());
        }
      }
    }
    for (const auto& c : spaceItems(v)) {
      bool isCap = false;
      for (const CSSValue* x : captured) isCap = isCap || x == c.get();
      if (isCap) continue;
      // Only the longhands a layer can carry: list-valued ones, and the others in the final layer.
      std::vector<RefPtr<const CSSValue>> masked = layer;
      for (size_t i = 0; i < longhands.size(); ++i)
        if (!listValued[i] && !last && !masked[i]) masked[i] = initialKeyword();
      if (!assign(longhands, masked, c, false)) {
        unplaced = true;
        continue;
      }
      for (size_t i = 0; i < longhands.size(); ++i)
        if (masked[i] != initialKeyword() && !layer[i]) layer[i] = masked[i];
    }
    for (size_t i = 0; i < longhands.size(); ++i) {
      if (!listValued[i]) {
        if (last) values[i] = layer[i];
        continue;
      }
      RefPtr<const CSSValue> item = layer[i];
      if (item && item->is<CSSValueList>() && item->to<CSSValueList>().separator() == CSSValueList::Separator::Comma &&
          item->to<CSSValueList>().size() == 1)
        item = item->to<CSSValueList>().items()[0];
      if (!item) {
        RefPtr<const CSSValue> init = initialValueOf(longhands[i]);
        if (init && init->is<CSSValueList>() && init->to<CSSValueList>().separator() == CSSValueList::Separator::Comma)
          init = init->to<CSSValueList>().items()[0];
        item = init ? init : initialKeyword();
      }
      lists[i].push_back(item);
    }
  }
  for (size_t i = 0; i < longhands.size(); ++i)
    if (listValued[i]) values[i] = CSSValueList::create(CSSValueList::Separator::Comma, std::move(lists[i]));
  return true;
}

}  // namespace

RefPtr<const CSSValue> initialValueOf(PropertyId id) {
  static auto* cache = new std::vector<std::pair<bool, RefPtr<const CSSValue>>>(kPropertyCount);
  size_t i = static_cast<size_t>(id);
  if (i >= kPropertyCount) return nullptr;
  auto& slot = (*cache)[i];
  if (!slot.first) {
    slot.first = true;
    const char* text = propertyMeta(id).initial;
    if (text && *text && !isShorthand(id)) {
      RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
      ParserContext ua;
      ua.mode = ParserMode::UserAgent;
      RefPtr<const CSSValue> v = parseLonghandValue(id, t->range(), ua);
      if (v && !v->is<CSSUnparsedValue>() && !v->is<CSSWideKeywordValue>()) slot.second = v;
    }
  }
  return slot.second;
}

bool expandShorthandGeneric(PropertyId shorthand, TokenRange value, const ParserContext& ctx, bool important,
                            std::vector<CSSPropertyValue>& out) {
  std::span<const PropertyId> longhands = longhandsOf(shorthand);
  if (longhands.empty()) return false;
  std::vector<RefPtr<const CSSValue>> values;
  bool unplaced = false;
  Expander e(ctx);
  if (!e.expand(shorthand, value, values, unplaced)) return false;
  if (unplaced) {
    // Accepted by the grammar but not mappable onto the longhands: keep it unparsed (round-trips via the shorthand).
    TokenRange r = value.trimmed();
    auto pending = CSSPendingSubstitutionValue::create(shorthand, CSSUnparsedValue::create(TokenizedText::owning(r), r, false, ctx.baseURL));
    for (PropertyId l : longhands) out.push_back({l, AtomicString(), pending, important, false});
    return true;
  }
  for (size_t i = 0; i < longhands.size(); ++i) {
    bool implicit = !values[i];
    out.push_back({longhands[i], AtomicString(), implicit ? initialKeyword() : values[i], important, implicit});
  }
  return true;
}

namespace {

bool isInitialValue(PropertyId id, const CSSPropertyValue& p) {
  if (p.implicit) return true;
  RefPtr<const CSSValue> init = initialValueOf(id);
  return init && init->cssText() == p.value->cssText();
}

String join(const std::vector<String>& parts, const char* sep) {
  StringBuilder b;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) b.append(sep);
    b.append(parts[i]);
  }
  return b.releaseString();
}

std::vector<String> compressSideTexts(std::vector<String> t) {
  if (t.size() == 4 && t[1] == t[3]) t.pop_back();
  if (t.size() == 3 && t[0] == t[2]) t.pop_back();
  if (t.size() == 2 && t[0] == t[1]) t.pop_back();
  return t;
}

}  // namespace

// CSSOM §6.7.2 "serialize a CSS value" for shorthands, folding the expansion patterns above.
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
    pending += p->value->kind() == CSSValue::Kind::PendingSubstitution || p->value->kind() == CSSValue::Kind::Unparsed;
    v.push_back(p);
  }
  if (wide || pending) {
    // All longhands must share the CSS-wide keyword, or come from one var()-containing shorthand value.
    for (const CSSPropertyValue* p : v)
      if (!p->value->equals(*v[0]->value)) return String::emptyString();
    if (v[0]->value->kind() == CSSValue::Kind::PendingSubstitution) {
      const auto& ps = v[0]->value->to<CSSPendingSubstitutionValue>();
      return ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String::emptyString();
    }
    return v[0]->value->kind() == CSSValue::Kind::Unparsed ? String::emptyString() : v[0]->value->cssText();
  }
  std::vector<String> text;
  for (const CSSPropertyValue* p : v) text.push_back(p->implicit ? String::emptyString() : p->value->cssText());
  if (isCornerGroup(longhands)) {
    std::vector<String> h, vv;
    for (const CSSPropertyValue* p : v) {
      if (!p->value->is<CSSPairValue>()) return String::emptyString();
      h.push_back(p->value->to<CSSPairValue>().first().cssText());
      vv.push_back(p->value->to<CSSPairValue>().second().cssText());
    }
    String hs = join(compressSideTexts(h), " ");
    String vs = join(compressSideTexts(vv), " ");
    return h == vv ? hs : hs + " / " + vs;
  }
  if (isSideGroup(longhands)) {
    for (const CSSPropertyValue* p : v)
      if (p->implicit) return String::emptyString();
    return join(compressSideTexts(text), " ");
  }
  // Layers: every list-valued longhand must have the same number of items.
  const ValueGrammar* g = grammarForProperty(shorthand);
  bool layered = g && g->syntax().size() > 1 &&
                 (g->syntax().back() == '#' || g->syntax().find("#? ,") != std::string::npos);
  if (layered) {
    // Blink omits initial components only in `||` layers (transition), not in a single-type layer (positions).
    bool omitInitial = g->syntax().find("||") != std::string::npos || g->syntax().find("<single-") != std::string::npos ||
                       g->syntax().find("-layer>") != std::string::npos;
    size_t count = 0;
    for (const CSSPropertyValue* p : v) {
      if (p->implicit || !p->value->is<CSSValueList>() || p->value->to<CSSValueList>().separator() != CSSValueList::Separator::Comma)
        continue;
      size_t n = p->value->to<CSSValueList>().size();
      if (count && n != count) return String::emptyString();
      count = n;
    }
    if (count) {
      std::vector<String> layers;
      for (size_t layer = 0; layer < count; ++layer) {
        std::vector<String> parts;
        for (size_t i = 0; i < v.size(); ++i) {
          const CSSPropertyValue* p = v[i];
          if (p->implicit) continue;
          RefPtr<const CSSValue> item;
          if (p->value->is<CSSValueList>() && p->value->to<CSSValueList>().separator() == CSSValueList::Separator::Comma)
            item = p->value->to<CSSValueList>().items()[layer];
          else if (layer + 1 == count)
            item = p->value;
          if (!item || item->is<CSSWideKeywordValue>()) continue;
          RefPtr<const CSSValue> init = initialValueOf(longhands[i]);
          if (init && init->is<CSSValueList>() && init->to<CSSValueList>().size() == 1)
            init = init->to<CSSValueList>().items()[0];
          if (omitInitial && init && init->cssText() == item->cssText()) continue;
          parts.push_back(item->cssText());
        }
        if (parts.empty()) {
          RefPtr<const CSSValue> first = v[0]->value;
          if (first->is<CSSValueList>() && layer < first->to<CSSValueList>().size())
            parts.push_back(first->to<CSSValueList>().items()[layer]->cssText());
        }
        layers.push_back(join(parts, " "));
      }
      return join(layers, ", ");
    }
  }
  if (longhands.size() == 2 && !v[0]->implicit && !v[1]->implicit) {
    RefPtr<const CSSValue> copy = reparse(longhands[1], *v[0]->value, ParserContext{});
    if (copy) return text[0] == text[1] ? text[0] : text[0] + " " + text[1];
  }
  // `||`-style: the components that differ from their initial value, side groups once.
  std::vector<String> parts;
  for (size_t i = 0; i < v.size(); ++i) {
    std::string group = sideless(longhands[i]);
    bool repeated = false;
    for (size_t j = 0; j < i; ++j) {
      if (sideless(longhands[j]) != group || group == std::string(propertyName(longhands[j]))) continue;
      if (text[j] != text[i]) return String::emptyString();
      repeated = true;
    }
    if (repeated || isInitialValue(longhands[i], *v[i])) continue;
    parts.push_back(text[i]);
  }
  if (parts.empty()) {
    for (size_t i = 0; i < v.size(); ++i)
      if (!v[i]->implicit) return text[i];
    RefPtr<const CSSValue> init = initialValueOf(longhands[0]);
    return init ? init->cssText() : String::emptyString();
  }
  return join(parts, " ");
}

}  // namespace web::css
