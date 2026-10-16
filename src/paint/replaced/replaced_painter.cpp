// ReplacedPainter (docs/design/paint.md §4). Wave-0 stub: replaced content (images, canvas bitmaps, video posters,
// child frames, embed/object fallbacks) is painted by paint-replaced-forms, which owns this directory; the box's
// background and borders are already painted by BoxPainter.
#include "paint/painters.h"

namespace web::paint {

void ReplacedPainter::paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&) {}

}  // namespace web::paint
