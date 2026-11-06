// Inline items, their immutable container InlineItemsData and the DOM <-> text-content OffsetMapping
// (docs/design/layout.md §10). Created by w0-layout; owned afterwards by layout-inline-breaking.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "fonts/shaper.h"
#include "gfx/writing_mode.h"
#include "layout/inline/shape_result_view.h"

namespace web::dom {
class Node;
}
namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class LayoutObject;
class BreakOpportunities;

struct InlineItem {
  enum class Type : uint8_t { Text, Control, AtomicInline, OpenTag, CloseTag, Floating, OutOfFlowPositioned,
    ListMarker, BidiControl, InitialLetterBox, BlockInInline, OpenRubyColumn, CloseRubyColumn, RubyLinePlaceholder };
  // CSS Text 3 §4.1.1: whether a collapsible space at the end of this item collapses with the next text.
  enum CollapseType : uint8_t {
    NotCollapsible,      // ends with something a following space does not collapse with
    Collapsible,         // ends with a collapsible space (a forced break pretends to, see items_builder.cpp)
    Collapsed,           // its trailing space was removed by a segment break rule or the end of the block
    OpaqueToCollapsing,  // collapsing looks through this item (tags, bidi controls, floats, out-of-flow)
  };
  Type type = Type::Text;
  LayoutObject* object = nullptr;
  uint32_t startOffset = 0, endOffset = 0;  // in InlineItemsData::textContent
  uint8_t bidiLevel = 0;
  unicode::Script script = unicode::Script::Common;  // of the item's first script run; the shape result has them all
  const style::ComputedStyle* style = nullptr;
  std::shared_ptr<const fonts::ShapeResult> shapeResult;  // Text items
  std::shared_ptr<const GlyphFontRuns> fontRuns;          // of shapeResult; null when it uses one font
  std::shared_ptr<const TextPositions> positions;         // of shapeResult
  // isEmptyItem: a line holding only such items is empty (CSS 2.1 §9.4.2). isBlockLevel: floats, out-of-flow and text
  // that collapsed away, which do not stop the block from collapsing through (layout-block-sizing).
  bool isEmptyItem = false, isBlockLevel = false, shouldCreateBoxFragment = false, isSymbolMarker = false;
  uint8_t endCollapseType = NotCollapsible;
  bool isEndCollapsibleNewline = false;  // the collapsible space run at the end held a segment break
  bool isForcedBreak = false;            // a preserved line feed or <br>: Control item holding U+000A
  // U+200B: a <wbr> (isEmptyItem false), or an opportunity that collapsing a space would lose (isEmptyItem true).
  bool isGeneratedBreak = false;
  bool isEmptyTextCombine = false;  // `text-combine-upright` text that was all spaces: no text, its box still takes 1em
  uint32_t length() const { return endOffset - startOffset; }
  gfx::TextDirection direction() const { return bidiLevel & 1 ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr; }
};

// DOM (Text node, offset) <-> text-content offsets (Blink's OffsetMapping). Units of one object are consecutive and in
// DOM order; together they cover the object's DOM characters and its characters of the text content.
class OffsetMapping {
 public:
  enum class UnitType : uint8_t {
    Identity,   // one DOM code unit to one text-content code unit
    Collapsed,  // DOM code units removed by white-space processing
    Variable,   // text-transform or -webkit-text-security changed the length: mapped as a whole
  };
  struct Unit {
    UnitType type = UnitType::Identity;
    const LayoutObject* object = nullptr;
    const dom::Node* node = nullptr;  // null for generated text
    uint32_t domStart = 0, domEnd = 0, contentStart = 0, contentEnd = 0;
    // First and last DOM offsets that map to text-content offset `offset` in [contentStart, contentEnd].
    uint32_t firstDomOffset(uint32_t offset) const;
    uint32_t lastDomOffset(uint32_t offset) const;
  };

