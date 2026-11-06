// XML serialization (DOM Parsing and Serialization §3, "XML serialization of a node") with namespace
// prefix generation and the require well-formed flag, and the XMLSerializer interface.
// Owner: html-serializer.
#include "html/markup/xml_serializer.h"
#include "html/xml/xml_parser.h"

#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/shadow_root.h"
#include "dom/element.h"
#include "html/parser/template_content.h"
#include "html/serializer.h"

namespace web::html {

namespace {

constexpr int kMaxDepth = 2000;  // deeper trees throw InvalidStateError instead of exhausting the stack

// --- XML 1.0 character classes ------------------------------------------------------------------

bool isXMLChar(uint32_t c) {
  return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF);
}

bool isNameStartChar(uint32_t c) {
  return c == ':' || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) ||
         (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D) || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) ||
         (c >= 0x2070 && c <= 0x218F) || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF) ||
         (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}

bool isNameChar(uint32_t c) {
  return isNameStartChar(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7 || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}

bool isPubidChar(uint32_t c) {
  if (c == 0x20 || c == 0xD || c == 0xA) return true;
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
  return c < 0x80 && std::u16string_view(u"-'()+,./:=?;!*#@$_%").find(static_cast<char16_t>(c)) != std::u16string_view::npos;
}

// Decodes the next code point; a lone surrogate yields 0xFFFFFFFF (not an XML character).
uint32_t nextCodePoint(StringView s, size_t& i) {
  char16_t c = s[i++];
  if (c >= 0xD800 && c <= 0xDBFF && i < s.size() && s[i] >= 0xDC00 && s[i] <= 0xDFFF) return 0x10000 + ((c - 0xD800u) << 10) + (s[i++] - 0xDC00u);
  if (c >= 0xD800 && c <= 0xDFFF) return 0xFFFFFFFFu;
  return c;
}

bool allXMLChars(StringView s) {
  for (size_t i = 0; i < s.size();)
    if (!isXMLChar(nextCodePoint(s, i))) return false;
  return true;
}

bool matchesName(StringView s) {
  if (s.empty()) return false;
  for (size_t i = 0; i < s.size();) {
    uint32_t c = nextCodePoint(s, i);
    if (i == 1 || (i == 2 && c > 0xFFFF)) {
      if (!isNameStartChar(c)) return false;
    } else if (!isNameChar(c)) {
      return false;
    }
  }
  return true;
}

bool allPubidChars(StringView s) {
  for (char16_t c : s)
    if (!isPubidChar(c)) return false;
  return true;
}

// --- namespace prefix map ---------------------------------------------------------------------

const AtomicString& norm(const AtomicString& ns) { return ns.isEmpty() ? AtomicString::null() : ns; }

// Work counters of one serialization (a hostile tree can declare very many prefixes): scanning steps
// and entries copied by copy-on-write. serialize() fails with InvalidStateError past the budget.
thread_local size_t gWork = 0, gCloned = 0;
constexpr size_t kMaxWork = 150'000'000, kMaxCloned = 600'000;

// "Namespace prefix map": namespace -> prefixes in order of addition (a null prefix is the default namespace).
// Copies share their storage and clone it on the first change, so elements that declare nothing cost nothing.
struct PrefixMap {
  using Entries = std::vector<std::pair<AtomicString, std::vector<AtomicString>>>;
  std::shared_ptr<Entries> data = std::make_shared<Entries>();

  const Entries& entries() const { return *data; }
  const std::vector<AtomicString>* find(const AtomicString& ns) const {
    gWork += data->size();
    for (const auto& e : *data)
      if (e.first == ns) return &e.second;
    return nullptr;
  }
  // "Add": a prefix is bound to one namespace at a time, so a later binding shadows an earlier one.
  void add(const AtomicString& ns, const AtomicString& prefix) {
    if (data.use_count() > 1) {
      data = std::make_shared<Entries>(*data);
      gCloned += data->size();
    }
    gWork += data->size() * 2;
    for (auto& e : *data) {
      if (e.first == ns) continue;
      for (size_t i = 0; i < e.second.size(); ++i)
        if (e.second[i] == prefix) {
          e.second.erase(e.second.begin() + static_cast<long>(i));
          break;
        }
    }
    for (auto& e : *data)
      if (e.first == ns) {
        for (const auto& p : e.second)
          if (p == prefix) return;
        e.second.push_back(prefix);
        return;
      }
    data->push_back({ns, {prefix}});
  }
  bool prefixBound(const AtomicString& prefix) const {
    gWork += data->size();
    for (const auto& e : *data)
      for (const auto& p : e.second)
        if (p == prefix) return true;
    return false;
  }
  bool contains(const AtomicString& ns, const AtomicString& prefix) const {
    if (const auto* l = find(ns))
      for (const auto& p : *l)
        if (p == prefix) return true;
    return false;
  }
};

// "Retrieving a preferred prefix string": the preferred prefix when it is bound to ns, else the most
// recently added prefix of ns; null when there is none (a null result also stands for the default namespace).
AtomicString preferredPrefix(const PrefixMap& map, const AtomicString& ns, const AtomicString& preferred) {
  const auto* list = map.find(ns);
  if (!list || list->empty()) return AtomicString::null();
  if (!preferred.isNull() && map.contains(ns, preferred)) return preferred;
  for (size_t i = list->size(); i-- > 0;)
    if (!(*list)[i].isNull()) return (*list)[i];
  return AtomicString::null();
}

// "Generating a prefix": ns1, ns2, ... added to the map.
AtomicString generatePrefix(PrefixMap& map, const AtomicString& ns, unsigned& prefixIndex) {
  AtomicString generated;
  do {
    generated = AtomicString(String(u"ns") + String::number(prefixIndex++));
  } while (map.prefixBound(generated));
  map.add(ns, generated);
  return generated;
}

void appendAttributeValue(StringBuilder& sb, StringView v) {
  for (char16_t c : v) {
    switch (c) {
      case '&': sb.append(StringView(u"&amp;")); break;
      case '<': sb.append(StringView(u"&lt;")); break;
      case '>': sb.append(StringView(u"&gt;")); break;
      case '"': sb.append(StringView(u"&quot;")); break;
      case '\t': sb.append(StringView(u"&#9;")); break;
      case '\n': sb.append(StringView(u"&#10;")); break;
      case '\r': sb.append(StringView(u"&#13;")); break;
      default: sb.append(c);
    }
  }
}

bool isHTMLVoidName(const AtomicString& n) {
  static constexpr std::u16string_view kVoid[] = {u"area", u"base", u"basefont", u"bgsound", u"br",   u"col",    u"embed", u"frame", u"hr",   u"img",
                                                  u"input", u"keygen", u"link",   u"menuitem", u"meta", u"param", u"source", u"track", u"wbr"};
  for (auto v : kVoid)
    if (n.view() == v) return true;
  return false;
}

class XMLSerializerImpl {
 public:
  XMLSerializerImpl(bool requireWellFormed, ExceptionState& es) : requireWF_(requireWellFormed), es_(es) { map_.add(ns_names::kXML, AtomicString("xml")); }

  bool failed() const { return failed_; }
  String result() { return out_.releaseString(); }

  void serializeTop(const dom::Node& node) { serialize(node, AtomicString::null(), map_, 0); }

  // innerHTML in an XML document: the children of `node`, each serialized as a top-level node (Chrome
  // declares the namespaces again; it does not take the ancestors' declarations into account).
  void serializeChildrenOf(const dom::Node& node) { children(node, AtomicString::null(), map_, 0); }

 private:
  void fail(const char* message) {
    if (failed_) return;
    failed_ = true;
    es_.throwDOMException(DOMExceptionCode::InvalidStateError, message);
  }

  // "Recording the namespace information": fills `map` and `localPrefixes` from xmlns attributes and
  // returns the local default namespace (null when the element declares none or declares "").
  static AtomicString recordNamespaceInformation(const dom::Element& e, PrefixMap& map, std::vector<std::pair<AtomicString, AtomicString>>& localPrefixes,
                                                 bool& hasDefault) {
    AtomicString def;
    for (const dom::Attribute& a : e.attributes()) {
      if (!(a.name.namespaceURI() == ns_names::kXMLNS)) continue;
      if (!a.name.hasPrefix() && a.name.localName().view() == u"xmlns") {
        hasDefault = true;
        def = norm(a.value);
      } else if (a.name.prefix().view() == u"xmlns") {
        const AtomicString& nsDef = a.value;
        const AtomicString& prefixDef = a.name.localName();
        if (nsDef.isEmpty()) continue;
        map.add(nsDef, prefixDef);
        localPrefixes.push_back({prefixDef, nsDef});
      }
    }
    return def;
  }

  void children(const dom::Node& node, const AtomicString& inherited, PrefixMap& map, int depth) {
    const dom::Node* first = node.firstChild();
    if (node.isElementNode()) {
      const auto& e = static_cast<const dom::Element&>(node);
      if (e.isHTMLElement() && e.localName().view() == u"template")
        if (const dom::DocumentFragment* content = templateContentOf(e)) first = content->firstChild();
    }
    for (const dom::Node* c = first; c && !failed_; c = c->nextSibling()) serialize(*c, inherited, map, depth);
  }

  void serialize(const dom::Node& node, const AtomicString& inherited, PrefixMap& map, int depth) {
    if (depth > kMaxDepth) return fail("The node is nested too deeply to serialize.");
    if (gWork > kMaxWork || gCloned > kMaxCloned) return fail("The node declares too many namespaces to serialize.");
    switch (node.nodeType()) {
      case dom::NodeType::Element: element(static_cast<const dom::Element&>(node), inherited, map, depth); break;
      case dom::NodeType::Document: {
        const auto& d = static_cast<const dom::Document&>(node);
        if (requireWF_ && !d.documentElement()) return fail("The document has no document element.");
        children(node, inherited, map, depth + 1);
        break;
      }
      case dom::NodeType::DocumentFragment: children(node, inherited, map, depth + 1); break;
      case dom::NodeType::DocumentType: doctype(static_cast<const dom::DocumentType&>(node)); break;
      case dom::NodeType::Text: {
        const String& data = static_cast<const dom::CharacterData&>(node).data();
        if (requireWF_ && !allXMLChars(data.view())) return fail("The text node contains characters that are not valid in XML.");
        for (char16_t c : data.view()) {
          if (c == '&') out_.append(StringView(u"&amp;"));
          else if (c == '<') out_.append(StringView(u"&lt;"));
          else if (c == '>') out_.append(StringView(u"&gt;"));
          else out_.append(c);
        }
        break;
      }
      case dom::NodeType::CDATASection: {
        const String& data = static_cast<const dom::CharacterData&>(node).data();
        if (requireWF_ && (!allXMLChars(data.view()) || data.contains(StringView(u"]]>")))) return fail("The CDATA section is not well-formed.");
        out_.append(StringView(u"<![CDATA["));
        out_.append(data);
        out_.append(StringView(u"]]>"));
        break;
      }
      case dom::NodeType::Comment: {
        const String& data = static_cast<const dom::CharacterData&>(node).data();
        if (requireWF_ && (!allXMLChars(data.view()) || data.contains(StringView(u"--")) || data.endsWith(StringView(u"-"))))
          return fail("The comment is not well-formed.");
        out_.append(StringView(u"<!--"));
        out_.append(data);
        out_.append(StringView(u"-->"));
        break;
      }
      case dom::NodeType::ProcessingInstruction: {
        const auto& pi = static_cast<const dom::ProcessingInstruction&>(node);
        if (requireWF_) {
          bool xmlTarget = pi.target().length() == 3 && pi.target().equalsIgnoringASCIICase(StringView(u"xml"));
          if (pi.target().contains(u':') || xmlTarget || !matchesName(pi.target().view()) || !allXMLChars(pi.data().view()) ||
              pi.data().contains(StringView(u"?>")))
            return fail("The processing instruction is not well-formed.");
        }
        out_.append(StringView(u"<?"));
        out_.append(pi.target());
        out_.append(u' ');
        out_.append(pi.data());
        out_.append(StringView(u"?>"));
        break;
      }
      default: break;
    }
  }

  void doctype(const dom::DocumentType& dt) {
    if (requireWF_) {
      if (!allPubidChars(dt.publicId().view())) return fail("The document type's public identifier is not well-formed.");
      if (!allXMLChars(dt.systemId().view()) || (dt.systemId().contains(u'"') && dt.systemId().contains(u'\'')))
        return fail("The document type's system identifier is not well-formed.");
    }
    out_.append(StringView(u"<!DOCTYPE "));
    out_.append(dt.name());
    if (!dt.publicId().isEmpty()) {
      out_.append(StringView(u" PUBLIC \""));
      out_.append(dt.publicId());
      out_.append(u'"');
    }
    if (!dt.systemId().isEmpty()) {
      if (dt.publicId().isEmpty()) out_.append(StringView(u" SYSTEM"));
      out_.append(StringView(u" \""));  // Chrome always uses double quotes, even around a quote
      out_.append(dt.systemId());
      out_.append(u'"');
    }
    out_.append(u'>');
  }

  void element(const dom::Element& e, const AtomicString& inheritedIn, PrefixMap& parentMap, int depth) {
    if (requireWF_ && (e.localName().view().find(u':') != StringView::npos || !matchesName(e.localName().view())))
      return fail("The element's local name is not a valid XML name.");
    PrefixMap map = parentMap;  // copy: declarations are scoped to this element and its descendants
    std::vector<std::pair<AtomicString, AtomicString>> localPrefixes;
    bool hasDefault = false;
    AtomicString localDefault = recordNamespaceInformation(e, map, localPrefixes, hasDefault);
    AtomicString inherited = inheritedIn;
    const AtomicString& ns = norm(e.namespaceURI());
    bool ignoreDefaultDecl = false;
    String qualified;
    StringBuilder tag;
    if (norm(inherited) == ns) {
      if (!localDefault.isNull()) ignoreDefaultDecl = true;
      if (ns == ns_names::kXML) qualified = String(u"xml:") + e.localName().string();
      else qualified = e.localName().string();
      tag.append(qualified);
    } else {
      const AtomicString& prefix = e.prefix();
      AtomicString candidate = ns.isNull() ? AtomicString::null() : preferredPrefix(map, ns, prefix);
      if (!candidate.isNull()) {
        qualified = candidate.string() + StringView(u":") + e.localName().string();
        if (!localDefault.isNull()) inherited = localDefault;
        tag.append(qualified);
      } else if (!prefix.isNull() && !ns.isNull()) {
        AtomicString p = prefix;
        for (const auto& lp : localPrefixes)
          if (lp.first == p) {
            p = generatePrefix(map, ns, prefixIndex_);
            break;
          }
        map.add(ns, p);
        qualified = p.string() + StringView(u":") + e.localName().string();
        tag.append(qualified);
        tag.append(StringView(u" xmlns:"));
        tag.append(p.view());
        tag.append(StringView(u"=\""));
        appendAttributeValue(tag, ns.view());
        tag.append(u'"');
        if (!localDefault.isNull()) inherited = localDefault;
      } else if (localDefault.isNull() || !(localDefault == ns)) {
        ignoreDefaultDecl = true;
        qualified = e.localName().string();
        inherited = ns;
        tag.append(qualified);
        tag.append(StringView(u" xmlns=\""));
        appendAttributeValue(tag, ns.view());
        tag.append(u'"');
      } else {
        qualified = e.localName().string();
        inherited = ns;
        tag.append(qualified);
      }
    }
    out_.append(u'<');
    out_.append(tag.view());
    attributes(e, map, ignoreDefaultDecl);
    if (failed_) return;
    bool skipEnd = false;
    if (!e.firstChild()) {
      if (ns == ns_names::kHTML && isHTMLVoidName(e.localName())) {
        out_.append(StringView(u" /"));
        skipEnd = true;
      } else if (!(ns == ns_names::kHTML)) {
        out_.append(u'/');
        skipEnd = true;
      }
    }
    out_.append(u'>');
    if (skipEnd) return;
    children(e, inherited, map, depth + 1);
    if (failed_) return;
    out_.append(StringView(u"</"));
    out_.append(qualified);
    out_.append(u'>');
  }

  void attributes(const dom::Element& e, PrefixMap& map, bool ignoreDefaultDecl) {
    for (const dom::Attribute& a : e.attributes()) {
      if (gWork > kMaxWork || gCloned > kMaxCloned) return fail("The node declares too many namespaces to serialize.");
      AtomicString candidate;
      const AtomicString& ans = norm(a.name.namespaceURI());
      StringBuilder generatedDecl;
      if (!ans.isNull()) {
        if (ans == ns_names::kXMLNS) {
          bool ignore = false;
          // Chrome keeps every prefixed declaration, even one an ancestor already made, and the one
          // for the xml prefix; only the default declaration an element's own namespace replaces is dropped.
          if (!a.name.hasPrefix() && ignoreDefaultDecl) ignore = true;
          if (ignore) continue;
          if (requireWF_ && a.value == ns_names::kXMLNS) return fail("The xmlns attribute's value is the XMLNS namespace.");
          if (requireWF_ && a.value.isEmpty() && a.name.hasPrefix()) return fail("The xmlns attribute's value is empty.");
          if (a.name.hasPrefix()) {
            // Chrome looks the prefix up like for any attribute: only a declaration that binds a prefix
            // to the XMLNS namespace itself (xmlns:p="http://www.w3.org/2000/xmlns/") changes it.
            candidate = preferredPrefix(map, ans, a.name.prefix());
            if (candidate.isNull()) candidate = AtomicString("xmlns");
          }
        } else {
          candidate = preferredPrefix(map, ans, a.name.prefix());
          if (candidate.isNull()) {
            if (ans == ns_names::kXML) {
              candidate = AtomicString("xml");
            } else {
              // Chrome reuses the attribute's own prefix when nothing else is bound to it.
              const AtomicString& own = a.name.prefix();
              if (!own.isNull() && own.view() != u"xmlns" && own.view() != u"xml" && !map.prefixBound(own)) {
                candidate = own;
                map.add(ans, candidate);
              } else {
                candidate = generatePrefix(map, ans, prefixIndex_);
              }
              out_.append(StringView(u" xmlns:"));
              out_.append(candidate.view());
              out_.append(StringView(u"=\""));
              StringBuilder v;
              appendAttributeValue(v, ans.view());
              out_.append(v.view());
              out_.append(u'"');
            }
          }
        }
      }
      if (requireWF_ && (a.name.localName().view().find(u':') != StringView::npos || !matchesName(a.name.localName().view()) ||
                         (a.name.localName().view() == u"xmlns" && ans.isNull())))
        return fail("The attribute's local name is not a valid XML name.");
      if (requireWF_ && !allXMLChars(a.value.view())) return fail("The attribute value contains characters that are not valid in XML.");
      out_.append(u' ');
      if (!candidate.isNull()) {
        out_.append(candidate.view());
        out_.append(u':');
      }
      out_.append(a.name.localName().view());
      out_.append(StringView(u"=\""));
      StringBuilder v;
      appendAttributeValue(v, a.value.view());
      out_.append(v.view());
      out_.append(u'"');
    }
  }

  StringBuilder out_;
  PrefixMap map_;
  unsigned prefixIndex_ = 1;
  bool requireWF_;
  bool failed_ = false;
  ExceptionState& es_;
};

}  // namespace

