// CSSPropertyValueSet storage and CSSOM §6.7 serialization of declaration
// blocks (with shorthand folding through serializeShorthandValue).
#include "css/om/property_value_set.h"

#include <algorithm>

#include "css/om/serialize.h"
#include "css/parser/parser.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"

namespace web::css {

namespace {

// Collects the declarations of a declaration list (style attribute, cssText).
class DeclarationCollector final : public ParserHandler {
 public:
  explicit DeclarationCollector(const ParserContext& ctx) : ctx_(ctx) {}
  AtRuleBlock startAtRule(StringView, TokenRange, bool, bool) override { return AtRuleBlock::Ignore; }
  void endAtRule() override {}
  bool startQualifiedRule(TokenRange, bool) override { return false; }
  void endQualifiedRule() override {}
  void declaration(StringView name, TokenRange value, bool important, uint32_t) override {
    PropertyId id = parsablePropertyId(name, ctx_.isUA());
    if (id == PropertyId::Invalid) return;
    parseDeclarationValue(id, id == PropertyId::Variable ? AtomicString(name) : AtomicString(), value, important, ctx_,
                          values);
  }
  std::vector<CSSPropertyValue> values;

 private:
  const ParserContext& ctx_;
};

bool samePropertyAs(const CSSPropertyValue& a, PropertyId id, const AtomicString& custom) {
  return a.id == id && (id != PropertyId::Variable || a.customName == custom);
}

}  // namespace

RefPtr<CSSPropertyValueSet> CSSPropertyValueSet::create(ParserMode mode) { return adoptRef(new CSSPropertyValueSet(mode)); }

RefPtr<CSSPropertyValueSet> CSSPropertyValueSet::parseDeclarations(StringView text, const ParserContext& ctx) {
  RefPtr<CSSPropertyValueSet> set = create(ctx.mode);
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text);
  DeclarationCollector collector(ctx);
  parseDeclarationList(tokens->range(), collector);
  set->addParsed(std::move(collector.values));
  return set;
}

const CSSPropertyValue* CSSPropertyValueSet::find(PropertyId id) const {
  for (const CSSPropertyValue& v : values_)
    if (v.id == id && id != PropertyId::Variable) return &v;
  return nullptr;
}

const CSSPropertyValue* CSSPropertyValueSet::findCustom(const AtomicString& name) const {
  for (const CSSPropertyValue& v : values_)
    if (v.id == PropertyId::Variable && v.customName == name) return &v;
  return nullptr;
}

bool CSSPropertyValueSet::setFromString(PropertyId id, const AtomicString& customName, StringView value,
                                        bool important, const ParserContext& ctx) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(value);
  TokenRange r = tokens->range();
  // CSSOM §6.6.1 setProperty: "parse a CSS value" — the value must be a <declaration-value> (no top-level ';'
  // or '!important', no stray closer or bad token); parseDeclarationValue checks it (isValidDeclarationValue).
  std::vector<CSSPropertyValue> parsed;
  if (!parseDeclarationValue(id, customName, r, important, ctx, parsed)) return false;
  for (CSSPropertyValue& v : parsed) setValue(std::move(v));
  return true;
}

void CSSPropertyValueSet::setValue(CSSPropertyValue value) {
  bump();
  for (CSSPropertyValue& v : values_) {
    if (samePropertyAs(v, value.id, value.customName)) {
      v = std::move(value);
      return;
    }
  }
  values_.push_back(std::move(value));
}

void CSSPropertyValueSet::addParsed(std::vector<CSSPropertyValue>&& values) {
  bump();
  for (CSSPropertyValue& value : values) {
    auto it = std::find_if(values_.begin(), values_.end(),
                           [&](const CSSPropertyValue& v) { return samePropertyAs(v, value.id, value.customName); });
    if (it == values_.end()) {
      values_.push_back(std::move(value));
    } else if (!it->important || value.important) {
      // CSSOM: the later declaration wins and moves to the end (declaration order is serialization order).
      values_.erase(it);
      values_.push_back(std::move(value));
    }
  }
}

bool CSSPropertyValueSet::remove(PropertyId id) {
  bool removed = false;
  auto drop = [&](PropertyId target) {
    auto it = std::remove_if(values_.begin(), values_.end(), [&](const CSSPropertyValue& v) {
      return v.id == target && target != PropertyId::Variable;
    });
    removed |= it != values_.end();
    values_.erase(it, values_.end());
  };
  drop(id);
  for (PropertyId l : longhandsOf(id)) drop(l);
  if (removed) bump();
  return removed;
}

bool CSSPropertyValueSet::removeCustom(const AtomicString& name) {
  auto it = std::remove_if(values_.begin(), values_.end(),
                           [&](const CSSPropertyValue& v) { return v.id == PropertyId::Variable && v.customName == name; });
  if (it == values_.end()) return false;
  values_.erase(it, values_.end());
  bump();
  return true;
}

void CSSPropertyValueSet::clear() {
  values_.clear();
  bump();
}

String CSSPropertyValueSet::getPropertyValue(PropertyId id) const {
  if (isShorthand(id)) return serializeShorthandValue(id, *this);
  const CSSPropertyValue* v = find(id);
  return v && v->value ? v->value->cssText() : String::emptyString();
}

String CSSPropertyValueSet::getCustomPropertyValue(const AtomicString& name) const {
  const CSSPropertyValue* v = findCustom(name);
  return v && v->value ? v->value->cssText() : String::emptyString();
}

bool CSSPropertyValueSet::isImportant(PropertyId id) const {
  if (isShorthand(id)) {
    std::span<const PropertyId> longhands = longhandsOf(id);
    if (longhands.empty()) return false;
    for (PropertyId l : longhands) {
      const CSSPropertyValue* v = find(l);
      if (!v || !v->important) return false;
    }
    return true;
  }
  const CSSPropertyValue* v = find(id);
  return v && v->important;
}

// CSSOM §6.7.2 "serialize a CSS declaration block": longhands whose shorthand
// serializes (all of its longhands present with one importance) are folded,
// using the first shorthand in id order that covers them.
String CSSPropertyValueSet::cssText() const {
  StringBuilder b;
  std::vector<bool> done(values_.size(), false);
  auto appendDecl = [&](std::string_view name, const String& custom, const String& value, bool important) {
    if (!b.isEmpty()) b.append(u' ');
    if (!custom.isNull()) {
      b.append(custom);
    } else {
      b.appendLatin1(name);
    }
    b.append(": ");
    b.append(value);
    if (important) b.append(" !important");
    b.append(u';');
  };
  for (size_t i = 0; i < values_.size(); ++i) {
    if (done[i]) continue;
    const CSSPropertyValue& v = values_[i];
    if (v.id == PropertyId::Variable) {
      appendDecl({}, v.customName.string(), v.value ? v.value->cssText() : String(), v.important);
      continue;
    }
    bool folded = false;
    for (PropertyId sh : shorthandsContaining(v.id)) {
      if (!isEnabled(sh)) continue;   // shorthands Chrome does not ship (border-left-radius, ...) are never used to fold
      String text = serializeShorthandValue(sh, *this);
      if (text.isEmpty()) continue;
      appendDecl(propertyName(sh), String(), text, v.important);
      for (PropertyId l : longhandsOf(sh))
        for (size_t j = 0; j < values_.size(); ++j)
          if (values_[j].id == l) done[j] = true;
      folded = true;
      break;
    }
    if (!folded) appendDecl(propertyName(v.id), String(), v.value ? v.value->cssText() : String(), v.important);
  }
  return b.releaseString();
}

}  // namespace web::css
