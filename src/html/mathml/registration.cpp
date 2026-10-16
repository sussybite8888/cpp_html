// MathMLElement and the MathML element factory (MathML Core §2.1).
// Owner: layout-mathml. Wave-0 version (w0-existing): one class for every
// MathML element.
#include "dom/document.h"
#include "generated/dom/element_names.h"
#include "html/mathml/mathml_element.h"

namespace web::html {

MathMLElement::MathMLElement(dom::Document& document, const dom::QualifiedName& name) : dom::Element(document, name) {}
MathMLElement::~MathMLElement() = default;

dom::EventListener* MathMLElement::attributeEventHandler(const AtomicString& type) {
  auto it = handlers_.find(type);
  return it == handlers_.end() ? nullptr : it->second.get();
}

void MathMLElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (listener)
    handlers_[type] = std::move(listener);
  else
    handlers_.erase(type);
}

void MathMLElement::traceJS(JSTracer& tracer) const {
  dom::Element::traceJS(tracer);
  for (const auto& [type, listener] : handlers_) listener->traceJS(tracer);
}

void registerMathMLElements() {
  static bool done = false;
  if (done) return;
  done = true;
  dom::registerElementFactory(ns_names::kMathML, [](dom::Document& doc, const dom::QualifiedName& name, bool) -> RefPtr<dom::Element> {
    return adoptRef(new MathMLElement(doc, name));
  });
}

}  // namespace web::html
