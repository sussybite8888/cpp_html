#include "gfx/bitmap.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace web::gfx {

namespace {
// Dimensions whose pixel buffer would exceed 256 MiB (64 Mpixels, beyond an 8K frame) are treated as empty:
// untrusted sizes never allocate absurdly. Callers that size a bitmap from hostile input check isEmpty().
bool tooLarge(int w, int h) { return static_cast<int64_t>(w) * h > (int64_t{1} << 26); }
}  // namespace

Bitmap::Bitmap(int width, int height) : width_(std::max(0, width)), height_(std::max(0, height)) {
  if (tooLarge(width_, height_)) width_ = height_ = 0;
  pixels_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
}

Bitmap::Bitmap(int width, int height, Bytes rgba) : width_(std::max(0, width)), height_(std::max(0, height)), pixels_(std::move(rgba)) {
  if (tooLarge(width_, height_)) width_ = height_ = 0;
  pixels_.resize(static_cast<size_t>(width_) * height_ * 4, 0);
}

void Bitmap::fill(Color c) {
  ++generation_;
  uint8_t px[4] = {c.r8(), c.g8(), c.b8(), c.a8()};
  for (size_t i = 0; i + 4 <= pixels_.size(); i += 4) std::memcpy(&pixels_[i], px, 4);
}

RefPtr<Bitmap> Bitmap::clone() const { return makeRef<Bitmap>(width_, height_, pixels_); }

RefPtr<Bitmap> Bitmap::cropped(const IntRect& r) const {
  IntRect c = r.intersection(IntRect(0, 0, width_, height_));
  auto out = makeRef<Bitmap>(std::max(0, c.width), std::max(0, c.height));
  for (int y = 0; y < c.height; ++y) std::memcpy(out->row(y), row(c.y + y) + c.x * 4, static_cast<size_t>(c.width) * 4);
  return out;
}

RefPtr<Bitmap> Bitmap::scaled(int nw, int nh, bool bilinear) const {
  auto out = makeRef<Bitmap>(nw, nh);
  if (isEmpty() || out->isEmpty()) return out;
  for (int y = 0; y < nh; ++y) {
    float sy = (y + 0.5f) * height_ / nh - 0.5f;
    for (int x = 0; x < nw; ++x) {
      float sx = (x + 0.5f) * width_ / nw - 0.5f;
      uint8_t* d = out->row(y) + x * 4;
      if (!bilinear) {
        int ix = std::clamp(static_cast<int>(std::lround(sx)), 0, width_ - 1);
        int iy = std::clamp(static_cast<int>(std::lround(sy)), 0, height_ - 1);
        std::memcpy(d, row(iy) + ix * 4, 4);
        continue;
      }
      int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, width_ - 1), x1 = std::min(x0 + 1, width_ - 1);
      int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, height_ - 1), y1 = std::min(y0 + 1, height_ - 1);
      float fx = std::clamp(sx - x0, 0.f, 1.f), fy = std::clamp(sy - y0, 0.f, 1.f);
      const uint8_t* p00 = row(y0) + x0 * 4;
      const uint8_t* p10 = row(y0) + x1 * 4;
      const uint8_t* p01 = row(y1) + x0 * 4;
      const uint8_t* p11 = row(y1) + x1 * 4;
      // Interpolate premultiplied to avoid dark fringes.
      float a00 = p00[3] / 255.f, a10 = p10[3] / 255.f, a01 = p01[3] / 255.f, a11 = p11[3] / 255.f;
      float a = (a00 * (1 - fx) + a10 * fx) * (1 - fy) + (a01 * (1 - fx) + a11 * fx) * fy;
      for (int ch = 0; ch < 3; ++ch) {
        float v = (p00[ch] * a00 * (1 - fx) + p10[ch] * a10 * fx) * (1 - fy) + (p01[ch] * a01 * (1 - fx) + p11[ch] * a11 * fx) * fy;
        d[ch] = a > 0 ? static_cast<uint8_t>(std::clamp(v / a + 0.5f, 0.f, 255.f)) : 0;
      }
      d[3] = static_cast<uint8_t>(std::clamp(a * 255 + 0.5f, 0.f, 255.f));
    }
  }
  return out;
}

bool Bitmap::isOpaque() const {
  // AND every pixel together (vectorises): the result's alpha byte is 255 only if every alpha byte was.
  const size_t n = pixels_.size() / 4;
  const uint8_t* p = pixels_.data();
  uint32_t acc = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i) {
    uint32_t w;
    std::memcpy(&w, p + i * 4, 4);
    acc &= w;
  }
  uint8_t bytes[4];
  std::memcpy(bytes, &acc, 4);
  return n == 0 || bytes[3] == 255;
}

void Bitmap::premultiply() {
  ++generation_;
  for (size_t i = 0; i + 4 <= pixels_.size(); i += 4) {
    unsigned a = pixels_[i + 3];
    if (a == 255) continue;
    for (int c = 0; c < 3; ++c) pixels_[i + c] = static_cast<uint8_t>((pixels_[i + c] * a + 127) / 255);
  }
}

void Bitmap::unpremultiply() {
  ++generation_;
  for (size_t i = 0; i + 4 <= pixels_.size(); i += 4) {
    unsigned a = pixels_[i + 3];
    if (a == 255 || a == 0) continue;
    for (int c = 0; c < 3; ++c) pixels_[i + c] = static_cast<uint8_t>(std::min(255u, (pixels_[i + c] * 255 + a / 2) / a));
  }
}

void Bitmap::compositeSourceOver(const Bitmap& src, int dx, int dy, float opacity) {
  ++generation_;
  for (int y = 0; y < src.height(); ++y) {
    int ty = dy + y;
    if (ty < 0 || ty >= height_) continue;
    for (int x = 0; x < src.width(); ++x) {
      int tx = dx + x;
      if (tx < 0 || tx >= width_) continue;
      const uint8_t* s = src.row(y) + x * 4;
      uint8_t* d = row(ty) + tx * 4;
      float sa = s[3] / 255.f * opacity;
      if (sa <= 0) continue;
      float da = d[3] / 255.f, oa = sa + da * (1 - sa);
      for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>(std::clamp((s[c] * sa + d[c] * da * (1 - sa)) / oa + 0.5f, 0.f, 255.f));
      d[3] = static_cast<uint8_t>(std::clamp(oa * 255 + 0.5f, 0.f, 255.f));
    }
  }
}

}  // namespace web::gfx
