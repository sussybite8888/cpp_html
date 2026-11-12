// The mutable box tree (docs/design/layout.md §2): LayoutObject and its subclasses. Every object keeps a strong
// reference to its node and registers itself on it; destruction unregisters. Destroying or detaching an object
// marks its container chain for layout and clears their cached results, so no fragment reachable from
// LayoutView::rootFragment() points to a destroyed object (fragments keep raw LayoutObject pointers).
// Created by w0-layout; owned afterwards by layout-tree.
#pragma once

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "dom/element.h"
#include "dom/node.h"
#include "gfx/image.h"
#include "layout/geometry/logical.h"
#include "layout/layout_types.h"
#include "style/computed_style.h"
#include "style/types/box.h"

namespace web::dom {
class Text;
}

namespace web::layout {

class BlockBreakToken;
class ConstraintSpace;
class ForeignLayoutAlgorithm;
class LayoutBox;
class LayoutResult;
class LayoutView;
class PhysicalBoxFragment;
class ScrollableArea;
struct AnchorScrollData;

// CSS Display 3 §2.4: `list-item`, with the outer and inner types Chrome accepts next to it.
inline bool styleIsListItem(const style::ComputedStyle& s) {
  return s.display() == style::EDisplay::ListItem || s.displayForm() == style::EDisplayForm::InlineListItem ||
         s.displayForm() == style::EDisplayForm::InlineFlowRootListItem;
}

// CSS Overflow 4 §5 legacy line clamping: `display: -webkit-box; -webkit-box-orient: vertical; -webkit-line-clamp: N` is a
// block container that truncates, as in Blink (LayoutObject::CreateObject makes a LayoutBlockFlow of it), not a flexbox.
inline bool styleIsLineClampedWebkitBox(const style::ComputedStyle& s) {
  return (s.display() == style::EDisplay::WebkitBox || s.display() == style::EDisplay::WebkitInlineBox) && s.lineClamp() > 0 &&
         s.boxOrient() == style::EBoxOrient::Vertical;
}

enum class LayoutObjectKind : uint8_t { Text, Inline, Box, Replaced, ListMarker, View, Foreign };
enum class FormattingContextKind : uint8_t { Block, Flex, Grid, Table, TableRowGroup, TableRow, TableCell,
  TableColumn, Replaced, Fieldset, Frameset, MathML, Ruby, Foreign };

class LayoutObject {
 public:
  virtual ~LayoutObject();
  LayoutObject(const LayoutObject&) = delete;
  LayoutObject& operator=(const LayoutObject&) = delete;

  LayoutObjectKind kind() const { return kind_; }
  dom::Node* node() const { return node_.get(); }  // null for anonymous objects; the generating element for pseudos
  bool isAnonymous() const { return !node_; }
  const dom::PseudoKey& pseudoKey() const { return pseudoKey_; }  // ::before/::after/::marker... (id + argument)
  bool isPseudoElement() const { return !pseudoKey_.isNone(); }
  // A box the tree builder created without a node: block wrapper of inline content (CSS 2.1 §9.2.1.1), anonymous
  // flex or grid item, wrapper of a block inside an inline, or a table fixup box.
  bool isAnonymousBox() const { return !node_ && isBox(); }
  // The anonymous block that holds block-level children of a LayoutInline (LayoutNG block-in-inline, layout.md §3):
  // the inline stays one object and this box is a block-level item of the inline formatting context.
  bool isBlockInInline() const;
  const style::ComputedStyle& style() const { return *style_; }
  const std::shared_ptr<const style::ComputedStyle>& styleRef() const { return style_; }
  // ARCHITECTURE.md §8.2: maps the difference onto dirty bits (layout/reattach -> needsLayout + intrinsic sizes;
  // paint, text/color, composite, overflow, z-index -> needsPaint). A paint-only change keeps cached results.
  void setStyle(std::shared_ptr<const style::ComputedStyle>, const style::StyleDifference&);

