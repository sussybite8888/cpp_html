#include "codec/png.h"

#include <cmath>
#include <cstring>

#include <memory>

#include "codec/color/transform.h"
#include "codec/inflate.h"
#include "codec/png/partial_inflate.h"

namespace web::codec {

namespace {
const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

struct Chunk {
  uint32_t type;
  ByteSpan data;
};

constexpr uint32_t tag(const char* s) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) | (static_cast<uint8_t>(s[1]) << 16) |
         (static_cast<uint8_t>(s[2]) << 8) | static_cast<uint8_t>(s[3]);
}

bool readChunks(ByteSpan data, std::vector<Chunk>& chunks) {
  if (!isPng(data)) return false;
  ByteReader r(data, 8);
  while (!r.atEnd()) {
    uint32_t len = r.u32be();
    uint32_t type = r.u32be();
    if (r.failed()) break;
    // A truncated chunk keeps the bytes that are present, so partial image data still decodes.
    size_t take = std::min<size_t>(len, r.remaining());
    ByteSpan body = r.bytes(take);
    bool whole = take == len;
    if (whole) r.u32be();  // CRC (not verified: browsers ignore it too)
    chunks.push_back({type, body});
    if (!whole || type == tag("IEND")) break;
  }
  return !chunks.empty();
}

int channelsFor(int colorType) {
  switch (colorType) {
    case 0: return 1;
    case 2: return 3;
    case 3: return 1;
    case 4: return 2;
    case 6: return 4;
    default: return 0;
  }
}

uint8_t paeth(int a, int b, int c) {
  int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
  if (pb <= pc) return static_cast<uint8_t>(b);
  return static_cast<uint8_t>(c);
}

// Unfilters up to `rows` scanlines of `rowBytes` bytes each (plus filter byte). Stops at the first row with an
// invalid filter type and returns the number of rows produced (PNG spec section 9).
size_t unfilter(const uint8_t* src, size_t rows, size_t rowBytes, int bpp, std::vector<uint8_t>& out) {
  out.assign(rows * rowBytes, 0);
  std::vector<uint8_t> zero(rowBytes, 0);
  for (size_t y = 0; y < rows; ++y) {
    uint8_t filter = src[y * (rowBytes + 1)];
    if (filter > 4) return y;
    const uint8_t* in = src + y * (rowBytes + 1) + 1;
    uint8_t* cur = out.data() + y * rowBytes;
    const uint8_t* prev = y ? out.data() + (y - 1) * rowBytes : zero.data();
    for (size_t i = 0; i < rowBytes; ++i) {
      int a = i >= static_cast<size_t>(bpp) ? cur[i - bpp] : 0;
      int b = prev[i];
      int c = i >= static_cast<size_t>(bpp) ? prev[i - bpp] : 0;
      int v = in[i];
      switch (filter) {
        case 1: v += a; break;
        case 2: v += b; break;
        case 3: v += (a + b) / 2; break;
        case 4: v += paeth(a, b, c); break;
        default: break;
      }
      cur[i] = static_cast<uint8_t>(v);
    }
  }
  return rows;
}

struct Header {
  int width, height, bitDepth, colorType, interlace;
};

