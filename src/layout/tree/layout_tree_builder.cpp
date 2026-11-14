// Box tree construction and incremental updates (docs/design/layout.md §3, ARCHITECTURE.md §9). Attaching follows
// Blink's AttachContext: a flat-tree walk that remembers the previous in-flow object; incremental updates reconcile
// an element's flat-tree children against its existing logical children with one cursor, so a DOM change costs a walk
// and only the objects that really changed are created, moved or destroyed. Normalization (anonymous boxes, fixups)
// is deferred to the end of an update and runs once per changed child list (tree/anonymous_boxes.cpp).
#include "layout/layout_tree_builder.h"

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/html_embedded_object.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "layout/counters/counters.h"
#include "layout/foreign_layout.h"
#include "layout/layout_view.h"
#include "style/types/box.h"

namespace web::layout {

namespace {

const AtomicString& htmlNamespace() {
  static const AtomicString ns("http://www.w3.org/1999/xhtml");
  return ns;
}

bool isHTML(const dom::Element& e, const char* name) {
  return e.namespaceURI() == htmlNamespace() && e.localName() == name;
}

std::optional<LayoutReplaced::ReplacedKind> replacedKindFor(const dom::Element& e) {
  if (e.namespaceURI() != htmlNamespace()) return std::nullopt;
  using K = LayoutReplaced::ReplacedKind;
  static const std::pair<AtomicString, K> kinds[] = {
      {AtomicString("img"), K::Image}, {AtomicString("canvas"), K::Canvas}, {AtomicString("video"), K::Video},
      {AtomicString("iframe"), K::IFrame}, {AtomicString("embed"), K::Embed}, {AtomicString("frame"), K::Frame},
      {AtomicString("audio"), K::Video}};
  for (const auto& [name, kind] : kinds)
    if (e.localName() == name) return kind;
  // HTML §4.8.7: <object> renders its fallback content (its children, as an ordinary box) without a loaded resource.
  static const AtomicString kObject("object"), kInput("input");
  if (e.localName() == kObject) {
    const auto* object = dynamic_cast<const html::HTMLEmbeddedObjectBase*>(&e);
    return object && object->useFallbackContent() ? std::nullopt : std::optional<K>(K::Object);
  }
  if (e.localName() == kInput && e.isReplacedElement()) return K::Image;  // <input type=image>
  return std::nullopt;
}

bool isWhitespaceChar(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool isAllWhitespace(StringView s) {
  for (char16_t c : s)
    if (!isWhitespaceChar(c)) return false;
  return true;
}

// CSS Content 3 §2 (Blink ShouldUseContentDataForElement): `content: <image>` replaces an element's contents.
const style::ContentItem* singleContentImage(const style::ComputedStyle& s) {
  const style::ContentData& c = s.contentData();
  if (c.mode != style::ContentData::Mode::Items || c.items.size() != 1) return nullptr;
  return c.items[0].kind == style::ContentItem::Kind::Image ? &c.items[0] : nullptr;
}

std::unique_ptr<LayoutObject> createObject(dom::Element& e, const std::shared_ptr<const style::ComputedStyle>& s) {
  if (e.namespaceURI() != htmlNamespace()) {
    if (ForeignLayoutFactory factory = layoutObjectFactoryFor(e.namespaceURI())) {
      std::unique_ptr<LayoutObject> o = factory(e, *s);
      if (o) o->setStyle(s, {});
      return o;
    }
  }
  if (const style::ContentItem* image = singleContentImage(*s))
    return std::make_unique<LayoutGeneratedImage>(e, s, image->image);
  if (e.namespaceURI() == htmlNamespace()) {
    static const AtomicString kBr("br"), kWbr("wbr");
    if (e.localName() == kBr) return std::make_unique<LayoutText>(&e, s, String(u"\n"));
    // Blink's LayoutWordBreak: a break opportunity in the items, nothing to paint.
    if (e.localName() == kWbr) return std::make_unique<LayoutText>(&e, s, String(u"​"));
  }
  if (auto kind = replacedKindFor(e)) return std::make_unique<LayoutReplaced>(&e, s, *kind);
  if (s->display() == style::EDisplay::Inline || s->display() == style::EDisplay::RubyText)
    return std::make_unique<LayoutInline>(&e, s);
  return std::make_unique<LayoutBox>(&e, s);
}

// Blink CanHaveGeneratedChildren (probed, tests/probes/layout-tree/behaviours-4.html): text controls, buttons made from
// an <input> and a <select> drawn as a menu keep ::before and ::after out of their inner boxes; a list box and the other
// inputs (checkbox, date, range) do generate them.
bool canHaveGeneratedChildren(const dom::Element& e, const style::ComputedStyle& s) {
  if (e.namespaceURI() != htmlNamespace()) return true;
  static const AtomicString kTextarea("textarea"), kSelect("select"), kInput("input");
  if (e.localName() == kTextarea) return false;
  if (e.localName() == kSelect) {
    if (s.appearance() == style::EAppearance::BaseSelect) return true;
    const auto* select = dynamic_cast<const html::HTMLSelectElement*>(&e);
    return select && select->displaySize() > 1;
  }
  if (e.localName() == kInput) {
    const auto* input = dynamic_cast<const html::HTMLInputElement*>(&e);
    if (!input) return true;
    const html::forms::InputType type = input->inputType();
    return !html::forms::isTextInputType(type) && !html::forms::isButtonType(type) && type != html::forms::InputType::Number;
  }
  return true;
}

// Blink CanHaveWhitespaceChildren: white space between the internal boxes of these parents never renders, except
// directly after text (it then is part of a text run: Flexbox 1 §4, Grid 2 §6).
bool mayHoldWhitespace(const LayoutObject& parent, const LayoutObject* prev) {
  if (!parent.isBox() || parent.isView()) return true;
  switch (static_cast<const LayoutBox&>(parent).formattingContextKind()) {
    case FormattingContextKind::Fieldset: case FormattingContextKind::Block: case FormattingContextKind::TableCell:
    case FormattingContextKind::Ruby: case FormattingContextKind::MathML:
      return true;
    default:
      break;
  }
  if (parent.node() && parent.node()->isElementNode() && isHTML(static_cast<const dom::Element&>(*parent.node()), "button"))
    return true;
  return prev && prev->isText();
}

// The first logical child of `parent` at or after `o`: anonymous boxes are transparent (they hold the children of
// `parent` that CSS required wrapping) and ::first-letter boxes belong to their text.
LayoutObject* settleLogical(LayoutObject* o, const LayoutObject& parent) {
  while (o) {
    const bool transparent = o->isAnonymousBox() && !o->isReplaced();
    const bool letter = o->isPseudoElement() && o->pseudoKey().id == dom::PseudoId::FirstLetter && !o->isText();
    if (transparent && o->firstChild()) {
      o = o->firstChild();
      continue;
    }
    if (!transparent && !letter) return o;
    o = o->nextInPreOrderAfterChildren(&parent);
  }
  return nullptr;
}
LayoutObject* nextLogical(const LayoutObject& o, const LayoutObject& parent) {
  return settleLogical(o.nextInPreOrderAfterChildren(&parent), parent);
}
LayoutObject* firstLogical(const LayoutObject& parent) { return settleLogical(parent.firstChild(), parent); }

// Insert in front of a split text's first-letter box, which the logical walk does not see.
LayoutObject* physicalInsertionPoint(LayoutObject* logical) {
  if (logical && logical->isText()) {
    if (LayoutObject* letter = static_cast<LayoutText*>(logical)->firstLetterPart(); letter && !logical->isPseudoElement())
      return letter;
  }
  return logical;
}

// The generated children of `node` that come after its flat-tree children: the cursor stops there.
bool isTrailingPseudoOf(const LayoutObject& o, const dom::Node* node) {
  return o.isPseudoElement() && o.node() == node && o.pseudoKey().id != dom::PseudoId::Marker &&
         o.pseudoKey().id != dom::PseudoId::Before && o.pseudoKey().id != dom::PseudoId::ScrollButton;
}
// ::before or ::after of a display: contents element: a child of the box its element's children went to.
bool isContentsPseudo(const LayoutObject& o) {
  return o.isPseudoElement() && !o.isText() && o.node() && !o.node()->layoutObject();
}
// Generated objects of `parent` and of its element children are managed by reattach, not by the cursor: step over any
// that the walk meets. Those of display: contents children are visited like the flat-tree children around them.
LayoutObject* skipPseudos(LayoutObject* o, const LayoutObject& parent) {
  while (o && o->isPseudoElement() && !o->isText() && !isTrailingPseudoOf(*o, parent.node()) && !isContentsPseudo(*o))
    o = nextLogical(*o, parent);
  return o;
}
// Detaching `node` destroys its box, its generated boxes and those of its flat-tree descendants, wherever they sit in
// the walked list: the cursor has to be off all of them first.
LayoutObject* stepOffSubtree(LayoutObject* cursor, const LayoutObject& parent, const dom::Node& node) {
  while (cursor && cursor->node() && dom::FlatTreeTraversal::contains(node, *cursor->node())) cursor = nextLogical(*cursor, parent);
  return cursor;
}

}  // namespace

LayoutTreeBuilder::LayoutTreeBuilder(LayoutView& view) : view_(view) {}

int LayoutTreeBuilder::depthOf(const LayoutObject& object) {
  int depth = 0;
  for (const LayoutObject* p = object.parent(); p; p = p->parent()) ++depth;
  return depth;
}

std::unique_ptr<LayoutBox> LayoutTreeBuilder::createAnonymousBox(const style::ComputedStyle& parent,
                                                                 style::EDisplay display) const {
  style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(parent);
  b.setDisplay(display);
  return std::make_unique<LayoutBox>(nullptr, b.build());
}

void LayoutTreeBuilder::rebuildAll(dom::Document& document) {
  while (LayoutObject* c = view_.firstChild()) view_.removeChild(*c);
  view_.setTopLayerBoxes({});
  view_.setHasCounterUsers(false);
  topLayerElements_.clear();
  for (const auto& e : document.topLayerElements()) topLayerElements_.insert(e.get());
  if (dom::Element* root = document.documentElement()) {
    AttachContext ctx;
    ctx.parent = &view_;
    attachNode(*root, ctx);
  }
  updateTopLayer(document);
  built_ = true;
  syncedTreeVersion_ = document.domTreeVersion();
  finish();
}

// --- attaching --------------------------------------------------------------------------------------------------

LayoutObject* LayoutTreeBuilder::insert(std::unique_ptr<LayoutObject> owned, AttachContext& ctx) {
  LayoutObject* object = owned.get();
  // `before` may live in an anonymous box of the parent; normalization repairs whatever this placement breaks.
  LayoutObject* before = physicalInsertionPoint(ctx.before);
  LayoutObject* physicalParent = before && before->parent() ? before->parent() : ctx.parent;
  physicalParent->insertChild(std::move(owned), before);
  markChildListChanged(*physicalParent);
  markChildListChanged(*ctx.parent);
  if (!object->isFloating() && !object->isOutOfFlowPositioned()) ctx.prevInFlow = object;
  return object;
}

// Blink Text::TextLayoutObjectIsNeeded: only collapsible white space can vanish, and only where it could not produce
// a space: at the start of a block, after a block, a line break or text ending in white space (CSS Text 3 §4.1.1
// decides the rest while collecting inline items).
bool LayoutTreeBuilder::textIsRendered(const dom::Text& text, const AttachContext& ctx) const {
  if (!ctx.parent->canHaveChildren() || text.length() == 0) return false;
  if (!isAllWhitespace(text.data().view())) return true;
  if (!mayHoldWhitespace(*ctx.parent, ctx.prevInFlow)) return false;
  const dom::Element* element = dom::FlatTreeTraversal::parentElement(text);
  const style::ComputedStyle& s = element && element->computedStyle() ? *element->computedStyle() : ctx.parent->style();
  if (s.whiteSpaceCollapse() != style::EWhiteSpaceCollapse::Collapse) return true;
  const LayoutObject* prev = ctx.prevInFlow;
  if (!prev) return ctx.parent->isInline();
  if (prev->isLineBreak()) return false;
  if (prev->isText()) {
    StringView v = static_cast<const LayoutText*>(prev)->text().view();
    return v.empty() || !isWhitespaceChar(v[v.size() - 1]);
  }
  return prev->isInlineLevel();
}

void LayoutTreeBuilder::attachText(dom::Text& text, AttachContext& ctx) {
  if (text.layoutObject() || !textIsRendered(text, ctx)) return;
  const dom::Element* element = dom::FlatTreeTraversal::parentElement(text);
  std::shared_ptr<const style::ComputedStyle> s =
      element && element->computedStyle() ? element->computedStyle() : ctx.parent->styleRef();
  insert(std::make_unique<LayoutText>(&text, std::move(s), text.data()), ctx);
}

void LayoutTreeBuilder::attachNode(dom::Node& node, AttachContext& ctx) {
  if (node.isTextNode()) attachText(static_cast<dom::Text&>(node), ctx);
  else if (node.isElementNode()) attachElement(static_cast<dom::Element&>(node), ctx);
}

void LayoutTreeBuilder::attachChildren(dom::Node& node, AttachContext& ctx) {
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c))
    attachNode(*c, ctx);
}

