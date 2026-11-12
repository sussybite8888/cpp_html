// Box tree operations, dirty bits and containing blocks (docs/design/layout.md §2). Created by w0-layout; owned
// afterwards by layout-tree.
#include "layout/layout_object.h"
#include "layout/forms/form_control_layout.h"
#include "layout/replaced/replaced_sizing.h"

#include "dom/character_data.h"
#include "dom/document.h"
#include "layout/layout_result.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/counters/counter_style.h"
#include "layout/scroll/scrollable_area.h"
#include "style/types/box.h"

namespace web::layout {

LayoutObject::LayoutObject(LayoutObjectKind kind, dom::Node* node, std::shared_ptr<const style::ComputedStyle> style,
                           const dom::PseudoKey& pseudo)
    : kind_(kind), node_(node), pseudoKey_(pseudo),
      style_(style ? std::move(style) : style::ComputedStyle::initialStyle()) {
  // The key's parent chain is borrowed by dom::PseudoKey; keep owned copies so nested pseudos stay valid.
  dom::PseudoKey* tail = &pseudoKey_;
  while (tail->parent) {
    pseudoKeyChain_.push_back(std::make_unique<dom::PseudoKey>(*tail->parent));
    tail->parent = pseudoKeyChain_.back().get();
    tail = pseudoKeyChain_.back().get();
  }
  if (!node_) return;
  if (isPseudoElement() && node_->isElementNode())
    static_cast<dom::Element&>(*node_).setPseudoElementLayoutObject(pseudoKey_, this);
  else if (!isPseudoElement())
    node_->setLayoutObject(this);
}

LayoutObject::~LayoutObject() {
  // No recursion: a child's children are spliced into this list before the child is deleted, so a script-built tree
  // of any depth is destroyed on a flat stack.
  while (LayoutObject* child = firstChild_) {
    firstChild_ = child->next_;
    if (child->firstChild_) {
      child->lastChild_->next_ = firstChild_;
      firstChild_ = child->firstChild_;
      child->firstChild_ = child->lastChild_ = nullptr;
    }
    child->parent_ = nullptr;
    delete child;
  }
  unregisterFromNode();
}

void LayoutObject::unregisterFromNode() {
  if (!node_) return;
  if (isPseudoElement()) {
    if (node_->isElementNode()) {
      auto& element = static_cast<dom::Element&>(*node_);
      if (element.pseudoElementLayoutObject(pseudoKey_) == this)
        element.setPseudoElementLayoutObject(pseudoKey_, nullptr);
    }
  } else if (node_->layoutObject() == this) {
    node_->setLayoutObject(nullptr);
  }
}

namespace {
bool transformChanged(const style::ComputedStyle& a, const style::ComputedStyle& b) {
  for (css::PropertyId id : {css::PropertyId::Transform, css::PropertyId::Translate, css::PropertyId::Rotate, css::PropertyId::Scale,
                             css::PropertyId::TransformOrigin, css::PropertyId::TransformBox, css::PropertyId::Perspective})
    if (!style::propertyEqual(id, a, b)) return true;
  return false;
}

// Whether the box or anything inside it is an anchor (CSS Anchor Positioning 1 §2): a box anchored to it follows its transformed
// border box, which only a layout of the anchored box finds out.
bool containsAnchorName(const LayoutObject& root) {
  for (const LayoutObject* o = &root; o; o = o->nextInPreOrder(&root))
    if (!o->style().anchorName().empty()) return true;
  return false;
}
}  // namespace

void LayoutObject::setStyle(std::shared_ptr<const style::ComputedStyle> style, const style::StyleDifference& diff) {
  if (!style) return;
  std::shared_ptr<const style::ComputedStyle> old = std::move(style_);
  style_ = std::move(style);
  // A change from one transform to another is no layout, but an anchored box positions itself by the transformed anchor.
  const bool anchorMoved = old && !diff.layout && !diff.reattach && !diff.positionedMovementOnly && transformChanged(*old, *style_) &&
                           containsAnchorName(*this);
  if (diff.reattach || diff.layout || diff.positionedMovementOnly || anchorMoved) setNeedsLayout();
  if (diff.reattach || diff.layout) setIntrinsicSizesDirty();
  if (diff.paint || diff.textOrColor || diff.composite || diff.visualOverflow || diff.zIndex) setNeedsPaint();
  styleDidChange(old.get());
}

void LayoutObject::insertChild(std::unique_ptr<LayoutObject> owned, LayoutObject* before) {
  LayoutObject* child = owned.release();
  DCHECK(!child->parent_);
  child->parent_ = this;
  if (before && before->parent_ == this) {
    child->next_ = before;
    child->prev_ = before->prev_;
    if (before->prev_) before->prev_->next_ = child;
    else firstChild_ = child;
    before->prev_ = child;
  } else {
    child->prev_ = lastChild_;
    if (lastChild_) lastChild_->next_ = child;
    else firstChild_ = child;
    lastChild_ = child;
  }
  child->setNeedsLayout();
  markContainerChainForLayoutAndClearCaches();
}

std::unique_ptr<LayoutObject> LayoutObject::removeChild(LayoutObject& child) {
  DCHECK(child.parent_ == this);
  if (child.prev_) child.prev_->next_ = child.next_;
  else firstChild_ = child.next_;
  if (child.next_) child.next_->prev_ = child.prev_;
  else lastChild_ = child.prev_;
  child.parent_ = child.prev_ = child.next_ = nullptr;
  if (child.isBox()) static_cast<LayoutBox&>(child).fragmentContainer_ = nullptr;
  // Destruction invariant (layout.md §2): no cached fragment of an ancestor may keep pointing at `child`.
  markContainerChainForLayoutAndClearCaches();
  return std::unique_ptr<LayoutObject>(&child);
}

LayoutObject* LayoutObject::nextInPreOrder(const LayoutObject* stayWithin) const {
  return firstChild_ ? firstChild_ : nextInPreOrderAfterChildren(stayWithin);
}

LayoutObject* LayoutObject::nextInPreOrderAfterChildren(const LayoutObject* stayWithin) const {
  for (const LayoutObject* o = this; o && o != stayWithin; o = o->parent_)
    if (o->next_) return o->next_;
  return nullptr;
}

void LayoutObject::setNeedsLayout() {
  needsLayout_ = true;
  setChildNeedsLayout();
}

void LayoutObject::setChildNeedsLayout() {
  // Always to the root: boxes that were never laid out (children of replaced elements, ...) keep stale bits, so an
  // early stop could leave an ancestor clean.
  for (LayoutObject* p = parent_; p; p = p->parent_) p->childNeedsLayout_ = true;
}

void LayoutObject::setIntrinsicSizesDirty() {
  for (LayoutObject* o = this; o; o = o->parent_) {
    o->intrinsicSizesDirty_ = true;
    if (o->isBox() || o->isView()) static_cast<LayoutBox*>(o)->clearCachedMinMaxSizes();
  }
}

void LayoutObject::markContainerChainForLayoutAndClearCaches() {
  for (LayoutObject* o = this; o; o = o->parent_) {
    o->needsLayout_ = true;
    o->childNeedsLayout_ = true;
    if (o->isBox()) {
      static_cast<LayoutBox*>(o)->clearLayoutResults();
      static_cast<LayoutBox*>(o)->clearCachedMinMaxSizes();
    }
  }
}

LayoutBox* LayoutObject::parentBox() const {
  for (LayoutObject* p = parent_; p; p = p->parent_)
    if (p->isBox()) return static_cast<LayoutBox*>(p);
  return nullptr;
}

// CSS 2.1 §10.1: in-flow boxes use the nearest block container ancestor; absolute and fixed boxes the nearest
// positioned / fixed-containing ancestor (CSS Position 3 §2.1).
LayoutBox* LayoutObject::containingBlock() const {
  if (isBox() && style().position() == style::EPosition::Fixed && !isView()) return containingBlockForFixedPosition();
  if (isBox() && style().position() == style::EPosition::Absolute && !isView())
    return containingBlockForAbsolutePosition();
  return parentBox();
}

// An inline containing block yields the box containing its fragments (the OOF candidate records the inline).
LayoutBox* LayoutObject::containingBlockForAbsolutePosition() const {
  for (LayoutObject* p = parent_; p; p = p->parent_)
    if (p->canContainAbsolutePositionObjects()) return p->isBox() ? static_cast<LayoutBox*>(p) : p->parentBox();
  return &view();
}
LayoutBox* LayoutObject::containingBlockForFixedPosition() const {
  for (LayoutObject* p = parent_; p; p = p->parent_)
    if (p->canContainFixedPositionObjects()) return p->isBox() ? static_cast<LayoutBox*>(p) : p->parentBox();
  return &view();
}

bool LayoutObject::canContainFixedPositionObjects() const {
  if (isView()) return true;
  if (isText()) return false;
  // CSS Transforms 1 §2 (transform, individual transforms, perspective, preserve-3d), Filter Effects 1 §3, CSS
  // Containment 2 §3.2/§3.3 (layout, paint), will-change. An inline box is a containing block only for what its
  // transform applies to, and transforms do not apply to non-replaced inlines (Blink: the same check).
  const style::ComputedStyle& s = style();
  const bool transformable = !isInline();
  if (transformable && (!s.transform().operations().empty() || s.translate() || s.rotate() || s.scale() ||
                        s.perspective() || s.transformStyle() == style::ETransformStyle::Preserve3d))
    return true;
  if (!s.filter().empty() || !s.backdropFilter().empty() || s.willChange().createsContainingBlock) return true;
  const style::ContainFlags contain = style::containFlags(s);
  return !isInline() && (contain.layout || contain.paint);
}

bool LayoutObject::canContainAbsolutePositionObjects() const {
  return !isText() && (isView() || style().position() != style::EPosition::Static || canContainFixedPositionObjects());
}
bool LayoutObject::isOutOfFlowPositioned() const {
  return isListMarker() || (isBox() && !isView() && style().hasOutOfFlowPosition());
}
// Blink: an anonymous block in an inline. The anonymous inline-table made for a stray table part is no block (anon-inline-parent).
bool LayoutObject::isBlockInInline() const {
  return isAnonymousBox() && parent_ && parent_->isInline() && style().display() == style::EDisplay::Block;
}
bool LayoutObject::isLineBreak() const {
  static const AtomicString kBr("br");
  return isText() && node_ && node_->isElementNode() && static_cast<const dom::Element&>(*node_).localName() == kBr;
}
bool LayoutObject::isFixedPositioned() const {
  return isBox() && !isView() && style().position() == style::EPosition::Fixed;
}

bool LayoutObject::isFloating() const {
  if (!isBox() || isView() || isOutOfFlowPositioned() || !style().isFloating() || isDocumentElement()) return false;
  // CSS Flexbox 1 §4 / Grid 2 §6: float does not apply to flex and grid items.
  // An anonymous parent does not count: one in a flex container is on its way out (normalizeFlexOrGridItems).
  LayoutBox* p = parentBox();
  while (p && p->isAnonymousBox()) p = p->parentBox();
  return !p || (p->formattingContextKind() != FormattingContextKind::Flex &&
                p->formattingContextKind() != FormattingContextKind::Grid);
}

bool LayoutObject::isInlineLevel() const {
  if (isText() || isInline()) return true;  // a LayoutInline whatever its display (ruby-text, a marker in an inline)
  if (isView() || isFloating() || isOutOfFlowPositioned()) return false;
  return style().isInlineLevel();
}

bool LayoutObject::isDocumentElement() const {
  return node_ && !isPseudoElement() && node_.get() == node_->document().documentElement();
}

LayoutView& LayoutObject::view() const {
  const LayoutObject* o = this;
  while (o->parent_) o = o->parent_;
  DCHECK(o->isView());
  return const_cast<LayoutView&>(static_cast<const LayoutView&>(*o));
}

// --- LayoutBoxModelObject ------------------------------------------------------------------------------------

PhysicalBoxStrut LayoutBoxModelObject::borderWidths() const {
  const style::ComputedStyle& s = style();
  auto width = [](float w, style::EBorderStyle st) {
    return st == style::EBorderStyle::None || st == style::EBorderStyle::Hidden ? LayoutUnit() : LayoutUnit(w);
  };
  return {width(s.borderTopWidth(), s.borderTopStyle()), width(s.borderRightWidth(), s.borderRightStyle()),
          width(s.borderBottomWidth(), s.borderBottomStyle()), width(s.borderLeftWidth(), s.borderLeftStyle())};
}

PhysicalBoxStrut LayoutBoxModelObject::paddingFor(LayoutUnit b) const { return computePhysicalPadding(style(), b); }
PhysicalBoxStrut LayoutBoxModelObject::marginsFor(LayoutUnit b) const { return computePhysicalMargins(style(), b); }

// --- LayoutInline / LayoutText ---------------------------------------------------------------------------------

LayoutInline::LayoutInline(dom::Node* node, std::shared_ptr<const style::ComputedStyle> style,
                           const dom::PseudoKey& pseudo)
    : LayoutBoxModelObject(LayoutObjectKind::Inline, node, std::move(style), pseudo) {}

LayoutText::LayoutText(dom::Node* node, std::shared_ptr<const style::ComputedStyle> style, String text,
                       const dom::PseudoKey& pseudo)
    : LayoutObject(LayoutObjectKind::Text, node, std::move(style), pseudo), text_(std::move(text)) {}

dom::Text* LayoutText::textNode() const {
  return node() && node()->isTextNode() ? static_cast<dom::Text*>(node()) : nullptr;
}

void LayoutText::setText(String text, bool forceRelayout) {
  if (!forceRelayout && text == text_) return;
  text_ = std::move(text);
  setNeedsLayout();
  setIntrinsicSizesDirty();
}

bool LayoutText::isWhitespaceOnly() const {
  for (char16_t c : text_.view())
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return false;
  return true;
}

// --- LayoutBox ---------------------------------------------------------------------------------------------------

LayoutBox::LayoutBox(dom::Node* node, std::shared_ptr<const style::ComputedStyle> style, const dom::PseudoKey& pseudo)
    : LayoutBox(LayoutObjectKind::Box, node, std::move(style), pseudo) {}

LayoutBox::LayoutBox(LayoutObjectKind kind, dom::Node* node, std::shared_ptr<const style::ComputedStyle> style,
                     const dom::PseudoKey& pseudo)
    : LayoutBoxModelObject(kind, node, std::move(style), pseudo) {
  LayoutBox::styleDidChange(nullptr);
}

LayoutBox::~LayoutBox() = default;

namespace {
bool overflowScrolls(const style::ComputedStyle& s) {
  using style::EOverflow;
  auto scrolls = [](EOverflow o) { return o == EOverflow::Hidden || o == EOverflow::Scroll || o == EOverflow::Auto; };
  return scrolls(s.overflowX()) || scrolls(s.overflowY());
}
}  // namespace

// The area is made for any box whose own overflow scrolls; scrollableArea() answers only while the box is a scroll container,
// which depends on the parent and the root's style (CSS Overflow 3 §3.3: <body> gives its overflow to the viewport), neither of
// which is known when the box is built or changes with the box's own style.
void LayoutBox::styleDidChange(const style::ComputedStyle*) {
  const bool wants = isView() || overflowScrolls(style());
  if (wants && !scrollableArea_) scrollableArea_ = std::make_unique<ScrollableArea>(*this);
  else if (!wants) scrollableArea_.reset();
}

ScrollableArea* LayoutBox::scrollableArea() const {
  return isView() || isScrollContainer() ? scrollableArea_.get() : nullptr;
}

// CSS Display 3 §2: the inner display type selects the formatting context.
FormattingContextKind LayoutBox::formattingContextKind() const {
  using style::EDisplay;
  if (styleIsLineClampedWebkitBox(style())) return FormattingContextKind::Block;
  switch (style().display()) {
    case EDisplay::Flex: case EDisplay::InlineFlex: case EDisplay::WebkitBox: case EDisplay::WebkitInlineBox:
      return FormattingContextKind::Flex;
    case EDisplay::Grid: case EDisplay::InlineGrid: return FormattingContextKind::Grid;
    case EDisplay::Table: case EDisplay::InlineTable: return FormattingContextKind::Table;
    case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup: case EDisplay::TableFooterGroup:
      return FormattingContextKind::TableRowGroup;
    case EDisplay::TableRow: return FormattingContextKind::TableRow;
    case EDisplay::TableCell: return FormattingContextKind::TableCell;
    case EDisplay::TableColumn: case EDisplay::TableColumnGroup: return FormattingContextKind::TableColumn;
    case EDisplay::Math: return FormattingContextKind::MathML;
    case EDisplay::Ruby: return FormattingContextKind::Ruby;
    default: break;
  }
  if (node() && node()->isElementNode() && !isPseudoElement()) {
    const auto& e = static_cast<const dom::Element&>(*node());
    if (e.isHTMLElement() && e.localName() == AtomicString("fieldset")) return FormattingContextKind::Fieldset;
    // Form controls share the Fieldset context kind: forms/ sizes them (layoutFieldset hands them to layoutFormControl).
    if (e.isHTMLElement() && formControlHasOwnLayout(e)) return FormattingContextKind::Fieldset;
    if (e.isHTMLElement() && e.localName() == AtomicString("frameset")) return FormattingContextKind::Frameset;
  }
  return FormattingContextKind::Block;
}

bool LayoutBox::establishesNewFormattingContext() const {
  if (isView() || isDocumentElement() || isFloating() || isOutOfFlowPositioned() || isReplaced()) return true;
  const style::ComputedStyle& s = style();
  using style::EDisplay;
  switch (s.display()) {
    case EDisplay::InlineBlock: case EDisplay::FlowRoot: case EDisplay::TableCell: case EDisplay::TableCaption:
    case EDisplay::WebkitBox: case EDisplay::WebkitInlineBox:  // also the one with a line clamp, which is a block flow
      return true;
    default: break;
  }
  if (formattingContextKind() != FormattingContextKind::Block) return true;
  if (isScrollContainer()) return true;
  if (LayoutBox* p = parentBox()) {
    FormattingContextKind pk = p->formattingContextKind();
    if (pk == FormattingContextKind::Flex || pk == FormattingContextKind::Grid) return true;  // flex/grid items
  }
  const style::ContainFlags contain = style::containFlags(s);
  if (contain.layout || contain.paint) return true;  // CSS Containment 2 §3.2, §3.3
  return s.columnCount().has_value() || !s.columnWidth().isAuto();  // CSS Multicol 1 §2
}

bool LayoutBox::isBlockContainer() const {
  FormattingContextKind k = formattingContextKind();
  return !isReplaced() && (k == FormattingContextKind::Block || k == FormattingContextKind::TableCell ||
                           k == FormattingContextKind::Fieldset);
}

bool LayoutBox::hasInlineChildren() const {
  bool anyInline = false;
  for (LayoutObject* c = firstChild(); c; c = c->nextSibling()) {
    if (c->isFloating() || c->isOutOfFlowPositioned()) continue;
    if (!c->isInlineLevel()) return false;
    anyInline = true;
  }
  return anyInline;
}

// CSS Overflow 3 §3.3: a <body> whose overflow went to the viewport is not a scroll container (nor a clip).
bool LayoutBox::isScrollContainer() const {
  return !isView() && overflowScrolls(style()) && !overflowPropagatesToViewport(*this);
}

const PhysicalBoxFragment* LayoutBox::firstFragment() const { return fragment(0); }

const PhysicalBoxFragment* LayoutBox::fragment(size_t index) const {
  return index < layoutResults_.size() && layoutResults_[index] ? &layoutResults_[index]->fragment() : nullptr;
}

void LayoutBox::setLayoutResult(RefPtr<const LayoutResult> result, size_t index) {
  if (index == 0) layoutResults_.clear();
  if (layoutResults_.size() <= index) layoutResults_.resize(index + 1);
  layoutResults_[index] = std::move(result);
}

PhysicalOffset LayoutBox::offsetInContainerFragment(size_t i) const {
  return i < locations_.size() ? locations_[i].offset : PhysicalOffset();
}
size_t LayoutBox::containerFragmentIndex(size_t i) const {
  return i < locations_.size() ? locations_[i].containerFragmentIndex : 0;
}

void LayoutBox::setOffsetInContainerFragment(size_t index, PhysicalOffset offset, size_t containerIndex,
                                             const LayoutBox* container) {
  if (locations_.size() <= index) locations_.resize(index + 1);
  locations_[index] = {offset, containerIndex};
  fragmentContainer_ = container;
}

const LayoutResult* LayoutBox::cachedLayoutResult(const ConstraintSpace& space, const BlockBreakToken* token) const {
  if (needsLayout() || childNeedsLayout() || token) return nullptr;
  if (space.cacheSlot() == CacheSlot::Measure) return cachedMeasureResult(space);
  if (layoutResults_.size() != 1 || !layoutResults_[0]) return nullptr;
  return layoutResults_[0]->constraintSpace() == space ? layoutResults_[0].get() : nullptr;
}

void LayoutBox::setCachedMeasureResult(RefPtr<const LayoutResult> r) { measureResult_ = std::move(r); }

const LayoutResult* LayoutBox::cachedMeasureResult(const ConstraintSpace& space) const {
  if (needsLayout() || childNeedsLayout() || !measureResult_) return nullptr;
  return measureResult_->constraintSpace() == space ? measureResult_.get() : nullptr;
}

void LayoutBox::clearLayoutResults() {
  layoutResults_.clear();
  measureResult_ = nullptr;
}
const std::optional<MinMaxSizesResult>& LayoutBox::cachedMinMaxSizes(MinMaxSizesType t) const {
  return minMax_[static_cast<size_t>(t)];
}
void LayoutBox::setCachedMinMaxSizes(MinMaxSizesType t, MinMaxSizesResult r) { minMax_[static_cast<size_t>(t)] = r; }
void LayoutBox::setAlgorithmData(std::unique_ptr<LayoutAlgorithmData> d) { algorithmData_ = std::move(d); }
void LayoutBox::setAnchorScrollData(std::unique_ptr<AnchorScrollData> d) { anchorScrollData_ = std::move(d); }
PhysicalSize LayoutBox::size() const { return firstFragment() ? firstFragment()->size() : PhysicalSize(); }

// --- LayoutReplaced / LayoutListMarker ------------------------------------------------------------------------

LayoutReplaced::LayoutReplaced(dom::Element* element, std::shared_ptr<const style::ComputedStyle> style,
                               ReplacedKind kind)
    : LayoutBox(LayoutObjectKind::Replaced, element, std::move(style)), replacedKind_(kind) {}

LayoutReplaced::LayoutReplaced(std::shared_ptr<const style::ComputedStyle> style, RefPtr<style::StyleImage> image)
    : LayoutBox(LayoutObjectKind::Replaced, nullptr, std::move(style)), image_(std::move(image)),
      replacedKind_(ReplacedKind::Image) {}

LayoutGeneratedImage::LayoutGeneratedImage(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style,
                                           RefPtr<style::StyleImage> image)
    : LayoutReplaced(&element, std::move(style), ReplacedKind::Image) {
  image_ = std::move(image);
}

gfx::IntrinsicSize LayoutGeneratedImage::intrinsicSize() const {
  return image_ ? image_->intrinsicSize(style().effectiveZoom()) : gfx::IntrinsicSize();
}

// CSS Images 3 §4, HTML §15.4: natural size and ratio of the element's content (replaced/replaced_sizing.cpp).
gfx::IntrinsicSize LayoutReplaced::intrinsicSize() const { return replacedNaturalSize(*this); }

LayoutListMarker::LayoutListMarker(dom::Element& listItem, std::shared_ptr<const style::ComputedStyle> style,
                                   const dom::PseudoKey& key)
    : LayoutBox(LayoutObjectKind::ListMarker, &listItem, std::move(style), key) {}

String LayoutListMarker::markerText() const { return markerText_; }
RefPtr<style::StyleImage> LayoutListMarker::markerImage() const { return style().listStyleImage(); }
bool LayoutListMarker::isSymbolMarker() const {
  return style().contentData().isNormal() && !style().listStyleImage() && isSymbolListStyle(style().listStyleType());
}

}  // namespace web::layout
