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

// Blink CanHaveGeneratedChildren: text controls and a <select> drawn by the platform keep ::before and ::after out of
// their inner boxes; other inputs (checkbox, button) do generate them.
bool canHaveGeneratedChildren(const dom::Element& e, const style::ComputedStyle& s) {
  if (e.namespaceURI() != htmlNamespace()) return true;
  static const AtomicString kTextarea("textarea"), kSelect("select"), kInput("input");
  if (e.localName() == kTextarea) return false;
  if (e.localName() == kSelect) return s.appearance() == style::EAppearance::BaseSelect;
  if (e.localName() == kInput) {
    const auto* input = dynamic_cast<const html::HTMLInputElement*>(&e);
    return !input || !html::forms::isTextInputType(input->inputType());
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
bool isTrailingPseudoOf(const LayoutObject& o, const dom::Node& node) {
  return o.isPseudoElement() && o.node() == &node && o.pseudoKey().id != dom::PseudoId::Marker &&
         o.pseudoKey().id != dom::PseudoId::Before && o.pseudoKey().id != dom::PseudoId::ScrollButton;
}
// Generated objects are managed by reattach, not by the cursor: step over any that the walk meets.
LayoutObject* skipPseudos(LayoutObject* o, const LayoutObject& parent, const dom::Node& node) {
  while (o && o->isPseudoElement() && !o->isText() && !isTrailingPseudoOf(*o, node)) o = nextLogical(*o, parent);
  return o;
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
        cursor = skipPseudos(cursor, *ctx.parent, node);
        moveToCursor(*object, ctx, cursor);
        syncLogicalText(text, static_cast<LayoutText&>(*object));
        ctx.prevInFlow = object;
      } else if (rendered) {
        cursor = skipPseudos(cursor, *ctx.parent, node);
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
        if (object == cursor) cursor = nextLogical(*object, *ctx.parent);
        detachSubtree(element);
      }
      continue;
    }
    if (s->isDisplayContents()) {
      if (object) {  // no longer has a box of its own
        if (object == cursor) cursor = nextLogical(*object, *ctx.parent);
        detachSubtree(element);
      }
      if (!element.isReplacedElement() && ctx.depth < kMaxTreeDepth) {
        ++ctx.depth;
        reconcileChildren(element, ctx, cursor, deep);
        --ctx.depth;
      }
      continue;
    }
    cursor = skipPseudos(cursor, *ctx.parent, node);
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
  LayoutObject* cursor = skipPseudos(firstLogical(object), object, element);
  // prevInFlow starts after the generated boxes in front of the flat-tree children.
  for (LayoutObject* o = firstLogical(object); o && o != cursor; o = nextLogical(*o, object))
    if (!o->isFloating() && !o->isOutOfFlowPositioned()) ctx.prevInFlow = o;
  reconcileChildren(element, ctx, cursor, deep);
  // Whatever the walk did not claim no longer belongs here (slot reassignment, nodes that left the flat tree).
  while (cursor && !isTrailingPseudoOf(*cursor, element)) {
    LayoutObject* stale = cursor;
    cursor = nextLogical(*cursor, object);
    if (stale->isPseudoElement() && !stale->isText()) continue;
    if (stale->node()) detachSubtree(*stale->node());
    else destroyObject(*stale);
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
  if (&element == element.document().documentElement() || inTopLayer(element)) return;
  LayoutObject* parent = layoutParentFor(element);
  if (!parent || parent->isView()) return;
  reconcileBox(static_cast<dom::Element&>(*parent->node()), *parent, false, depthOf(*parent));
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
    attachElement(*root, ctx);
  }
  const std::vector<LayoutBox*> topLayer = view_.topLayerBoxes();
  for (LayoutBox* box : topLayer)
    if (box->node()) reconcileBox(static_cast<dom::Element&>(*box->node()), *box, true, 1);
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
    for (LayoutObject* o : have) {
      if (o->isPseudoElement()) destroyObject(*o);
    }
    for (LayoutObject* c = view_.firstChild(); c;) {
      LayoutObject* next = c->nextSibling();
      if (c != rootBox && !c->isPseudoElement() && c->node()) detachSubtree(*c->node());
      c = next;
    }
    for (dom::Element* e : wanted) {
      detachSubtree(*e);  // it may have a box in its old place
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
    const auto& ps = element.pseudoElementStyle(key);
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

void LayoutTreeBuilder::applyStyleChange(const style::StyleRecalcChange& change) {
  dom::Element* element = change.element;
  if (!element) return;
  const std::shared_ptr<const style::ComputedStyle>& s = element->computedStyle();
  LayoutObject* object = element->layoutObject();
  // The merged difference includes the generated boxes': a changed `content` or marker position rebuilds them too.
  if (change.reattach || change.diff.reattach || (s && !object && !s->isDisplayNone() && !s->isDisplayContents())) {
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
  object->setStyle(s, change.diff);
  // A float or position change can turn a block-level child into a neutral one (CSS 2.1 §9.2.1.1, §9.5, §9.7).
  if (object->parent() && (wasInlineLevel != object->isInlineLevel() ||
                           wasOutOfFlow != (object->isFloating() || object->isOutOfFlowPositioned())))
    markChildListChanged(*object->parent());
  refreshDerivedStyles(*element, object, change.diff);
  if (!change.diff.isEmpty()) updateFirstLetter(*element, *object);
}

void LayoutTreeBuilder::update(dom::Document& document, const std::vector<style::StyleRecalcChange>& changes) {
  if (!view_.firstChild() && !built_) return rebuildAll(document);
  topLayerElements_.clear();
  for (const auto& e : document.topLayerElements()) topLayerElements_.insert(e.get());
  for (const style::StyleRecalcChange& change : changes) applyStyleChange(change);
  if (needsDocumentSync_ || document.domTreeVersion() != syncedTreeVersion_) syncDocument(document);
  updateTopLayer(document);
  finish();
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

void LayoutTreeBuilder::finish() {
  flushChildLists(view_);
  CounterTree::update(view_);
}

}  // namespace web::layout
