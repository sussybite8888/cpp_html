// WebP: RIFF container (WebP container specification), still images (VP8,
// VP8L, VP8X with ALPH), animations (ANIM/ANMF) and EXIF orientation. Frames
// are composited onto the canvas the way libwebp's WebPAnimDecoder (and so
// Chrome) does, and every frame is handed out as a full-canvas bitmap.
#include "codec/webp.h"

#include <algorithm>
#include <cstring>

#include "codec/webp/alpha.h"
#include "codec/webp/vp8.h"
#include "codec/webp/vp8l.h"
#include "codec/webp/yuv.h"

namespace web::codec {

namespace {

using namespace webp;

constexpr size_t kMaxCanvasPixels = size_t{1} << 26;
constexpr size_t kMaxAnimationBytes = size_t{768} << 20;

constexpr uint32_t fourcc(const char (&s)[5]) {
  return static_cast<uint32_t>(s[0]) | (static_cast<uint32_t>(s[1]) << 8) | (static_cast<uint32_t>(s[2]) << 16) |
         (static_cast<uint32_t>(s[3]) << 24);
}
inline uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
inline uint32_t le24(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16); }

struct Chunk {
  uint32_t tag = 0;
  ByteSpan payload;
  bool truncated = false;  // the declared size ran past the end of the data
};

// Reads the chunk at `pos` in `data` (8-byte header, payload padded to even size).
bool nextChunk(ByteSpan data, size_t& pos, Chunk& out) {
  if (pos + 8 > data.size()) return false;
  const uint64_t size = le32(&data[pos + 4]);
  out.tag = le32(&data[pos]);
  const size_t start = pos + 8;
  const size_t avail = data.size() - start;
  out.truncated = size > avail;
  out.payload = data.subspan(start, static_cast<size_t>(std::min<uint64_t>(size, avail)));
  const uint64_t next = start + size + (size & 1);
  pos = next > data.size() ? data.size() : static_cast<size_t>(next);
  return true;
}

// The still image carried by a frame: VP8 (+ ALPH) or VP8L.
struct ImageData {
  ByteSpan alph, vp8, vp8l;
  bool valid() const { return !vp8.empty() || !vp8l.empty(); }
};

struct FrameInfo {
  int x = 0, y = 0, width = 0, height = 0;
  int durationMs = 0;
  bool blend = true, disposeBackground = false;
  bool hasAlpha = false;
  ImageData image;
};

struct Container {
  bool vp8x = false, animated = false, alphaFlag = false;
  int canvasWidth = 0, canvasHeight = 0;
  int loopCount = 0;
  ImageData image;  // still image
  ByteSpan exif;
  std::vector<FrameInfo> frames;
};

// Dimensions and alpha hint of the bitstream inside an ImageData.
bool imageInfo(const ImageData& d, int& w, int& h, bool& hasAlpha) {
  if (!d.vp8l.empty()) {
    Vp8lHeader hdr;
    if (!parseVp8lHeader(d.vp8l, hdr)) return false;
    w = hdr.width, h = hdr.height, hasAlpha = hdr.hasAlpha;
    return true;
  }
  Vp8Header hdr;
  if (!parseVp8Header(d.vp8, hdr)) return false;
  w = hdr.width, h = hdr.height, hasAlpha = !d.alph.empty();
  return true;
}

// Sub-chunks of an ANMF payload (or the top level of a simple file): the first
// ALPH and the first VP8 / VP8L chunk.
void collectImage(ByteSpan body, ImageData& image) {
  size_t pos = 0;
  Chunk c;
  while (!image.valid() && nextChunk(body, pos, c)) {
    if (c.tag == fourcc("ALPH") && image.alph.empty())
      image.alph = c.payload;
    else if (c.tag == fourcc("VP8 "))
      image.vp8 = c.payload;
    else if (c.tag == fourcc("VP8L"))
      image.vp8l = c.payload;
  }
}

// WebP container specification: RIFF header, then VP8X / ANIM / ANMF / image / EXIF chunks.
// A RIFF size larger than the file (a truncated download) is tolerated.
bool parseContainer(ByteSpan data, Container& c) {
  if (data.size() < 12 || memcmp(data.data(), "RIFF", 4) != 0 || memcmp(data.data() + 8, "WEBP", 4) != 0) return false;
  const uint64_t riffSize = le32(&data[4]);
  if (riffSize < 4) return false;
  if (riffSize + 8 < data.size()) data = data.first(static_cast<size_t>(riffSize + 8));
  size_t pos = 12;
  Chunk chunk;
  bool sawImage = false;
  for (size_t chunkStart = pos; nextChunk(data, pos, chunk); chunkStart = pos) {
    if (chunk.tag == fourcc("VP8X")) {
      if (chunk.payload.size() < 10 || c.vp8x) return false;
      c.vp8x = true;
      const uint8_t flags = chunk.payload[0];
      c.animated = flags & 0x02;
      c.alphaFlag = flags & 0x10;
      c.canvasWidth = static_cast<int>(le24(&chunk.payload[4])) + 1;
      c.canvasHeight = static_cast<int>(le24(&chunk.payload[7])) + 1;
      if (static_cast<size_t>(c.canvasWidth) * c.canvasHeight > kMaxCanvasPixels) return false;
    } else if (chunk.tag == fourcc("ANIM")) {
      if (chunk.payload.size() >= 6) c.loopCount = chunk.payload[4] | (chunk.payload[5] << 8);
    } else if (chunk.tag == fourcc("ANMF") && c.animated) {
      if (chunk.payload.size() < 16) break;
      FrameInfo f;
      f.x = static_cast<int>(le24(&chunk.payload[0])) * 2;
      f.y = static_cast<int>(le24(&chunk.payload[3])) * 2;
      f.width = static_cast<int>(le24(&chunk.payload[6])) + 1;
      f.height = static_cast<int>(le24(&chunk.payload[9])) + 1;
      f.durationMs = static_cast<int>(le24(&chunk.payload[12]));
      f.disposeBackground = chunk.payload[15] & 1;
      f.blend = !(chunk.payload[15] & 2);
      collectImage(chunk.payload.subspan(16), f.image);
      int w, h;
      if (!f.image.valid() || !imageInfo(f.image, w, h, f.hasAlpha) || w != f.width || h != f.height) break;
      if (f.x + f.width > c.canvasWidth || f.y + f.height > c.canvasHeight) break;
      c.frames.push_back(f);
      if (chunk.truncated) break;
    } else if (chunk.tag == fourcc("EXIF")) {
      c.exif = chunk.payload;
    } else if (!c.animated && !sawImage && (chunk.tag == fourcc("ALPH") || chunk.tag == fourcc("VP8 ") || chunk.tag == fourcc("VP8L"))) {
      collectImage(data.subspan(chunkStart), c.image);  // picks up ALPH together with its VP8 sibling
      sawImage = c.image.valid();
      if (!sawImage) break;
    }
  }
  if (c.animated) return !c.frames.empty();
  if (!c.image.valid()) return false;
  int w, h;
  bool alpha;
  if (!imageInfo(c.image, w, h, alpha)) return false;
  if (c.vp8x && (w != c.canvasWidth || h != c.canvasHeight)) return false;
  c.canvasWidth = w;
  c.canvasHeight = h;
  c.alphaFlag = c.vp8x ? (c.alphaFlag || alpha) : alpha;
  return true;
}

// EXIF 2.3 / TIFF 6.0: the Orientation tag (0x0112) of the first IFD, 1..8, else 1.
int exifOrientation(ByteSpan exif) {
  if (exif.size() >= 6 && memcmp(exif.data(), "Exif\0\0", 6) == 0) exif = exif.subspan(6);
  if (exif.size() < 8) return 1;
  const bool little = exif[0] == 'I' && exif[1] == 'I';
  if (!little && !(exif[0] == 'M' && exif[1] == 'M')) return 1;
  auto u16 = [&](size_t at) -> uint32_t {
    if (at + 2 > exif.size()) return 0;
    return little ? exif[at] | (exif[at + 1] << 8) : (exif[at] << 8) | exif[at + 1];
  };
  auto u32 = [&](size_t at) -> uint32_t { return little ? u16(at) | (u16(at + 2) << 16) : (u16(at) << 16) | u16(at + 2); };
  if (u16(2) != 42) return 1;
  const size_t ifd = u32(4);
  const uint32_t count = u16(ifd);
  for (uint32_t i = 0; i < count && i < 256; ++i) {
    const size_t entry = ifd + 2 + static_cast<size_t>(i) * 12;
    if (entry + 12 > exif.size()) break;
    if (u16(entry) == 0x0112) {
      const uint32_t v = u16(entry + 8);
      return v >= 1 && v <= 8 ? static_cast<int>(v) : 1;
    }
  }
  return 1;
}

// Applies an EXIF orientation (1..8) to RGBA pixels, returning the new dimensions.
Bytes orientPixels(const Bytes& src, int& w, int& h, int orientation) {
  if (orientation <= 1) return src;
  const int ow = w, oh = h;
  const bool swap = orientation >= 5;
  const int nw = swap ? oh : ow, nh = swap ? ow : oh;
  Bytes dst(src.size());
  for (int y = 0; y < oh; ++y) {
    for (int x = 0; x < ow; ++x) {
      int dx, dy;
      switch (orientation) {
        case 2: dx = ow - 1 - x, dy = y; break;
        case 3: dx = ow - 1 - x, dy = oh - 1 - y; break;
        case 4: dx = x, dy = oh - 1 - y; break;
        case 5: dx = y, dy = x; break;
        case 6: dx = oh - 1 - y, dy = x; break;
        case 7: dx = oh - 1 - y, dy = ow - 1 - x; break;
        default: dx = y, dy = ow - 1 - x; break;  // 8
      }
      memcpy(&dst[(static_cast<size_t>(dy) * nw + dx) * 4], &src[(static_cast<size_t>(y) * ow + x) * 4], 4);
    }
  }
  w = nw;
  h = nh;
  return dst;
}

// Decodes one VP8 / VP8L (+ ALPH) image to straight RGBA. Data that ends early
// leaves the remaining rows transparent.
bool decodeImage(const ImageData& d, int& w, int& h, Bytes& rgba) {
  if (!d.vp8l.empty()) {
    Vp8lHeader hdr;
    std::vector<uint32_t> argb;
    int rows = 0;
    if (decodeVp8l(d.vp8l, hdr, argb, rows) == LosslessStatus::Error) return false;
    w = hdr.width, h = hdr.height;
    rgba.assign(static_cast<size_t>(w) * h * 4, 0);
    for (size_t i = 0, n = static_cast<size_t>(rows) * w; i < n; ++i) {
      const uint32_t p = argb[i];
      uint8_t* o = &rgba[i * 4];
      o[0] = static_cast<uint8_t>(p >> 16), o[1] = static_cast<uint8_t>(p >> 8), o[2] = static_cast<uint8_t>(p), o[3] = static_cast<uint8_t>(p >> 24);
    }
    return true;
  }
  Yuv420 yuv;
  if (!decodeVp8(d.vp8, yuv)) return false;
  w = yuv.width, h = yuv.height;
  rgba.assign(static_cast<size_t>(w) * h * 4, 0);
  yuvToRgba(yuv, yuv.rowsDecoded, rgba.data());
  std::vector<uint8_t> alpha;
  if (!d.alph.empty() && decodeAlphaPlane(d.alph, w, h, alpha)) {
    for (size_t i = 0, n = static_cast<size_t>(yuv.rowsDecoded) * w; i < n; ++i) rgba[i * 4 + 3] = alpha[i];
  }
  return true;
}

// libwebp anim_decode.c BlendPixelNonPremult: "source over" on straight alpha
// with the same integer rounding as libwebp.
void blendPixel(uint8_t* src, const uint8_t* dst) {
  const uint32_t srcA = src[3];
  if (srcA == 0) {
    memcpy(src, dst, 4);
    return;
  }
  const uint32_t dstFactor = (static_cast<uint32_t>(dst[3]) * (256 - srcA)) >> 8;
  const uint32_t blendA = srcA + dstFactor;
  const uint32_t scale = (1u << 24) / blendA;
  for (int c = 0; c < 3; ++c) src[c] = static_cast<uint8_t>(((src[c] * srcA + dst[c] * dstFactor) * scale) >> 24);
  src[3] = static_cast<uint8_t>(blendA);
}
void blendRow(uint8_t* src, const uint8_t* dst, int count) {
  for (int i = 0; i < count; ++i)
    if (src[i * 4 + 3] != 255) blendPixel(src + i * 4, dst + i * 4);
}

RefPtr<gfx::BitmapImage> decodeAnimation(const Container& c, int orientation) {
  const int cw = c.canvasWidth, ch = c.canvasHeight;
  const size_t canvasBytes = static_cast<size_t>(cw) * ch * 4;
  Bytes canvas(canvasBytes), prevDisposed(canvasBytes, 0);
  std::vector<gfx::BitmapImage::Frame> out;
  const FrameInfo* prev = nullptr;
  bool prevWasKey = false;
  for (size_t i = 0; i < c.frames.size(); ++i) {
    const FrameInfo& f = c.frames[i];
    if ((out.size() + 1) * canvasBytes > kMaxAnimationBytes) break;
    int w, h;
    Bytes pixels;
    if (!decodeImage(f.image, w, h, pixels) || w != f.width || h != f.height) break;
    // libwebp anim_decode.c IsKeyFrame: frames that can ignore the canvas below them.
    const bool fullFrame = f.width == cw && f.height == ch;
    bool key;
    if (!prev)
      key = true;
    else if ((!f.hasAlpha || !f.blend) && fullFrame)
      key = true;
    else
      key = prev->disposeBackground && ((prev->width == cw && prev->height == ch) || prevWasKey);
    if (key)
      std::fill(canvas.begin(), canvas.end(), 0);
    else
      canvas = prevDisposed;
    for (int y = 0; y < f.height; ++y)
      memcpy(&canvas[(static_cast<size_t>(f.y + y) * cw + f.x) * 4], &pixels[static_cast<size_t>(y) * w * 4], static_cast<size_t>(w) * 4);
    if (prev && f.blend && !key) {
      for (int y = 0; y < f.height; ++y) {
        const size_t rowBase = (static_cast<size_t>(f.y + y) * cw) * 4;
        if (!prev->disposeBackground) {
          blendRow(&canvas[rowBase + f.x * 4], &prevDisposed[rowBase + f.x * 4], f.width);
          continue;
        }
        // The previous frame's rectangle is transparent, so only the parts of this
        // row outside it are blended (libwebp FindBlendRangeAtRow).
        const int cy = f.y + y;
        const int srcMax = f.x + f.width, prevMaxX = prev->x + prev->width, prevMaxY = prev->y + prev->height;
        int left1 = -1, width1 = 0, left2 = -1, width2 = 0;
        if (cy < prev->y || cy >= prevMaxY || f.x >= prevMaxX || srcMax <= prev->x) {
          left1 = f.x, width1 = f.width;
        } else {
          if (f.x < prev->x) left1 = f.x, width1 = prev->x - f.x;
          if (srcMax > prevMaxX) left2 = prevMaxX, width2 = srcMax - prevMaxX;
        }
        if (width1 > 0) blendRow(&canvas[rowBase + left1 * 4], &prevDisposed[rowBase + left1 * 4], width1);
        if (width2 > 0) blendRow(&canvas[rowBase + left2 * 4], &prevDisposed[rowBase + left2 * 4], width2);
      }
    }
    prevDisposed = canvas;
    if (f.disposeBackground) {
      for (int y = 0; y < f.height; ++y)
        memset(&prevDisposed[(static_cast<size_t>(f.y + y) * cw + f.x) * 4], 0, static_cast<size_t>(f.width) * 4);
    }
    int ow = cw, oh = ch;
    Bytes oriented = orientPixels(canvas, ow, oh, orientation);
    out.push_back({makeRef<gfx::Bitmap>(ow, oh, std::move(oriented)), f.durationMs / 1000.0});
    prev = &f;
    prevWasKey = key;
  }
  if (out.empty()) return nullptr;
  if (out.size() == 1) return gfx::BitmapImage::create(out[0].bitmap);
  return gfx::BitmapImage::createAnimated(std::move(out), c.loopCount);
}

}  // namespace

std::optional<ImageHeader> readWebPHeader(ByteSpan data) {
  Container c;
  if (!parseContainer(data, c)) return std::nullopt;
  ImageHeader h;
  h.format = ImageFormat::WebP;
  h.width = c.canvasWidth;
  h.height = c.canvasHeight;
  h.animated = c.animated && c.frames.size() > 1;
  h.hasAlpha = c.alphaFlag;
  if (exifOrientation(c.exif) >= 5) std::swap(h.width, h.height);
  return h;
}

RefPtr<gfx::BitmapImage> decodeWebP(ByteSpan data) {
  Container c;
  if (!parseContainer(data, c)) return nullptr;
  const int orientation = exifOrientation(c.exif);
  if (c.animated) return decodeAnimation(c, orientation);
  int w = 0, h = 0;
  Bytes rgba;
  if (!decodeImage(c.image, w, h, rgba)) return nullptr;
  rgba = orientPixels(rgba, w, h, orientation);
  return gfx::BitmapImage::create(makeRef<gfx::Bitmap>(w, h, std::move(rgba)));
}

}  // namespace web::codec
