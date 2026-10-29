// Selection state and the setSelectionRange / setRangeText algorithms of text controls (HTML §4.10.18.6.x). Pure
// functions over (state, value); HTMLInputElement and HTMLTextAreaElement keep the state. Owner: html-forms-dom.
#pragma once

#include "base/exception_state.h"
#include "base/string.h"

namespace web::html {

enum class SelectionDirection : uint8_t { None, Forward, Backward };
enum class SelectionMode : uint8_t { Select, Start, End, Preserve };

struct TextSelection {
  unsigned start = 0, end = 0;
  SelectionDirection direction = SelectionDirection::None;
};

const char* selectionDirectionName(SelectionDirection d);
SelectionDirection parseSelectionDirection(const String& s);

// §4.10.18.6.x "set the selection range": clamps to `length`, collapses end below start.
void applySelectionRange(TextSelection& sel, unsigned length, unsigned start, unsigned end, SelectionDirection direction);
// §4.10.18.6.x setRangeText(): returns the new value; IndexSizeError into `es` when end < start.
String applySetRangeText(TextSelection& sel, const String& value, const String& replacement, unsigned start, unsigned end,
                         SelectionMode mode, ExceptionState& es);

}  // namespace web::html
