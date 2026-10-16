// Table layout declarations (CSS Tables 3, docs/design/layout.md §11). The entry points are in layout_algorithm.h;
// this header carries the per-table structure the table package caches on the box. Created by w0-layout; owned
// afterwards by layout-table.
#pragma once

#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"

namespace web::layout {

// Column structure cached on the table box (LayoutBox::algorithmData()); fields are added by layout-table.
class TableAlgorithmData final : public LayoutAlgorithmData {};

}  // namespace web::layout