void LayoutTreeBuilder::attachElement(dom::Element& element, AttachContext& ctx) {
  if (element.layoutObject() || ctx.depth >= kMaxTreeDepth) return;
  const std::shared_ptr<const style::ComputedStyle>& s = element.computedStyle();
  if (!s || s->isDisplayNone() || !element.layoutObjectIsNeeded()) return;
  // CSS Position 4 §2: top-layer boxes are children of the LayoutView, not of their DOM parents.
  if (inTopLayer(element) && attachingTopLayerElement_ != &element) return;
  if (s->isDisplayContents()) {
    // CSS Display 3 §2.8 Appendix B: contents computes to none on these; style already did it for most of them.
    if (element.isReplacedElement()) return;
    ++ctx.depth;
    attachStandardPseudo(element, dom::PseudoId::Before, ctx);
    attachChildren(element, ctx);
    attachStandardPseudo(element, dom::PseudoId::After, ctx);
    --ctx.depth;
    return;
  }
  attachScrollPseudos(element, *s, ctx, true);
  std::unique_ptr<LayoutObject> owned = createObject(element, s);
  if (!owned) return;
  LayoutObject* object = insert(std::move(owned), ctx);
  attachElementContents(element, *object, ctx.depth + 1);
  attachScrollPseudos(element, *s, ctx, false);
}

