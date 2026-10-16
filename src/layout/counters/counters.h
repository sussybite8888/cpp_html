// CSS Lists 3 counters, quotes and list marker text with CSS Counter Styles 3 (docs/design/layout.md §3).
// Declared by w0-layout; owned by layout-tree.
#pragma once

#include "base/atomic_string.h"
#include "base/string.h"

namespace web::layout {

class LayoutObject;
class LayoutView;

class CounterTree {
 public:
  static void update(LayoutView&);  // recomputes counters and quote depths in tree order (CSS Lists 3 §4.5)
};
// counter()/counters() text for `object` in a predefined or @counter-style style (CSS Lists 3 §4.6).
String counterText(const LayoutObject& object, const AtomicString& counterName, const AtomicString& counterStyle,
                   const String& separator = String());
String markerTextFor(const LayoutObject& listItem);  // ::marker text with its suffix (CSS Lists 3 §3.3)

}  // namespace web::layout
