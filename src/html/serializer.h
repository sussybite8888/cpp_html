// HTML serialization (HTML §13.3) and the markup APIs built on parsing and
// serialization: innerHTML, outerHTML, insertAdjacentHTML,
// Range.createContextualFragment, setHTMLUnsafe, getHTML, DOMParser input,
// and the XML serializer used for XML documents (DOM Parsing).
#pragma once

#include "base/string.h"
#include "dom/node.h"

namespace web::dom {
class DocumentFragment;
class Element;
class Range;
class ShadowRoot;
}  // namespace web::dom

namespace web::html {

struct SerializeOptions {
  bool serializableShadowRoots = false;
  std::vector<dom::ShadowRoot*> shadowRoots;  // explicitly included roots (getHTML)
  bool requireWellFormed = false;             // XML serializer
};

// "HTML fragment serialization algorithm" applied to node's children.
String serializeFragment(const dom::Node& node, const SerializeOptions& options = {});
// Serializes the node itself (outerHTML).
String serializeNode(const dom::Node& node, const SerializeOptions& options = {});
// Escapes text per "escaping a string" (attribute mode escapes quotes).
String escapeString(StringView text, bool attributeMode);
// XML serialization (DOM Parsing §2.1), for XML/XHTML documents.
String serializeXML(const dom::Node& node, bool requireWellFormed, ExceptionState& es);

// Element.innerHTML / outerHTML / insertAdjacentHTML (manifest-mapped).
String innerHTML(const dom::Element& element);
void setInnerHTML(dom::Element& element, const String& markup, ExceptionState& es);
String outerHTML(const dom::Element& element);
void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es);
void insertAdjacentHTML(dom::Element& element, const String& where, const String& markup, ExceptionState& es);
void setHTMLUnsafe(dom::Element& element, const String& markup);
String getHTML(const dom::Element& element, const SerializeOptions& options);
// ShadowRoot.innerHTML and setHTMLUnsafe.
String shadowRootInnerHTML(const dom::ShadowRoot& root);
void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState& es);
// Range.createContextualFragment.
RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState& es);

}  // namespace web::html
