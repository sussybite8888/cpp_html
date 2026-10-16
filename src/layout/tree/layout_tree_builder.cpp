// Wave-0 layout tree building (docs/design/layout.md §3, §15): one LayoutObject per element whose display is not
// none (display: contents contributes its children), a LayoutText per rendered text node (CSS Text 3 §4.1.1
// white-space-only text between blocks is dropped), <br> as a forced-break LayoutText, replaced elements without
// children, ::before/::after boxes with their string content, and foreign-namespace objects from registered
// factories. No anonymous boxes, markers, counters or top layer yet. Created by w0-layout; replaced by layout-tree.
#include "layout/layout_tree_builder.h"

#include "css/values/css_value.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "layout/counters/counters.h"
#include "layout/foreign_layout.h"
#include "layout/layout_view.h"

namespace web::layout {

namespace {

const AtomicString& htmlNamespace() {
  static const AtomicString ns("http://www.w3.org/1999/xhtml");
  return ns;
}

std::optional<LayoutReplaced::ReplacedKind> replacedKindFor(const dom::Element& e) {
  if (e.namespaceURI() != htmlNamespace()) return std::nullopt;
  using K = LayoutReplaced::ReplacedKind;
  static const std::pair<const char*, K> kinds[] = {{"img", K::Image}, {"canvas", K::Canvas}, {"video", K::Video},
      {"iframe", K::IFrame}, {"embed", K::Embed}, {"object", K::Object}, {"frame", K::Frame}, {"audio", K::Video}};
  for (const auto& [name, kind] : kinds)
    if (e.localName() == AtomicString(name)) return kind;
  return std::nullopt;
}

bool isHTML(const dom::Element& e, const char* name) {
  return e.namespaceURI() == htmlNamespace() && e.localName() == AtomicString(name);
}

// The text of ::before/::after from `content` (CSS Content 3 §2): strings only in wave 0.
String generatedContentText(const style::ComputedStyle& s) {
  const css::CSSValue* v = s.content().get();
  if (!v) return String();
  StringBuilder sb;
  auto add = [&](const css::CSSValue& item) {
    if (item.is<css::CSSStringValue>()) sb.append(item.to<css::CSSStringValue>().value());
  };
  if (v->is<css::CSSValueList>())
    for (const auto& item : v->to<css::CSSValueList>().items()) add(*item);
  else
    add(*v);
  return sb.toString();
}

std::unique_ptr<LayoutObject> createObject(dom::Element& e, const std::shared_ptr<const style::ComputedStyle>& s) {
  if (e.namespaceURI() != htmlNamespace()) {
    if (ForeignLayoutFactory factory = layoutObjectFactoryFor(e.namespaceURI())) {
      std::unique_ptr<LayoutObject> o = factory(e, *s);
      if (o) o->setStyle(s, {});
      return o;
    }
  }
  if (isHTML(e, "br")) return std::make_unique<LayoutText>(&e, s, String(u"\n"));
  if (auto kind = replacedKindFor(e)) return std::make_unique<LayoutReplaced>(&e, s, *kind);
  if (s->display() == style::EDisplay::Inline || s->display() == style::EDisplay::RubyText)
    return std::make_unique<LayoutInline>(&e, s);
  return std::make_unique<LayoutBox>(&e, s);
}

// Whether a flat-tree sibling generates an inline-level box (text counts as inline).
std::optional<bool> siblingIsInline(const dom::Node* n, bool forward) {
  for (; n; n = forward ? dom::FlatTreeTraversal::nextSibling(*n) : dom::FlatTreeTraversal::previousSibling(*n)) {
    if (n->isTextNode()) return true;
    if (!n->isElementNode()) continue;
    const auto& style = n->computedStyle();
    if (!style || style->isDisplayNone()) continue;
    if (style->isDisplayContents()) return true;
    return style->isInlineLevel() && !style->isFloating() && !style->hasOutOfFlowPosition();
  }
  return std::nullopt;
}

}  // namespace

LayoutTreeBuilder::LayoutTreeBuilder(LayoutView& view) : view_(view) {}

void LayoutTreeBuilder::rebuildAll(dom::Document& document) {
  while (LayoutObject* c = view_.firstChild()) view_.removeChild(*c);
  if (dom::Element* root = document.documentElement()) attach(*root, view_, nullptr);
  CounterTree::update(view_);
}

// CSS Text 3 §4.1.1: collapsible white space between block-level boxes or at the start/end of a block vanishes.
bool LayoutTreeBuilder::textIsRendered(const dom::Text& text) const {
  if (text.length() == 0) return false;
  for (char16_t c : text.data().view())
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return true;
  const dom::Element* parent = dom::FlatTreeTraversal::parentElement(text);
  if (parent && parent->computedStyle() &&
      parent->computedStyle()->whiteSpaceCollapse() != style::EWhiteSpaceCollapse::Collapse)
    return true;
  std::optional<bool> prev = siblingIsInline(dom::FlatTreeTraversal::previousSibling(text), false);
  std::optional<bool> next = siblingIsInline(dom::FlatTreeTraversal::nextSibling(text), true);
  return prev.value_or(false) && next.value_or(false);
}

void LayoutTreeBuilder::attach(dom::Node& node, LayoutObject& parent, LayoutObject* before) {
  if (node.layoutObject()) return;
  if (node.isTextNode()) {
    auto& text = static_cast<dom::Text&>(node);
    if (!textIsRendered(text)) return;
    const dom::Element* pe = dom::FlatTreeTraversal::parentElement(text);
    std::shared_ptr<const style::ComputedStyle> s = pe && pe->computedStyle() ? pe->computedStyle() : parent.styleRef();
    parent.insertChild(std::make_unique<LayoutText>(&text, std::move(s), text.data()), before);
    return;
  }
  if (!node.isElementNode()) return;
  auto& element = static_cast<dom::Element&>(node);
  const std::shared_ptr<const style::ComputedStyle>& s = element.computedStyle();
  if (!s || s->isDisplayNone() || !element.layoutObjectIsNeeded()) return;
  if (s->isDisplayContents()) {  // CSS Display 3 §2.5: contents behaves as none on replaced elements
    if (!replacedKindFor(element)) attachChildren(element, parent, before);
    return;
  }
  std::unique_ptr<LayoutObject> owned = createObject(element, s);
  if (!owned) return;
  LayoutObject* object = owned.get();
  parent.insertChild(std::move(owned), before);
  if (object->isReplaced() || object->isText()) return;  // replaced content and <br> have no box children
  attachPseudo(element, dom::PseudoId::Before, *object);
  attachChildren(element, *object, nullptr);
  attachPseudo(element, dom::PseudoId::After, *object);
}

void LayoutTreeBuilder::attachChildren(dom::Node& node, LayoutObject& parent, LayoutObject* before) {
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c))
    attach(*c, parent, before);
}