void LayoutTreeBuilder::attachElementContents(dom::Element& element, LayoutObject& object, int depth) {
  if (!object.canHaveChildren()) return;
  AttachContext inner;
  inner.parent = &object;
  inner.depth = depth;
  const style::ComputedStyle& s = object.style();
  const bool generated = canHaveGeneratedChildren(element, s);
  if (generated && styleIsListItem(s)) attachMarker(element, nullptr, s, object);
  if (generated) attachStandardPseudo(element, dom::PseudoId::Before, inner);
  attachChildren(element, inner);
  if (generated) attachStandardPseudo(element, dom::PseudoId::After, inner);
  attachControlPseudos(element, s, inner);
  updateFirstLetter(element, object);
  markChildListChanged(object);
}

// --- reconciling ------------------------------------------------------------------------------------------------

void LayoutTreeBuilder::moveToCursor(LayoutObject& object, AttachContext& ctx, LayoutObject*& cursor) {
  if (&object == cursor) {
    cursor = nextLogical(object, *ctx.parent);
    return;
  }
  LayoutObject* before = physicalInsertionPoint(cursor);
  LayoutObject& target = before && before->parent() ? *before->parent() : *ctx.parent;
  LayoutObject* oldParent = object.parent();
  if (object.isText()) {
    if (LayoutObject* letter = static_cast<LayoutText&>(object).firstLetterPart()) moveChild(*letter, target, before);
  }
  moveChild(object, target, before);
  markChildListChanged(*oldParent);
  markChildListChanged(target);
  markChildListChanged(*ctx.parent);
}

