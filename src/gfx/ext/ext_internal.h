// Internal to src/gfx: state shared by the ExtCanvas translation units (canvas_ext.cpp and ext/*.cpp).
// Not a public header; nothing outside gfx includes it.
#pragma once

#include <memory>
#include <vector>

#include "canvas.h"
#include "gfx/canvas_ext.h"

namespace web::gfx {

namespace ext_internal {
inline ::Color toCanvasColor(const Color& c) { return ::Color{c.r8(), c.g8(), c.b8(), c.a8()}; }

inline void applyTransform(::Canvas& c, const AffineTransform& t) {
  c.setTransform(static_cast<float>(t.a), static_cast<float>(t.b), static_cast<float>(t.c), static_cast<float>(t.d),
                 static_cast<float>(t.e), static_cast<float>(t.f));
}

struct State {
  AffineTransform transform;
  float alpha = 1;
  IntRect clipBounds;
};
}  // namespace ext_internal
using ext_internal::applyTransform;
using ext_internal::toCanvasColor;

struct ExtCanvas::Impl {
  using State = ext_internal::State;
  std::vector<State> stack;
  State state;
  std::vector<std::unique_ptr<::Canvas>> scratch;
  struct Layer {
    LayerOptions options;
    std::unique_ptr<::Canvas> surface;
    ::Canvas* previousTarget;
    State savedState;
    std::vector<State> savedStack;
  };
  std::vector<Layer> layers;
};

}  // namespace web::gfx
