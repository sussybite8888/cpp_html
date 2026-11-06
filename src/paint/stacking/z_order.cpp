// CSS 2.1 Appendix E steps 3, 8 and 9: stacked descendants are painted by the nearest ancestor stacking context in
// z-index order; ties keep tree order (Blink's PaintLayerStackingNode::RebuildZOrderLists).
#include "paint/stacking/z_order.h"

#include <algorithm>
#include <vector>

#include "paint/paint_layer.h"

namespace web::paint {

namespace {

void collect(const PaintLayer& layer, std::vector<PaintLayer*>& neg, std::vector<PaintLayer*>& zero,
             std::vector<PaintLayer*>& pos) {
  for (PaintLayer* child : layer.children()) {
    if (child->isInTopLayer()) continue;   // CSS Position 4: outside every stacking context's lists
    if (child->isStacked()) {
      if (child->zIndex() < 0) neg.push_back(child);
      else if (child->zIndex() > 0) pos.push_back(child);
      else zero.push_back(child);
    }
    // A stacking context paints its own stacked descendants; anything else passes them up to us.
    if (!child->isStackingContext()) collect(*child, neg, zero, pos);
  }
}

}  // namespace

void rebuildZOrderLists(PaintLayer& stackingContext) {
  std::vector<PaintLayer*> neg, zero, pos;
  collect(stackingContext, neg, zero, pos);
  auto byZ = [](const PaintLayer* a, const PaintLayer* b) { return a->zIndex() < b->zIndex(); };
  std::stable_sort(neg.begin(), neg.end(), byZ);
  std::stable_sort(pos.begin(), pos.end(), byZ);
  stackingContext.setZOrderLists(std::move(neg), std::move(zero), std::move(pos));
}

}  // namespace web::paint
