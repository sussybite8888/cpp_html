// CSSOM §6.6.1 CSSStyleDeclaration over a CSSPropertyValueSet, and the
// element inline style (CSSOM §6.7 "the style attribute").
#include "css/om/css_style_declaration.h"

#include "base/string_utils.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_sheet.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/element.h"

namespace web::css {

String CSSStyleDeclaration::cssFloat() const { return getPropertyValue("float"); }

void CSSStyleDeclaration::setCssFloat(const String& v, ExceptionState& es) { setProperty("float", v, String::emptyString(), es); }

RefPtr<PropertySetCSSStyleDeclaration> PropertySetCSSStyleDeclaration::forRule(CSSPropertyValueSet& s, CSSRule& r) {
  return adoptRef(new PropertySetCSSStyleDeclaration(s, &r, nullptr));
}

RefPtr<PropertySetCSSStyleDeclaration> PropertySetCSSStyleDeclaration::forElement(CSSPropertyValueSet& s, dom::Element& e) {
  return adoptRef(new PropertySetCSSStyleDeclaration(s, nullptr, &e));
}

const ScriptWrappable* PropertySetCSSStyleDeclaration::wrapperOwner() const {
  if (element_) return element_;
  return rule_;
}

ParserContext PropertySetCSSStyleDeclaration::context() const {
  ParserContext ctx;
  CSSStyleSheet* sheet = rule_ ? rule_->parentStyleSheet() : nullptr;
  if (sheet) ctx = sheet->parserContext();
  if (element_) ctx.mode = element_->document().inQuirksMode() ? ParserMode::Quirks : ParserMode::Standards;
  return ctx;
}

void PropertySetCSSStyleDeclaration::didMutate() {
  if (rule_) rule_->didMutate();
  if (element_) InlineStyle::ensure(*element_).synchronizeAttribute(*element_);
}

namespace {

// CSSOM: custom properties keep their case; other names are ASCII case-insensitive.
PropertyId idFor(const String& name, AtomicString& custom) {
  PropertyId id = parsablePropertyId(name.view(), false);
  if (id == PropertyId::Variable && name.length() <= 2) return PropertyId::Invalid;   // `--` alone is not a custom property
  if (id == PropertyId::Variable) custom = AtomicString(name);
  return id;
}

}  // namespace

unsigned PropertySetCSSStyleDeclaration::length() const { return static_cast<unsigned>(set_->size()); }

String PropertySetCSSStyleDeclaration::item(unsigned i) const {
  if (i >= set_->size()) return String::emptyString();
  const CSSPropertyValue& v = set_->at(i);
  return v.id == PropertyId::Variable ? v.customName.string() : String::fromLatin1(cssomPropertyName(v.id));
}

String PropertySetCSSStyleDeclaration::getPropertyValue(const String& name) const {
  AtomicString custom;
  PropertyId id = idFor(name, custom);
  if (id == PropertyId::Invalid) return String::emptyString();
  return id == PropertyId::Variable ? set_->getCustomPropertyValue(custom) : set_->getPropertyValue(id);
}

String PropertySetCSSStyleDeclaration::getPropertyPriority(const String& name) const {
  AtomicString custom;
  PropertyId id = idFor(name, custom);
  bool important = false;
  if (id == PropertyId::Variable) {
    const CSSPropertyValue* v = set_->findCustom(custom);
    important = v && v->important;
  } else if (id != PropertyId::Invalid) {
    important = set_->isImportant(id);
  }
  return important ? String("important") : String::emptyString();
}

// CSSOM §6.6.1 setProperty(): empty value removes; priority must be "" or "important".
void PropertySetCSSStyleDeclaration::setProperty(const String& name, const String& value, const String& priority,
                                                 ExceptionState& es) {
  AtomicString custom;
  PropertyId id = idFor(name, custom);
  if (id == PropertyId::Invalid) return;
  if (value.isEmpty()) {
    removeProperty(name, es);
    return;
  }
  if (!priority.isEmpty() && !priority.equalsIgnoringASCIICase(u"important")) return;
  if (set_->setFromString(id, custom, value.view(), !priority.isEmpty(), context())) didMutate();
}

String PropertySetCSSStyleDeclaration::removeProperty(const String& name, ExceptionState&) {
  AtomicString custom;
  PropertyId id = idFor(name, custom);
  if (id == PropertyId::Invalid) return String::emptyString();
  String old = getPropertyValue(name);
  bool removed = id == PropertyId::Variable ? set_->removeCustom(custom) : set_->remove(id);
  if (removed) didMutate();
  return old;
}

void PropertySetCSSStyleDeclaration::setCssText(const String& text, ExceptionState&) {
  RefPtr<CSSPropertyValueSet> parsed = CSSPropertyValueSet::parseDeclarations(text.view(), context());
  set_->clear();
  std::vector<CSSPropertyValue> values;
  for (size_t i = 0; i < parsed->size(); ++i) values.push_back(parsed->at(i));
  set_->addParsed(std::move(values));
  didMutate();
}

// --- InlineStyle ----------------------------------------------------------------------------

InlineStyle::InlineStyle() : properties_(CSSPropertyValueSet::create(ParserMode::Standards)) {}

InlineStyle::~InlineStyle() {
  if (declaration_) declaration_->clearOwner();
}

InlineStyle* InlineStyle::from(const dom::Element& e) { return static_cast<InlineStyle*>(e.inlineStyleData()); }

InlineStyle& InlineStyle::ensure(dom::Element& e) {
  if (InlineStyle* s = from(e)) return *s;
  RefPtr<InlineStyle> s = adoptRef(new InlineStyle());
  InlineStyle* raw = s.get();
  e.setInlineStyleData(std::move(s));
  return *raw;
}

void InlineStyle::attributeChanged(dom::Element& e, const String& value) {
  if (synchronizing_) return;
  ParserContext ctx;
  ctx.mode = e.document().inQuirksMode() ? ParserMode::Quirks : ParserMode::Standards;
  ctx.baseURL = e.document().baseURL();
  RefPtr<CSSPropertyValueSet> parsed = CSSPropertyValueSet::parseDeclarations(value.view(), ctx);
  properties_->clear();
  std::vector<CSSPropertyValue> values;
  for (size_t i = 0; i < parsed->size(); ++i) values.push_back(parsed->at(i));
  properties_->addParsed(std::move(values));
}

CSSStyleDeclaration& InlineStyle::declaration(dom::Element& e) {
  if (!declaration_) declaration_ = PropertySetCSSStyleDeclaration::forElement(*properties_, e);
  return *declaration_;
}

void InlineStyle::synchronizeAttribute(dom::Element& e) {
  synchronizing_ = true;
  ExceptionState es;
  e.setAttribute(AtomicString("style"), AtomicString(properties_->cssText()), es);
  synchronizing_ = false;
}

}  // namespace web::css