// Expands one unfiltered image (or Adam7 pass) into the RGBA bitmap.
void writePixels(const std::vector<uint8_t>& raw, const Header& h, int passWidth, int passHeight, size_t rowBytes,
                 const std::vector<uint8_t>& palette, const std::vector<uint8_t>& trns, gfx::Bitmap& out,
                 int startX, int startY, int stepX, int stepY) {
  int channels = channelsFor(h.colorType);
  int bd = h.bitDepth;
  auto sample = [&](const uint8_t* row, int x, int ch) -> int {
    // Returns the sample scaled to 8 bits (16-bit takes the high byte).
    int index = x * channels + ch;
    switch (bd) {
      case 1: return ((row[index >> 3] >> (7 - (index & 7))) & 1) * 255;
      case 2: return ((row[index >> 2] >> (6 - 2 * (index & 3))) & 3) * 85;
      case 4: return ((row[index >> 1] >> (4 - 4 * (index & 1))) & 15) * 17;
      case 8: return row[index];
      case 16: return row[index * 2];
      default: return 0;
    }
  };
  auto rawSample = [&](const uint8_t* row, int x) -> int {  // palette index / grey raw value
    switch (bd) {
      case 1: return (row[x >> 3] >> (7 - (x & 7))) & 1;
      case 2: return (row[x >> 2] >> (6 - 2 * (x & 3))) & 3;
      case 4: return (row[x >> 1] >> (4 - 4 * (x & 1))) & 15;
      case 8: return row[x];
      case 16: return (row[x * 2] << 8) | row[x * 2 + 1];
      default: return 0;
    }
  };
  int greyMax = (1 << std::min(bd, 16)) - 1;
  for (int py = 0; py < passHeight; ++py) {
    const uint8_t* row = raw.data() + static_cast<size_t>(py) * rowBytes;
    int y = startY + py * stepY;
    if (y >= h.height) break;
    for (int px = 0; px < passWidth; ++px) {
      int x = startX + px * stepX;
      if (x >= h.width) break;
      uint8_t r, g, b, a = 255;
      switch (h.colorType) {
        case 0: {
          int v = rawSample(row, px);
          r = g = b = static_cast<uint8_t>(bd == 16 ? v >> 8 : v * 255 / greyMax);
          if (trns.size() >= 2 && v == ((trns[0] << 8) | trns[1])) a = 0;
          break;
        }
        case 2: {
          r = static_cast<uint8_t>(sample(row, px, 0));
          g = static_cast<uint8_t>(sample(row, px, 1));
          b = static_cast<uint8_t>(sample(row, px, 2));
          if (trns.size() >= 6) {
            int rr = bd == 16 ? ((row[px * 6] << 8) | row[px * 6 + 1]) : r;
            int gg = bd == 16 ? ((row[px * 6 + 2] << 8) | row[px * 6 + 3]) : g;
            int bb = bd == 16 ? ((row[px * 6 + 4] << 8) | row[px * 6 + 5]) : b;
            if (rr == ((trns[0] << 8) | trns[1]) && gg == ((trns[2] << 8) | trns[3]) && bb == ((trns[4] << 8) | trns[5])) a = 0;
          }
          break;
        }
        case 3: {
          int idx = rawSample(row, px);
          if (static_cast<size_t>(idx) * 3 + 2 < palette.size()) {
            r = palette[idx * 3];
            g = palette[idx * 3 + 1];
            b = palette[idx * 3 + 2];
          } else {
            r = g = b = 0;
          }
          if (static_cast<size_t>(idx) < trns.size()) a = trns[idx];
          break;
        }
        case 4: {
          r = g = b = static_cast<uint8_t>(sample(row, px, 0));
          a = static_cast<uint8_t>(sample(row, px, 1));
          break;
        }
        case 6:
        default: {
          r = static_cast<uint8_t>(sample(row, px, 0));
          g = static_cast<uint8_t>(sample(row, px, 1));
          b = static_cast<uint8_t>(sample(row, px, 2));
          a = static_cast<uint8_t>(sample(row, px, 3));
          break;
        }
      }
      uint8_t* d = out.row(y) + x * 4;
      d[0] = r;
      d[1] = g;
      d[2] = b;
      d[3] = a;
    }
  }
}

