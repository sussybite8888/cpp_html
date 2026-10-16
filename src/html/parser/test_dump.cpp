// html5lib-format tree dump for tests.
// Owner: html-parser (split verbatim from src/html/parser/parser_stub.cpp by w0-existing).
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

// --- Test dump --------------------------------------------------------------------------------

String dumpTreeForTests(const dom::Node& root, int indent) {
  StringBuilder out;
  auto line = [&](int depth, const String& text) {
    out.append("| ");
    for (int i = 0; i < depth; ++i) out.append("  ");
    out.append(text);
    out.append(u'\n');
  };
  std::function<void(const dom::Node&, int)> dump = [&](const dom::Node& node, int depth) {
    for (const dom::Node* c = node.firstChild(); c; c = c->nextSibling()) {
      switch (c->nodeType()) {
        case dom::NodeType::Element: {
          const auto* e = static_cast<const dom::Element*>(c);
          String name = e->localName().string();
          if (e->namespaceURI() == ns_names::kSVG) name = "svg " + name;
          else if (e->namespaceURI() == ns_names::kMathML) name = "math " + name;
          line(depth, "<" + name + ">");
          std::vector<const dom::Attribute*> attrs;
          for (const dom::Attribute& a : e->attributes()) attrs.push_back(&a);
          std::sort(attrs.begin(), attrs.end(), [](const dom::Attribute* a, const dom::Attribute* b) { return a->name.toString() < b->name.toString(); });
          for (const dom::Attribute* a : attrs) {
            String an = a->name.localName().string();
            if (a->name.namespaceURI() == ns_names::kXLink) an = "xlink " + an;
            else if (a->name.namespaceURI() == ns_names::kXML) an = "xml " + an;
            else if (a->name.namespaceURI() == ns_names::kXMLNS) an = "xmlns " + an;
            line(depth + 1, an + "=\"" + a->value.string() + "\"");
          }
          if (e->isHTMLElement() && e->localName() == html_names::kTemplate) {
            line(depth + 1, "content");
            // template contents live in a fragment: the html-tree-builder package wires this
          }
          if (const dom::ShadowRoot* sr = e->authorShadowRoot()) {
            line(depth + 1, "shadow-root (" + String(sr->isOpen() ? "open" : "closed") + ")");
            dump(*sr, depth + 2);
          }
          dump(*c, depth + 1);
          break;
        }
        case dom::NodeType::Text:
        case dom::NodeType::CDATASection:
          line(depth, "\"" + static_cast<const dom::CharacterData*>(c)->data() + "\"");
          break;
        case dom::NodeType::Comment:
          line(depth, "<!-- " + static_cast<const dom::CharacterData*>(c)->data() + " -->");
          break;
        case dom::NodeType::DocumentType: {
          const auto* dt = static_cast<const dom::DocumentType*>(c);
          String s = "<!DOCTYPE " + dt->name();
          if (!dt->publicId().isEmpty() || !dt->systemId().isEmpty()) s = s + " \"" + dt->publicId() + "\" \"" + dt->systemId() + "\"";
          line(depth, s + ">");
          break;
        }
        default: break;
      }
    }
  };
  dump(root, indent);
  return out.releaseString();
}

}  // namespace web::html
