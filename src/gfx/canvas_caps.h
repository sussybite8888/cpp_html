// CanvasCaps: which native shortcuts a cpp_canvas backend offers
// (docs/cpp_canvas_capabilities.md §9, ARCHITECTURE.md §10 "Raster backend").
//
// The default policy is parity: ExtCanvas implements every missing feature on
// the CPU on both backends, so native and emscripten render identically. A
// capability bit only matters when a shortcut is opted in explicitly.
// Created by w0-lower-modules; owned by gfx-raster-core.
#pragma once

class Canvas;  // cpp_canvas

namespace web::gfx {

struct CanvasCaps {
  bool hasBlendModes = false;      // globalCompositeOperation is honoured
  bool hasShadows = false;         // setShadow* is honoured
  bool hasFilters = false;         // the filter property is honoured
  bool hasSmoothing = false;       // imageSmoothingEnabled/Quality is honoured
  bool drawCanvasAffine = false;   // drawCanvas honours rotation, mirroring and subpixel offsets
  bool putImageReplaces = false;   // putImageData replaces (browser) instead of source-over blending (native)
  bool cssColorStrings = false;    // setFillStyle(string) parses CSS colors
  bool shapedText = false;         // fillText shapes with the browser's engine
};

// Capabilities of the backend `canvas` runs on (native: all false; emscripten: all true).
CanvasCaps capsFor(::Canvas& canvas);

}  // namespace web::gfx
