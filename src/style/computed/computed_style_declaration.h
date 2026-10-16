// getComputedStyle(element, pseudo) (CSSOM §9, docs/design/style.md §5): the read-only CSSStyleDeclaration over an
// element's computed style. Created by w0-style; later owned by style-cascade.
#pragma once

#include "css/om/css_style_declaration.h"
#include "dom/element.h"

namespace web::style {

class ComputedStyle;

class ComputedStyleDeclaration final : public css::CSSStyleDeclaration {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ComputedStyleDeclaration(dom::Element&, dom::Element::PseudoId, const AtomicString& pseudoArgument);
  // CSSOM §6.6: enumeration order is Chrome's (enabled unprefixed longhands alphabetically, then -webkit- ones).
  unsigned length() const override;
  String item(unsigned) const override;
  String getPropertyValue(const String& name) const override;
  String getPropertyPriority(const String& name) const override { return String::emptyString(); }
  // Read-only: setProperty/removeProperty/setCssText throw NoModificationAllowedError.
  void setProperty(const String& name, const String& value, const String& priority, ExceptionState&) override;
  String removeProperty(const String& name, ExceptionState&) override;
  String cssText() const override { return String::emptyString(); }  // Chrome returns "" for computed styles
  void setCssText(const String&, ExceptionState&) override;
  css::CSSRule* parentRule() const override { return nullptr; }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  std::shared_ptr<const ComputedStyle> computedStyle() const;  // forces style first
  RefPtr<dom::Element> element_;
  dom::Element::PseudoId pseudo_;
  AtomicString pseudoArgument_;
};

// Window.getComputedStyle(elt, pseudoElt) (CSSOM §9): parses `pseudo` ("", "::before", ":after", "::marker", ...).
RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element&, const String& pseudo);

}  // namespace web::style