String serializeXML(const dom::Node& node, bool requireWellFormed, ExceptionState& es) {
  gWork = gCloned = 0;
  XMLSerializerImpl s(requireWellFormed, es);
  s.serializeTop(node);
  if (s.failed()) return String();
  // Blink MarkupAccumulator::AppendXMLDeclaration: a Document that was parsed with an XML declaration serializes it first
  // (version and, when present, encoding and standalone="yes").
  if (node.nodeType() == dom::NodeType::Document) {
    const XMLDeclaration& d = xmlDeclaration(static_cast<const dom::Document&>(node));
    if (d.present) {
      StringBuilder b;
      b.append(String("<?xml version=\"") + d.version + "\"");
      if (!d.encoding.isNull() && !d.encoding.isEmpty()) b.append(String(" encoding=\"") + d.encoding + "\"");
      if (d.standalone) b.append(String(" standalone=\"yes\""));
      b.append(String("?>"));
      b.append(s.result());
      return b.releaseString();
    }
  }
  return s.result();
}

String serializeXMLChildren(const dom::Node& node, bool requireWellFormed, ExceptionState& es) {
  gWork = gCloned = 0;
  XMLSerializerImpl s(requireWellFormed, es);
  s.serializeChildrenOf(node);
  return s.failed() ? String() : s.result();
}

RefPtr<XMLSerializer> XMLSerializer::create(dom::ExecutionContext&, ExceptionState&) { return adoptRef(new XMLSerializer()); }

String XMLSerializer::serializeToString(dom::Node& root, ExceptionState& es) { return serializeXML(root, false, es); }

}  // namespace web::html