  // Tree: the parent owns its children (intrusive doubly linked list).
  LayoutObject* parent() const { return parent_; }
  LayoutObject* firstChild() const { return firstChild_; }
  LayoutObject* lastChild() const { return lastChild_; }
  LayoutObject* previousSibling() const { return prev_; }
  LayoutObject* nextSibling() const { return next_; }
  void insertChild(std::unique_ptr<LayoutObject> child, LayoutObject* before);  // before == null appends
  std::unique_ptr<LayoutObject> removeChild(LayoutObject& child);
  // Pre-order traversal within `stayWithin` (null = whole tree).
  LayoutObject* nextInPreOrder(const LayoutObject* stayWithin = nullptr) const;
  LayoutObject* nextInPreOrderAfterChildren(const LayoutObject* stayWithin = nullptr) const;

  // Dirty bits (ARCHITECTURE.md §8.2).
  void setNeedsLayout();
  void setChildNeedsLayout();
  bool needsLayout() const { return needsLayout_; }
  bool childNeedsLayout() const { return childNeedsLayout_; }
  bool selfOrDescendantNeedsLayout() const { return needsLayout_ || childNeedsLayout_; }
  void clearNeedsLayout() { needsLayout_ = childNeedsLayout_ = false; }
  void setIntrinsicSizesDirty();
  bool intrinsicSizesDirty() const { return intrinsicSizesDirty_; }
  void clearIntrinsicSizesDirty() { intrinsicSizesDirty_ = false; }
  void setNeedsPaint() { needsPaint_ = true; }
  bool needsPaint() const { return needsPaint_; }
  void clearNeedsPaint() { needsPaint_ = false; }

  // Containing blocks (CSS 2.1 §10.1, Position 3 §2.1).
  LayoutBox* containingBlock() const;
  LayoutBox* containingBlockForAbsolutePosition() const;  // nearest positioned box (an inline's containing box)
  LayoutBox* containingBlockForFixedPosition() const;     // LayoutView unless transform/filter/contain/...
  // The nearest ancestor LayoutBox (the box whose fragments contain ours for in-flow content).
  LayoutBox* parentBox() const;

  bool isText() const { return kind_ == LayoutObjectKind::Text; }
  bool isInline() const { return kind_ == LayoutObjectKind::Inline; }  // a LayoutInline (span-like box)
  bool isBox() const { return kind_ != LayoutObjectKind::Text && kind_ != LayoutObjectKind::Inline &&
                              kind_ != LayoutObjectKind::Foreign; }
  bool isReplaced() const { return kind_ == LayoutObjectKind::Replaced; }
  bool isView() const { return kind_ == LayoutObjectKind::View; }
  bool isListMarker() const { return kind_ == LayoutObjectKind::ListMarker; }
  bool isForeign() const { return kind_ == LayoutObjectKind::Foreign; }
  bool isFloating() const;              // float != none, not out of flow, not the root
  // position: absolute | fixed (boxes only), and LayoutListMarker: an outside marker never takes part in the flow of
  // its list item, so every sibling walk, margin-collapsing path and inline run skips it (CSS Lists 3 §3.5). The block
  // algorithm that positions markers checks isListMarker() first; its containing block is the list item.
  bool isOutOfFlowPositioned() const;
  bool isFixedPositioned() const;
  bool isInlineLevel() const;           // CSS Display 3 §2.1 outer display inline (text is inline-level)
  bool isDocumentElement() const;
  // Text, <br> and replaced objects have no children in the box tree (their content is not boxes).
  bool canHaveChildren() const { return !isText() && !isReplaced(); }
  bool isLineBreak() const;  // the LayoutText of a <br>
  // Establishes the containing block for absolutely positioned descendants (CSS Position 3 §2.1).
  bool canContainAbsolutePositionObjects() const;
  bool canContainFixedPositionObjects() const;
  LayoutView& view() const;

 protected:
  LayoutObject(LayoutObjectKind, dom::Node*, std::shared_ptr<const style::ComputedStyle>,
               const dom::PseudoKey& pseudo = {});
  virtual void styleDidChange(const style::ComputedStyle* /*old*/) {}
  // Invalidates cached results of this object and of every container up to the root (destruction invariant).
  void markContainerChainForLayoutAndClearCaches();

