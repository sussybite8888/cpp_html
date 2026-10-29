// HTMLTemplateElement (HTML §4.12.3), HTMLSlotElement (HTML §4.12.4) and the noscript element (HTML §4.12.2).
#pragma once

#include <variant>
#include <vector>

#include "dom/character_data.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/parser/template_content.h"

namespace web::html {

class HTMLTemplateElement final : public HTMLElement, public TemplateContentHost {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTemplateElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLTemplateElement() override;

  // HTML §4.12.3: the template contents, a DocumentFragment whose node document is the node document's
  // "appropriate template contents owner document" and whose host is this element (created on first use).
  dom::DocumentFragment* content() { return &templateContent(); }
  dom::DocumentFragment& templateContent() override;
  // Enumerated attributes limited to known values: shadowrootmode (missing and invalid: ""), and
  // shadowrootslotassignment (missing and invalid: "named").
  String shadowRootMode() const;
  void setShadowRootMode(const String& value);
  String shadowRootSlotAssignment() const;
  void setShadowRootSlotAssignment(const String& value);

  bool isTemplateElement() const override { return true; }
  void cloningSteps(dom::Node& copy, bool subtree) const override;
  void didMoveToNewDocument(dom::Document& oldDocument) override;

 private:
  RefPtr<dom::DocumentFragment> content_;
};

// AssignedNodesOptions (HTML §4.12.4).
struct AssignedNodesOptions {
  bool flatten = false;
};

class HTMLSlotElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLSlotElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  using dom::Element::assign;
  using dom::Element::assignedElements;
  using dom::Element::assignedNodes;
  // HTML §4.12.4 assignedNodes() / assignedElements(): the slot's assigned nodes, or with flatten the result of
  // "find flattened slottables" (DOM §4.2.2.3).
  std::vector<RefPtr<dom::Node>> assignedNodes(const AssignedNodesOptions& options) const;
  std::vector<RefPtr<dom::Element>> assignedElements(const AssignedNodesOptions& options) const;
  // HTML §4.12.4 assign(...nodes).
  void assign(const std::vector<std::variant<RefPtr<dom::Element>, RefPtr<dom::Text>>>& nodes);
  bool isSlotElementBase() const override { return true; }
};

// HTML §4.12.2: noscript content is not rendered when scripting is enabled (Blink's
// HTMLNoScriptElement::LayoutObjectIsNeeded); with scripting disabled it renders as its markup was parsed.
class HTMLNoScriptElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO_AS(HTMLElement);

 public:
  HTMLNoScriptElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool layoutObjectIsNeeded() const override { return !document().scriptingEnabled(); }
};

class HTMLMenuElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLMenuElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
};

}  // namespace web::html
