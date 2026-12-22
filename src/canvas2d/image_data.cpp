#include "canvas2d/image_data.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#include "js/realm.h"
#endif

namespace web::canvas2d {
namespace {
constexpr int64_t kMaxPixels = int64_t{1} << 27;  // 512 MiB of RGBA8; Chrome refuses far less than this

// --- colour spaces (CSS Color 4 §10) and half floats ------------------------------------------------------------------

bool isLinear(PredefinedColorSpace s) { return s == PredefinedColorSpace::SrgbLinear || s == PredefinedColorSpace::DisplayP3Linear; }
bool isP3(PredefinedColorSpace s) { return s == PredefinedColorSpace::DisplayP3 || s == PredefinedColorSpace::DisplayP3Linear; }

// The sRGB transfer function (display-p3 uses the same), extended to negative values.
float toLinear(float v) {
  const float a = std::fabs(v);
  return std::copysign(a <= 0.04045f ? a / 12.92f : std::pow((a + 0.055f) / 1.055f, 2.4f), v);
}
float fromLinear(float v) {
  const float a = std::fabs(v);
  return std::copysign(a <= 0.0031308f ? a * 12.92f : 1.055f * std::pow(a, 1 / 2.4f) - 0.055f, v);
}

void convertColor(PredefinedColorSpace from, PredefinedColorSpace to, float (&rgb)[3]) {
  if (from == to) return;
  if (!isLinear(from))
    for (float& v : rgb) v = toLinear(v);
  if (isP3(from) != isP3(to)) {
    static constexpr float kSrgbToP3[3][3] = {{0.8224619687f, 0.1775380313f, 0}, {0.0331941989f, 0.9668058011f, 0}, {0.0170826307f, 0.0723974407f, 0.9105199286f}};
    static constexpr float kP3ToSrgb[3][3] = {{1.2249401763f, -0.2249401763f, 0}, {-0.0420569547f, 1.0420569547f, 0}, {-0.0196375546f, -0.0786360456f, 1.0982736001f}};
    const auto& m = isP3(to) ? kSrgbToP3 : kP3ToSrgb;
    const float r = rgb[0], g = rgb[1], b = rgb[2];
    for (int i = 0; i < 3; ++i) rgb[i] = m[i][0] * r + m[i][1] * g + m[i][2] * b;
  }
  if (!isLinear(to))
    for (float& v : rgb) v = fromLinear(v);
}

uint16_t toHalf(float f) {
  uint32_t x;
  std::memcpy(&x, &f, sizeof x);
  const uint32_t sign = (x >> 16) & 0x8000;
  const int exponent = static_cast<int>((x >> 23) & 0xff) - 127 + 15;
  uint32_t mantissa = x & 0x7fffff;
  if (((x >> 23) & 0xff) == 0xff) return static_cast<uint16_t>(sign | 0x7c00 | (mantissa ? 0x200 : 0));
  if (exponent >= 31) return static_cast<uint16_t>(sign | 0x7c00);
  if (exponent <= 0) {  // subnormal
    if (exponent < -10) return static_cast<uint16_t>(sign);
    mantissa |= 0x800000;
    const int shift = 14 - exponent;
    return static_cast<uint16_t>(sign | ((mantissa >> shift) + ((mantissa >> (shift - 1)) & 1)));
  }
  return static_cast<uint16_t>(sign | (((static_cast<uint32_t>(exponent) << 10) | (mantissa >> 13)) + ((mantissa >> 12) & 1)));
}

float fromHalf(uint16_t h) {
  const int exponent = (h >> 10) & 31;
  const float mantissa = static_cast<float>(h & 0x3ff);
  float v = exponent == 0 ? mantissa * 0x1p-24f
            : exponent == 31 ? (mantissa != 0 ? NAN : INFINITY)
                             : std::ldexp(mantissa + 1024, exponent - 25);
  return (h & 0x8000) ? -v : v;
}

uint8_t toByte(float v) { return v > 0 ? static_cast<uint8_t>(std::lround(std::min(v, 1.0f) * 255)) : 0; }  // NaN: 0

}  // namespace

RefPtr<ImageData> ImageData::createForCanvas(int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is zero.");
    return nullptr;
  }
  const int64_t w = sw < 0 ? -int64_t{sw} : sw, h = sh < 0 ? -int64_t{sh} : sh;
  return create(static_cast<uint32_t>(std::min<int64_t>(w, UINT32_MAX)), static_cast<uint32_t>(std::min<int64_t>(h, UINT32_MAX)), settings, es);
}

RefPtr<ImageData> ImageData::create(uint32_t sw, uint32_t sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is zero.");
    return nullptr;
  }
  const int64_t limit = settings.pixelFormat == ImageDataPixelFormat::RgbaFloat16 ? kMaxPixels / 2 : kMaxPixels;
  if (sw > INT32_MAX || sh > INT32_MAX || static_cast<int64_t>(sw) * static_cast<int64_t>(sh) > limit) {
    es.throwRangeError("The requested image size exceeds the supported range.");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = static_cast<int>(sw);
  d->height_ = static_cast<int>(sh);
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  d->storage_.assign(static_cast<size_t>(sw) * sh * d->bytesPerPixel(), 0);
  return d;
}

