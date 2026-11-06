// Anonymous table box fixup (CSS Tables 3 §3.1, CSS 2.1 §17.2.1), called by the layout tree builder on every child list that
// changed, after the block/inline separation. Declared by w0-layout; owned by layout-table.
#pragma once

namespace web::layout {

class LayoutBox;
class LayoutTreeBuilder;

// Wraps misparented table-internal children of `parent` in anonymous table / row group / row / cell boxes, and undoes what is
// no longer needed of earlier wrapping. Idempotent. It changes nothing above `parent` except that a block-in-inline wrapper may
// become an anonymous inline-table and get siblings; it destroys nothing but anonymous descendants of `parent`.
void fixupTableChildren(LayoutTreeBuilder&, LayoutBox& parent);

}  // namespace web::layout
