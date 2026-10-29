// HTMLTemplateElement (HTML §4.12.3) and HTMLSlotElement (HTML §4.12.4).
#include "html/elements/scripting/html_template_slot.h"

#include "dom/document.h"
#include "html/elements/interactive/interactive_names.h"

namespace web::html {

HTMLTemplateElement::~HTMLTemplateElement() {
  if (content_) content_->setFragmentHost(nullptr);
}

dom::DocumentFragment& HTMLTemplateElement::templateContent() {
  if (!content_) {
    // "When a template element is created, the user agent must ... let doc be the template element's node
    // document's appropriate template contents owner document; create a DocumentFragment whose node document is doc
    // and host is the template element; set the template element's template contents to the newly created
    // DocumentFragment."
    content_ = dom::DocumentFragment::create(document().ensureTemplateDocument());
    content_->setIsTemplateContent(true);
    content_->setFragmentHost(this);
  }
  return *content_;
}

String HTMLTemplateElement::shadowRootMode() const {
  const AtomicString& v = getAttribute(names::shadowrootmode());
  if (v.equalsIgnoringASCIICase(u"open")) return "open";
  if (v.equalsIgnoringASCIICase(u"closed")) return "closed";
  return String::emptyString();
}

void HTMLTemplateElement::setShadowRootMode(const String& value) { setAttribute(names::shadowrootmode(), AtomicString(value)); }

String HTMLTemplateElement::shadowRootSlotAssignment() const {
  return getAttribute(names::shadowrootslotassignment()).equalsIgnoringASCIICase(u"manual") ? "manual" : "named";
}

void HTMLTemplateElement::setShadowRootSlotAssignment(const String& value) {
  setAttribute(names::shadowrootslotassignment(), AtomicString(value));
}

// HTML §4.12.3 "The cloning steps for template elements given node, copy, and subtree": when subtree is true, clone
// every child of node's template contents into copy's template contents (in copy's template contents' document).
void HTMLTemplateElement::cloningSteps(dom::Node& copy, bool subtree) const {
  HTMLElement::cloningSteps(copy, subtree);
  if (!subtree || !content_ || !content_->firstChild()) return;
  if (!copy.isElementNode() || !static_cast<dom::Element&>(copy).isHTMLElement() ||
      !static_cast<HTMLElement&>(copy).isTemplateElement())
    return;
  dom::DocumentFragment& target = static_cast<HTMLTemplateElement&>(copy).templateContent();
  for (dom::Node* child = content_->firstChild(); child; child = child->nextSibling()) {
    IgnoredExceptionState es;
    if (RefPtr<dom::Node> clone = child->cloneNodeInto(target.document(), true, es)) target.appendChildInternal(clone);
  }
}

// HTML §4.12.3 "The adopting steps": adopt the template contents into the new node document's appropriate template
// contents owner document.
void HTMLTemplateElement::didMoveToNewDocument(dom::Document& oldDocument) {
  HTMLElement::didMoveToNewDocument(oldDocument);
  if (!content_) return;
  dom::Document& owner = document().ensureTemplateDocument();
  if (&content_->document() != &owner) owner.adoptNodeInternal(*content_);
}

std::vector<RefPtr<dom::Node>> HTMLSlotElement::assignedNodes(const AssignedNodesOptions& options) const {
  std::vector<RefPtr<dom::Node>> out;
  for (dom::Node* n : dom::Element::assignedNodes(options.flatten)) out.emplace_back(n);
  return out;
}

std::vector<RefPtr<dom::Element>> HTMLSlotElement::assignedElements(const AssignedNodesOptions& options) const {
  std::vector<RefPtr<dom::Element>> out;
  for (dom::Element* e : dom::Element::assignedElements(options.flatten)) out.emplace_back(e);
  return out;
}

void HTMLSlotElement::assign(const std::vector<std::variant<RefPtr<dom::Element>, RefPtr<dom::Text>>>& nodes) {
  std::vector<RefPtr<dom::Node>> list;
  list.reserve(nodes.size());
  for (const auto& n : nodes)
    std::visit([&](const auto& p) { list.emplace_back(p.get()); }, n);
  dom::Element::assign(list);
}

}  // namespace web::html