// CSS Display 3 §2.5: the ::before and ::after of a display: contents element are children of ctx.parent, in order.
void LayoutTreeBuilder::reconcileContentsPseudo(dom::Element& element, dom::PseudoId id, AttachContext& ctx, LayoutObject*& cursor) {
  cursor = skipPseudos(cursor, *ctx.parent);
  if (LayoutObject* existing = element.pseudoElementLayoutObject(dom::PseudoKey(id))) {
    moveToCursor(*existing, ctx, cursor);
    if (!existing->isFloating() && !existing->isOutOfFlowPositioned()) ctx.prevInFlow = existing;
    return;
  }
  ctx.before = cursor;
  attachStandardPseudo(element, id, ctx);
  ctx.before = nullptr;
}

void LayoutTreeBuilder::syncLogicalText(dom::Text& text, LayoutText& object) {
  const String& data = text.data();
  if (LayoutObject* letter = object.firstLetterPart()) {
    if (const LayoutObject* inner = letter->firstChild(); inner && inner->isText()) {
      const String& head = static_cast<const LayoutText*>(inner)->text();
      if (data.length() == head.length() + object.text().length() && data.view().substr(0, head.length()) == head.view() &&
          data.view().substr(head.length()) == object.text().view())
        return;
    }
    undoFirstLetter(*letter);  // the owning block re-splits the new text when it finishes reconciling
  }
  object.setText(data, false);
}

// One cursor walks the logical children of ctx.parent (through anonymous boxes) while the flat-tree children are
// visited in order; what is not where it should be moves in front of the cursor, what is left behind the cursor at the
// end is stale (reconcileBox removes it). `deep` also visits the children of the elements that stay.
void LayoutTreeBuilder::reconcileChildren(dom::Node& node, AttachContext& ctx, LayoutObject*& cursor, bool deep) {
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c)) {
    if (c->isTextNode()) {
      auto& text = static_cast<dom::Text&>(*c);
      LayoutObject* object = text.layoutObject();
      const bool rendered = textIsRendered(text, ctx);
      if (object && !rendered) {
        if (object == cursor) cursor = nextLogical(*object, *ctx.parent);
        destroyObject(*object);
      } else if (object) {
        cursor = skipPseudos(cursor, *ctx.parent);
        moveToCursor(*object, ctx, cursor);
        syncLogicalText(text, static_cast<LayoutText&>(*object));
        ctx.prevInFlow = object;
      } else if (rendered) {
        cursor = skipPseudos(cursor, *ctx.parent);
        ctx.before = cursor;
        attachText(text, ctx);
        ctx.before = nullptr;
      }
      continue;
    }
    if (!c->isElementNode()) continue;
    auto& element = static_cast<dom::Element&>(*c);
    const std::shared_ptr<const style::ComputedStyle>& s = element.computedStyle();
    LayoutObject* object = element.layoutObject();
    const bool wanted = s && !s->isDisplayNone() && element.layoutObjectIsNeeded() && !inTopLayer(element);
    if (!wanted) {
      if (object && !inTopLayer(element)) {
        cursor = stepOffSubtree(cursor, *ctx.parent, element);
        detachSubtree(element);
      }
      continue;
    }
    if (s->isDisplayContents()) {
      if (object) {  // no longer has a box of its own
        cursor = stepOffSubtree(cursor, *ctx.parent, element);
        detachSubtree(element);
      }
      if (!element.isReplacedElement() && ctx.depth < kMaxTreeDepth) {
        ++ctx.depth;
        reconcileContentsPseudo(element, dom::PseudoId::Before, ctx, cursor);
        reconcileChildren(element, ctx, cursor, deep);
        reconcileContentsPseudo(element, dom::PseudoId::After, ctx, cursor);
        --ctx.depth;
      }
      continue;
    }
    cursor = skipPseudos(cursor, *ctx.parent);
    if (!object) {
      ctx.before = cursor;
      attachElement(element, ctx);
      ctx.before = nullptr;
      continue;
    }
    moveToCursor(*object, ctx, cursor);
    if (!object->isFloating() && !object->isOutOfFlowPositioned()) ctx.prevInFlow = object;
    if (deep) reconcileBox(element, *object, true, ctx.depth + 1);
  }
}

