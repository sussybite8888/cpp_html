// The markup APIs (DOM Parsing and Serialization §2, HTML "dynamic markup insertion"):
// innerHTML, outerHTML, insertAdjacentHTML, setHTMLUnsafe, ShadowRoot.innerHTML,
// Range.createContextualFragment and Document.parseHTMLUnsafe.
// Fragment parsing: the HTML fragment parser for HTML documents, the XML fragment parser for XML documents.
// Owner: html-serializer.
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/execution_context.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "html/elements/scripting/html_script_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/template_content.h"
#include "html/serializer.h"
#include "html/xml/xml_parser.h"

namespace web::html {

namespace {

bool isTemplate(const dom::Element& e) { return e.isHTMLElement() && e.localName().view() == u"template"; }

// "Fragment parsing algorithm steps" of DOM Parsing §2.4 for the context element's document.
RefPtr<dom::DocumentFragment> parseMarkup(dom::Element& context, const String& markup, bool allowDeclarativeShadowRoots, ExceptionState& es) {
  if (context.document().isXMLDocument()) {
    RefPtr<dom::DocumentFragment> fragment = parseXMLFragment(context, markup.view(), es);
    if (!fragment && !es.hadException()) es.throwDOMException(DOMExceptionCode::SyntaxError, "The provided markup is invalid XML, and therefore cannot be inserted into an XML document.");
    return fragment;
  }
  return parseFragment(context, markup.view(), allowDeclarativeShadowRoots);
}

// The node whose children innerHTML/setHTMLUnsafe replace: a template's contents for a template.
dom::ContainerNode* replacementTarget(dom::Element& element) {
  if (isTemplate(element))
    if (dom::DocumentFragment* content = templateContentOf(element)) return content;
  return &element;
}

// "If the context is not an element, or an html element in an HTML document, a new body element".
dom::Element* contextElementOrBody(dom::ContainerNode* parent, dom::Document& document, RefPtr<dom::Element>& holder) {
  dom::Element* ctx = parent && parent->isElementNode() ? static_cast<dom::Element*>(parent) : nullptr;
  if (ctx && document.isHTMLDocument() && ctx->isHTMLElement() && ctx->localName().view() == u"html") ctx = nullptr;
  if (!ctx) {
    holder = document.createElement(dom::QualifiedName::html(AtomicString("body")), false);
    ctx = holder.get();
  }
  return ctx;
}

}  // namespace

String innerHTML(const dom::Element& element, ExceptionState& es) {
  if (element.document().isXMLDocument()) return serializeXMLChildren(element, false, es);
  return serializeFragment(element);
}

String innerHTML(const dom::Element& element) {
  IgnoredExceptionState es;
  return innerHTML(element, es);
}

void setInnerHTML(dom::Element& element, const String& markup, ExceptionState& es) {
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(element, markup, false, es);
  if (!fragment) return;
  replacementTarget(element)->replaceAllChildren(fragment);
}

String outerHTML(const dom::Element& element, ExceptionState& es) {
  if (element.document().isXMLDocument()) return serializeXML(element, false, es);
  return serializeNode(element);
}

String outerHTML(const dom::Element& element) {
  IgnoredExceptionState es;
  return outerHTML(element, es);
}

void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es) {
  dom::ContainerNode* parent = element.parentNode();
  if (!parent) return;
  if (parent->isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "This element's parent is of type '#document', which is not an element node.");
    return;
  }
  // Unlike insertAdjacentHTML, an html parent is a real context (Chrome parses head and body into it).
  RefPtr<dom::Element> holder;
  dom::Element* context = parent->isElementNode() ? static_cast<dom::Element*>(parent) : nullptr;
  if (!context) {
    holder = element.document().createElement(dom::QualifiedName::html(AtomicString("body")), false);
    context = holder.get();
  }
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(*context, markup, false, es);
  if (!fragment) return;
  parent->replaceChild(fragment, element, es);
}

