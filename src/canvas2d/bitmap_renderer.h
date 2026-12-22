// ImageBitmapRenderingContext (HTML §4.12.5.1.16): displays ImageBitmaps transferred into the canvas.
#pragma once

#include <variant>

#include "canvas2d/canvas_types.h"
#include "canvas2d/image_bitmap.h"
#include "canvas2d/offscreen_canvas.h"
#include "html/canvas/canvas_context.h"
#include "html/canvas/html_canvas_element.h"

namespace web::canvas2d {

class ImageBitmapRenderingContext final : public html::CanvasRenderingContext {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ImageBitmapRenderingContext> create(html::HTMLCanvasElement&, bool alpha, gfx::IntSize size = gfx::IntSize(300, 150));
  static RefPtr<ImageBitmapRenderingContext> createForOffscreen(OffscreenCanvas&, bool alpha);
  // The context of a <canvas> whose control was transferred to `offscreen` (HTML §4.12.5.3 "placeholder canvas element"):
  // it shows whatever the OffscreenCanvas currently holds. Call it on the context a placeholder's getContext("bitmaprenderer")
  // created.
  void mirrorOffscreen(OffscreenCanvas& offscreen);
  // The OffscreenCanvas drew: the placeholder repaints.
  void offscreenDidDraw();
  WeakPtr<ImageBitmapRenderingContext> weakPtr() { return weak_.getWeakPtr(); }
  // The <canvas> element of the context (null for an OffscreenCanvas) and its width x height attributes' size.
  html::HTMLCanvasElement* element() const { return element_; }
  gfx::IntSize elementSize() const { return elementSize_; }
  // readonly attribute (HTMLCanvasElement or OffscreenCanvas) canvas
  std::variant<RefPtr<html::HTMLCanvasElement>, RefPtr<OffscreenCanvas>> canvas() const;
  // transferFromImageBitmap(bitmap): the context takes the pixels and closes `bitmap`; null clears the display.
  // InvalidStateError for an already closed bitmap.
  void transferFromImageBitmap(RefPtr<ImageBitmap> bitmap, ExceptionState&);
  const ScriptWrappable* wrapperOwner() const override;

  // html::CanvasRenderingContext
  RefPtr<const gfx::Bitmap> bitmap() const override;
  void resize(int width, int height) override;  // the canvas size changed: clear
  bool isOpaque() const override { return !alpha_; }
  String contextType() const override { return "bitmaprenderer"; }

 private:
  ImageBitmapRenderingContext(html::HTMLCanvasElement* element, OffscreenCanvas* offscreen, bool alpha)
      : element_(element), offscreen_(offscreen), alpha_(alpha) {}
  html::HTMLCanvasElement* element_;
  OffscreenCanvas* offscreen_;
  bool alpha_;
  gfx::IntSize elementSize_{0, 0};
  RefPtr<const gfx::Bitmap> pixels_;
  RefPtr<OffscreenCanvas> mirrored_;  // the offscreen canvas that owns the pixels shown: kept alive for the placeholder
  WeakPtrFactory<ImageBitmapRenderingContext> weak_{this};
};

}  // namespace web::canvas2d