void LayoutTreeBuilder::reconcileBox(dom::Element& element, LayoutObject& object, bool deep, int depth) {
  if (!object.canHaveChildren()) return;
  if (depth >= kMaxTreeDepth) return;
  AttachContext ctx;
  ctx.parent = &object;
  ctx.depth = depth;
  LayoutObject* cursor = skipPseudos(firstLogical(object), object);
  // prevInFlow starts after the generated boxes in front of the flat-tree children; attaching a marker does not set it.
  for (LayoutObject* o = firstLogical(object); o && o != cursor; o = nextLogical(*o, object))
    if (!o->isFloating() && !o->isOutOfFlowPositioned() && o->pseudoKey().id != dom::PseudoId::Marker) ctx.prevInFlow = o;
  reconcileChildren(element, ctx, cursor, deep);
  // Whatever the walk did not claim no longer belongs here (slot reassignment, nodes that left the flat tree).
  while (cursor && !isTrailingPseudoOf(*cursor, &element)) {
    LayoutObject* stale = cursor;
    dom::Node* owner = stale->node();
    if (stale->isPseudoElement() && !stale->isText()) {
      cursor = nextLogical(*stale, object);
      // Directly: style recalc forgets the generated boxes of elements in a display: none subtree, so no detach finds it.
      if (isContentsPseudo(*stale)) destroyObject(*stale);
      continue;
    }
    if (!owner) {
      cursor = nextLogical(*stale, object);
      destroyObject(*stale);
      continue;
    }
    cursor = stepOffSubtree(cursor, object, *owner);
    detachSubtree(*owner);
  }
  updateFirstLetter(element, object);
}

// The nearest box-generating flat-tree ancestor (display: contents passes through), or null when not rendered.
LayoutObject* LayoutTreeBuilder::layoutParentFor(const dom::Node& node) const {
  for (const dom::Node* p = dom::FlatTreeTraversal::parent(node); p; p = dom::FlatTreeTraversal::parent(*p)) {
    if (LayoutObject* o = p->layoutObject()) return o->canHaveChildren() ? o : nullptr;
    if (p->isDocumentNode()) return &view_;
    if (!p->isElementNode() || !p->computedStyle() || !p->computedStyle()->isDisplayContents()) return nullptr;
  }
  return nullptr;
}

void LayoutTreeBuilder::reconcileFrom(dom::Element& element) {
  if (&element == element.document().documentElement()) return;
  LayoutObject* parent = layoutParentFor(element);
  if (!parent || parent->isView()) return;
  reconcileBox(static_cast<dom::Element&>(*parent->node()), *parent, false, depthOf(*parent));
  // The first letter of any block around it may sit in, or depend on, what changed. A DOM change gets the same from the
  // deep document walk; a style change reaches only here.
  for (LayoutObject* o = parent->parent(); o && !o->isView(); o = o->parent())
    if (o->node() && !o->isPseudoElement()) updateFirstLetter(static_cast<dom::Element&>(*o->node()), *o);
}

// CSS Display 3: the document's whole box tree against the flat tree. Runs when the DOM changed, because a mutation
// does not always restyle anything (a new Text node, a text's data) and the notification reaches only style.
void LayoutTreeBuilder::syncDocument(dom::Document& document) {
  dom::Element* root = document.documentElement();
  LayoutObject* rootBox = root ? root->layoutObject() : nullptr;
  if (rootBox) {
    reconcileBox(*root, *rootBox, true, 1);
  } else if (root) {
    AttachContext ctx;
    ctx.parent = &view_;
    ctx.before = view_.firstChild();  // the root box stays in front of the top layer
    attachElement(*root, ctx);
  }
  // By owner: reconciling one top-layer box can destroy another whose element left the flat tree inside it.
  std::vector<dom::Element*> topLayer;
  for (LayoutBox* box : view_.topLayerBoxes())
    if (box->node()) topLayer.push_back(static_cast<dom::Element*>(box->node()));
  for (dom::Element* e : topLayer)
    if (LayoutObject* box = e->layoutObject()) reconcileBox(*e, *box, true, 1);
  syncedTreeVersion_ = document.domTreeVersion();
  needsDocumentSync_ = false;
}

void LayoutTreeBuilder::syncIfDomChanged() {
  if (!built_ || view_.document().domTreeVersion() == syncedTreeVersion_) return;
  update(view_.document(), {});
}

