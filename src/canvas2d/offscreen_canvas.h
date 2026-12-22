// OffscreenCanvas and OffscreenCanvasRenderingContext2D (HTML §4.12.5.2, §4.12.5.3). Main thread only in this engine:
// there is no worker yet; structuredClone's transfer list moves one (serialization.cpp).
#pragma once

#include <functional>
#include <optional>

#include "base/promise.h"
#include "canvas2d/canvas_2d_base.h"
#include "canvas2d/image_bitmap.h"
#include "dom/event_target.h"
#include "html/event_handlers.h"

namespace web::js {
struct SerializableOps;
}

namespace web::canvas2d {

class OffscreenCanvas;
class ImageBitmapRenderingContext;

// Runs `commit` after the next rendering update of `document` (the bindings install it: canvas2d is below the browser).
// Without one a placeholder <canvas> takes its OffscreenCanvas's size at once.
using PlaceholderCommitScheduler = void (*)(dom::Document& document, std::function<void()> commit);
void setPlaceholderCommitScheduler(PlaceholderCommitScheduler scheduler);

class OffscreenCanvasRenderingContext2D final : public RefCounted<OffscreenCanvasRenderingContext2D>, public ScriptWrappable,
                                                public BaseRenderingContext2D {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<OffscreenCanvasRenderingContext2D> create(OffscreenCanvas&, const CanvasRenderingContext2DSettings&);
  OffscreenCanvas& canvas() const { return canvas_; }
  RefPtr<const gfx::Bitmap> bitmap() const { return currentBitmap(); }
  void resize(int width, int height) { resizeBacking(width, height); }
  void clearBitmap() { clearPixels(); }
  const ScriptWrappable* wrapperOwner() const override;

 protected:
  void contentDidChange() override;
  void originTainted() override;

 private:
  OffscreenCanvasRenderingContext2D(OffscreenCanvas& canvas, const CanvasRenderingContext2DSettings& settings)
      : BaseRenderingContext2D(300, 150, settings), canvas_(canvas) {}
  OffscreenCanvas& canvas_;
};

class OffscreenCanvas final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<OffscreenCanvas> create(uint64_t width, uint64_t height);
  static const js::SerializableOps& serializableOps();  // [Transferable] only: structured cloning throws DataCloneError
  // Transferred away (HTML §4.12.5.2 transfer steps): the object is 0 x 0 and unusable.
  bool isDetached() const { return detached_; }
  // The transfer steps: InvalidStateError with a context. Hands back the placeholder link and detaches the canvas.
  struct Moved {
    uint64_t width = 0, height = 0;
    bool originClean = true;
    WeakPtr<ImageBitmapRenderingContext> placeholder;
  };
  std::optional<Moved> detach(ExceptionState&);
  // The transfer-receiving steps: a new canvas with what `detach` returned.
  static RefPtr<OffscreenCanvas> receive(const Moved&);
  ~OffscreenCanvas() override;  // out of line: ImageBitmapRenderingContext is incomplete here
  uint64_t width() const { return width_; }
  uint64_t height() const { return height_; }
  // Setting either dimension resets the context's pixels and drawing state (HTML §4.12.5.2).
  void setWidth(uint64_t width);
  void setHeight(uint64_t height);
  // getContext("2d"|"bitmaprenderer", settings): the one context of this canvas, created on first use; null when a
  // different context type was already chosen.
  RefPtr<OffscreenCanvasRenderingContext2D> getContext2D(const CanvasRenderingContext2DSettings& settings = {});
  RefPtr<ImageBitmapRenderingContext> getBitmapRenderer(const ImageBitmapRenderingContextSettings& settings = {});
  // Pixels of the context (a fresh transparent bitmap when none exists yet); null for a 0-sized or too large canvas.
  RefPtr<const gfx::Bitmap> currentBitmap() const;
  bool originClean() const { return originClean_; }
  void setOriginClean(bool clean) { originClean_ = clean; }
  // transferControlToOffscreen: the placeholder <canvas> element's context shows this canvas (nothing when it is gone).
  void setPlaceholder(WeakPtr<ImageBitmapRenderingContext> placeholder);
  void contentDidChange();
  // Moves the pixels into an ImageBitmap and clears the canvas; InvalidStateError without a 2d context.
  RefPtr<ImageBitmap> transferToImageBitmap(ExceptionState&);
  // convertToBlob(options): the pixels encoded as PNG or JPEG (other types fall back to PNG, HTML §4.12.5.2); resolves
  // with a Blob, rejects with SecurityError when tainted, InvalidStateError without a context and IndexSizeError for an
  // empty canvas.
  RefPtr<Promise> convertToBlob(const ImageEncodeOptions& options = {});

  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(contextlost)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(contextrestored)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) { handlers_.set(this, type, std::move(listener)); }
  void traceJS(JSTracer& tracer) const override {
    dom::EventTarget::traceJS(tracer);
    handlers_.trace(tracer);
  }

 private:
  OffscreenCanvas(uint64_t width, uint64_t height);
  void resizeContext();
  // HTML §4.12.5.3 "placeholder canvas element": the element takes the size of the frame the canvas pushes to it, at
  // the rendering update after the task that drew or resized (Chrome: review2.chrome.json "placeholderTiming").
  std::optional<gfx::IntSize> frameSize() const;
  void schedulePlaceholderCommit();
  void commitPlaceholderSize();
  uint64_t width_, height_;
  bool originClean_ = true;
  bool detached_ = false;
  bool commitPending_ = false;
  RefPtr<OffscreenCanvasRenderingContext2D> context_;
  RefPtr<ImageBitmapRenderingContext> bitmapContext_;
  WeakPtr<ImageBitmapRenderingContext> placeholder_;
  html::EventHandlerMap handlers_;
};

}  // namespace web::canvas2d
