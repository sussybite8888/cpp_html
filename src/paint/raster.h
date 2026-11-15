// Raster (docs/design/paint.md §5): interprets a DisplayList onto a gfx::ExtCanvas. The device scale factor is the
// base transform; LayerParams (CSS px) become device-space gfx::LayerOptions. Created by w0-paint; owned afterwards
// by paint-core.
#pragma once

#include <cstdint>

#include "gfx/canvas_ext.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "paint/display_list.h"

namespace web::paint {

struct RasterOptions {
  float deviceScaleFactor = 1;
  gfx::IntRect damage;                              // device px; empty = everything
  // Device px of the list's space at the canvas's (0, 0): a tile of a larger surface (the compositor's tiles and patches).
  // Raster is translation-invariant at whole device px, so a tile equals that part of the whole surface.
  gfx::IntPoint origin;
  gfx::Color baseBackground = gfx::Color::white();  // painted under everything (transparent = none)
  bool textContrastBoost = true;
  bool exactCoverage = true;   // exact-area rasteriser for glyphs and small paths (gfx-raster-core)
  // A shape moved by whole device px or shown in part rasterizes to the same pixels (gfx::ExtCanvas::setTranslationInvariant):
  // the interactive window's tiles, patches and full repaints must agree exactly. Off for headless output.
  bool translationInvariant = false;
  int64_t surfaceBudget = 0;   // device px the live effect surfaces may hold at once; 0 = surfacePixelBudget of the canvas
  int64_t* peakSurfacePixels = nullptr;   // out, when set: the most device px they held
};

void rasterize(const DisplayList&, gfx::ExtCanvas&, const RasterOptions&);

// What one raster may keep alive in effect surfaces: every nested group holds a surface (4 bytes per device px) while its
// contents draw. A group that would exceed this draws without one (see Interpreter::runWithoutSurface).
int64_t surfacePixelBudget(int canvasWidth, int canvasHeight);

// LayerParams in CSS px -> LayerOptions in the canvas's current device space. `cssToDevice` is the canvas
// transform at the BeginLayer item (the DSF base, plus the offset of any enclosing raster layer).
gfx::LayerOptions toLayerOptions(const LayerParams&, const gfx::AffineTransform& cssToDevice);

}  // namespace web::paint
