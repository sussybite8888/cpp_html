// Bitmap: an RGBA8 pixel buffer with *straight* (non-premultiplied) alpha,
// row-major, no padding. This matches cpp_canvas's getImageData/putImageData
// format so buffers move between the two without conversion.
//
// Used for decoded images, glyph masks, canvas_ext scratch surfaces, blur and
// filter intermediates, screenshots and the image diff tool.
#pragma once

#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <unordered_map>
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

namespace detail {
// A process-unique id that a copy of its owner does not inherit (caches key resampled images by it).
struct BitmapSerial {
  uint64_t id;
  BitmapSerial() : id(next()) {}
  BitmapSerial(const BitmapSerial&) : id(next()) {}
  BitmapSerial& operator=(const BitmapSerial&) {
    id = next();
    return *this;
  }
  static uint64_t next() {
    static uint64_t counter = 0;
    return ++counter;
  }
};
}  // namespace detail

// A least-recently-used cache with a byte budget (resampled images, glyph masks). Main thread only, like the engine.
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class LruCache {
 public:
  explicit LruCache(size_t budgetBytes) : budget_(budgetBytes) {}
  Value* find(const Key& key) {
    auto it = map_.find(key);
    if (it == map_.end()) return nullptr;
    list_.splice(list_.begin(), list_, it->second);
    return &it->second->value;
  }
  Value* insert(const Key& key, Value value, size_t cost) {
    if (auto it = map_.find(key); it != map_.end()) {
      used_ -= it->second->cost;
      list_.erase(it->second);
      map_.erase(it);
    }
    list_.push_front({key, std::move(value), cost});
    map_[key] = list_.begin();
    used_ += cost;
    while (used_ > budget_ && list_.size() > 1) {
      used_ -= list_.back().cost;
      map_.erase(list_.back().key);
      list_.pop_back();
    }
    return &list_.front().value;
  }
  void clear() {
    list_.clear();
    map_.clear();
    used_ = 0;
  }
  size_t size() const { return list_.size(); }
  size_t bytes() const { return used_; }

 private:
  struct Entry {
    Key key;
    Value value;
    size_t cost;
  };
  size_t budget_, used_ = 0;
  std::list<Entry> list_;
  std::unordered_map<Key, typename std::list<Entry>::iterator, Hash> map_;
};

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
  // Every mutable accessor bumps generation(), so (uid(), generation()) names one immutable state of the pixels.
  uint8_t* data() {
    ++generation_;
    return pixels_.data();
  }
  const uint8_t* data() const { return pixels_.data(); }
  Bytes& bytes() {
    ++generation_;
    return pixels_;
  }
  const Bytes& bytes() const { return pixels_; }
  uint64_t uid() const { return serial_.id; }
  uint32_t generation() const { return generation_; }
  uint8_t* row(int y) {
    ++generation_;
    return pixels_.data() + static_cast<size_t>(y) * stride();
  }
  const uint8_t* row(int y) const { return pixels_.data() + static_cast<size_t>(y) * stride(); }

  Color pixel(int x, int y) const {
    const uint8_t* p = row(y) + x * 4;
    return Color::fromRGBA8(p[0], p[1], p[2], p[3]);
  }
  void setPixel(int x, int y, Color c) {
    ++generation_;
    uint8_t* p = pixels_.data() + static_cast<size_t>(y) * stride() + x * 4;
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
  detail::BitmapSerial serial_;
  uint32_t generation_ = 0;
};

}  // namespace web::gfx
