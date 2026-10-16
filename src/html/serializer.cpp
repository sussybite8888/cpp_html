// HTML serialization and markup APIs (HTML §13.3).
// Owner: html-serializer (split verbatim from src/html/parser/parser_stub.cpp by w0-existing).
#include <algorithm>
#include "base/log.h"
#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "dom/range.h"
#include "html/serializer.h"

namespace web::html {

// --- Serializer (skeleton) --------------------------------------------------------------------

namespace {
// Void elements (HTML §13.1.2), duplicated from the tree builder's list when
// the stub file was split.
bool isVoidElement(const AtomicString& n) {
  static const AtomicString* const kVoid[] = {&html_names::kArea, &html_names::kBase, &html_names::kBr, &html_names::kCol, &html_names::kEmbed,
                                              &html_names::kHr, &html_names::kImg, &html_names::kInput, &html_names::kLink, &html_names::kMeta,
                                              &html_names::kSource, &html_names::kTrack, &html_names::kWbr, &html_names::kParam};
  for (auto* v : kVoid)
    if (n == *v) return true;
  return false;
}
}  // namespace

String escapeString(StringView text, bool attributeMode) {
  StringBuilder sb;
  for (char16_t c : text) {
    switch (c) {
      case '&': sb.append("&amp;"); break;
      case 0xA0: sb.append("&nbsp;"); break;
      case '"':
        if (attributeMode) sb.append("&quot;");
        else sb.append(c);
        break;
      case '<':
        if (!attributeMode) sb.append("&lt;");
        else sb.append(c);
        break;
      case '>':
        if (!attributeMode) sb.append("&gt;");
        else sb.append(c);
        break;
      default: sb.append(c);
    }
  }
  return sb.releaseString();
}

namespace {
void serializeInto(const dom::Node& node, StringBuilder& out, const SerializeOptions& options, bool includeSelf);

void serializeChildren(const dom::Node& node, StringBuilder& out, const SerializeOptions& options) {
  for (const dom::Node* c = node.firstChild(); c; c = c->nextSibling()) serializeInto(*c, out, options, true);
}

void serializeInto(const dom::Node& node, StringBuilder& out, const SerializeOptions& options, bool includeSelf) {
  switch (node.nodeType()) {
    case dom::NodeType::Element: {
      const auto* e = static_cast<const dom::Element*>(&node);
      String tag = e->isHTMLElement() || e->isSVGElement() || e->isMathMLElement() ? e->localName().string() : e->tagQName().toString();
      if (includeSelf) {
        out.append(u'<');
        out.append(tag);
        for (const dom::Attribute& a : e->attributes()) {
          out.append(u' ');
          const auto& ns = a.name.namespaceURI();
          if (ns.isNull()) out.append(a.name.localName().string());
          else if (ns == ns_names::kXML) out.append("xml:" + a.name.localName().string());
          else if (ns == ns_names::kXMLNS) out.append(a.name.localName() == "xmlns" ? String("xmlns") : "xmlns:" + a.name.localName().string());
          else if (ns == ns_names::kXLink) out.append("xlink:" + a.name.localName().string());
          else out.append(a.name.toString());
          out.append("=\"");
          out.append(escapeString(a.value.view(), true));
          out.append(u'"');
        }
        out.append(u'>');
        if (e->isHTMLElement() && isVoidElement(e->localName())) return;
      }
      if (const dom::ShadowRoot* sr = e->authorShadowRoot(); sr && (options.serializableShadowRoots && sr->serializable())) {
        out.append("<template shadowrootmode=\"");
        out.append(sr->isOpen() ? "open" : "closed");
        out.append("\">");
        serializeChildren(*sr, out, options);
        out.append("</template>");
      }
      serializeChildren(node, out, options);
      if (includeSelf) {
        out.append("</");
        out.append(tag);
        out.append(u'>');
      }
      break;
    }
    case dom::NodeType::Text: {
      const auto* t = static_cast<const dom::Text*>(&node);
      const dom::Element* parent = node.parentElement();
      bool raw = parent && parent->isHTMLElement() &&
                 (parent->localName() == html_names::kStyle || parent->localName() == html_names::kScript || parent->localName() == html_names::kXmp ||
                  parent->localName() == html_names::kIframe || parent->localName() == html_names::kNoembed || parent->localName() == html_names::kNoframes ||
                  parent->localName() == html_names::kPlaintext);
      out.append(raw ? t->data() : escapeString(t->data().view(), false));
      break;
    }
    case dom::NodeType::Comment: out.append("<!--" + static_cast<const dom::CharacterData*>(&node)->data() + "-->"); break;
    case dom::NodeType::ProcessingInstruction: {
      const auto* pi = static_cast<const dom::ProcessingInstruction*>(&node);
      out.append("<?" + pi->target() + " " + pi->data() + ">");
      break;
    }
    case dom::NodeType::DocumentType: out.append("<!DOCTYPE " + static_cast<const dom::DocumentType*>(&node)->name() + ">"); break;
    case dom::NodeType::Document:
    case dom::NodeType::DocumentFragment: serializeChildren(node, out, options); break;
    default: break;
  }
}
}  // namespace

String serializeFragment(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  serializeChildren(node, out, options);
  return out.releaseString();
}

String serializeNode(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  serializeInto(node, out, options, true);
  return out.releaseString();
}

String serializeXML(const dom::Node& node, bool, ExceptionState&) { return serializeNode(node); }

String innerHTML(const dom::Element& element) { return serializeFragment(element); }

void setInnerHTML(dom::Element& element, const String& markup, ExceptionState&) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(element, markup.view());
  dom::Node& target = element.isHTMLElement() && element.localName() == html_names::kTemplate ? element : element;
  target.replaceAllChildren(frag);
}