void LayoutTreeBuilder::textChanged(dom::Text& text) {
  LayoutObject* parent = layoutParentFor(text);
  if (!parent && text.layoutObject()) return destroyObject(*text.layoutObject());
  if (!parent || parent->isView()) return;
  reconcileBox(static_cast<dom::Element&>(*parent->node()), *parent, false, depthOf(*parent));
  finish();
}

// --- destruction ------------------------------------------------------------------------------------------------

// layout.md §2: LayoutObject::removeChild marks the container chain and clears its cached results.
void LayoutTreeBuilder::destroyObject(LayoutObject& object) {
  if (object.isText()) {
    auto& text = static_cast<LayoutText&>(object);
    if (LayoutObject* letter = text.firstLetterPart()) {
      text.setFirstLetterPart(nullptr);
      if (LayoutObject* letterParent = letter->parent()) letterParent->removeChild(*letter);
    }
  }
  LayoutObject* parent = object.parent();
  if (!parent) return;
  if (parent == &view_ && object.isBox()) view_.removeTopLayerBox(static_cast<LayoutBox*>(&object));
  markChildListChanged(*parent);
  parent->removeChild(object);
}

namespace {
// Generated boxes that are not inside the box of their originating element.
bool pseudoLivesOutsideBox(dom::PseudoId id) {
  switch (id) {
    case dom::PseudoId::Backdrop: case dom::PseudoId::ScrollButton: case dom::PseudoId::ScrollMarkerGroup:
    case dom::PseudoId::ScrollMarker: case dom::PseudoId::ViewTransition:
      return true;
    default:
      return false;
  }
}
}  // namespace

void LayoutTreeBuilder::detachElementPseudos(dom::Element& element) {
  const bool hasBox = element.layoutObject();
  element.forEachPseudoElementData([&](const dom::PseudoKey& key, const auto&, LayoutObject*) {
    // Re-read: an earlier iteration may have destroyed this entry's object with its outer pseudo.
    LayoutObject* o = element.pseudoElementLayoutObject(key);
    if (o && (!hasBox || pseudoLivesOutsideBox(key.id))) destroyObject(*o);
  });
}

// Removal from the DOM and reattach: destroys the boxes of the flat subtree of `node`. Iterative: a display: none or
// display: contents chain has no depth limit.
void LayoutTreeBuilder::detachSubtree(dom::Node& node) {
  for (dom::Node* n = &node; n;) {
    if (n->isElementNode()) detachElementPseudos(static_cast<dom::Element&>(*n));
    LayoutObject* o = n->layoutObject();
    if (o && !o->isView()) {
      destroyObject(*o);
      n = dom::FlatTreeTraversal::nextSkippingChildren(*n, &node);
    } else {
      n = dom::FlatTreeTraversal::next(*n, &node);
    }
  }
  // Top-layer boxes of descendants are children of the view, so they do not go with an ancestor's box.
  if (view_.topLayerBoxes().empty()) return;
  const std::vector<LayoutBox*> topLayer = view_.topLayerBoxes();
  for (LayoutBox* box : topLayer) {
    dom::Node* owner = box->node();
    if (!owner || owner == &node || !dom::FlatTreeTraversal::contains(node, *owner)) continue;
    auto& element = static_cast<dom::Element&>(*owner);
    detachElementPseudos(element);
    destroyObject(*box);
  }
}

// --- the top layer (CSS Position 4 §2, §4) ----------------------------------------------------------------------

void LayoutTreeBuilder::updateTopLayer(dom::Document& document) {
  dom::Element* root = document.documentElement();
  LayoutObject* rootBox = root ? root->layoutObject() : nullptr;
  // An element is rendered in the top layer only if its flat-tree ancestors are rendered.
  auto rendered = [&](dom::Element& e) {
    const auto& s = e.computedStyle();
    if (!s || s->isDisplayNone() || s->isDisplayContents() || !e.layoutObjectIsNeeded()) return false;
    if (!dom::FlatTreeTraversal::isInFlatTree(e)) return false;  // an unassigned slottable renders nowhere
    for (const dom::Element* a = dom::FlatTreeTraversal::parentElement(e); a; a = dom::FlatTreeTraversal::parentElement(*a)) {
      const auto& as = a->computedStyle();
      if (!as || as->isDisplayNone()) return false;
      if (a->isReplacedElement() && !as->isDisplayContents()) return false;
    }
    return true;
  };
  std::vector<dom::Element*> wanted;
  for (const auto& e : document.topLayerElements())
    if (rendered(*e)) wanted.push_back(e.get());
  // In order already? (the common case: an empty top layer, or nothing changed)
  std::vector<LayoutObject*> have;
  for (LayoutObject* c = view_.firstChild(); c; c = c->nextSibling())
    if (c != rootBox && !(c->isPseudoElement() && c->pseudoKey().id != dom::PseudoId::Backdrop)) have.push_back(c);
  size_t i = 0;
  bool same = true;
  for (dom::Element* e : wanted) {
    if (i < have.size() && have[i]->isPseudoElement() && have[i]->node() == e) ++i;
    if (i >= have.size() || have[i] != e->layoutObject()) {
      same = false;
      break;
    }
    ++i;
  }
  same = same && i == have.size();
  if (!same) {
    // Everything goes before anything is attached: detaching an element also destroys the top-layer boxes of its
    // descendants, whose order in the list says nothing about nesting.
    std::vector<dom::Node*> owners;
    for (LayoutObject* o : have) {
      if (o->isPseudoElement()) destroyObject(*o);
      else if (o->node()) owners.push_back(o->node());
    }
    for (dom::Node* owner : owners)
      if (owner->layoutObject()) detachSubtree(*owner);
    for (dom::Element* e : wanted) detachSubtree(*e);  // it may have a box in its old place
    for (dom::Element* e : wanted) {
      AttachContext ctx;
      ctx.parent = &view_;
      attachStandardPseudo(*e, dom::PseudoId::Backdrop, ctx);
      attachingTopLayerElement_ = e;
      attachElement(*e, ctx);
      attachingTopLayerElement_ = nullptr;
    }
  }
  std::vector<LayoutBox*> boxes;
  for (dom::Element* e : wanted)
    if (LayoutObject* o = e->layoutObject(); o && o->isBox()) boxes.push_back(static_cast<LayoutBox*>(o));
  view_.setTopLayerBoxes(std::move(boxes));
  if (root) attachViewTransitionTree(*root);
}