 private:
  friend class LayoutTreeBuilder;
  void unregisterFromNode();
  LayoutObjectKind kind_;
  RefPtr<dom::Node> node_;
  dom::PseudoKey pseudoKey_;
  std::vector<std::unique_ptr<dom::PseudoKey>> pseudoKeyChain_;  // owned copies of pseudoKey_.parent chain
  std::shared_ptr<const style::ComputedStyle> style_;
  LayoutObject* parent_ = nullptr;
  LayoutObject* firstChild_ = nullptr;  // owned (released into raw pointers; deleted by the parent)
  LayoutObject* lastChild_ = nullptr;
  LayoutObject* prev_ = nullptr;
  LayoutObject* next_ = nullptr;
  bool needsLayout_ = true, childNeedsLayout_ = false, intrinsicSizesDirty_ = true, needsPaint_ = true;
  // Tree builder bookkeeping: this object's child list changed (normalize it) / some descendant's did.
  bool childListDirty_ = false, descendantChildListDirty_ = false;
};

// Margins, borders and padding helpers from style (CSS 2.1 §8).
class LayoutBoxModelObject : public LayoutObject {
 public:
  PhysicalBoxStrut borderWidths() const;  // 0 for none/hidden styles
  PhysicalBoxStrut paddingFor(LayoutUnit percentageBase) const;   // percentages against the CB inline size
  PhysicalBoxStrut marginsFor(LayoutUnit percentageBase) const;   // auto margins resolve to 0
  bool isPositioned() const { return style().position() != style::EPosition::Static; }
  bool isRelPositioned() const { return style().position() == style::EPosition::Relative; }
  bool isStickyPositioned() const { return style().position() == style::EPosition::Sticky; }

 protected:
  using LayoutObject::LayoutObject;
};

// Where an inline-level fragment lives (recorded by InlineLayoutAlgorithm).
struct InlineFragmentRef {
  const LayoutBox* containingBox = nullptr;  // the block container whose fragment holds the line box
  uint32_t fragmentIndex = 0;                // which fragment of that box (fragmentation)
  uint32_t lineIndex = 0;                    // index of the PhysicalLineBoxFragment among the box fragment's children
  uint32_t childIndex = 0;                   // index of the text fragment / inline box fragment inside the line box
};

class LayoutInline final : public LayoutBoxModelObject {
 public:
  LayoutInline(dom::Node*, std::shared_ptr<const style::ComputedStyle>, const dom::PseudoKey& = {});
  // Geometry lives in the line box fragments of the containing block, located through fragmentRefs().
  std::span<const InlineFragmentRef> fragmentRefs() const { return fragmentRefs_; }  // InlineBox fragments per line
  bool isFirstLineAnonymous() const { return false; }
  void clearFragmentRefs() { fragmentRefs_.clear(); }
  void addFragmentRef(const InlineFragmentRef& r) { fragmentRefs_.push_back(r); }

 private:
  std::vector<InlineFragmentRef> fragmentRefs_;
};

class LayoutText : public LayoutObject {
 public:
  // `node`: the Text node (registered as its layout object), the <br>/<wbr> element, or null for generated text.
  // A non-empty `pseudo` is the ::first-letter part of a split text: it names the Text node but does not register.
  LayoutText(dom::Node*, std::shared_ptr<const style::ComputedStyle>, String text, const dom::PseudoKey& pseudo = {});
  dom::Text* textNode() const;               // null for generated text (content: "x", markers)
  // The text this object lays out. layout-inline-breaking applies text-transform and -webkit-text-security while
  // collecting items, where it can keep the offset mapping; the tree holds the untransformed characters.
  const String& text() const { return text_; }
  void setText(String text, bool forceRelayout);
  // CSS Pseudo 4 §2.4 ::first-letter splits a Text node's characters between a first-letter part and this remainder
  // (Blink's LayoutTextFragment pair): text() starts at DOM offset textStartOffset() of textNode(). Zero otherwise.
  uint32_t textStartOffset() const { return textStartOffset_; }
  void setTextStartOffset(uint32_t offset) { textStartOffset_ = offset; }
  LayoutObject* firstLetterPart() const { return firstLetterPart_; }  // the first-letter box split off this text
  void setFirstLetterPart(LayoutObject* part) { firstLetterPart_ = part; }
  // The `content` item this generated text shows (counter(), counters(), quotes: CounterTree fills text()).
  const style::ContentItem* contentItem() const { return contentItem_.get(); }
  void setContentItem(const style::ContentItem& item) { contentItem_ = std::make_unique<style::ContentItem>(item); }
  bool isWhitespaceOnly() const;
  // Inline item range in the containing block's InlineItemsData (set by InlineNode).
  uint32_t firstItemIndex() const { return firstItemIndex_; }
  uint32_t itemCount() const { return itemCount_; }
  void setItemRange(uint32_t first, uint32_t count) { firstItemIndex_ = first; itemCount_ = count; }
  std::span<const InlineFragmentRef> fragmentRefs() const { return fragmentRefs_; }  // visual line order
  void clearFragmentRefs() { fragmentRefs_.clear(); }
  void addFragmentRef(const InlineFragmentRef& r) { fragmentRefs_.push_back(r); }
  // Generated text keeps the style of its pseudo-element; text of a DOM node follows its parent's style.

