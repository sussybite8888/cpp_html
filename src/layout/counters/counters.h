// CSS Lists 3 counters, quotes and list marker text with CSS Counter Styles 3 (docs/design/layout.md §3).
// Declared by w0-layout; owned by layout-tree.
#pragma once

#include "base/atomic_string.h"
#include "base/string.h"
#include "layout/counters/counter_style.h"
#include "style/computed_style.h"

namespace web::layout {

class LayoutObject;
class LayoutView;

class CounterTree {
 public:
  // Recomputes counters, list item ordinals and quote depths in tree order (CSS Lists 3 §4.5, CSS Content 3 §3.2) and
  // writes the text of every ::marker and every counter() / counters() / quote object. A no-op for a tree without any.
  static void update(LayoutView&);
};
// counter() or (with a non-null separator) counters() text for `object` in a predefined or @counter-style style
// (CSS Lists 3 §4.6), as seen after the object's own counter properties were applied. Walks the document: a query API.
String counterText(const LayoutObject& object, const AtomicString& counterName, const AtomicString& counterStyle,
                   const String& separator = String());
String markerTextFor(const LayoutObject& listItem);  // ::marker text with its suffix (CSS Lists 3 §3.3)
// CSS Content 3 §2.1: the alternative text of a generated box's `content` (`content: url(x) / "alt" counter(n)`).
// Not rendered; for accessibility and a reader of the box tree.
String contentAltText(const LayoutObject& generatedBox);
// The quotes of an element's style for a nesting depth; `quotes: auto` uses Chrome's language table with the locale.
String quoteTextFor(const style::ComputedStyle&, const AtomicString& locale, size_t depth, bool open);

}  // namespace web::layout
