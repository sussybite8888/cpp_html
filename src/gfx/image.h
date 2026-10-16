// gfx::Image: what the painter draws for <img>, CSS images and canvas sources.
//
// A BitmapImage wraps decoded frames (possibly animated: GIF/APNG/WebP).
// Vector images (SVG documents, CSS gradients) implement the same interface
// and paint at any size; see svg/svg_image.h and gfx/gradient.h.
//
// Intrinsic size semantics follow CSS Images 3 §4: an image may have an
// intrinsic width, height and/or aspect ratio, each possibly absent.
#pragma once

#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/bitmap.h"
#include "gfx/geometry.h"

namespace web::gfx {

struct IntrinsicSize {
  std::optional<float> width;
  std::optional<float> height;
  std::optional<float> aspectRatio;  // width / height
  bool hasAnyDimension() const { return width || height; }
};

class ExtCanvas;

class Image : public RefCounted<Image> {
 public:
  ~Image() override = default;
  virtual IntrinsicSize intrinsicSize() const = 0;
  // Device size when the image is drawn at `defaultObjectSize` per the CSS
  // "default sizing algorithm" with no specified size (concrete object size).
  virtual Size concreteObjectSize(Size defaultObjectSize) const;
  virtual bool isBitmap() const { return false; }
  virtual bool isAnimated() const { return false; }
  // Frame to show at `time` seconds since the animation started.
  virtual RefPtr<Bitmap> frameAt(double time) const { return nullptr; }
  virtual size_t frameCount() const { return 1; }
  virtual bool isOpaque() const { return false; }
  // Draws the image scaled to `dest`, sampling the `src` sub-rectangle in
  // image pixel space. Vector images rasterize at the destination size.
  virtual void draw(ExtCanvas& canvas, const Rect& dest, const Rect& src, bool smooth, double time) const = 0;
  // Same with the full sampling quality (`image-rendering`). The default maps
  // Nearest to draw(smooth = false) and everything else to smooth = true.
  virtual void drawSampled(ExtCanvas& canvas, const Rect& dest, const Rect& src, ImageSampling sampling, double time) const;
};

class BitmapImage : public Image {
 public:
  struct Frame {
    RefPtr<Bitmap> bitmap;
    double duration = 0;  // seconds; 0 means "single frame"
  };
  static RefPtr<BitmapImage> create(RefPtr<Bitmap> bitmap);
  static RefPtr<BitmapImage> createAnimated(std::vector<Frame> frames, int loopCount /* 0 = forever */);

  IntrinsicSize intrinsicSize() const override;
  bool isBitmap() const override { return true; }
  bool isAnimated() const override { return frames_.size() > 1; }
  RefPtr<Bitmap> frameAt(double time) const override;
  size_t frameCount() const override { return frames_.size(); }
  bool isOpaque() const override;
  void draw(ExtCanvas& canvas, const Rect& dest, const Rect& src, bool smooth, double time) const override;
  void drawSampled(ExtCanvas& canvas, const Rect& dest, const Rect& src, ImageSampling sampling, double time) const override;
  const Bitmap& firstFrame() const { return *frames_.front().bitmap; }
  // Device pixel ratio the image was decoded for (srcset 2x, image-set()).
  float density = 1;

 private:
  std::vector<Frame> frames_;
  int loopCount_ = 0;
  double totalDuration_ = 0;
};

}  // namespace web::gfx
