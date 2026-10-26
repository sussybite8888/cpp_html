// HTML fragment serialization (HTML §13.3.1) and escaping.
// Owner: html-serializer. The markup setters are in markup/markup_apis.cpp, XML in markup/xml_serializer.cpp.
#include "html/serializer.h"

#include <string_view>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "html/parser/template_content.h"

namespace web::html {

namespace {

bool nameIs(const AtomicString& n, std::u16string_view s) { return n.view() == s; }

// "serializes as void" (HTML §13.3.1): the HTML element names of the void list, including the
// obsolete basefont, bgsound, frame and keygen.
bool isVoidElement(const dom::Element& e) {
  if (!e.isHTMLElement()) return false;
  static constexpr std::u16string_view kVoid[] = {u"area", u"base", u"basefont", u"bgsound", u"br",    u"col",    u"embed", u"frame", u"hr",
                                                  u"img",  u"input", u"keygen",  u"link",    u"meta",  u"param",  u"source", u"track", u"wbr"};
  for (auto v : kVoid)
    if (nameIs(e.localName(), v)) return true;
  return false;
}

// Text children of these HTML elements are written without escaping (noscript only when scripting is enabled).
bool isRawTextParent(const dom::Element& p) {
  if (!p.isHTMLElement()) return false;
  static constexpr std::u16string_view kRaw[] = {u"style", u"script", u"xmp", u"iframe", u"noembed", u"noframes", u"plaintext"};
  for (auto v : kRaw)
    if (nameIs(p.localName(), v)) return true;
  return nameIs(p.localName(), u"noscript") && p.document().scriptingEnabled();
}

void appendEscaped(StringBuilder& sb, StringView text, bool attributeMode) {
  for (char16_t c : text) {
    switch (c) {
      case '&': sb.append(StringView(u"&amp;")); break;
      case 0xA0: sb.append(StringView(u"&nbsp;")); break;
      case '"':
        if (attributeMode) sb.append(StringView(u"&quot;"));
        else sb.append(c);
        break;
      case '<': sb.append(StringView(u"&lt;")); break;
      case '>': sb.append(StringView(u"&gt;")); break;
      default: sb.append(c);
    }
  }
}

class HTMLSerializer {
 public:
  HTMLSerializer(StringBuilder& out, const SerializeOptions& options) : out_(out), options_(options) {}

  // Serializes the children of `root` (and, with includeRoot, root itself).
  void run(const dom::Node& root, bool includeRoot) {
    if (includeRoot) open(root);
    else enterChildren(root, String());
    while (!stack_.empty()) {
      Frame& f = stack_.back();
      const dom::Node* n = f.next;
      if (!n) {
        out_.append(f.endTag);
        stack_.pop_back();
        continue;
      }
      f.next = n->nextSibling();
      open(*n);
    }
  }

 private:
  struct Frame {
    const dom::Node* next;  // the next child to serialize
    String endTag;          // appended when the children are done
  };

  bool includesShadowRoot(const dom::ShadowRoot& sr) const {
    if (options_.serializableShadowRoots && sr.serializable()) return true;
    for (const dom::ShadowRoot* r : options_.shadowRoots)
      if (r == &sr) return true;
    return false;
  }

  // Pushes the frames that serialize the children of `n`: the template contents for a template,
  // and the shadow root template (HTML §13.3.1 step 2) in front of an element's children.
  void enterChildren(const dom::Node& n, String endTag) {
    const dom::Node* container = &n;
    const dom::Element* host = nullptr;
    if (n.isElementNode()) {
      const auto& e = static_cast<const dom::Element&>(n);
      const dom::DocumentFragment* content = e.isHTMLElement() && nameIs(e.localName(), u"template") ? templateContentOf(e) : nullptr;
      if (content) container = content;
      else host = &e;
    }
    stack_.push_back({container->firstChild(), std::move(endTag)});
    if (!host) return;
    const dom::ShadowRoot* sr = host->authorShadowRoot();
    if (!sr || !includesShadowRoot(*sr)) return;
    out_.append(StringView(u"<template shadowrootmode=\""));
    out_.append(sr->isOpen() ? StringView(u"open") : StringView(u"closed"));
    out_.append(u'"');
    if (sr->delegatesFocus()) out_.append(StringView(u" shadowrootdelegatesfocus=\"\""));
    if (sr->serializable()) out_.append(StringView(u" shadowrootserializable=\"\""));
    if (sr->clonable()) out_.append(StringView(u" shadowrootclonable=\"\""));
    out_.append(u'>');
    stack_.push_back({sr->firstChild(), String(u"</template>")});
  }

