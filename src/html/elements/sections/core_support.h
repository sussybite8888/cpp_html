// Helpers shared by the html-elements-core element classes (HTML §2.6 reflecting content attributes, §2.3 microsyntaxes,
// §15 presentational hints): interned attribute names, enumerated and numeric reflection, legacy colour and dimension
// parsing, and the declarations the style layer reads through PresentationalHintCollector.
#pragma once

#include <initializer_list>
#include <optional>

#include "base/atomic_string.h"
#include "dom/document.h"
#include "dom/element.h"

namespace web::html::core {

// The QualifiedName of the content attribute named by a string literal, interned once per use site.
#define CORE_ATTR(literal)                                                                                \
  ([]() -> const ::web::dom::QualifiedName& {                                                            \
    static const ::web::dom::QualifiedName q = ::web::dom::QualifiedName::attribute(::web::AtomicString(literal)); \
    return q;                                                                                            \
  }())

// HTML §2.6.1 "limited to only known values" / enumerated attributes: the canonical keyword whose ASCII-case-
// insensitive match is the attribute value, else `missing` (attribute absent) or `invalid`. A null C string is the
// empty string.
String enumerated(const dom::Element& element, const dom::QualifiedName& name, std::initializer_list<const char*> keywords,
                  const char* missing, const char* invalid);

// HTML §2.6.1 reflected unsigned long with a default and a clamped range ([ReflectDefault], [ReflectRange]): the
// parsed non-negative integer when it lies in [min, max], else `fallback`.
unsigned reflectedUnsigned(const dom::Element& element, const dom::QualifiedName& name, unsigned fallback, unsigned min,
                           unsigned max);
// The setter: values outside [min, max] store the default (HTML §2.6.1, "limited to only non-negative numbers ...").
void setReflectedUnsigned(dom::Element& element, const dom::QualifiedName& name, unsigned value, unsigned fallback,
                          unsigned min, unsigned max);

// HTML §2.6.1 [ReflectURL]: the absolute URL when the attribute parses against the node document's base URL, else the
// attribute value; "" when absent. (Same as embedded::reflectedURL.)
String reflectedURL(const dom::Element& element, const dom::QualifiedName& name);

// HTML §2.3.5 "rules for parsing a legacy colour value": the CSS colour text (`rgb(r, g, b)`), or nullopt for failure
// (and for "transparent" / the empty string, which map to no hint).
std::optional<String> parseLegacyColor(StringView input);

// HTML §15.3.1 "rules for parsing dimension values" mapped onto a CSS length ("12px", "50%"); nullopt when invalid.
std::optional<String> dimensionToCSS(StringView input);
// HTML §15.3 "map to the dimension property": width/height style hints (also used with the `0` special case).
void addDimensionHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value);
// Adds `property: <legacy colour>` when the value parses.
void addColorHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value);
// HTML §15.3.? "rules for parsing a non-negative integer" mapped to pixels (hspace, vspace, border, cellpadding...).
void addPixelHint(dom::PresentationalHintCollector& out, const char* property, const AtomicString& value);
// `background-image: url(...)` from a `background` attribute, resolved against the document base URL.
void addBackgroundHint(dom::PresentationalHintCollector& out, const dom::Element& element, const AtomicString& value);
// The `align` attribute mapped onto `text-align` for block elements ("center", "left", "right", "justify" and the
// -webkit-* values Blink maps for div/p/h1 (HTML §15.3.2): "middle" is center).
void addAlignTextHint(dom::PresentationalHintCollector& out, const AtomicString& value);

// Element tasks and events (see embedded_support.h: shared implementations).
void queueTask(dom::Element& element, std::function<void()> task);
void fireEvent(dom::EventTarget& target, const char* type);

// The nearest ancestor (or self) HTML element with this local name, or null.
dom::Element* closestHTMLAncestor(const dom::Node& node, const char* localName);
// The text of an element's Text children (HTML "child text content"), and descendant text content.
String childTextContent(const dom::Element& element);

}  // namespace web::html::core
