// ARIAMixin element reference attributes (HTML §2.6.2 "reflecting element references", ARIA reflection): the explicitly
// set element(s) of `ariaActiveDescendantElement`, `ariaControlsElements`, ... and their content attribute fallbacks
// (the IDs listed in aria-activedescendant, aria-controls, ...). The string-valued ARIAMixin attributes are plain
// [Reflect]ed attributes handled by the generated bindings.
#pragma once

#include <optional>
#include <vector>

#include "dom/element.h"

namespace web::html {

// Single element reference (ariaActiveDescendantElement <-> aria-activedescendant).
dom::Element* ariaReferencedElement(const dom::Element& host, const char* attribute);
void setAriaReferencedElement(dom::Element& host, const char* attribute, dom::Element* value);
// FrozenArray<Element>? reference lists (ariaControlsElements <-> aria-controls, ...). nullopt: the attribute is absent
// and nothing was set explicitly.
std::optional<std::vector<RefPtr<dom::Element>>> ariaReferencedElements(const dom::Element& host, const char* attribute);
void setAriaReferencedElements(dom::Element& host, const char* attribute, const std::optional<std::vector<RefPtr<dom::Element>>>& value);
// A change of the content attribute forgets the explicitly set elements (HTML "reflecting element references" steps).
void clearAriaReferences(dom::Element& host, const dom::QualifiedName& changedAttribute);

// The IDL accessor names, one pair per attribute: ariaActiveDescendantElement(host) / setAriaActiveDescendantElement(host, v).
#define HTML_ARIA_SINGLE_REFERENCES(X) X(ariaActiveDescendantElement, AriaActiveDescendantElement, "aria-activedescendant")
#define HTML_ARIA_LIST_REFERENCES(X)                                                                                      \
  X(ariaControlsElements, AriaControlsElements, "aria-controls") X(ariaDescribedByElements, AriaDescribedByElements, "aria-describedby") \
  X(ariaDetailsElements, AriaDetailsElements, "aria-details") X(ariaErrorMessageElements, AriaErrorMessageElements, "aria-errormessage")    \
  X(ariaFlowToElements, AriaFlowToElements, "aria-flowto") X(ariaLabelledByElements, AriaLabelledByElements, "aria-labelledby")          \
  X(ariaOwnsElements, AriaOwnsElements, "aria-owns")

#define HTML_DECLARE_ARIA_SINGLE(get, Set, attr) \
  dom::Element* get(dom::Element& host);         \
  void set##Set(dom::Element& host, dom::Element* value);
#define HTML_DECLARE_ARIA_LIST(get, Set, attr)                                                  \
  std::optional<std::vector<RefPtr<dom::Element>>> get(dom::Element& host);                    \
  void set##Set(dom::Element& host, const std::optional<std::vector<RefPtr<dom::Element>>>& value);
HTML_ARIA_SINGLE_REFERENCES(HTML_DECLARE_ARIA_SINGLE)
HTML_ARIA_LIST_REFERENCES(HTML_DECLARE_ARIA_LIST)
#undef HTML_DECLARE_ARIA_SINGLE
#undef HTML_DECLARE_ARIA_LIST

}  // namespace web::html
