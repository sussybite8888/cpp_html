// Immutable physical fragments (docs/design/layout.md §6, LayoutNG's NGPhysicalFragment family). Fragments never
// store a style: style() always reads the layout object's current style, so a paint-only style change that reuses a
// cached LayoutResult paints the new style. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "layout/fragment/break_token.h"
#include "layout/geometry/logical.h"
#include "layout/inline/inline_item.h"
#include "layout/inline/shape_result_view.h"
#include "layout/layout_types.h"

namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class AnchorQuery;
class LayoutObject;
class LayoutText;
struct FragmentExtensionData;

class PhysicalFragment : public RefCounted<PhysicalFragment> {
 public:
  enum class Type : uint8_t { Box, LineBox, Text };
  ~PhysicalFragment() override;
  Type type() const { return type_; }
  PhysicalSize size() const { return size_; }
  // Always layoutObject()->style() (the first-line style for first-line fragments). Line boxes have no object and
  // return the containing block's style.
  const style::ComputedStyle& style() const;
  const LayoutObject* layoutObject() const { return object_; }  // null for line boxes (raw; layout.md §2 invariant)
  bool isFirstLineStyle() const { return isFirstLineStyle_; }
  bool isBox() const { return type_ == Type::Box; }
  bool isLineBox() const { return type_ == Type::LineBox; }
  bool isText() const { return type_ == Type::Text; }

 protected:
  PhysicalFragment(Type t, const LayoutObject* o, PhysicalSize s, bool firstLine)
      : object_(o), size_(s), type_(t), isFirstLineStyle_(firstLine) {}
  const LayoutObject* object_;
  PhysicalSize size_;
  Type type_;
  bool isFirstLineStyle_;
};

struct PhysicalFragmentLink {
  RefPtr<const PhysicalFragment> fragment;
  PhysicalOffset offset;
};

class PhysicalBoxFragment final : public PhysicalFragment {
 public:
  enum class BoxType : uint8_t { Normal, InlineBox /* span-like, per line */, AtomicInline, Floating,
                                 OutOfFlowPositioned, BlockFlowRoot, ColumnBox, PageBox, RenderedLegend };
  struct Init {
    const LayoutObject* object = nullptr;
    PhysicalSize size;
    BoxType boxType = BoxType::Normal;
    std::vector<PhysicalFragmentLink> children;
    PhysicalBoxStrut borders, padding;
    std::optional<LayoutUnit> firstBaseline, lastBaseline;
    PhysicalRect scrollableOverflow, inkOverflow;
    RefPtr<const BlockBreakToken> breakToken;
    bool isFirstForNode = true, isLastForNode = true, hasLayer = false, isFormattingContextRoot = false,
         isMonolithic = false, isFirstLineStyle = false, isHiddenForPaint = false;
    std::unique_ptr<AnchorQuery> anchorQuery;
    std::unique_ptr<FragmentExtensionData> extensionData;
  };
  static RefPtr<const PhysicalBoxFragment> create(Init init);
  ~PhysicalBoxFragment() override;

  BoxType boxType() const { return d_.boxType; }
  const std::vector<PhysicalFragmentLink>& children() const { return d_.children; }
  const PhysicalBoxStrut& borders() const { return d_.borders; }
  const PhysicalBoxStrut& padding() const { return d_.padding; }
  std::optional<LayoutUnit> firstBaseline() const { return d_.firstBaseline; }
  std::optional<LayoutUnit> lastBaseline() const { return d_.lastBaseline; }
  PhysicalRect scrollableOverflow() const { return d_.scrollableOverflow; }  // in this fragment's coordinate space
  PhysicalRect inkOverflow() const { return d_.inkOverflow; }
  const BlockBreakToken* breakToken() const { return d_.breakToken.get(); }
  bool isFirstForNode() const { return d_.isFirstForNode; }
  bool isLastForNode() const { return d_.isLastForNode; }
  bool hasLayer() const { return d_.hasLayer; }
  bool isFormattingContextRoot() const { return d_.isFormattingContextRoot; }
  bool isMonolithic() const { return d_.isMonolithic; }
  // Past a `-webkit-line-clamp` point (CSS Overflow 4 §5): laid out for the scrollable overflow, not painted.
  bool isHiddenForPaint() const { return d_.isHiddenForPaint; }
  const AnchorQuery* anchorQuery() const { return d_.anchorQuery.get(); }  // anchors in this subtree (§6.2)
  const FragmentExtensionData* extensionData() const { return d_.extensionData.get(); }
  bool isInlineBox() const { return d_.boxType == BoxType::InlineBox; }
  PhysicalRect borderBoxRect() const { return {{}, size_}; }
  PhysicalRect paddingBoxRect() const;
  PhysicalRect contentBoxRect() const;

 private:
  explicit PhysicalBoxFragment(Init&& init);
  Init d_;
};

class PhysicalLineBoxFragment final : public PhysicalFragment {
 public:
  struct Init {
    const LayoutObject* containingBlock = nullptr;  // for style(); not exposed as layoutObject()
    PhysicalSize size;
    std::vector<PhysicalFragmentLink> children;
    FontHeight metrics;
    TextDirection baseDirection = TextDirection::Ltr;
    bool hasPropagatedDescendants = false, isFirstLine = false;
  };
  static RefPtr<const PhysicalLineBoxFragment> create(Init init);
  const std::vector<PhysicalFragmentLink>& children() const { return d_.children; }  // text, inline boxes, atomics
  FontHeight metrics() const { return d_.metrics; }                                   // ascent/descent of the line
  TextDirection baseDirection() const { return d_.baseDirection; }
  bool hasPropagatedDescendants() const { return d_.hasPropagatedDescendants; }
  const LayoutObject* containingBlockObject() const { return d_.containingBlock; }

 private:
  explicit PhysicalLineBoxFragment(Init&& init);
  Init d_;
};

class PhysicalTextFragment final : public PhysicalFragment {
 public:
  enum class TextType : uint8_t { Normal, Symbol /* list marker */, Generated, FlowControl /* <br>, tab */ };
  struct Init {
    const LayoutText* text = nullptr;
    PhysicalSize size;
    RefPtr<const InlineItemsData> itemsData;
    uint32_t startOffset = 0, endOffset = 0;
    ShapeResultView shape;
    TextType textType = TextType::Normal;
    FontHeight metrics;
    bool isHyphenated = false, isEllipsis = false, isFirstLine = false;
  };
  static RefPtr<const PhysicalTextFragment> create(Init init);
  const LayoutText& layoutText() const;
  uint32_t startOffset() const { return d_.startOffset; }  // in InlineItemsData::textContent
  uint32_t endOffset() const { return d_.endOffset; }
  const ShapeResultView& shape() const { return d_.shape; }  // glyph sub-range of a shared fonts::ShapeResult
  TextType textType() const { return d_.textType; }
  bool isHyphenated() const { return d_.isHyphenated; }
  bool isEllipsis() const { return d_.isEllipsis; }
  FontHeight metrics() const { return d_.metrics; }  // primary font ascent/descent
  // Valid for the fragment's lifetime: the fragment keeps its InlineItemsData alive.
  StringView text() const;
  const RefPtr<const InlineItemsData>& itemsData() const { return d_.itemsData; }
  const style::ComputedStyle* itemStyle() const;  // the style of the inline item the fragment is cut from, null when unknown

 private:
  explicit PhysicalTextFragment(Init&& init);
  Init d_;
};

}  // namespace web::layout
