// Raster (docs/design/paint.md §5): interprets a DisplayList onto a gfx::ExtCanvas. The device scale factor is the
// base transform; LayerParams (CSS px) become device-space gfx::LayerOptions. Created by w0-paint; owned afterwards
// by paint-core.
#pragma once

#include "gfx/canvas_ext.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "paint/display_list.h"

namespace web::paint {

struct RasterOptions {
  float deviceScaleFactor = 1;
  gfx::IntRect damage;                              // device px; empty = everything
  gfx::Color baseBackground = gfx::Color::white();  // painted under everything (transparent = none)
  bool textContrastBoost = true;
  bool exactCoverage = true;   // exact-area rasteriser for glyphs and small paths (gfx-raster-core)
};

void rasterize(const DisplayList&, gfx::ExtCanvas&, const RasterOptions&);

// LayerParams in CSS px -> LayerOptions in the canvas's current device space. `cssToDevice` is the canvas
// transform at the BeginLayer item (the DSF base, plus the offset of any enclosing raster layer).
gfx::LayerOptions toLayerOptions(const LayerParams&, const gfx::AffineTransform& cssToDevice);

}  // namespace web::paint