// --- style changes ----------------------------------------------------------------------------------------------

// What depends on an element's style without being the element's box: its text children share its style object, its
// anonymous boxes inherit from it, its generated boxes have their own styles.
void LayoutTreeBuilder::refreshDerivedStyles(dom::Element& element, LayoutObject* object,
                                             const style::StyleDifference& diff) {
  const std::shared_ptr<const style::ComputedStyle>& s = element.computedStyle();
  for (dom::Node* c = dom::FlatTreeTraversal::firstChild(element); c; c = dom::FlatTreeTraversal::nextSibling(*c)) {
    if (!c->isTextNode()) continue;
    if (LayoutObject* t = c->layoutObject()) t->setStyle(s, diff);
  }
  // A generated box's anonymous descendants and generated text follow that box's style.
  std::function<void(LayoutObject&)> refreshAnonymous = [&](LayoutObject& parent) {
    for (LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) {
      if (c->isText() && !c->node()) {
        c->setStyle(parent.styleRef(), diff);
      } else if (c->isAnonymousBox()) {
        style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(parent.style());
        b.setDisplay(c->style().display());
        c->setStyle(b.build(), diff);
        refreshAnonymous(*c);
      }
    }
  };
  if (object) refreshAnonymous(*object);
  element.forEachPseudoElementData([&](const dom::PseudoKey& key, const auto&, LayoutObject*) {
    LayoutObject* o = element.pseudoElementLayoutObject(key);
    std::shared_ptr<const style::ComputedStyle> ps = element.pseudoElementStyle(key);
    if (o && !ps && key.id == dom::PseudoId::Marker) {  // not stored: resolved from what it is the marker of
      const auto& outer = key.parent ? element.pseudoElementStyle(*key.parent) : s;
      const LayoutObject* outerBox = key.parent ? element.pseudoElementLayoutObject(*key.parent) : nullptr;
      if (outer) ps = markerStyle(element, key, *outer);
      else if (outerBox) ps = markerStyle(element, key, outerBox->style());
    }
    if (!o || !ps) return;
    if (key.id == dom::PseudoId::FirstLetter) return;  // updateFirstLetter
    if (ps->isDisplayContents()) {  // its box is a plain inline: see attachPseudo
      style::ComputedStyleBuilder b = style::ComputedStyleBuilder::inheriting(*ps);
      b.setDisplay(style::EDisplay::Inline);
      o->setStyle(b.build(), diff);
    } else {
      o->setStyle(ps, diff);
    }
    refreshAnonymous(*o);
  });
}

// CSS Lists 3 §3: whether a marker of this element, or of one of its generated boxes, should now be there or not, or be
// another kind of box. The same decisions as attachElementContents and attachPseudo, through planMarker.
bool LayoutTreeBuilder::markersOutOfDate(dom::Element& element) const {
  const std::shared_ptr<const style::ComputedStyle>& s = element.computedStyle();
  if (!s || s->isDisplayNone()) return false;
  const dom::PseudoKey key(dom::PseudoId::Marker);
  if (const LayoutObject* object = element.layoutObject(); object && object->canHaveChildren()) {
    const LayoutObject* existing = element.pseudoElementLayoutObject(key);
    if (canHaveGeneratedChildren(element, *s) && styleIsListItem(*s)) {
      if (!markerIsCurrent(existing, planMarker(element, key, *s, *object))) return true;
    } else if (existing) {
      return true;
    }
  }
  bool stale = false;
  element.forEachPseudoElementData([&](const dom::PseudoKey& outer, const auto& stored, LayoutObject* box) {
    if (stale || !box || outer.id == dom::PseudoId::Marker) return;
    const dom::PseudoKey nested(dom::PseudoId::Marker, AtomicString(), &outer);
    const LayoutObject* existing = element.pseudoElementLayoutObject(nested);
    const style::ComputedStyle& itemStyle = stored ? *stored : box->style();
    if (styleIsListItem(itemStyle)) stale = !markerIsCurrent(existing, planMarker(element, nested, itemStyle, *box));
    else stale = existing != nullptr;
  });
  return stale;
}

