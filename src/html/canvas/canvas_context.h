// CanvasRenderingContext: the base of every canvas context ("2d",
// "bitmaprenderer"), and the context factory registry (HTML §4.12.5
// getContext). html cannot depend on canvas2d, so canvas2d registers its
// factories at engine initialisation (registerCanvasContexts()) and
// HTMLCanvasElement::getContext looks them up here.
// Owner after wave 0: html-elements-embedded.
#pragma once

#include <functional>

#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "gfx/bitmap.h"

namespace web::html {

class HTMLCanvasElement;

// The context-independent creation attributes (CanvasRenderingContext2DSettings
// and ImageBitmapRenderingContextSettings members), converted by the
// getContext binding.
struct CanvasContextAttributes {
  bool alpha = true;
  bool desynchronized = false;
  String colorSpace = "srgb";   // PredefinedColorSpace
  String colorType = "unorm8";  // CanvasColorType
  bool willReadFrequently = false;
};

class CanvasRenderingContext : public RefCounted<CanvasRenderingContext>, public ScriptWrappable {
 public:
  ~CanvasRenderingContext() override = default;
  // "2d", "bitmaprenderer", ...
  virtual String contextType() const = 0;
  // The current pixels (straight alpha sRGB), for painting, toDataURL and
  // drawImage(canvas). Null when the canvas has no pixels (0x0).
  virtual RefPtr<const gfx::Bitmap> bitmap() const = 0;
  // The canvas element's width/height changed: reset the bitmap (and, for
  // "2d", the drawing state) to the new size.
  virtual void resize(int width, int height) = 0;
  // alpha: false contexts (paint may skip the backdrop).
  virtual bool isOpaque() const = 0;
  // Bumped by contexts whenever the pixels change, so painters can cache.
  uint64_t contentVersion() const { return contentVersion_; }

 protected:
  CanvasRenderingContext() = default;
  void didDraw() { ++contentVersion_; }

 private:
  uint64_t contentVersion_ = 0;
};

// Creates a context for `canvas`, or null when the type is unsupported
// ("webgl", "webgl2", "webgpu").
using CanvasContextFactory = std::function<RefPtr<CanvasRenderingContext>(HTMLCanvasElement& canvas, const CanvasContextAttributes&)>;

// Registers (or replaces) the factory for a context type; an empty factory
// removes it.
void registerCanvasContextFactory(const String& contextType, CanvasContextFactory factory);
// The factory for `contextType` (exact, case-sensitive match as in HTML
// §4.12.5.1 getContext), or null.
const CanvasContextFactory* canvasContextFactory(const String& contextType);

}  // namespace web::html