// Decodes a zlib-compressed image (or APNG frame) stream. Truncated or corrupt streams yield the scanlines that
// could be recovered (the rest stays transparent); nullptr when no scanline survives.
RefPtr<gfx::Bitmap> decodeImageData(const Bytes& idat, const Header& h, const std::vector<uint8_t>& palette,
                                    const std::vector<uint8_t>& trns, const color::Transform* toSrgb) {
  int channels = channelsFor(h.colorType);
  if (!channels) return nullptr;
  int bitsPerPixel = channels * h.bitDepth;
  int bpp = std::max(1, bitsPerPixel / 8);
  struct Pass { int sx, sy, dx, dy, w, hgt; size_t rowBytes, offset; };
  std::vector<Pass> passes;
  size_t total = 0;
  if (!h.interlace) {
    size_t rb = (static_cast<size_t>(h.width) * bitsPerPixel + 7) / 8;
    passes.push_back({0, 0, 1, 1, h.width, h.height, rb, 0});
    total = (rb + 1) * h.height;
  } else {
    // Adam7 (PNG spec section 8.2).
    static const int sx[7] = {0, 4, 0, 2, 0, 1, 0}, sy[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
    for (int p = 0; p < 7; ++p) {
      int pw = (h.width - sx[p] + dx[p] - 1) / dx[p], ph = (h.height - sy[p] + dy[p] - 1) / dy[p];
      if (pw <= 0 || ph <= 0) continue;
      size_t rb = (static_cast<size_t>(pw) * bitsPerPixel + 7) / 8;
      passes.push_back({sx[p], sy[p], dx[p], dy[p], pw, ph, rb, total});
      total += (rb + 1) * ph;
    }
  }
  // Strict inflate when the stream cannot expand beyond a small multiple of the expected size (deflate expands at
  // most ~1032:1); otherwise, and after any failure, the tolerant bounded inflater keeps what it can decode.
  Bytes raw;
  if (idat.size() <= (2 * total + 65536) / 1032) {
    if (auto r = inflateZlib(idat)) raw = std::move(*r);
  }
  if (raw.empty()) inflateZlibPartial(idat, total, raw);
  if (raw.empty()) return nullptr;
  auto bitmap = gfx::Bitmap::create(h.width, h.height);
  bool any = false;
  for (const Pass& p : passes) {
    if (p.offset >= raw.size()) break;
    size_t rows = std::min<size_t>(p.hgt, (raw.size() - p.offset) / (p.rowBytes + 1));
    if (!rows) break;
    std::vector<uint8_t> unf;
    size_t good = unfilter(raw.data() + p.offset, rows, p.rowBytes, bpp, unf);
    if (good) {
      writePixels(unf, h, p.w, static_cast<int>(good), p.rowBytes, palette, trns, *bitmap, p.sx, p.sy, p.dx, p.dy);
      any = true;
    }
    if (good < static_cast<size_t>(p.hgt)) break;
  }
  if (!any) return nullptr;
  if (toSrgb) toSrgb->convertRgba(bitmap->data(), static_cast<size_t>(h.width) * static_cast<size_t>(h.height));
  return bitmap;
}

// Color management, in Chrome's precedence (Blink PNGImageDecoder over libpng): a usable cICP chunk (H.273 code points,
// full-range RGB; probed: it beats sRGB, iCCP and gAMA); an sRGB chunk means sRGB and overrides everything below;
// otherwise a usable iCCP profile; otherwise gAMA, with cHRM when it is also present (cHRM alone is ignored). A gAMA-only file whose gamma is within 5% of 1/2.2 counts as sRGB, which is what Chrome does (probed with
// gAMA 43182..47727). A profile whose color space does not match the image (RGB profile on a gray image) is unusable.
// Returns nullptr when the pixels already are sRGB or the color information is unusable.
std::unique_ptr<color::Transform> pngTransform(const std::vector<Chunk>& chunks, const Header& h) {
  bool srgb = false;
  const ByteSpan* cicp = nullptr;
  const ByteSpan* iccp = nullptr;
  const ByteSpan* gama = nullptr;
  const ByteSpan* chrm = nullptr;
  for (const Chunk& c : chunks) {
    if (c.type == tag("IDAT")) break;  // color chunks must precede the image data
    if (c.type == tag("sRGB")) srgb = true;
    if (c.type == tag("cICP") && c.data.size() >= 4 && !cicp) cicp = &c.data;
    if (c.type == tag("iCCP") && !iccp) iccp = &c.data;
    if (c.type == tag("gAMA") && c.data.size() >= 4 && !gama) gama = &c.data;
    if (c.type == tag("cHRM") && c.data.size() >= 32 && !chrm) chrm = &c.data;
  }
  const bool grayImage = h.colorType == 0 || h.colorType == 4;
  std::optional<color::Profile> profile;
  if (cicp && (*cicp)[2] == 0 && (*cicp)[3] == 1) profile = color::profileFromCicp((*cicp)[0], (*cicp)[1]);
  if (!profile && srgb) return nullptr;
  if (!profile && iccp) {
    ByteSpan d = *iccp;
    size_t nameLen = 0;
    while (nameLen < d.size() && d[nameLen] != 0) ++nameLen;
    if (nameLen >= 1 && nameLen <= 79 && nameLen + 2 < d.size() && d[nameLen + 1] == 0) {
      Bytes icc;
      inflateZlibPartial(d.subspan(nameLen + 2), color::kMaxProfileBytes + 1, icc);
      if (icc.size() <= color::kMaxProfileBytes) profile = color::parseIcc(icc);
      if (profile && profile->space != (grayImage ? color::Space::Gray : color::Space::Rgb)) profile.reset();
    }
  }
  if (!profile && gama) {
    ByteReader g(*gama);
    uint32_t value = g.u32be();
    if (value == 0 || value > 0x7FFFFFFFu) return nullptr;
    double gamma = value / 100000.0;
    std::optional<color::Chromaticities> xy;
    if (chrm) {
      ByteReader r(*chrm);
      double v[8];
      for (double& x : v) x = r.u32be() / 100000.0;
      color::Chromaticities c{v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]};
      if (color::chromaticitiesValid(c)) xy = c;
    }
    if (!xy && std::fabs(gamma - 1 / 2.2) <= 0.05 / 2.2) return nullptr;
    profile = color::profileFromGamma(gamma, xy ? &*xy : nullptr);
  }
  if (!profile) return nullptr;
  auto t = color::Transform::create(*profile);
  if (!t || t->isSrgbEquivalent()) return nullptr;
  return t;
}