// CSS Pseudo 4 §2.1: ::before/::after exist when `content` computes to something other than none/normal (style
// only stores pseudo styles that generate boxes).
void LayoutTreeBuilder::attachPseudo(dom::Element& element, dom::PseudoId id, LayoutObject& parent) {
  dom::PseudoKey key(id);
  const std::shared_ptr<const style::ComputedStyle>& s = element.pseudoElementStyle(key);
  if (!s || s->isDisplayNone() || s->isDisplayContents()) return;
  std::unique_ptr<LayoutObject> box;
  if (s->display() == style::EDisplay::Inline) box = std::make_unique<LayoutInline>(&element, s, key);
  else box = std::make_unique<LayoutBox>(&element, s, key);
  String text = generatedContentText(*s);
  if (!text.isEmpty()) box->insertChild(std::make_unique<LayoutText>(nullptr, s, std::move(text)), nullptr);
  parent.insertChild(std::move(box), id == dom::PseudoId::Before ? parent.firstChild() : nullptr);
}

void LayoutTreeBuilder::detachSubtree(dom::Node& node) {
  if (LayoutObject* o = node.layoutObject()) {
    if (o->isView()) return;
    if (LayoutObject* p = o->parent()) p->removeChild(*o);  // the returned unique_ptr destroys the subtree
    return;
  }
  // No box of its own (display: contents, not rendered): its flat-tree children may still have boxes.
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c))
    detachSubtree(*c);
}

