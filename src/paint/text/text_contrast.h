// The text coverage-contrast LUT: how much heavier than the exact outline coverage Chrome-macOS text is drawn
// (docs/design/paint.md §4 "optional coverage-contrast LUT", RasterOptions::textContrastBoost). Calibrated on the
// tests/pages/text reference screenshots (see the constants' comment in text_contrast.cpp). Owned by paint-text.
#pragma once

#include "gfx/color.h"

namespace web::paint {

struct TextContrast {
  float gamma = 1;           // coverage c becomes c^(1/gamma) before tinting (ExtCanvas::setTextContrast)
  float emboldenPerEm = 0;   // stem thickening per side as a fraction of the font size (ExtCanvas::setTextEmbolden)
};

// CoreText's smoothing darkens dark text on light backgrounds and barely touches light text, so the LUT is keyed by
// the text color's luminance (interpolated between the dark-text and light-text entries).
TextContrast textContrastFor(gfx::Color fill);

}  // namespace web::paint