String outerHTML(const dom::Element& element) { return serializeNode(element); }

void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es) {
  dom::ContainerNode* parent = element.parentNode();
  if (!parent) return;
  if (parent->isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "This element's parent is of type '#document', which is not an element node.");
    return;
  }
  dom::Element* context = parent->isElementNode() ? static_cast<dom::Element*>(parent) : nullptr;
  RefPtr<dom::Element> body;
  if (!context) {
    body = element.document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    context = body.get();
  }
  RefPtr<dom::DocumentFragment> frag = parseFragment(*context, markup.view());
  parent->replaceChild(frag, element, es);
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
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + where + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.");
    return;
  }
  dom::Element* ctx = context->isElementNode() ? static_cast<dom::Element*>(context) : nullptr;
  RefPtr<dom::Element> body;
  if (!ctx) {
    body = element.document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    ctx = body.get();
  }
  RefPtr<dom::DocumentFragment> frag = parseFragment(*ctx, markup.view());
  if (w == "beforebegin") element.parentNode()->insertBefore(frag, &element, es);
  else if (w == "afterbegin") element.insertBefore(frag, element.firstChild(), es);
  else if (w == "beforeend") element.appendChild(frag, es);
  else element.parentNode()->insertBefore(frag, element.nextSibling(), es);
}

void setHTMLUnsafe(dom::Element& element, const String& markup) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(element, markup.view(), true);
  element.replaceAllChildren(frag);
}

String getHTML(const dom::Element& element, const SerializeOptions& options) { return serializeFragment(element, options); }
String shadowRootInnerHTML(const dom::ShadowRoot& root) { return serializeFragment(root); }
void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState&) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(root.host(), markup.view());
  root.replaceAllChildren(frag);
}

RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState&) {
  dom::Node* node = range.startContainer();
  dom::Element* element = node->isElementNode() ? static_cast<dom::Element*>(node) : node->parentElement();
  RefPtr<dom::Element> body;
  if (!element || (element->isHTMLElement() && element->localName() == html_names::kHtml)) {
    body = node->document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    element = body.get();
  }
  return parseFragment(*element, markup.view());
}

}  // namespace web::html