bool parseHeader(const std::vector<Chunk>& chunks, Header& h) {
  if (chunks.empty() || chunks[0].type != tag("IHDR") || chunks[0].data.size() < 13) return false;
  ByteReader r(chunks[0].data);
  h.width = static_cast<int>(r.u32be());
  h.height = static_cast<int>(r.u32be());
  h.bitDepth = r.u8();
  h.colorType = r.u8();
  r.u8();  // compression
  r.u8();  // filter
  h.interlace = r.u8();
  if (h.width <= 0 || h.height <= 0 || h.width > 1 << 15 || h.height > 1 << 15) return false;
  if (static_cast<size_t>(h.width) * h.height > (size_t{1} << 26) || h.interlace > 1) return false;
  if (!channelsFor(h.colorType)) return false;
  switch (h.bitDepth) {
    case 1: case 2: case 4: case 8: case 16: break;
    default: return false;
  }
  // Allowed bit depths per color type (PNG spec table 11.1).
  if (h.colorType == 3 && h.bitDepth == 16) return false;
  if ((h.colorType == 2 || h.colorType == 4 || h.colorType == 6) && h.bitDepth < 8) return false;
  return true;
}

}  // namespace

bool isPng(ByteSpan data) { return data.size() >= 8 && std::memcmp(data.data(), kSignature, 8) == 0; }

std::optional<PngInfo> readPngInfo(ByteSpan data) {
  std::vector<Chunk> chunks;
  if (!readChunks(data, chunks)) return std::nullopt;
  Header h;
  if (!parseHeader(chunks, h)) return std::nullopt;
  PngInfo info;
  info.width = h.width;
  info.height = h.height;
  info.bitDepth = h.bitDepth;
  info.colorType = h.colorType;
  info.interlaced = h.interlace != 0;
  info.hasTransparency = h.colorType == 4 || h.colorType == 6;
  for (const Chunk& c : chunks) {
    if (c.type == tag("tRNS")) info.hasTransparency = true;
    if (c.type == tag("acTL") && c.data.size() >= 8) {
      int frames = static_cast<int>(ByteReader(c.data).u32be());
      info.animated = frames > 1;
      info.frameCount = std::max(1, frames);
    }
  }
  return info;
}

RefPtr<gfx::Bitmap> decodePng(ByteSpan data) {
  std::vector<Chunk> chunks;
  if (!readChunks(data, chunks)) return nullptr;
  Header h;
  if (!parseHeader(chunks, h)) return nullptr;
  Bytes idat;
  std::vector<uint8_t> palette, trns;
  for (const Chunk& c : chunks) {
    if (c.type == tag("IDAT")) idat.insert(idat.end(), c.data.begin(), c.data.end());
    else if (c.type == tag("PLTE")) palette.assign(c.data.begin(), c.data.end());
    else if (c.type == tag("tRNS")) trns.assign(c.data.begin(), c.data.end());
  }
  if (idat.empty()) return nullptr;
  auto toSrgb = pngTransform(chunks, h);
  return decodeImageData(idat, h, palette, trns, toSrgb.get());
}

