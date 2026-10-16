// ImageBitmapRenderingContext (HTML §4.12.5.1.16): displays ImageBitmaps transferred into the canvas.
#pragma once

#include "canvas2d/canvas_types.h"
#include "canvas2d/image_bitmap.h"
#include "html/canvas/canvas_context.h"

namespace web::canvas2d {

class ImageBitmapRenderingContext final : public html::CanvasRenderingContext {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ImageBitmapRenderingContext> create(html::HTMLCanvasElement&, bool alpha, gfx::IntSize size = gfx::IntSize(300, 150));
  html::HTMLCanvasElement& canvas() const { return canvas_; }
  // transferFromImageBitmap(bitmap): the context takes the pixels and closes `bitmap`; null clears the display.
  // InvalidStateError for an already closed bitmap.
  void transferFromImageBitmap(RefPtr<ImageBitmap> bitmap, ExceptionState&);

  // html::CanvasRenderingContext
  RefPtr<const gfx::Bitmap> bitmap() const override { return pixels_; }
  void resize(int width, int height) override;  // the canvas size changed: clear
  bool isOpaque() const override { return !alpha_; }
  String contextType() const override { return "bitmaprenderer"; }

 private:
  ImageBitmapRenderingContext(html::HTMLCanvasElement& canvas, bool alpha) : canvas_(canvas), alpha_(alpha) {}
  html::HTMLCanvasElement& canvas_;
  bool alpha_;
  RefPtr<const gfx::Bitmap> pixels_;
};

}  // namespace web::canvas2d
