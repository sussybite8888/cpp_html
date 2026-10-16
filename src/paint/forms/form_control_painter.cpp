// FormControlPainter (docs/design/paint.md §4). Wave-0 stub: native-appearance controls are painted by
// paint-replaced-forms, which owns this directory; returning false lets CSS painting apply.
#include "paint/painters.h"

namespace web::paint {

bool FormControlPainter::paint(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&) {
  return false;
}

}  // namespace web::paint
