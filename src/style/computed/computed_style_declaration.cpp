// getComputedStyle (CSSOM §9). Created by w0-style; later owned by style-cascade.
#include "style/computed/computed_style_declaration.h"

#include <algorithm>
#include <string>
#include <vector>

#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "style/computed/computed_value.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

// CSSOM §6.6 "the computed style declaration" enumerates longhands; Chrome lists enabled unprefixed longhands
// alphabetically, then -webkit- ones (style-cascade verifies the list against chrome_properties.json).
const std::vector<css::PropertyId>& enumeratedProperties() {
  static const std::vector<css::PropertyId>* list = [] {
    auto* out = new std::vector<css::PropertyId>();
    for (size_t i = 2; i < css::kPropertyCount; ++i) {
      auto id = static_cast<css::PropertyId>(i);
      if (!css::isEnabled(id) || css::isShorthand(id) || css::isInternal(id)) continue;
      out->push_back(id);
    }
    std::stable_sort(out->begin(), out->end(), [](css::PropertyId a, css::PropertyId b) {
      std::string_view x = css::propertyName(a), y = css::propertyName(b);
      bool px = x.starts_with("-"), py = y.starts_with("-");
      return px != py ? py : x < y;
    });
    return out;
  }();
  return *list;
}

}  // namespace

ComputedStyleDeclaration::ComputedStyleDeclaration(dom::Element& element, dom::Element::PseudoId pseudo,
                                                   const AtomicString& argument)
    : element_(&element), pseudo_(pseudo), pseudoArgument_(argument) {}

const ScriptWrappable* ComputedStyleDeclaration::wrapperOwner() const { return element_.get(); }

std::shared_ptr<const ComputedStyle> ComputedStyleDeclaration::computedStyle() const {
  dom::Document& doc = element_->document();
  doc.updateStyleAndLayoutIfNeeded();  // CSSOM §9 step: update style (and layout for resolved values)
  if (!doc.renderingHost()) return element_->computedStyle();
  return StyleEngine::from(doc).ensureComputedStyle(*element_, dom::PseudoKey(pseudo_, pseudoArgument_));
}

unsigned ComputedStyleDeclaration::length() const { return static_cast<unsigned>(enumeratedProperties().size()); }

String ComputedStyleDeclaration::item(unsigned index) const {
  const auto& list = enumeratedProperties();
  return index < list.size() ? String::fromUtf8(css::propertyName(list[index])) : String::emptyString();
}

String ComputedStyleDeclaration::getPropertyValue(const String& name) const {
  css::PropertyId id = css::propertyIdFromName(name.view());
  if (id == css::PropertyId::Invalid || !css::isEnabled(id)) return String::emptyString();
  auto style = computedStyle();
  if (!style) return String::emptyString();
  if (id == css::PropertyId::Variable) {
    const css::CSSValue* v = style->customProperties().get(AtomicString(name));
    return v ? v->cssText() : String::emptyString();
  }
  if (css::isShorthand(id)) return String::emptyString();  // shorthand serialization: style-cascade
  if (ResolvedValueProvider* provider = resolvedValueProvider()) {
    if (auto resolved = provider->resolvedValue(*element_, pseudo_, id, *style)) return *resolved;
  }
  ComputedValueContext ctx;
  ctx.element = element_.get();
  ctx.pseudo = dom::PseudoKey(pseudo_, pseudoArgument_);
  ctx.zoom = 1;
  ctx.forResolvedValue = true;
  auto value = computedValueForProperty(id, *style, ctx);
  return value ? value->cssText() : String::emptyString();
}

void ComputedStyleDeclaration::setProperty(const String&, const String&, const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
}

String ComputedStyleDeclaration::removeProperty(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
  return String::emptyString();
}

void ComputedStyleDeclaration::setCssText(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
}

// CSSOM §9 getComputedStyle step 4: a pseudo-element argument starting with ':' selects ::before, ::after,
// ::marker, ...; an unknown one yields an empty declaration in Chrome (we fall back to the element).
RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element& element, const String& pseudo) {
  std::string p = pseudo.toUtf8();
  std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return std::tolower(c); });
  dom::PseudoId id = dom::PseudoId::None;
  if (p == "::before" || p == ":before") id = dom::PseudoId::Before;
  else if (p == "::after" || p == ":after") id = dom::PseudoId::After;
  else if (p == "::marker") id = dom::PseudoId::Marker;
  else if (p == "::first-line" || p == ":first-line") id = dom::PseudoId::FirstLine;
  else if (p == "::first-letter" || p == ":first-letter") id = dom::PseudoId::FirstLetter;
  else if (p == "::backdrop") id = dom::PseudoId::Backdrop;
  else if (p == "::placeholder") id = dom::PseudoId::Placeholder;
  else if (p == "::selection") id = dom::PseudoId::Selection;
  return makeRef<ComputedStyleDeclaration>(element, id, AtomicString());
}

}  // namespace web::style
