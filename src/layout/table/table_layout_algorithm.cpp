// Wave-0 stub of the table (CSS Tables 3 §3-§5) entry points: block flow fallback (docs/design/layout.md §15).
// Created by w0-layout; replaced by layout-table.
#include "layout/layout_algorithm.h"
#include "layout/table/table_layout_algorithm.h"

namespace web::layout {

WEB_LAYOUT_BLOCK_FLOW_FALLBACK(Table)
WEB_LAYOUT_BLOCK_FLOW_FALLBACK(TableRowGroup)
WEB_LAYOUT_BLOCK_FLOW_FALLBACK(TableRow)
WEB_LAYOUT_BLOCK_FLOW_FALLBACK(TableCell)

}  // namespace web::layout
