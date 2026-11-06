// CSS Text 3 §7.3 text-align: justify, §8.4 expansion opportunities: spreads free space over a line's opportunities by
// giving its text results new advances (Blink's ApplyJustification and ShapeResultSpacing). Owned by
// layout-inline-lines.
#pragma once

#include "layout/inline/line_info.h"

namespace web::layout {

// Justifies `line` into `space`, the room left on it. False: there is nothing to justify and it aligns to the start.
bool applyJustification(LayoutUnit space, StringView textContent, LineInfo& line);
// The end of what is justified: the end of the visible text, before preserved spaces that hang.
uint32_t endOffsetForJustify(StringView textContent, const LineInfo& line);

// Blink's Character::IsCJKIdeographOrSymbol.
bool isCjkIdeographOrSymbol(uint32_t codePoint);

}  // namespace web::layout
