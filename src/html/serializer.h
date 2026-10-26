// HTML serialization (HTML §13.3) and the markup APIs built on parsing and
// serialization: innerHTML, outerHTML, insertAdjacentHTML,
// Range.createContextualFragment, setHTMLUnsafe, getHTML, Document.parseHTMLUnsafe
// and the XML serializer used for XML documents (DOM Parsing and Serialization).
// Owner: html-serializer. Implementation: serializer.cpp (HTML), markup/xml_serializer.cpp
// (XML serialization, XMLSerializer), markup/markup_apis.cpp (the markup setters).
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "dom/node.h"

namespace web::dom {
class Document;
class DocumentFragment;
class ExecutionContext;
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

// The IDL dictionary GetHTMLOptions.
struct GetHTMLOptions {
  bool serializableShadowRoots = false;
  std::vector<RefPtr<dom::ShadowRoot>> shadowRoots;
};

// "HTML fragment serialization algorithm" (HTML §13.3.1) applied to node's children.
// Iterative: arbitrarily deep trees do not use the native stack.
String serializeFragment(const dom::Node& node, const SerializeOptions& options = {});
// Serializes the node itself (outerHTML).
String serializeNode(const dom::Node& node, const SerializeOptions& options = {});
// Escapes text per "escaping a string" (HTML §13.3.1; attribute mode escapes quotes and angle brackets).
String escapeString(StringView text, bool attributeMode);
// XML serialization (DOM Parsing §3.2) of node itself, for XML/XHTML documents and XMLSerializer.
// Throws InvalidStateError on `es` when requireWellFormed and the node cannot be serialized
// to well-formed XML; returns the empty string then.
String serializeXML(const dom::Node& node, bool requireWellFormed, ExceptionState& es);
// The XML serialization of node's children, each as a top-level node (innerHTML in an XML document;
// like Chrome, namespace declarations of the ancestors are not taken into account).
String serializeXMLChildren(const dom::Node& node, bool requireWellFormed, ExceptionState& es);

// Element.innerHTML / outerHTML / insertAdjacentHTML (manifest-mapped). The getters use the XML
// serialization in XML documents. Chrome does not apply the require well-formed flag there (text with
// control characters, "--" in comments serialize without error), so neither do these.
String innerHTML(const dom::Element& element);
String innerHTML(const dom::Element& element, ExceptionState& es);
void setInnerHTML(dom::Element& element, const String& markup, ExceptionState& es);
String outerHTML(const dom::Element& element);
String outerHTML(const dom::Element& element, ExceptionState& es);
void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es);
void insertAdjacentHTML(dom::Element& element, const String& where, const String& markup, ExceptionState& es);
void setHTMLUnsafe(dom::Element& element, const String& markup);
// Element.getHTML(options) / ShadowRoot.getHTML(options).
String getHTML(const dom::Element& element, const SerializeOptions& options);
String getHTML(const dom::Element& element, const GetHTMLOptions& options);
String getHTML(const dom::ShadowRoot& root, const GetHTMLOptions& options);
// ShadowRoot.innerHTML and setHTMLUnsafe.
String shadowRootInnerHTML(const dom::ShadowRoot& root);
String shadowRootInnerHTML(const dom::ShadowRoot& root, ExceptionState& es);
void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState& es);
void setHTMLUnsafe(dom::ShadowRoot& root, const String& markup);
// Range.createContextualFragment.
RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState& es);
// Document.parseHTMLUnsafe(html): a new HTML document, scripting disabled, declarative shadow
// roots allowed. `document` supplies the creator's URL.
RefPtr<dom::Document> parseHTMLUnsafe(dom::ExecutionContext& context, const String& markup);

}  // namespace web::html
