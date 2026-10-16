// MathMLElement (MathML Core §2.1, the MathMLElement interface) and the
// MathML namespace element factory. Owner after wave 0: layout-mathml.
#pragma once

#include <map>

#include "dom/element.h"

namespace web::html {

class MathMLElement : public dom::Element {
  DEFINE_WRAPPERTYPEINFO();

 public:
  MathMLElement(dom::Document& document, const dom::QualifiedName& name);
  ~MathMLElement() override;
  bool isMathMLElement() const override { return true; }
  // HTMLOrSVGElement / GlobalEventHandlers members (dataset, nonce,
  // autofocus, tabIndex, focus/blur) come from the bindings manifest; the
  // event handler attribute map lives here.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  void traceJS(JSTracer& tracer) const override;

 private:
  std::map<AtomicString, RefPtr<dom::EventListener>> handlers_;
};

// Registers the MathML namespace factory with dom::registerElementFactory
// (every MathML local name creates a MathMLElement until layout-mathml adds
// per-element classes). Called by registerHTMLElements().
void registerMathMLElements();

}  // namespace web::html
