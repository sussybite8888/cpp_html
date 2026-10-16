// A glyph sub-range of a shared fonts::ShapeResult (docs/design/layout.md §6.2): what one text fragment paints.
// Created by w0-layout; owned afterwards by layout-inline-items.
#pragma once

#include <cstdint>
#include <memory>

#include "fonts/shaper.h"

namespace web::layout {

struct ShapeResultView {
  std::shared_ptr<const fonts::ShapeResult> result;
  uint32_t startGlyph = 0, endGlyph = 0;  // [startGlyph, endGlyph) in result->glyphs (visual order)
  float width = 0;                        // sum of the range's advances, px
  float startOffsetX = 0;                 // x of startGlyph from the start of `result`, px
  bool isEmpty() const { return !result || startGlyph >= endGlyph; }
};

}  // namespace web::layout