LayoutObject* LayoutTreeBuilder::layoutParentFor(const dom::Node& node) const {
  for (const dom::Node* p = dom::FlatTreeTraversal::parent(node); p; p = dom::FlatTreeTraversal::parent(*p)) {
    if (LayoutObject* o = p->layoutObject()) return o;
    if (p->isDocumentNode()) return &view_;
    if (!p->isElementNode() || !p->computedStyle() || !p->computedStyle()->isDisplayContents()) return nullptr;
  }
  return nullptr;
}

// The box to insert before so the flat-tree order is kept (before the parent's ::after box at the end).
LayoutObject* LayoutTreeBuilder::nextLayoutSibling(const dom::Node& node, const LayoutObject& parent) const {
  for (const dom::Node* n = dom::FlatTreeTraversal::nextSibling(node); n; n = dom::FlatTreeTraversal::nextSibling(*n))
    if (LayoutObject* o = n->layoutObject(); o && o->parent() == &parent) return o;
  LayoutObject* last = parent.lastChild();
  return last && last->isPseudoElement() && last->pseudoKey().id == dom::PseudoId::After ? last : nullptr;
}

void LayoutTreeBuilder::reattach(dom::Element& element) {
  detachSubtree(element);
  if (&element == element.document().documentElement()) {
    attach(element, view_, nullptr);
    return;
  }
  if (LayoutObject* parent = layoutParentFor(element)) attach(element, *parent, nextLayoutSibling(element, *parent));
}

void LayoutTreeBuilder::textChanged(dom::Text& text) {
  LayoutObject* o = text.layoutObject();
  if (o && o->isText()) {
    if (textIsRendered(text)) return static_cast<LayoutText*>(o)->setText(text.data(), false);
    if (o->parent()) o->parent()->removeChild(*o);
    return;
  }
  if (LayoutObject* parent = layoutParentFor(text); parent && textIsRendered(text))
    attach(text, *parent, nextLayoutSibling(text, *parent));
}

// Text nodes have no style records: attach/update them under every rendered element touched by a change.
void LayoutTreeBuilder::syncSubtree(dom::Node& node) {
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c)) {
    if (c->isTextNode()) {
      textChanged(static_cast<dom::Text&>(*c));
    } else if (c->isElementNode() && !c->layoutObject() && c->computedStyle() &&
               !c->computedStyle()->isDisplayNone()) {
      if (c->computedStyle()->isDisplayContents()) syncSubtree(*c);
      else reattach(static_cast<dom::Element&>(*c));
    }
  }
}

void LayoutTreeBuilder::update(dom::Document& document, const std::vector<style::StyleRecalcChange>& changes) {
  if (!view_.firstChild()) return rebuildAll(document);
  for (const style::StyleRecalcChange& change : changes) {
    dom::Element* element = change.element;
    if (!element) continue;
    const auto& s = element->computedStyle();
    if (change.reattach || (!element->layoutObject() && s && !s->isDisplayNone() && !s->isDisplayContents())) {
      reattach(*element);
      continue;
    }
    LayoutObject* o = element->layoutObject();
    if (!o) continue;
    o->setStyle(element->computedStyle(), change.diff);
    // Text children share the element's style; generated boxes take their pseudo styles.
    for (LayoutObject* c = o->firstChild(); c; c = c->nextSibling()) {
      if (c->isText() && c->node() && c->node()->isTextNode()) c->setStyle(element->computedStyle(), change.diff);
      if (!c->isPseudoElement()) continue;
      const auto& ps = element->pseudoElementStyle(c->pseudoKey());
      if (!ps) continue;
      c->setStyle(ps, change.diff);
      for (LayoutObject* t = c->firstChild(); t; t = t->nextSibling())
        if (t->isText() && !t->node()) t->setStyle(ps, change.diff);
    }
    syncSubtree(*element);
  }
  CounterTree::update(view_);
}

}  // namespace web::layout