void LayoutTreeBuilder::applyStyleChange(const style::StyleRecalcChange& change) {
  dom::Element* element = change.element;
  if (!element) return;
  const std::shared_ptr<const style::ComputedStyle>& s = element->computedStyle();
  LayoutObject* object = element->layoutObject();
  // The merged difference includes the generated boxes': a changed `content` or marker position rebuilds them too.
  // A -webkit-box that gains or loses its line clamp changes between flexbox and block flow, which have other children:
  // white space, floats, anonymous boxes (Blink's NeedsReattachLayoutTree).
  const bool clampChanged = s && object && styleIsLineClampedWebkitBox(object->style()) != styleIsLineClampedWebkitBox(*s);
  if (change.reattach || change.diff.reattach || (s && !object && !s->isDisplayNone() && !s->isDisplayContents()) ||
      clampChanged || markersOutOfDate(*element)) {
    detachSubtree(*element);
    if (element == view_.document().documentElement()) needsDocumentSync_ = true;  // no parent box to reconcile
    else reconcileFrom(*element);
    return;
  }
  if (!s) return;
  if (!object) {
    if (s->isDisplayContents()) refreshDerivedStyles(*element, nullptr, change.diff);
    return;
  }
  const bool wasInlineLevel = object->isInlineLevel(), wasOutOfFlow = object->isFloating() || object->isOutOfFlowPositioned();
  const bool collapseChanged = object->style().whiteSpaceCollapse() != s->whiteSpaceCollapse();
  object->setStyle(s, change.diff);
  refreshDerivedStyles(*element, object, change.diff);
  // A float or position change can turn a block-level child into a neutral one (CSS 2.1 §9.2.1.1, §9.5, §9.7), and the
  // white space around it may now produce a space or stop to. Likewise the white space inside on a `white-space` change.
  if (object->parent() && (wasInlineLevel != object->isInlineLevel() ||
                           wasOutOfFlow != (object->isFloating() || object->isOutOfFlowPositioned()))) {
    markChildListChanged(*object->parent());
    reconcileFrom(*element);
  }
  if (collapseChanged) reconcileBox(*element, *object, false, depthOf(*object));
  if (!change.diff.isEmpty()) updateFirstLetter(*element, *object);
}

void LayoutTreeBuilder::update(dom::Document& document, const std::vector<style::StyleRecalcChange>& changes) {
  if (!view_.firstChild() && !built_) return rebuildAll(document);
  // No style change, no DOM change since the last sync, no top layer and no child list waiting: the box tree is the one the
  // last update left, and so are the counters, quotes and marker texts CounterTree wrote into it. Every rendering update
  // and every forced layout (a wheel event's hit test, a scroll) comes here; CounterTree::update walks the whole document.
  const bool unchanged = changes.empty() && !needsDocumentSync_ && document.domTreeVersion() == syncedTreeVersion_ &&
                         document.topLayerElements().empty() && view_.topLayerBoxes().empty() && !view_.childListDirty_ &&
                         !view_.descendantChildListDirty_;
  topLayerElements_.clear();
  for (const auto& e : document.topLayerElements()) topLayerElements_.insert(e.get());
  for (const style::StyleRecalcChange& change : changes) applyStyleChange(change);
  if (needsDocumentSync_ || document.domTreeVersion() != syncedTreeVersion_) syncDocument(document);
  updateTopLayer(document);
  finish(!unchanged);
}

// --- end of an update -------------------------------------------------------------------------------------------

void LayoutTreeBuilder::markChildListChanged(LayoutObject& object) {
  object.childListDirty_ = true;
  if (object.isAnonymousBox() && object.parent()) object.parent()->childListDirty_ = true;
  for (LayoutObject* p = object.parent(); p && !p->descendantChildListDirty_; p = p->parent())
    p->descendantChildListDirty_ = true;
}

void LayoutTreeBuilder::flushChildLists(LayoutObject& object) {
  if (object.descendantChildListDirty_) {
    object.descendantChildListDirty_ = false;
    for (LayoutObject* c = object.firstChild(); c; c = c->nextSibling()) flushChildLists(*c);
  }
  if (object.childListDirty_) {
    object.childListDirty_ = false;
    normalizeChildList(object);
  }
}

void LayoutTreeBuilder::finish(bool countersMayHaveChanged) {
  flushChildLists(view_);
  if (countersMayHaveChanged) CounterTree::update(view_);
}

}  // namespace web::layout