  std::optional<uint32_t> textContentOffset(const dom::Node&, uint32_t domOffset) const;
  struct DomPosition {
    const dom::Node* node;
    uint32_t offset;
  };
  DomPosition domPosition(uint32_t textContentOffset, bool preferAfter) const;
  std::pair<uint32_t, uint32_t> textContentRange(const LayoutObject&) const;
  const std::vector<Unit>& units() const { return units_; }
  // DOM offset inside `object` of text-content offset `contentOffset` (clamped to the object's range). `preferAfter`
  // takes the end of a collapsed run the offset sits on, otherwise its start.
  uint32_t domOffsetFor(const LayoutObject&, uint32_t contentOffset, bool preferAfter) const;

  // The DOM view of a text fragment, as Blink's LayoutText::GetTextBoxInfo (what DOMSnapshot textBoxes report and the
  // layout JSON compares): one piece per unit that is not collapsed, clamped to [contentStart, contentEnd). A text with
  // a length-changing transform is reported as the reference probes it, see offset_mapping.cpp.
  struct TextBoxPiece {
    uint32_t contentStart, contentEnd, domStart, domEnd;
  };
  std::vector<TextBoxPiece> textBoxPieces(const LayoutObject&, uint32_t contentStart, uint32_t contentEnd) const;

 private:
  friend class OffsetMappingBuilder;
  struct Range {
    uint32_t first = 0, count = 0;
  };
  Range rangeFor(const LayoutObject&) const;
  String text_;  // the text content
  std::vector<Unit> units_;
  std::unordered_map<const LayoutObject*, Range> objects_;
  std::unordered_map<const dom::Node*, std::vector<Range>> nodes_;
};

struct InlineItemsData final : RefCounted<InlineItemsData> {  // immutable once built; held as RefPtr<const ...>
  String textContent;                                         // white space processed, text-transformed
  std::vector<InlineItem> items;
  std::unique_ptr<OffsetMapping> offsetMapping;
  // Keep the items' `style` pointers valid: a rebuilt tree may replace an object's style while old fragments live on.
  std::vector<std::shared_ptr<const style::ComputedStyle>> styles;
  std::shared_ptr<const style::ComputedStyle> blockStyle;  // the block's style, or its ::first-line style
  // Script runs of the text content, by end offset (Blink's RunSegmenter over the whole text, so Common characters take
  // the script around them across items). Empty: all Latin, as Blink treats Latin-1 text.
  struct ScriptSegment {
    uint32_t end;
    unicode::Script script;
  };
  std::vector<ScriptSegment> scriptSegments;
  String language;                                             // of the block, for line-break (see languageOf)
  gfx::TextDirection baseDirection = gfx::TextDirection::Ltr;  // of the first paragraph (the block's, or P2/P3)
  bool isBidiEnabled = false;  // some item is not at the paragraph level, or the paragraph is RTL
  bool hasUnicodeBidiPlainText = false;
  bool isEmptyInline = true;   // no item generates a line box (CSS 2.1 §9.4.2)
  bool isBlockLevel = true;    // only floats, out-of-flow boxes and text that collapsed away
  uint32_t firstContentItem = 0;  // the first item that makes a line box: lines before it are empty
  bool hasFloats = false, hasForcedBreak = false, hasBlockInInline = false, hasClonedDecorations = false;
  // Memos filled during line breaking; they are functions of the immutable data above.
  mutable std::map<uint64_t, std::shared_ptr<const BreakOpportunities>> breakOpportunities;
  struct TextWrapMemo {
    int32_t availableRaw = -1;     // the available inline size (raw LayoutUnit) it was computed for
    int32_t balancedRaw = -1;      // text-wrap: balance: the narrower width to break at; -1: not applicable
    // text-wrap: pretty: the width to break the line starting at a text offset at (raw LayoutUnit), sorted.
    std::vector<std::pair<uint32_t, int32_t>> prettyLines;
  };
  mutable std::optional<TextWrapMemo> textWrapMemo;
};

}  // namespace web::layout
