// ScrollPainter (docs/design/paint.md §4 Scrollbars). Scrollbars are never painted headless (--hide-scrollbars,
// ARCHITECTURE.md §15); interactive macOS overlay scrollbars are added by browser-interactive-web in the Overlay
// phase. Scroll clips and offsets themselves are ClipNodes/ScrollNodes built in property_trees.cpp.
#include "paint/painters.h"

namespace web::paint {

void ScrollPainter::paintOverlay(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintContext&) {}

}  // namespace web::paint