  void appendAttributeName(const dom::QualifiedName& q) {
    const AtomicString& ns = q.namespaceURI();
    if (ns.isNull()) {
      out_.append(q.localName().view());
    } else if (ns == ns_names::kXML) {
      out_.append(StringView(u"xml:"));
      out_.append(q.localName().view());
    } else if (ns == ns_names::kXMLNS) {
      if (!nameIs(q.localName(), u"xmlns")) out_.append(StringView(u"xmlns:"));
      out_.append(q.localName().view());
    } else if (ns == ns_names::kXLink) {
      out_.append(StringView(u"xlink:"));
      out_.append(q.localName().view());
    } else {
      out_.append(q.toString());  // qualified name
    }
  }

  void open(const dom::Node& node) {
    switch (node.nodeType()) {
      case dom::NodeType::Element: {
        const auto& e = static_cast<const dom::Element&>(node);
        // HTML, MathML and SVG elements use the local name, any other the qualified name.
        String tag = e.isHTMLElement() || e.isSVGElement() || e.isMathMLElement() ? e.localName().string() : e.tagQName().toString();
        out_.append(u'<');
        out_.append(tag);
        for (const dom::Attribute& a : e.attributes()) {
          out_.append(u' ');
          appendAttributeName(a.name);
          out_.append(StringView(u"=\""));
          appendEscaped(out_, a.value.view(), true);
          out_.append(u'"');
        }
        out_.append(u'>');
        if (isVoidElement(e)) return;
        enterChildren(e, String(u"</") + tag + String(u">"));
        break;
      }
      case dom::NodeType::Text:
      case dom::NodeType::CDATASection: {
        const dom::Element* parent = node.parentElement();
        const String& data = static_cast<const dom::CharacterData&>(node).data();
        if (parent && isRawTextParent(*parent)) out_.append(data);
        else appendEscaped(out_, data.view(), false);
        break;
      }
      case dom::NodeType::Comment:
        out_.append(StringView(u"<!--"));
        out_.append(static_cast<const dom::CharacterData&>(node).data());
        out_.append(StringView(u"-->"));
        break;
      case dom::NodeType::ProcessingInstruction: {
        const auto& pi = static_cast<const dom::ProcessingInstruction&>(node);
        out_.append(StringView(u"<?"));
        out_.append(pi.target());
        out_.append(u' ');
        out_.append(pi.data());
        out_.append(StringView(u"?>"));  // Chrome writes "?>"; the HTML parser strips the "?" it found
        break;
      }
      case dom::NodeType::DocumentType:
        out_.append(StringView(u"<!DOCTYPE "));
        out_.append(static_cast<const dom::DocumentType&>(node).name());
        out_.append(u'>');
        break;
      case dom::NodeType::Document:
      case dom::NodeType::DocumentFragment: enterChildren(node, String()); break;
      default: break;
    }
  }

  StringBuilder& out_;
  const SerializeOptions& options_;
  std::vector<Frame> stack_;
};

}  // namespace

String escapeString(StringView text, bool attributeMode) {
  StringBuilder sb;
  appendEscaped(sb, text, attributeMode);
  return sb.releaseString();
}

String serializeFragment(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  HTMLSerializer(out, options).run(node, false);
  return out.releaseString();
}

String serializeNode(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  HTMLSerializer(out, options).run(node, true);
  return out.releaseString();
}

String getHTML(const dom::Element& element, const SerializeOptions& options) { return serializeFragment(element, options); }

String getHTML(const dom::Element& element, const GetHTMLOptions& options) {
  SerializeOptions o;
  o.serializableShadowRoots = options.serializableShadowRoots;
  for (const auto& r : options.shadowRoots)
    if (r) o.shadowRoots.push_back(r.get());
  return serializeFragment(element, o);
}

String getHTML(const dom::ShadowRoot& root, const GetHTMLOptions& options) {
  SerializeOptions o;
  o.serializableShadowRoots = options.serializableShadowRoots;
  for (const auto& r : options.shadowRoots)
    if (r) o.shadowRoots.push_back(r.get());
  return serializeFragment(root, o);
}

}  // namespace web::html