 private:
  String text_;
  uint32_t textStartOffset_ = 0;
  LayoutObject* firstLetterPart_ = nullptr;
  std::unique_ptr<style::ContentItem> contentItem_;
  uint32_t firstItemIndex_ = 0, itemCount_ = 0;
  std::vector<InlineFragmentRef> fragmentRefs_;
};

class LayoutAlgorithmData {
 public:
  virtual ~LayoutAlgorithmData() = default;
};

class LayoutBox : public LayoutBoxModelObject {
 public:
  LayoutBox(dom::Node*, std::shared_ptr<const style::ComputedStyle>, const dom::PseudoKey& = {});
  ~LayoutBox() override;

  virtual FormattingContextKind formattingContextKind() const;
  // BFC roots: floats, abspos, inline-block, overflow != visible/clip, flow-root, flex/grid items, table cells and
  // captions, contain: layout|paint, multicol, the root (CSS 2.1 §9.4.1, CSS Display 3 §2.3).
  bool establishesNewFormattingContext() const;
  bool isBlockContainer() const;
  bool hasInlineChildren() const;  // every in-flow child is inline-level (an inline formatting context)
  bool isScrollContainer() const;  // overflow-x or overflow-y is hidden|scroll|auto (CSS Overflow 3 §3) and not given to the viewport (§3.3)
  // A foreign box (SVG root, MathML) supplies its own algorithm; null for CSS boxes.
  virtual ForeignLayoutAlgorithm* foreignLayoutAlgorithm() const { return nullptr; }

  // Layout results and fragments (one per fragmentainer).
  const std::vector<RefPtr<const LayoutResult>>& layoutResults() const { return layoutResults_; }
  const PhysicalBoxFragment* firstFragment() const;
  const PhysicalBoxFragment* fragment(size_t index) const;
  void setLayoutResult(RefPtr<const LayoutResult>, size_t fragmentIndex);
  // Offset of fragment `fragmentIndex` inside its container's fragment (set by BoxFragmentBuilder when the parent
  // builds its fragment); with containerFragmentIndex this locates every box fragment in O(depth).
  PhysicalOffset offsetInContainerFragment(size_t fragmentIndex) const;
  size_t containerFragmentIndex(size_t fragmentIndex) const;
  const LayoutBox* fragmentContainer() const { return fragmentContainer_; }  // box whose fragment contains ours
  void setOffsetInContainerFragment(size_t fragmentIndex, PhysicalOffset, size_t containerFragmentIndex,
                                    const LayoutBox* container);
  const LayoutResult* cachedLayoutResult(const ConstraintSpace&, const BlockBreakToken*) const;
  void setCachedMeasureResult(RefPtr<const LayoutResult>);
  const LayoutResult* cachedMeasureResult(const ConstraintSpace&) const;
  void clearLayoutResults();

  // Intrinsic sizes cache (cleared by setIntrinsicSizesDirty).
  const std::optional<MinMaxSizesResult>& cachedMinMaxSizes(MinMaxSizesType) const;
  void setCachedMinMaxSizes(MinMaxSizesType, MinMaxSizesResult);
  void clearCachedMinMaxSizes() { minMax_[0].reset(); minMax_[1].reset(); }

