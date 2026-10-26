// XML fragment parsing algorithm (DOM Parsing and Serialization §2.4) for
// innerHTML, insertAdjacentHTML and friends in XML documents. Owner: xml-parser.
#include <vector>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "html/xml/xml_impl.h"

namespace web::html {

using namespace xml;

namespace {

void appendEscaped(U16& out, StringView value) {
  for (char16_t c : value) {
    if (c == '&') out += u"&amp;";
    else if (c == '<') out += u"&lt;";
    else if (c == '\'') out += u"&apos;";
    else out.push_back(c);
  }
}

}  // namespace

RefPtr<dom::DocumentFragment> parseXMLFragment(dom::Element& context, StringView markup, ExceptionState& es) {
  dom::Document& document = context.document();
  RefPtr<dom::DocumentFragment> fragment = document.createDocumentFragment();

  // 1. The context element's in-scope namespaces become declarations on a
  // wrapper element, so prefixes in `markup` resolve as they do in the document.
  std::vector<std::pair<AtomicString, AtomicString>> declarations;  // (prefix, uri)
  AtomicString defaultNs;
  bool haveDefault = false;
  for (const dom::Node* n = &context; n; n = n->parentNode()) {
    if (!n->isElementNode()) continue;
    for (const dom::Attribute& a : static_cast<const dom::Element*>(n)->attributes()) {
      if (a.name.namespaceURI() != ns_names::kXMLNS) continue;
      if (a.name.hasPrefix()) {
        bool known = false;
        for (const auto& d : declarations) known |= d.first == a.name.localName();
        if (!known) declarations.emplace_back(a.name.localName(), a.value);
      } else if (!haveDefault) {
        haveDefault = true;
        defaultNs = a.value;
      }
    }
  }
  if (!haveDefault && !context.namespaceURI().isNull() && context.prefix().isNull()) {
    haveDefault = true;
    defaultNs = context.namespaceURI();
  }

  U16 source = u"<xmlfragment";
  if (haveDefault) {
    source += u" xmlns='";
    appendEscaped(source, defaultNs.view());
    source += u"'";
  }
  for (const auto& d : declarations) {
    if (d.first.view() == u"xml" || d.first.view() == u"xmlns" || d.second.isEmpty()) continue;
    source += u" xmlns:";
    source += U16(d.first.view());
    source += u"='";
    appendEscaped(source, d.second.view());
    source += u"'";
  }
  source += u">";
  source.append(markup.data(), markup.size());
  source += u"</xmlfragment>";

  // 2. Parse into the fragment (scripts never run), then lift the wrapper's children.
  XMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  XMLDocumentParser::Impl parser(document, options);
  parser.container = fragment.get();
  parser.fragmentMode = true;
  parser.appendText(StringView(source.data(), source.size()));
  parser.finish();
  if (parser.failed || !fragment->firstChild() || !fragment->firstChild()->isElementNode()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The provided markup is invalid XML, and therefore cannot be inserted into an XML document.");
    return nullptr;
  }
  RefPtr<dom::Node> wrapper = fragment->firstChild();
  while (dom::Node* child = wrapper->firstChild()) {
    RefPtr<dom::Node> keep(child);
    wrapper->removeChildInternal(*child, true);
    fragment->appendChildInternal(keep, true);
  }
  fragment->removeChildInternal(*wrapper, true);
  return fragment;
}

}  // namespace web::html
