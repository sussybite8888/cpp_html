#include "gfx/image.h"

#include <cmath>

#include "gfx/canvas_ext.h"

namespace web::gfx {

Size Image::concreteObjectSize(Size defaultObjectSize) const {
  // CSS Images 3 §4.4 default sizing algorithm with no specified size.
  IntrinsicSize is = intrinsicSize();
  if (is.width && is.height) return Size(*is.width, *is.height);
  if (is.width && is.aspectRatio) return Size(*is.width, *is.width / *is.aspectRatio);
  if (is.height && is.aspectRatio) return Size(*is.height * *is.aspectRatio, *is.height);
  if (is.aspectRatio) {
    // Contain constraint against the default object size.
    float w = defaultObjectSize.width, h = w / *is.aspectRatio;
    if (h > defaultObjectSize.height) {
      h = defaultObjectSize.height;
      w = h * *is.aspectRatio;
    }
    return Size(w, h);
  }
  return Size(is.width.value_or(defaultObjectSize.width), is.height.value_or(defaultObjectSize.height));
}

RefPtr<BitmapImage> BitmapImage::create(RefPtr<Bitmap> bitmap) {
  auto img = adoptRef(new BitmapImage());
  img->frames_.push_back({std::move(bitmap), 0});
  return img;
}

RefPtr<BitmapImage> BitmapImage::createAnimated(std::vector<Frame> frames, int loopCount) {
  auto img = adoptRef(new BitmapImage());
  img->frames_ = std::move(frames);
  img->loopCount_ = loopCount;
  for (const Frame& f : img->frames_) img->totalDuration_ += f.duration;
  return img;
}

IntrinsicSize BitmapImage::intrinsicSize() const {
  const Bitmap& b = firstFrame();
  IntrinsicSize s;
  s.width = b.width() / density;
  s.height = b.height() / density;
  if (b.height() > 0) s.aspectRatio = static_cast<float>(b.width()) / b.height();
  return s;
}

RefPtr<Bitmap> BitmapImage::frameAt(double time) const {
  if (frames_.size() == 1 || totalDuration_ <= 0) return frames_.front().bitmap;
  double t = time;
  if (loopCount_ > 0 && t >= totalDuration_ * loopCount_) return frames_.back().bitmap;
  t = std::fmod(t, totalDuration_);
  for (const Frame& f : frames_) {
    if (t < f.duration) return f.bitmap;
    t -= f.duration;
  }
  return frames_.back().bitmap;
}

bool BitmapImage::isOpaque() const { return frames_.size() == 1 && firstFrame().isOpaque(); }

void Image::drawSampled(ExtCanvas& canvas, const Rect& dest, const Rect& src, ImageSampling sampling, double time) const {
  draw(canvas, dest, src, sampling != ImageSampling::Nearest, time);
}

void BitmapImage::draw(ExtCanvas& canvas, const Rect& dest, const Rect& src, bool smooth, double time) const {
  drawSampled(canvas, dest, src, smooth ? ImageSampling::HighQuality : ImageSampling::Nearest, time);
}

void BitmapImage::drawSampled(ExtCanvas& canvas, const Rect& dest, const Rect& src, ImageSampling sampling, double time) const {
  RefPtr<Bitmap> frame = frameAt(time);
  if (frame) canvas.drawBitmap(*frame, dest, src, sampling);
}

}  // namespace web::gfx