  // Per-formatting-context data owned by the algorithm package (grid placement, table structure, flex cache).
  LayoutAlgorithmData* algorithmData() const { return algorithmData_.get(); }
  void setAlgorithmData(std::unique_ptr<LayoutAlgorithmData>);
  ScrollableArea* scrollableArea() const;  // non-null for scroll containers and the view
  // Static position recorded by the parent algorithm for out-of-flow boxes.
  const StaticPosition& staticPosition() const { return staticPosition_; }
  void setStaticPosition(const StaticPosition& p) { staticPosition_ = p; }
  // Anchor positioning: snapshotted scroll adjustment for an anchored box whose anchor is inside a scroller.
  const AnchorScrollData* anchorScrollData() const { return anchorScrollData_.get(); }
  void setAnchorScrollData(std::unique_ptr<AnchorScrollData>);

  // Border box size of the first fragment (zero before layout).
  PhysicalSize size() const;

 protected:
  LayoutBox(LayoutObjectKind, dom::Node*, std::shared_ptr<const style::ComputedStyle>, const dom::PseudoKey& = {});
  void styleDidChange(const style::ComputedStyle* old) override;

 private:
  struct FragmentLocation {
    PhysicalOffset offset;
    size_t containerFragmentIndex = 0;
  };
  std::vector<RefPtr<const LayoutResult>> layoutResults_;
  RefPtr<const LayoutResult> measureResult_;
  std::vector<FragmentLocation> locations_;
  const LayoutBox* fragmentContainer_ = nullptr;
  std::array<std::optional<MinMaxSizesResult>, 2> minMax_;
  std::unique_ptr<LayoutAlgorithmData> algorithmData_;
  std::unique_ptr<ScrollableArea> scrollableArea_;
  StaticPosition staticPosition_;
  std::unique_ptr<AnchorScrollData> anchorScrollData_;
  friend class LayoutObject;
};

class LayoutReplaced : public LayoutBox {
 public:
  enum class ReplacedKind : uint8_t { Image, Canvas, Video, IFrame, Embed, Object, Frame, FormControl, Other };
  LayoutReplaced(dom::Element*, std::shared_ptr<const style::ComputedStyle>, ReplacedKind);
  LayoutReplaced(std::shared_ptr<const style::ComputedStyle>, RefPtr<style::StyleImage>);  // anonymous: see below
  ReplacedKind replacedKind() const { return replacedKind_; }
  FormattingContextKind formattingContextKind() const override { return FormattingContextKind::Replaced; }
  // Natural size and ratio (CSS Images 3 §4); wave 0: 300x150 for canvas/iframe/video/embed/object, none otherwise.
  virtual gfx::IntrinsicSize intrinsicSize() const;
  virtual bool hasIntrinsicContent() const { return false; }

 protected:
  RefPtr<style::StyleImage> image_;

 private:
  ReplacedKind replacedKind_;
};

// An image from `content` or list-style-image (CSS Content 3 §2, CSS Lists 3 §3.1), or an element whose `content` is
// a single image (Blink's LayoutImage over StyleGeneratedImage). `image` is null until a StyleImage factory exists.
class LayoutGeneratedImage final : public LayoutReplaced {
 public:
  LayoutGeneratedImage(std::shared_ptr<const style::ComputedStyle> style, RefPtr<style::StyleImage> image)
      : LayoutReplaced(std::move(style), std::move(image)) {}
  LayoutGeneratedImage(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style,
                       RefPtr<style::StyleImage> image);
  const RefPtr<style::StyleImage>& image() const { return image_; }
  gfx::IntrinsicSize intrinsicSize() const override;
  bool hasIntrinsicContent() const override { return image_ != nullptr; }
};

// The box of an outside ::marker (CSS Lists 3 §3.5), always the first child of its list item, generated children
// inside: its text (what markerText() returns) or a LayoutGeneratedImage. Inside markers are LayoutInlines with the
// same children. Which ordinal and text it shows is computed by CounterTree in tree order.
class LayoutListMarker final : public LayoutBox {
 public:
  LayoutListMarker(dom::Element& listItem, std::shared_ptr<const style::ComputedStyle>, const dom::PseudoKey&);
  String markerText() const;
  RefPtr<style::StyleImage> markerImage() const;
  bool isSymbolMarker() const;  // disc, circle, square, disclosure-*: painted as a shape, not a glyph
  void setMarkerText(String t) { markerText_ = std::move(t); }

 private:
  String markerText_;
};

}  // namespace web::layout
