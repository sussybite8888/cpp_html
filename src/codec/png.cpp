#include "codec/png.h"

#include <cmath>
#include <cstring>

#include "codec/inflate.h"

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
    ByteSpan body = r.bytes(len);
    r.u32be();  // CRC (not verified: browsers ignore it too)
    if (r.failed()) return !chunks.empty();
    chunks.push_back({type, body});
    if (type == tag("IEND")) break;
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

// Unfilters `rows` scanlines of `rowBytes` bytes each (plus filter byte).
bool unfilter(const uint8_t* src, size_t rows, size_t rowBytes, int bpp, std::vector<uint8_t>& out) {
  out.assign(rows * rowBytes, 0);
  std::vector<uint8_t> zero(rowBytes, 0);
  for (size_t y = 0; y < rows; ++y) {
    uint8_t filter = src[y * (rowBytes + 1)];
    const uint8_t* in = src + y * (rowBytes + 1) + 1;
    uint8_t* cur = out.data() + y * rowBytes;
    const uint8_t* prev = y ? out.data() + (y - 1) * rowBytes : zero.data();
    for (size_t i = 0; i < rowBytes; ++i) {
      int a = i >= static_cast<size_t>(bpp) ? cur[i - bpp] : 0;
      int b = prev[i];
      int c = i >= static_cast<size_t>(bpp) ? prev[i - bpp] : 0;
      int v = in[i];
      switch (filter) {
        case 0: break;
        case 1: v += a; break;
        case 2: v += b; break;
        case 3: v += (a + b) / 2; break;
        case 4: v += paeth(a, b, c); break;
        default: return false;
      }
      cur[i] = static_cast<uint8_t>(v);
    }
  }
  return true;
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

RefPtr<gfx::Bitmap> decodeImageData(const Bytes& idat, const Header& h, const std::vector<uint8_t>& palette,
                                    const std::vector<uint8_t>& trns) {
  auto raw = inflateZlib(idat);
  if (!raw) return nullptr;
  int channels = channelsFor(h.colorType);
  if (!channels) return nullptr;
  int bitsPerPixel = channels * h.bitDepth;
  int bpp = std::max(1, bitsPerPixel / 8);
  auto bitmap = gfx::Bitmap::create(h.width, h.height);
  if (!h.interlace) {
    size_t rowBytes = (static_cast<size_t>(h.width) * bitsPerPixel + 7) / 8;
    if (raw->size() < (rowBytes + 1) * h.height) return nullptr;
    std::vector<uint8_t> unf;
    if (!unfilter(raw->data(), h.height, rowBytes, bpp, unf)) return nullptr;
    writePixels(unf, h, h.width, h.height, rowBytes, palette, trns, *bitmap, 0, 0, 1, 1);
    return bitmap;
  }
  // Adam7.
  static const int sx[7] = {0, 4, 0, 2, 0, 1, 0}, sy[7] = {0, 0, 4, 0, 2, 0, 1};
  static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
  size_t offset = 0;
  for (int pass = 0; pass < 7; ++pass) {
    int pw = (h.width - sx[pass] + dx[pass] - 1) / dx[pass];
    int ph = (h.height - sy[pass] + dy[pass] - 1) / dy[pass];
    if (pw <= 0 || ph <= 0) continue;
    size_t rowBytes = (static_cast<size_t>(pw) * bitsPerPixel + 7) / 8;
    if (raw->size() < offset + (rowBytes + 1) * ph) return nullptr;
    std::vector<uint8_t> unf;
    if (!unfilter(raw->data() + offset, ph, rowBytes, bpp, unf)) return nullptr;
    writePixels(unf, h, pw, ph, rowBytes, palette, trns, *bitmap, sx[pass], sy[pass], dx[pass], dy[pass]);
    offset += (rowBytes + 1) * ph;
  }
  return bitmap;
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
  if (!channelsFor(h.colorType)) return false;
  switch (h.bitDepth) {
    case 1: case 2: case 4: case 8: case 16: break;
    default: return false;
  }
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
  for (const Chunk& c : chunks)
    if (c.type == tag("acTL") && c.data.size() >= 8) {
      info.animated = true;
      info.frameCount = static_cast<int>(ByteReader(c.data).u32be());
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
  return decodeImageData(idat, h, palette, trns);
}

RefPtr<gfx::BitmapImage> decodePngImage(ByteSpan data) {
  // APNG frame assembly (fcTL/fdAT, dispose/blend ops) is part of the codec
  // package; the default frame is decoded here.
  RefPtr<gfx::Bitmap> bitmap = decodePng(data);
  if (!bitmap) return nullptr;
  return gfx::BitmapImage::create(std::move(bitmap));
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