namespace {

struct ApngFrame {
  uint32_t width = 0, height = 0, x = 0, y = 0;
  double duration = 0;  // seconds
  int dispose = 0, blend = 0;
  bool isDefaultImage = false;  // its data is the IDAT stream
  Bytes data;
};

// APNG blend op 1 (over) on straight-alpha pixels.
void blendOver(uint8_t* d, const uint8_t* s) {
  int sa = s[3];
  if (sa == 255 || d[3] == 0) {
    std::memcpy(d, s, 4);
    return;
  }
  if (sa == 0) return;
  int da = d[3];
  int outA = sa * 255 + da * (255 - sa);  // scaled by 255
  for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>((s[c] * sa * 255 + d[c] * da * (255 - sa) + outA / 2) / outA);
  d[3] = static_cast<uint8_t>((outA + 127) / 255);
}

}  // namespace

RefPtr<gfx::BitmapImage> decodePngImage(ByteSpan data) {
  std::vector<Chunk> chunks;
  if (!readChunks(data, chunks)) return nullptr;
  Header h;
  if (!parseHeader(chunks, h)) return nullptr;
  Bytes idat;
  std::vector<uint8_t> palette, trns;
  std::vector<ApngFrame> frames;
  bool haveActl = false;
  uint32_t numPlays = 0;
  for (const Chunk& c : chunks) {
    if (c.type == tag("IDAT")) {
      idat.insert(idat.end(), c.data.begin(), c.data.end());
      // An fcTL before the first IDAT makes the default image the first animation frame.
      if (!frames.empty() && frames.back().isDefaultImage) frames.back().data.insert(frames.back().data.end(), c.data.begin(), c.data.end());
    } else if (c.type == tag("PLTE")) {
      palette.assign(c.data.begin(), c.data.end());
    } else if (c.type == tag("tRNS")) {
      trns.assign(c.data.begin(), c.data.end());
    } else if (c.type == tag("acTL") && c.data.size() >= 8 && !haveActl) {
      ByteReader r(c.data);
      r.u32be();
      numPlays = r.u32be();
      haveActl = true;
    } else if (c.type == tag("fcTL") && haveActl && c.data.size() >= 26) {
      ByteReader r(c.data);
      r.u32be();  // sequence number
      ApngFrame f;
      f.width = r.u32be();
      f.height = r.u32be();
      f.x = r.u32be();
      f.y = r.u32be();
      uint16_t num = r.u16be(), den = r.u16be();
      f.duration = static_cast<double>(num) / (den ? den : 100);  // APNG spec: denominator 0 means 100
      f.dispose = r.u8();
      f.blend = r.u8();
      f.isDefaultImage = idat.empty();
      frames.push_back(std::move(f));
    } else if (c.type == tag("fdAT") && c.data.size() > 4 && !frames.empty() && !frames.back().isDefaultImage) {
      frames.back().data.insert(frames.back().data.end(), c.data.begin() + 4, c.data.end());
    }
  }
  if (idat.empty() && frames.empty()) return nullptr;
  auto toSrgb = pngTransform(chunks, h);
  if (!haveActl || frames.empty()) {
    auto bitmap = idat.empty() ? nullptr : decodeImageData(idat, h, palette, trns, toSrgb.get());
    return bitmap ? gfx::BitmapImage::create(std::move(bitmap)) : nullptr;
  }

  // Compose frames onto the canvas (APNG spec section 4.7.5, "Output buffer").
  auto canvas = gfx::Bitmap::create(h.width, h.height);
  std::vector<gfx::BitmapImage::Frame> out;
  RefPtr<gfx::Bitmap> before;  // canvas before the previous frame, for dispose op 2
  const ApngFrame* prev = nullptr;
  size_t totalBytes = 0;
  for (const ApngFrame& f : frames) {
    if (f.width == 0 || f.height == 0 || f.x + static_cast<uint64_t>(f.width) > static_cast<uint32_t>(h.width) ||
        f.y + static_cast<uint64_t>(f.height) > static_cast<uint32_t>(h.height))
      break;
    totalBytes += canvas->bytes().size();
    if (totalBytes > (size_t{512} << 20)) break;
    Header fh = h;
    fh.width = static_cast<int>(f.width);
    fh.height = static_cast<int>(f.height);
    auto pixels = decodeImageData(f.data, fh, palette, trns, toSrgb.get());
    if (!pixels) break;
    if (prev) {
      int op = prev->dispose;
      if (op == 1 || (op == 2 && !before)) {
        for (uint32_t y = 0; y < prev->height; ++y) std::memset(canvas->row(prev->y + y) + prev->x * 4, 0, prev->width * 4ull);
      } else if (op == 2) {
        canvas = before->clone();
      }
    }
    before = f.dispose == 2 ? canvas->clone() : nullptr;
    for (uint32_t y = 0; y < f.height; ++y) {
      const uint8_t* s = pixels->row(y);
      uint8_t* d = canvas->row(f.y + y) + f.x * 4;
      if (f.blend == 0) {
        std::memcpy(d, s, f.width * 4ull);
      } else {
        for (uint32_t x = 0; x < f.width; ++x) blendOver(d + x * 4, s + x * 4);
      }
    }
    out.push_back({canvas->clone(), f.duration});
    prev = &f;
  }
  if (out.empty()) {
    auto bitmap = idat.empty() ? nullptr : decodeImageData(idat, h, palette, trns, toSrgb.get());
    return bitmap ? gfx::BitmapImage::create(std::move(bitmap)) : nullptr;
  }
  if (out.size() == 1) return gfx::BitmapImage::create(out[0].bitmap);
  return gfx::BitmapImage::createAnimated(std::move(out), static_cast<int>(std::min<uint32_t>(numPlays, 1u << 30)));
}

