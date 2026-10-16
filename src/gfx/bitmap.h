// Bitmap: an RGBA8 pixel buffer with *straight* (non-premultiplied) alpha,
// row-major, no padding. This matches cpp_canvas's getImageData/putImageData
// format so buffers move between the two without conversion.
//
// Used for decoded images, glyph masks, canvas_ext scratch surfaces, blur and
// filter intermediates, screenshots and the image diff tool.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/bytes.h"
#include "base/ref_counted.h"
#include "gfx/color.h"
#include "gfx/geometry.h"

namespace web::gfx {

// Image resampling quality (CSS `image-rendering`): pixelated and crisp-edges
// map to Nearest, auto to HighQuality (box/mip reduction, bicubic or
// bilinear enlargement), smooth/low-quality to Bilinear.
enum class ImageSampling : uint8_t { Nearest, Bilinear, HighQuality };

class Bitmap : public RefCounted<Bitmap> {
 public:
  Bitmap() = default;
  Bitmap(int width, int height);  // zero-initialised (transparent black)
  Bitmap(int width, int height, Bytes rgba);  // takes ownership; size must be w*h*4
  static RefPtr<Bitmap> create(int width, int height) { return makeRef<Bitmap>(width, height); }

  int width() const { return width_; }
  int height() const { return height_; }
  IntSize size() const { return {width_, height_}; }
  bool isEmpty() const { return width_ <= 0 || height_ <= 0; }
  size_t stride() const { return static_cast<size_t>(width_) * 4; }
  uint8_t* data() { return pixels_.data(); }
  const uint8_t* data() const { return pixels_.data(); }
  Bytes& bytes() { return pixels_; }
  const Bytes& bytes() const { return pixels_; }
  uint8_t* row(int y) { return pixels_.data() + static_cast<size_t>(y) * stride(); }
  const uint8_t* row(int y) const { return pixels_.data() + static_cast<size_t>(y) * stride(); }

  Color pixel(int x, int y) const {
    const uint8_t* p = row(y) + x * 4;
    return Color::fromRGBA8(p[0], p[1], p[2], p[3]);
  }
  void setPixel(int x, int y, Color c) {
    uint8_t* p = row(y) + x * 4;
    p[0] = c.r8();
    p[1] = c.g8();
    p[2] = c.b8();
    p[3] = c.a8();
  }
  void fill(Color c);
  void clear() { fill(Color::transparent()); }
  RefPtr<Bitmap> clone() const;
  RefPtr<Bitmap> cropped(const IntRect& r) const;
  // Nearest or bilinear resampling.
  RefPtr<Bitmap> scaled(int newWidth, int newHeight, bool bilinear) const;
  // Pixel-exact 1-bit alpha check (used to skip work for fully opaque images).
  bool isOpaque() const;
  // Premultiply/unpremultiply in place (filters and blur operate premultiplied).
  void premultiply();
  void unpremultiply();
  // Source-over composite of `src` at (dx, dy) with optional opacity.
  void compositeSourceOver(const Bitmap& src, int dx, int dy, float opacity = 1);

 private:
  int width_ = 0, height_ = 0;
  Bytes pixels_;
};

}  // namespace web::gfx
