// getComputedStyle(element, pseudo) (CSSOM §9, docs/design/style.md §5): the read-only CSSStyleDeclaration over an
// element's computed style. Created by w0-style; owned by style-cascade.
#pragma once

#include <cstdint>
#include <vector>

#include "css/om/css_style_declaration.h"
#include "dom/element.h"

namespace web::style {

class ComputedStyle;

class ComputedStyleDeclaration final : public css::CSSStyleDeclaration {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ComputedStyleDeclaration(dom::Element&, dom::Element::PseudoId, const AtomicString& pseudoArgument);
  // An empty declaration (length 0, every value ""): getComputedStyle with an invalid pseudo-element (Chrome 156).
  static RefPtr<ComputedStyleDeclaration> createEmpty(dom::Element&);
  // CSSOM §9 / Chrome 156: the longhands Chrome computes, unprefixed names alphabetically, then -webkit- names
  // alphabetically (src/css/properties/chrome_properties.json), then the custom properties (sorted by name; Chrome's
  // own order is its hash-map order).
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

  // The enumerated longhand names (without custom properties), in order.
  static const std::vector<String>& enumeratedNames();

 private:
  // CSSOM §9 getComputedStyle step 4 as Chrome 156 applies it: no declarations unless the element is connected in
  // a document with a browsing context (a rendering host); an element outside the flat tree (an unassigned child of
  // a shadow host, fallback content of a slot that has assigned nodes, their descendants) lists the longhands with ""
  // values and no custom properties.
  enum class Availability : uint8_t { None, NamesOnly, Values };
  Availability availability() const;
  std::shared_ptr<const ComputedStyle> computedStyle() const;  // forces style first; null unless Values
  std::vector<AtomicString> customPropertyNames(const ComputedStyle&) const;
  String valueFor(css::PropertyId, const String& name, const ComputedStyle&) const;
  RefPtr<dom::Element> element_;
  dom::Element::PseudoId pseudo_;
  AtomicString pseudoArgument_;
  bool empty_ = false;
};

// Window.getComputedStyle(elt, pseudoElt) (CSSOM §9 step 3-4 as Chrome 156 parses it): "" and names without a colon
// other than before/after/first-line/first-letter style the element; a ':'-prefixed name must be a supported
// pseudo-element (one colon only for the four legacy names) or the declaration is empty.
RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element&, const String& pseudo);
// The pseudo-element a getComputedStyle argument names: nullopt for an invalid argument (empty declaration).
std::optional<dom::PseudoKey> parseComputedStylePseudo(const String& pseudo);

}  // namespace web::style