Bytes encodePng(const gfx::Bitmap& bitmap, int level) {
  ByteWriter w;
  w.append(ByteSpan(kSignature, 8));
  auto chunk = [&](const char* type, ByteSpan body) {
    w.u32be(static_cast<uint32_t>(body.size()));
    Bytes typeAndBody(type, type + 4);
    typeAndBody.insert(typeAndBody.end(), body.begin(), body.end());
    w.append(typeAndBody);
    w.u32be(crc32(typeAndBody));
  };
  bool opaque = bitmap.isOpaque();
  int channels = opaque ? 3 : 4;
  {
    ByteWriter ihdr;
    ihdr.u32be(static_cast<uint32_t>(bitmap.width()));
    ihdr.u32be(static_cast<uint32_t>(bitmap.height()));
    ihdr.u8(8);
    ihdr.u8(opaque ? 2 : 6);
    ihdr.u8(0);
    ihdr.u8(0);
    ihdr.u8(0);
    chunk("IHDR", ihdr.bytes());
  }
  size_t rowBytes = static_cast<size_t>(bitmap.width()) * channels;
  Bytes raw;
  raw.reserve((rowBytes + 1) * bitmap.height());
  std::vector<uint8_t> prev(rowBytes, 0), cur(rowBytes), best, candidate(rowBytes);
  for (int y = 0; y < bitmap.height(); ++y) {
    const uint8_t* src = bitmap.row(y);
    for (int x = 0; x < bitmap.width(); ++x)
      for (int c = 0; c < channels; ++c) cur[x * channels + c] = src[x * 4 + c];
    // Adaptive filter: pick the filter with the smallest sum of absolute values.
    int bestFilter = 0;
    uint64_t bestScore = ~0ull;
    for (int f = 0; f < 5; ++f) {
      uint64_t score = 0;
      for (size_t i = 0; i < rowBytes; ++i) {
        int a = i >= static_cast<size_t>(channels) ? cur[i - channels] : 0;
        int b = prev[i];
        int c = i >= static_cast<size_t>(channels) ? prev[i - channels] : 0;
        int v = cur[i];
        switch (f) {
          case 1: v -= a; break;
          case 2: v -= b; break;
          case 3: v -= (a + b) / 2; break;
          case 4: v -= paeth(a, b, c); break;
          default: break;
        }
        candidate[i] = static_cast<uint8_t>(v);
        score += static_cast<uint8_t>(std::abs(static_cast<int8_t>(candidate[i])));
      }
      if (score < bestScore) {
        bestScore = score;
        bestFilter = f;
        best = candidate;
      }
    }
    raw.push_back(static_cast<uint8_t>(bestFilter));
    raw.insert(raw.end(), best.begin(), best.end());
    prev = cur;
  }
  chunk("IDAT", deflateZlib(raw, level));
  chunk("IEND", ByteSpan());
  return w.bytes();
}

}  // namespace web::codec
