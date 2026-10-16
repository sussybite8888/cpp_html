// Anonymous table box fixup (CSS Tables 3 §3.1), called by the layout tree builder. Declared by w0-layout; owned
// by layout-table.
#pragma once

namespace web::layout {

class LayoutBox;
class LayoutTreeBuilder;

// Wraps misparented table-internal children of `parent` in anonymous table / row group / row / cell boxes.
void fixupTableChildren(LayoutTreeBuilder&, LayoutBox& parent);

}  // namespace web::layout