RefPtr<ImageData> ImageData::create(Bytes data, uint32_t sw, std::optional<uint32_t> sh, const ImageDataSettings& settings, ExceptionState& es) {
  const size_t bytesPerPixel = settings.pixelFormat == ImageDataPixelFormat::RgbaFloat16 ? 8 : 4;
  if (data.empty()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input data has zero elements.");
    return nullptr;
  }
  if (data.size() % bytesPerPixel != 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input data length is not a multiple of 4.");
    return nullptr;
  }
  const size_t pixels = data.size() / bytesPerPixel;
  if (sw == 0 || pixels % sw != 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not a multiple of (4 * width).");
    return nullptr;
  }
  const size_t height = pixels / sw;
  if (height == 0 || (sh && *sh != height)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not equal to (4 * width * height).");
    return nullptr;
  }
  if (sw > INT32_MAX || height > INT32_MAX) {
    es.throwRangeError("The requested image size exceeds the supported range.");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = static_cast<int>(sw);
  d->height_ = static_cast<int>(height);
  d->storage_ = std::move(data);
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  return d;
}

RefPtr<ImageData> ImageData::fromBitmap(const gfx::Bitmap& bitmap, const ImageDataSettings& settings) {
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = bitmap.width();
  d->height_ = bitmap.height();
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  d->storage_.assign(static_cast<size_t>(d->width_) * d->height_ * d->bytesPerPixel(), 0);
  for (int y = 0; y < d->height_; ++y) d->writeSrgb(0, y, bitmap.row(y), d->width_);
  return d;
}

void ImageData::writeSrgb(int x, int y, const uint8_t* rgba, int count) {
  uint8_t* out = storage_.data() + (static_cast<size_t>(y) * width_ + x) * bytesPerPixel();
  const bool half = pixelFormat_ == ImageDataPixelFormat::RgbaFloat16;
  if (!half && colorSpace_ == PredefinedColorSpace::Srgb) {
    std::memcpy(out, rgba, static_cast<size_t>(count) * 4);
    return;
  }
  for (int i = 0; i < count; ++i, rgba += 4) {
    float rgb[3] = {rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f};
    convertColor(PredefinedColorSpace::Srgb, colorSpace_, rgb);
    if (half) {
      const uint16_t v[4] = {toHalf(rgb[0]), toHalf(rgb[1]), toHalf(rgb[2]), toHalf(rgba[3] / 255.0f)};
      std::memcpy(out, v, sizeof v);
      out += sizeof v;
    } else {
      for (float c : rgb) *out++ = toByte(c);
      *out++ = rgba[3];
    }
  }
}

RefPtr<gfx::Bitmap> ImageData::toBitmap(gfx::IntRect rect) const {
  syncFromScript();
  rect = rect.intersection(gfx::IntRect(0, 0, width_, height_));
  RefPtr<gfx::Bitmap> out = makeRef<gfx::Bitmap>(rect.width, rect.height);
  const bool half = pixelFormat_ == ImageDataPixelFormat::RgbaFloat16;
  for (int y = 0; y < rect.height; ++y) {
    const uint8_t* in = storage_.data() + (static_cast<size_t>(rect.y + y) * width_ + rect.x) * bytesPerPixel();
    uint8_t* to = out->row(y);
    if (!half && colorSpace_ == PredefinedColorSpace::Srgb) {
      std::memcpy(to, in, static_cast<size_t>(rect.width) * 4);
      continue;
    }
    for (int x = 0; x < rect.width; ++x, in += bytesPerPixel()) {
      float v[4];
      if (half) {
        uint16_t h[4];
        std::memcpy(h, in, sizeof h);
        for (int k = 0; k < 4; ++k) v[k] = fromHalf(h[k]);
      } else {
        for (int k = 0; k < 4; ++k) v[k] = in[k] / 255.0f;
      }
      float rgb[3] = {v[0], v[1], v[2]};
      convertColor(colorSpace_, PredefinedColorSpace::Srgb, rgb);
      for (float c : rgb) *to++ = toByte(c);
      *to++ = toByte(v[3]);
    }
  }
  return out;
}

// Reads the pixels back from the typed array script holds: script may have written to it since the last native read.
// Without a current realm the native copy stands; so it does once the array's buffer was detached (false then).
bool ImageData::syncFromScript() const {
#if CPP_HTML_ENABLE_JS
  if (dataArray_.isEmpty()) return true;
  js::Realm* realm = js::Realm::current();
  if (!realm || !realm->isAlive()) return true;
  JSContext* ctx = js::context(*realm);
  JSValue array = js::dupSlot(ctx, dataArray_);
  size_t offset = 0, length = 0, bytesPerElement = 0;
  JSValue buffer = JS_GetTypedArrayBuffer(ctx, array, &offset, &length, &bytesPerElement);
  bool attached = false;
  if (!JS_IsException(buffer)) {
    size_t size = 0;
    uint8_t* bytes = JS_GetArrayBuffer(ctx, &size, buffer);
    attached = bytes && offset + length <= size && length == storage_.size();
    if (attached) std::memcpy(storage_.data(), bytes + offset, length);
    JS_FreeValue(ctx, buffer);
  }
  if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));  // a detached buffer
  JS_FreeValue(ctx, array);
  return attached;
#else
  return true;
#endif
}

const Bytes& ImageData::data() const {
  syncFromScript();
  return storage_;
}

}  // namespace web::canvas2d
