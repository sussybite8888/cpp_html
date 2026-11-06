// Collects the items of an inline formatting context (Blink's InlineItemsBuilder): text content after CSS Text 3 §4.1.1
// white-space processing, §2.1 text-transform and -webkit-text-security, bidi control characters for unicode-bidi (CSS
// Writing Modes 4 §2.2), and the offset mapping.
#pragma once

#include <string>
#include <vector>

#include "layout/inline/inline_item.h"
#include "layout/inline/items/offset_mapping_builder.h"

namespace web::layout {

class LayoutBox;
class LayoutInline;
class LayoutText;

// The language of a text: its style's locale, and while the `lang` attribute does not reach that (reported as a
// contract change), the element's inherited language (HTML §3.2.6.2).
String languageOf(const LayoutObject&);

class InlineItemsBuilder {
 public:
  explicit InlineItemsBuilder(InlineItemsData& data) : data_(data) {}

  void enterBlock(const style::ComputedStyle&);
  void exitBlock();
  void appendText(LayoutText&);
  void enterInline(LayoutInline&);
  void exitInline(LayoutObject&);
  void appendAtomicInline(LayoutObject&);
  void appendInitialLetterBox(LayoutObject&);
  void appendFloating(LayoutObject&);
  void appendOutOfFlowPositioned(LayoutObject&);
  void appendListMarker(LayoutObject&);
  void appendBlockInInline(LayoutObject&);
  // Moves the text and the mapping into the data and computes the data's summary flags.
  void finish();

 private:
  // The characters of a LayoutText after text-transform and security, with what they map to (null: one to one).
  struct VariableUnit {
    uint32_t contentStart, contentEnd, domStart, domEnd;
  };
  struct Source {
    StringView text;
    const std::vector<VariableUnit>* variables = nullptr;
    size_t nextVariable = 0;
  };
  struct BidiContext {
    LayoutObject* object;
    char16_t enter, exit;
  };

  InlineItem& addItem(InlineItem::Type, uint32_t start, uint32_t end, LayoutObject*);
  InlineItem& appendOpaque(InlineItem::Type, char16_t, LayoutObject*);
  InlineItem& appendOpaque(InlineItem::Type, LayoutObject*);
  void enterBidi(LayoutObject*, char16_t enter, char16_t exit);
  void exitBidi(LayoutObject*);
  void appendEmptyTextItem(LayoutText&);
  void appendCollapseWhitespace(Source&, uint32_t start, uint32_t end, LayoutText&);
  void appendPreserveWhitespace(Source&, LayoutText&);
  void appendPreserveNewline(Source&, LayoutText&);
  void appendForcedBreak(LayoutObject&);
  void appendForcedBreakCollapseWhitespace(LayoutObject&);
  void appendBreakOpportunity(LayoutObject&);
  void appendGeneratedBreakOpportunity(LayoutObject&);
  void appendSourceRange(Source&, uint32_t from, uint32_t to);
  void mapSourceRange(Source&, uint32_t from, uint32_t to, bool keep);
  InlineItem* lastItemToCollapseWith();
  void removeTrailingCollapsibleSpace(InlineItem&);
  void removeTrailingCollapsibleSpaceIfExists();
  void restoreTrailingCollapsibleSpace(InlineItem&);
  void restoreTrailingCollapsibleSpaceIfRemoved();
  bool shouldRemoveNewline(uint32_t spaceIndex, StringView after, size_t afterIndex) const;
  void applyTextTransformAndSecurity(const LayoutText&, String& text, std::vector<VariableUnit>& variables) const;

  InlineItemsData& data_;
  std::u16string text_;
  OffsetMappingBuilder mapping_;
  std::vector<BidiContext> bidiContext_;
  size_t collapseItem_ = 0, collapseScanEnd_ = 0;  // lastItemToCollapseWith: 1 + its result, how far it has looked
};

// Whether U+0020, U+000A, U+000D or U+0009: what CSS Text 3 §4.1.1 collapses (Blink's IsCollapsibleSpace).
inline bool isCollapsibleSpace(char16_t c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

}  // namespace web::layout
