#include "html/forms/text_selection.h"

#include <algorithm>

namespace web::html {

// HTML §4.10.18.8 "APIs for the text control selections": selectionDirection, setSelectionRange() and setRangeText().
const char* selectionDirectionName(SelectionDirection d) {
  return d == SelectionDirection::Forward ? "forward" : d == SelectionDirection::Backward ? "backward" : "none";
}
SelectionDirection parseSelectionDirection(const String& s) {
  if (s == "forward") return SelectionDirection::Forward;
  if (s == "backward") return SelectionDirection::Backward;
  return SelectionDirection::None;
}

// §4.10.18.8 setSelectionRange(): clamp end to the value length, start to end, then set the direction.
void applySelectionRange(TextSelection& sel, unsigned length, unsigned start, unsigned end, SelectionDirection direction) {
  end = std::min(end, length);
  start = std::min(start, end);
  sel = {start, end, direction};
}

// §4.10.18.8 setRangeText(): replace [start, end) and update the selection per the SelectionMode
// (select, start, end, preserve).
String applySetRangeText(TextSelection& sel, const String& value, const String& replacement, unsigned start, unsigned end,
                         SelectionMode mode, ExceptionState& es) {
  if (end < start) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The provided end value is less than the start value.");
    return value;
  }
  unsigned length = static_cast<unsigned>(value.length());
  start = std::min(start, length);
  end = std::min(end, length);
  unsigned selStart = sel.start, selEnd = sel.end;
  String result = value.substring(0, start) + replacement.view() + value.substring(end).view();
  unsigned newEnd = start + static_cast<unsigned>(replacement.length());
  int delta = static_cast<int>(replacement.length()) - static_cast<int>(end - start);
  switch (mode) {
    case SelectionMode::Select: selStart = start, selEnd = newEnd; break;
    case SelectionMode::Start: selStart = selEnd = start; break;
    case SelectionMode::End: selStart = selEnd = newEnd; break;
    case SelectionMode::Preserve:
      // The selection start/end move with the text that stays in place.
      if (selStart > end) selStart = static_cast<unsigned>(static_cast<int>(selStart) + delta);
      else if (selStart > start) selStart = start;
      if (selEnd > end) selEnd = static_cast<unsigned>(static_cast<int>(selEnd) + delta);
      else if (selEnd > start) selEnd = newEnd;
      break;
  }
  applySelectionRange(sel, static_cast<unsigned>(result.length()), selStart, selEnd, mode == SelectionMode::Preserve ? sel.direction : SelectionDirection::None);
  return result;
}

}  // namespace web::html
