// html5lib-format tree dump for tests (tests/data/html5lib-tests/tree-construction/README.md).
#include <algorithm>
#include <utility>
#include <vector>

#include "dom/character_data.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "html/parser/template_content.h"
#include "html/parser/tree_builder.h"

namespace web::html {

namespace {

void line(StringBuilder& out, int depth, StringView text) {
  out.append("| ");
  for (int i = 0; i < depth; ++i) out.append("  ");
  out.append(text);
  out.append(u'\n');
}

// The "attribute name string": a namespace designator and the local name.
String attributeNameString(const dom::QualifiedName& name) {
  const AtomicString& ns = name.namespaceURI();
  if (ns == ns_names::kXLink) return "xlink " + name.localName().string();
  if (ns == ns_names::kXML) return "xml " + name.localName().string();
  if (ns == ns_names::kXMLNS) return "xmlns " + name.localName().string();
  return name.localName().string();
}

// Iterative pre-order walk (script-built trees and nested template contents
// may be deeper than any native stack).
struct Work {
  enum class Kind : uint8_t { Node, Children, Line } kind;
  const dom::Node* node;
  int depth;
  const char16_t* text;
};

void pushChildren(std::vector<Work>& work, const dom::Node& parent, int depth) {
  size_t first = work.size();
  for (const dom::Node* c = parent.firstChild(); c; c = c->nextSibling()) work.push_back({Work::Kind::Node, c, depth, nullptr});
  std::reverse(work.begin() + static_cast<long>(first), work.end());
}

void dumpNode(StringBuilder& out, std::vector<Work>& work, const dom::Node& node, int depth) {
  switch (node.nodeType()) {
    case dom::NodeType::Element: {
      const auto& e = static_cast<const dom::Element&>(node);
      StringBuilder tag;
      tag.append(u'<');
      if (e.namespaceURI() == ns_names::kSVG)
        tag.append("svg ");
      else if (e.namespaceURI() == ns_names::kMathML)
        tag.append("math ");
      tag.append(e.localName().string());
      tag.append(u'>');
      line(out, depth, tag.view());
      std::vector<std::pair<String, String>> attrs;
      for (const dom::Attribute& a : e.attributes()) attrs.emplace_back(attributeNameString(a.name), a.value.string());
      std::sort(attrs.begin(), attrs.end(), [](const auto& a, const auto& b) { return a.first.view() < b.first.view(); });
      for (const auto& [name, value] : attrs) {
        StringBuilder s;
        s.append(name);
        s.append("=\"");
        s.append(value);
        s.append(u'"');
        line(out, depth + 1, s.view());
      }
      // Output order: template contents, shadow root, light children
      // (pushed in reverse).
      work.push_back({Work::Kind::Children, &e, depth + 1, nullptr});
      if (const dom::ShadowRoot* sr = e.authorShadowRoot()) {
        work.push_back({Work::Kind::Children, sr, depth + 2, nullptr});
        work.push_back({Work::Kind::Line, nullptr, depth + 1, sr->isOpen() ? u"shadow-root (open)" : u"shadow-root (closed)"});
      }
      if (const dom::DocumentFragment* content = templateContentOf(e)) {
        work.push_back({Work::Kind::Children, content, depth + 2, nullptr});
        work.push_back({Work::Kind::Line, nullptr, depth + 1, u"content"});
      }
      return;
    }
    case dom::NodeType::Text:
    case dom::NodeType::CDATASection: {
      StringBuilder s;
      s.append(u'"');
      s.append(static_cast<const dom::CharacterData&>(node).data());
      s.append(u'"');
      line(out, depth, s.view());
      return;
    }
    case dom::NodeType::Comment: {
      StringBuilder s;
      s.append("<!-- ");
      s.append(static_cast<const dom::CharacterData&>(node).data());
      s.append(" -->");
      line(out, depth, s.view());
      return;
    }
    case dom::NodeType::ProcessingInstruction: {
      const auto& pi = static_cast<const dom::ProcessingInstruction&>(node);
      StringBuilder s;
      s.append("<?");
      s.append(pi.target());
      s.append(u' ');
      s.append(pi.data());
      s.append(u'>');
      line(out, depth, s.view());
      return;
    }
    case dom::NodeType::DocumentType: {
      const auto& dt = static_cast<const dom::DocumentType&>(node);
      StringBuilder s;
      s.append("<!DOCTYPE ");
      s.append(dt.name());
      if (!dt.publicId().isEmpty() || !dt.systemId().isEmpty()) {
        s.append(" \"");
        s.append(dt.publicId());
        s.append("\" \"");
        s.append(dt.systemId());
        s.append(u'"');
      }
      s.append(u'>');
      line(out, depth, s.view());
      return;
    }
    default:
      return;
  }
}

void dumpChildren(StringBuilder& out, const dom::Node& root, int baseDepth) {
  std::vector<Work> work;
  pushChildren(work, root, baseDepth);
  while (!work.empty()) {
    Work w = work.back();
    work.pop_back();
    if (w.kind == Work::Kind::Line)
      line(out, w.depth, StringView(w.text));
    else if (w.kind == Work::Kind::Children)
      pushChildren(work, *w.node, w.depth);
    else
      dumpNode(out, work, *w.node, w.depth);
  }
}

}  // namespace

String dumpTreeForTests(const dom::Node& root, int indent) {
  StringBuilder out;
  dumpChildren(out, root, indent);
  return out.releaseString();
}

}  // namespace web::html
