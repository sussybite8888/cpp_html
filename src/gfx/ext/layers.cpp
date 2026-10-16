// Owner: gfx-effects-layers. Offscreen layers (beginLayer/endLayer).
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include <algorithm>
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

void ExtCanvas::beginLayer(const LayerOptions& options) {
  Impl::Layer layer;
  layer.options = options;
  IntRect bounds = options.bounds.isEmpty() ? IntRect(0, 0, width(), height()) : options.bounds;
  layer.surface = std::make_unique<::Canvas>(::Canvas::createVirtual(std::max(1, bounds.width), std::max(1, bounds.height)));
  layer.surface->clear(::Color{0, 0, 0, 0});
  layer.previousTarget = target_;
  layer.savedState = impl_->state;
  layer.savedStack = std::move(impl_->stack);
  impl_->stack.clear();
  target_ = layer.surface.get();
  impl_->state.clipBounds = IntRect(0, 0, bounds.width, bounds.height);
  impl_->state.alpha = 1;
  // Content drawn in device space shifts by the layer origin.
  impl_->state.transform = AffineTransform::translation(-bounds.x, -bounds.y) * layer.savedState.transform;
  applyTransform(*target_, impl_->state.transform);
  impl_->layers.push_back(std::move(layer));
}

void ExtCanvas::endLayer() {
  if (impl_->layers.empty()) return;
  Impl::Layer layer = std::move(impl_->layers.back());
  impl_->layers.pop_back();
  target_ = layer.previousTarget;
  impl_->state = layer.savedState;
  impl_->stack = std::move(layer.savedStack);
  IntRect bounds = layer.options.bounds.isEmpty() ? IntRect(0, 0, width(), height()) : layer.options.bounds;
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(impl_->state.alpha * layer.options.opacity);
  if (layer.options.transform && !layer.options.transform->isIdentity()) {
    AffineTransform t = layer.options.transform->toAffine();
    applyTransform(*target_, t);
  }
  target_->drawCanvas(*layer.surface, static_cast<float>(bounds.x), static_cast<float>(bounds.y));
  target_->restore();
  applyTransform(*target_, impl_->state.transform);
}

int ExtCanvas::layerDepth() const { return static_cast<int>(impl_->layers.size()); }

}  // namespace web::gfx