void insertAdjacentHTML(dom::Element& element, const String& where, const String& markup, ExceptionState& es) {
  String w = where.toLowerASCII();
  dom::ContainerNode* context = nullptr;
  if (w == "beforebegin" || w == "afterend") {
    context = element.parentNode();
    if (!context || context->isDocumentNode()) {
      es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "The element has no parent.");
      return;
    }
  } else if (w == "afterbegin" || w == "beforeend") {
    context = &element;
  } else {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         "The value provided ('" + where + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.");
    return;
  }
  RefPtr<dom::Element> holder;
  dom::Element* ctx = contextElementOrBody(context, element.document(), holder);
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(*ctx, markup, false, es);
  if (!fragment) return;
  if (w == "beforebegin") element.parentNode()->insertBefore(fragment, &element, es);
  else if (w == "afterbegin") element.insertBefore(fragment, element.firstChild(), es);
  else if (w == "beforeend") element.appendChild(fragment, es);
  else element.parentNode()->insertBefore(fragment, element.nextSibling(), es);
}

void setHTMLUnsafe(dom::Element& element, const String& markup) {
  // A document that is not an HTML document has no HTML fragment parser to apply here; the XML
  // fragment parser has no declarative shadow DOM, so XML documents take the same path as innerHTML.
  IgnoredExceptionState es;
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(element, markup, true, es);
  if (!fragment) return;
  replacementTarget(element)->replaceAllChildren(fragment);
}

String shadowRootInnerHTML(const dom::ShadowRoot& root, ExceptionState& es) {
  if (root.document().isXMLDocument()) return serializeXMLChildren(root.host(), false, es);
  return serializeFragment(root);
}

String shadowRootInnerHTML(const dom::ShadowRoot& root) {
  IgnoredExceptionState es;
  return shadowRootInnerHTML(root, es);
}

void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState& es) {
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(root.host(), markup, false, es);
  if (!fragment) return;
  root.replaceAllChildren(fragment);
}

void setHTMLUnsafe(dom::ShadowRoot& root, const String& markup) {
  IgnoredExceptionState es;
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(root.host(), markup, true, es);
  if (!fragment) return;
  root.replaceAllChildren(fragment);
}

RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState& es) {
  dom::Node* node = range.startContainer();
  dom::Element* element = nullptr;
  if (node->isElementNode()) element = static_cast<dom::Element*>(node);
  else if (node->nodeType() == dom::NodeType::Text || node->nodeType() == dom::NodeType::Comment || node->nodeType() == dom::NodeType::CDATASection)
    element = node->parentElement();
  RefPtr<dom::Element> holder;
  if (!element || (node->document().isHTMLDocument() && element->isHTMLElement() && element->localName().view() == u"html")) {
    holder = node->document().createElement(dom::QualifiedName::html(AtomicString("body")), false);
    element = holder.get();
  }
  RefPtr<dom::DocumentFragment> fragment = parseMarkup(*element, markup, false, es);
  // DOM Parsing §2.2 step 6: "unmark all scripts in fragment as 'already started' and as 'parser-inserted'", so the scripts
  // of the returned fragment run when it is inserted.
  if (fragment)
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*fragment); e; e = dom::ElementTraversal::next(*e, fragment.get()))
      if (auto* script = dynamic_cast<HTMLScriptElement*>(e)) {
        script->setAlreadyStarted(false);
        script->setParserInserted(false);
      }
  return fragment;
}

RefPtr<dom::Document> parseHTMLUnsafe(dom::ExecutionContext& context, const String& markup) {
  dom::Document::Init init;
  init.url = context.url();
  init.type = dom::DocumentType_::HTML;
  init.contentType = "text/html";
  init.inertScripting = true;
  RefPtr<dom::Document> document = dom::Document::create(init);
  DocumentParseOptions options;
  options.scriptingFlag = false;
  options.allowDeclarativeShadowRoots = true;
  parseDocument(*document, markup.view(), options);
  return document;
}

}  // namespace web::html
