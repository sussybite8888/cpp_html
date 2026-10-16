// Inline items, their immutable container InlineItemsData and the DOM <-> text-content OffsetMapping
// (docs/design/layout.md §10). Created by w0-layout; owned afterwards by layout-inline-items.
#pragma once

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "fonts/shaper.h"

namespace web::dom {
class Node;
}
namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class LayoutObject;

struct InlineItem {
  enum class Type : uint8_t { Text, Control, AtomicInline, OpenTag, CloseTag, Floating, OutOfFlowPositioned,
    ListMarker, BidiControl, InitialLetterBox, BlockInInline, OpenRubyColumn, CloseRubyColumn, RubyLinePlaceholder };
  Type type = Type::Text;
  LayoutObject* object = nullptr;
  uint32_t startOffset = 0, endOffset = 0;  // in InlineItemsData::textContent
  uint8_t bidiLevel = 0;
  unicode::Script script = unicode::Script::Common;
  const style::ComputedStyle* style = nullptr;
  std::shared_ptr<const fonts::ShapeResult> shapeResult;  // Text items
  bool isEmptyItem = false, isBlockLevel = false, shouldCreateBoxFragment = false, isSymbolMarker = false;
  uint8_t endCollapseType = 0;
  uint32_t length() const { return endOffset - startOffset; }
};

// DOM (Text node, offset) <-> text-content offsets (identity, collapsed white space, generated text).
class OffsetMapping {
 public:
  std::optional<uint32_t> textContentOffset(const dom::Node&, uint32_t domOffset) const;
  struct DomPosition {
    const dom::Node* node;
    uint32_t offset;
  };
  DomPosition domPosition(uint32_t textContentOffset, bool preferAfter) const;
  std::pair<uint32_t, uint32_t> textContentRange(const LayoutObject&) const;

  // Building (InlineNode): one unit per LayoutText; contentOffsets[i] is the text-content offset of DOM offset
  // domStart + i (size = DOM length + 1), monotonic non-decreasing.
  struct Unit {
    const LayoutObject* object = nullptr;
    const dom::Node* node = nullptr;  // null for generated text
    uint32_t domStart = 0;
    std::vector<uint32_t> contentOffsets;
  };
  void appendUnit(Unit u) { units_.push_back(std::move(u)); }
  const std::vector<Unit>& units() const { return units_; }
  // DOM offset inside `object` of text-content offset `contentOffset` (clamped to the object's range).
  uint32_t domOffsetFor(const LayoutObject&, uint32_t contentOffset, bool preferAfter) const;

 private:
  const Unit* unitFor(const LayoutObject&) const;
  std::vector<Unit> units_;
};

struct InlineItemsData final : RefCounted<InlineItemsData> {  // immutable once built; held as RefPtr<const ...>
  String textContent;                                          // white space processed, text-transformed
  std::vector<InlineItem> items;
  std::unique_ptr<OffsetMapping> offsetMapping;
};

}  // namespace web::layout
