// BMP (Windows BITMAPCOREHEADER, BITMAPINFOHEADER and its V2-V5 extensions,
// OS/2 2.x headers) and ICO/CUR containers.
//
// Pixel layouts: 1/4/8 bpp palettized, 16 bpp (555 default or BITFIELDS),
// 24 bpp, 32 bpp (BI_RGB or BITFIELDS), BI_RLE8 and BI_RLE4 (RLE leaves
// uncovered pixels transparent, as Chrome does). Rows are bottom-up unless the
// height is negative. A 32 bpp bitmap whose alpha channel is entirely zero is
// treated as opaque (Chrome's rule for the many BMPs that leave it unused).
// ICO/CUR directories select the largest entry (area, then color depth); an
// entry is either an embedded PNG or a headerless DIB whose height covers the
// XOR bitmap plus a 1-bpp AND mask.
#include "codec/bmp.h"

#include <algorithm>
#include <cstring>

#include "codec/png.h"

namespace web::codec {

namespace {

constexpr size_t kMaxPixels = size_t{1} << 26;
constexpr uint32_t kRgb = 0, kRle8 = 1, kRle4 = 2, kBitfields = 3, kAlphaBitfields = 6;

struct Dib {
  int width = 0, height = 0;  // height is the absolute value, already halved for ICO
  bool topDown = false;
  int bpp = 0;
  uint32_t compression = kRgb;
  uint32_t masks[4] = {0, 0, 0, 0};
  bool hasMasks = false;
  size_t paletteOffset = 0;  // offsets are relative to the DIB start
  int paletteEntries = 0;
  int paletteStride = 4;
  size_t pixelOffset = 0;
  int xorHeight = 0;  // rows of the color bitmap
};

uint32_t rd32(ByteSpan d, size_t at) {
  return at + 4 <= d.size() ? ByteReader(d, at).u32le() : 0;
}
uint16_t rd16(ByteSpan d, size_t at) { return at + 2 <= d.size() ? ByteReader(d, at).u16le() : 0; }

// Parses the DIB header at the start of `dib`. `ico`: height covers XOR + AND bitmaps.
// `fileOffset`: bfOffBits relative to the DIB start, or 0 when absent (ICO).
bool parseDib(ByteSpan dib, bool ico, size_t fileOffset, Dib& d) {
  if (dib.size() < 12) return false;
  uint32_t hs = rd32(dib, 0);
  int32_t w, h;
  if (hs == 12) {  // OS/2 BITMAPCOREHEADER
    w = rd16(dib, 4);
    h = static_cast<int16_t>(rd16(dib, 6));
    d.bpp = rd16(dib, 10);
    d.paletteStride = 3;
  } else if (hs >= 40 && hs <= 124 && dib.size() >= hs) {
    w = static_cast<int32_t>(rd32(dib, 4));
    h = static_cast<int32_t>(rd32(dib, 8));
    d.bpp = rd16(dib, 14);
    d.compression = rd32(dib, 16);
  } else if (hs == 16 && dib.size() >= 16) {  // OS/2 2.x short header: INFOHEADER prefix, no compression field
    w = static_cast<int32_t>(rd32(dib, 4));
    h = static_cast<int32_t>(rd32(dib, 8));
    d.bpp = rd16(dib, 14);
  } else {
    return false;
  }
  if (w <= 0 || h == 0 || w > 65535 || h == INT32_MIN || std::abs(h) > 65535) return false;
  d.width = w;
  d.topDown = h < 0;
  d.height = std::abs(h);
  d.xorHeight = d.height;
  if (ico) {
    d.height /= 2;
    d.xorHeight = d.height;
    if (d.height <= 0) return false;
  }
  if (static_cast<size_t>(d.width) * d.height > kMaxPixels) return false;
  if (d.bpp != 1 && d.bpp != 2 && d.bpp != 4 && d.bpp != 8 && d.bpp != 16 && d.bpp != 24 && d.bpp != 32) return false;
  if (d.bpp == 2) return false;  // Windows CE only
  size_t afterHeader = hs;
  uint32_t clrUsed = hs >= 40 ? rd32(dib, 32) : 0;  // V4/V5 masks apply only with BITFIELDS
  switch (d.compression) {
    case kRgb: break;
    case kRle8: if (d.bpp != 8 || d.topDown) return false; break;
    case kRle4: if (d.bpp != 4 || d.topDown) return false; break;
    case kBitfields:
    case kAlphaBitfields: if (d.bpp != 16 && d.bpp != 32) return false; break;
    default: return false;  // JPEG/PNG-in-BMP, CMYK: unsupported
  }
  if (d.compression == kBitfields || d.compression == kAlphaBitfields) {
    if (hs >= 52) {
      for (int i = 0; i < 3; ++i) d.masks[i] = rd32(dib, 40 + i * 4);
      if (hs >= 56) d.masks[3] = rd32(dib, 52);
    } else if (hs == 40) {  // masks follow the INFOHEADER
      int n = d.compression == kAlphaBitfields ? 4 : 3;
      for (int i = 0; i < n; ++i) d.masks[i] = rd32(dib, 40 + i * 4);
      afterHeader += n * 4;
    }
    d.hasMasks = true;
  }
  if (d.bpp <= 8) {
    d.paletteEntries = clrUsed ? static_cast<int>(std::min<uint32_t>(clrUsed, 1u << d.bpp)) : (1 << d.bpp);
    d.paletteOffset = afterHeader;
  }
  size_t paletteEnd = afterHeader + static_cast<size_t>(d.paletteEntries) * d.paletteStride;
  d.pixelOffset = fileOffset && fileOffset >= afterHeader && fileOffset < dib.size() ? fileOffset : paletteEnd;
  return d.pixelOffset < dib.size();
}

struct Channel {
  int shift = 0, bits = 0;
  uint32_t mask = 0;
  uint8_t extract(uint32_t px) const {
    if (!mask) return 0;
    uint32_t v = (px & mask) >> shift;
    if (bits == 8) return static_cast<uint8_t>(v);
    if (bits > 8) return static_cast<uint8_t>(v >> (bits - 8));
    return static_cast<uint8_t>(v * 255 / ((1u << bits) - 1));
  }
};
Channel makeChannel(uint32_t mask) {
  Channel c;
  c.mask = mask;
  if (!mask) return c;
  while (!((mask >> c.shift) & 1)) ++c.shift;
  uint32_t m = mask >> c.shift;
  while (m & 1) {
    ++c.bits;
    m >>= 1;
  }
  if (c.bits > 16) c.bits = 16;  // masks must be contiguous; clamp pathological ones
  return c;
}

// Decodes the DIB color data into RGBA. `ico` additionally applies the AND mask.
RefPtr<gfx::Bitmap> decodeDib(ByteSpan dib, const Dib& d, bool ico) {
  auto bitmap = gfx::Bitmap::create(d.width, d.height);
  ByteSpan pix = dib.subspan(d.pixelOffset);
  auto dstRow = [&](int fileRow) { return bitmap->row(d.topDown ? fileRow : d.height - 1 - fileRow); };

  std::vector<uint8_t> palette;  // RGBA
  if (d.bpp <= 8) {
    palette.assign(256 * 4, 0);
    for (int i = 0; i < d.paletteEntries; ++i) {
      size_t at = d.paletteOffset + static_cast<size_t>(i) * d.paletteStride;
      if (at + d.paletteStride > std::min(dib.size(), d.pixelOffset)) break;
      palette[i * 4] = dib[at + 2];
      palette[i * 4 + 1] = dib[at + 1];
      palette[i * 4 + 2] = dib[at];
      palette[i * 4 + 3] = 255;
    }
  }

  if (d.compression == kRle8 || d.compression == kRle4) {
    // Run-length data (Microsoft BMP spec): {count, value} runs and {0, code} escapes.
    int x = 0, y = 0;
    size_t i = 0;
    auto put = [&](int idx) {
      if (x < d.width && y < d.height) {
        uint8_t* p = dstRow(y) + x * 4;
        std::memcpy(p, &palette[idx * 4], 4);
      }
      ++x;
    };
    bool rle4 = d.compression == kRle4;
    while (i + 1 < pix.size() && y < d.height) {
      uint8_t count = pix[i], value = pix[i + 1];
      i += 2;
      if (count > 0) {
        for (int k = 0; k < count; ++k) put(rle4 ? (k & 1 ? value & 15 : value >> 4) : value);
        continue;
      }
      if (value == 0) { x = 0; ++y; }               // end of line
      else if (value == 1) break;                     // end of bitmap
      else if (value == 2) {                          // delta
        if (i + 1 >= pix.size()) break;
        x += pix[i];
        y += pix[i + 1];
        i += 2;
      } else {                                        // absolute run of `value` pixels
        int n = value;
        size_t bytes = rle4 ? (n + 1) / 2 : n;
        for (int k = 0; k < n; ++k) {
          size_t at = i + (rle4 ? k / 2 : k);
          if (at >= pix.size()) break;
          put(rle4 ? (k & 1 ? pix[at] & 15 : pix[at] >> 4) : pix[at]);
        }
        i += bytes + (bytes & 1);  // runs are word-aligned
      }
    }
    return bitmap;
  }

  size_t stride = ((static_cast<size_t>(d.width) * d.bpp + 31) / 32) * 4;
  Channel ch[4];
  if (d.bpp == 16 || d.bpp == 32) {
    uint32_t m[4] = {d.masks[0], d.masks[1], d.masks[2], d.masks[3]};
    if (!d.hasMasks || (!m[0] && !m[1] && !m[2])) {
      if (d.bpp == 16) { m[0] = 0x7C00; m[1] = 0x03E0; m[2] = 0x001F; m[3] = 0; }
      else { m[0] = 0x00FF0000; m[1] = 0x0000FF00; m[2] = 0x000000FF; m[3] = d.hasMasks ? 0 : 0xFF000000; }
    }
    for (int k = 0; k < 4; ++k) ch[k] = makeChannel(m[k]);
  }
  bool sawAlpha = false;
  int rows = std::min<size_t>(d.xorHeight, pix.size() / std::max<size_t>(stride, 1) + 1);
  for (int fy = 0; fy < rows; ++fy) {
    size_t off = static_cast<size_t>(fy) * stride;
    if (off >= pix.size()) break;
    const uint8_t* row = pix.data() + off;
    size_t avail = pix.size() - off;
    uint8_t* out = dstRow(fy);
    for (int x = 0; x < d.width; ++x) {
      uint8_t* p = out + x * 4;
      switch (d.bpp) {
        case 1: case 4: case 8: {
          size_t bit = static_cast<size_t>(x) * d.bpp;
          if (bit / 8 >= avail) return bitmap;
          int idx = (row[bit / 8] >> (8 - d.bpp - (bit & 7))) & ((1 << d.bpp) - 1);
          std::memcpy(p, &palette[idx * 4], 4);
          break;
        }
        case 16: {
          if (static_cast<size_t>(x) * 2 + 2 > avail) return bitmap;
          uint32_t v = row[x * 2] | (row[x * 2 + 1] << 8);
          p[0] = ch[0].extract(v); p[1] = ch[1].extract(v); p[2] = ch[2].extract(v);
          p[3] = ch[3].mask ? ch[3].extract(v) : 255;
          if (ch[3].mask && p[3]) sawAlpha = true;
          break;
        }
        case 24: {
          if (static_cast<size_t>(x) * 3 + 3 > avail) return bitmap;
          p[0] = row[x * 3 + 2]; p[1] = row[x * 3 + 1]; p[2] = row[x * 3]; p[3] = 255;
          break;
        }
        default: {  // 32
          if (static_cast<size_t>(x) * 4 + 4 > avail) return bitmap;
          uint32_t v = row[x * 4] | (row[x * 4 + 1] << 8) | (row[x * 4 + 2] << 16) | (static_cast<uint32_t>(row[x * 4 + 3]) << 24);
          p[0] = ch[0].extract(v); p[1] = ch[1].extract(v); p[2] = ch[2].extract(v);
          p[3] = ch[3].mask ? ch[3].extract(v) : 255;
          if (ch[3].mask && p[3]) sawAlpha = true;
          break;
        }
      }
    }
  }
  bool hasAlphaChannel = (d.bpp == 16 || d.bpp == 32) && ch[3].mask;
  if (hasAlphaChannel && !sawAlpha) {
    // Unused alpha channel: opaque (unless an ICO AND mask below supplies transparency).
    for (size_t i = 3; i < bitmap->bytes().size(); i += 4) bitmap->bytes()[i] = 255;
  }
  if (ico && !(hasAlphaChannel && sawAlpha)) {
    // 1-bpp AND mask after the color bitmap: set bits are transparent.
    size_t maskStride = ((static_cast<size_t>(d.width) + 31) / 32) * 4;
    size_t maskStart = d.pixelOffset + stride * d.xorHeight;
    for (int fy = 0; fy < d.height; ++fy) {
      size_t off = maskStart + static_cast<size_t>(fy) * maskStride;
      if (off + maskStride > dib.size()) break;
      uint8_t* out = dstRow(fy);
      for (int x = 0; x < d.width; ++x)
        if ((dib[off + x / 8] >> (7 - (x & 7))) & 1) std::memset(out + x * 4, 0, 4);
    }
  }
  return bitmap;
}

struct IcoEntry {
  int width = 0, height = 0, bpp = 0;
  size_t offset = 0, size = 0;
};

// Picks the largest entry (area, then bit depth). Returns false for an invalid directory.
bool pickIcoEntry(ByteSpan data, IcoEntry& best) {
  if (data.size() < 6 || rd16(data, 0) != 0) return false;
  uint16_t type = rd16(data, 2), count = rd16(data, 4);
  if ((type != 1 && type != 2) || count == 0) return false;
  bool found = false;
  for (int i = 0; i < count; ++i) {
    size_t at = 6 + static_cast<size_t>(i) * 16;
    if (at + 16 > data.size()) break;
    IcoEntry e;
    e.width = data[at] ? data[at] : 256;
    e.height = data[at + 1] ? data[at + 1] : 256;
    e.bpp = type == 1 ? rd16(data, at + 6) : 0;
    e.size = rd32(data, at + 8);
    e.offset = rd32(data, at + 12);
    if (e.offset >= data.size() || e.size == 0) continue;
    e.size = std::min(e.size, data.size() - e.offset);
    if (!found || e.width * e.height > best.width * best.height ||
        (e.width * e.height == best.width * best.height && e.bpp > best.bpp)) {
      best = e;
      found = true;
    }
  }
  return found;
}

bool isIcoData(ByteSpan d) { return d.size() >= 6 && rd16(d, 0) == 0 && (rd16(d, 2) == 1 || rd16(d, 2) == 2); }

RefPtr<gfx::Bitmap> decodeIcoEntry(ByteSpan data, const IcoEntry& e) {
  ByteSpan body = data.subspan(e.offset, e.size);
  if (isPng(body)) return decodePng(body);
  Dib d;
  if (!parseDib(body, true, 0, d) || d.compression == kRle8 || d.compression == kRle4) return nullptr;
  return decodeDib(body, d, true);
}

}  // namespace

std::optional<ImageHeader> readBmpHeader(ByteSpan data) {
  ImageHeader h;
  if (isIcoData(data)) {
    IcoEntry e;
    if (!pickIcoEntry(data, e)) return std::nullopt;
    h.format = ImageFormat::Ico;
    h.hasAlpha = true;
    ByteSpan body = data.subspan(e.offset, e.size);
    if (isPng(body)) {
      auto info = readPngInfo(body);
      if (!info) return std::nullopt;
      h.width = info->width;
      h.height = info->height;
    } else {
      Dib d;
      if (!parseDib(body, true, 0, d)) return std::nullopt;
      h.width = d.width;
      h.height = d.height;
    }
    return h;
  }
  if (data.size() < 26 || data[0] != 'B' || data[1] != 'M') return std::nullopt;
  Dib d;
  ByteSpan dib = data.subspan(14);
  if (!parseDib(dib, false, rd32(data, 10) >= 14 ? rd32(data, 10) - 14 : 0, d)) return std::nullopt;
  h.format = ImageFormat::Bmp;
  h.width = d.width;
  h.height = d.height;
  h.hasAlpha = d.compression == kRle8 || d.compression == kRle4 || d.bpp == 32 ||
               (d.hasMasks && d.masks[3] != 0);
  return h;
}

RefPtr<gfx::BitmapImage> decodeBmp(ByteSpan data) {
  if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') {
    if (data.size() < 26) return nullptr;
    Dib d;
    ByteSpan dib = data.subspan(14);
    uint32_t off = rd32(data, 10);
    if (!parseDib(dib, false, off >= 14 ? off - 14 : 0, d)) return nullptr;
    auto bitmap = decodeDib(dib, d, false);
    return bitmap ? gfx::BitmapImage::create(std::move(bitmap)) : nullptr;
  }
  IcoEntry e;
  if (!pickIcoEntry(data, e)) return nullptr;
  auto bitmap = decodeIcoEntry(data, e);
  return bitmap ? gfx::BitmapImage::create(std::move(bitmap)) : nullptr;
}

}  // namespace web::codec
