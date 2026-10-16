// OffscreenCanvas and OffscreenCanvasRenderingContext2D (HTML §4.12.5.2, §4.12.5.3). Main thread only in this
// engine (no workers). Owner after wave 0: canvas2d.
#pragma once

#include "base/promise.h"
#include "canvas2d/canvas_2d_base.h"
#include "canvas2d/image_bitmap.h"

namespace web::canvas2d {

class OffscreenCanvas;

class OffscreenCanvasRenderingContext2D final : public RefCounted<OffscreenCanvasRenderingContext2D>, public ScriptWrappable,
                                                public BaseRenderingContext2D {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<OffscreenCanvasRenderingContext2D> create(OffscreenCanvas&, const CanvasRenderingContext2DSettings&);
  OffscreenCanvas& canvas() const { return canvas_; }
  RefPtr<const gfx::Bitmap> bitmap() const { return currentBitmap(); }
  void resize(int width, int height) { resizeBacking(width, height); }
  void clearBitmap() { clearPixels(); }

 protected:
  void contentDidChange() override {}

 private:
  OffscreenCanvasRenderingContext2D(OffscreenCanvas& canvas, const CanvasRenderingContext2DSettings& settings)
      : BaseRenderingContext2D(300, 150, settings.alpha), canvas_(canvas) {}
  OffscreenCanvas& canvas_;
};

struct ImageEncodeOptions {
  String type = "image/png";
  double quality = 1;
};

class OffscreenCanvas final : public RefCounted<OffscreenCanvas>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<OffscreenCanvas> create(unsigned width, unsigned height);
  unsigned width() const { return width_; }
  unsigned height() const { return height_; }
  // Setting either dimension resets the context's pixels and drawing state (HTML §4.12.5.2).
  void setWidth(unsigned width);
  void setHeight(unsigned height);
  // getContext("2d", settings): the one context of this canvas, created on first use; null when a different
  // context type was already chosen.
  RefPtr<OffscreenCanvasRenderingContext2D> getContext2D(const CanvasRenderingContext2DSettings& settings = {});
  // Pixels of the 2d context (a fresh transparent bitmap when none exists yet); null for a 0-sized canvas.
  RefPtr<const gfx::Bitmap> currentBitmap() const;
  // Moves the pixels into an ImageBitmap and clears the canvas; InvalidStateError without a 2d context.
  RefPtr<ImageBitmap> transferToImageBitmap(ExceptionState&);
  // convertToBlob(options): PNG-encodes the pixels (other types fall back to PNG, HTML §4.12.5.2). The promise
  // resolves with the encoded bytes; the webapi Blob wrapper is applied by the bindings.
  RefPtr<Promise> convertToBlob(const ImageEncodeOptions& options = {});

 private:
  OffscreenCanvas(unsigned width, unsigned height) : width_(width), height_(height) {}
  unsigned width_, height_;
  RefPtr<OffscreenCanvasRenderingContext2D> context_;
};

}  // namespace web::canvas2d
