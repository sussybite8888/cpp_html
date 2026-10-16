// Wave-0 stubs of counters and markers (no counter tree, no markers yet). Created by w0-layout; replaced by
// layout-tree.
#include "layout/counters/counters.h"

namespace web::layout {

void CounterTree::update(LayoutView&) {}
String counterText(const LayoutObject&, const AtomicString&, const AtomicString&, const String&) { return String(); }
String markerTextFor(const LayoutObject&) { return String(); }

}  // namespace web::layout
