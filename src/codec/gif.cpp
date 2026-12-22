// GIF87a/89a decoder (GIF89a specification, W3C 1998; LZW per Appendix F).
//
// The file is parsed in one structural pass (frames, extensions, color tables)
// that never decodes pixel data; readGifHeader() reuses that pass. decodeGif()
// then LZW-decodes each frame and composes it onto a canvas using the
// disposal method of the previous frame, the way Chrome does: the logical
// screen background color is ignored (the canvas starts transparent), method 2
// clears the frame rectangle to transparent, method 3 restores the canvas as
// it was before the frame was drawn.
#include "codec/gif.h"

#include <algorithm>
#include <cstring>

namespace web::codec {

namespace {

constexpr size_t kMaxCanvasPixels = size_t{1} << 26;
constexpr size_t kMaxTotalFrameBytes = size_t{512} << 20;

struct FrameInfo {
  int left = 0, top = 0, width = 0, height = 0;
  bool interlaced = false;
  size_t localTableOffset = 0;  // 0 = none
  int localTableEntries = 0;
  int minCodeSize = 0;
  size_t dataOffset = 0;  // first data sub-block (size byte)
  int delayMs = 100;
  int disposal = 0;
  int transparentIndex = -1;
};

struct Structure {
  int screenWidth = 0, screenHeight = 0;
  size_t globalTableOffset = 0;
  int globalTableEntries = 0;
  int loopField = -1;  // NETSCAPE2.0 loop count, -1 when the extension is absent
  bool anyTransparency = false;
  std::vector<FrameInfo> frames;
};

// Skips a chain of data sub-blocks starting at `r`'s position. Returns false when truncated.
bool skipSubBlocks(ByteReader& r) {
  while (true) {
    uint8_t n = r.u8();
    if (r.failed()) return false;
    if (n == 0) return true;
    r.skip(n);
    if (r.failed()) return false;
  }
}

// Parses the block structure. `maxFrames` bounds the work for header-only calls.
bool parseStructure(ByteSpan data, Structure& s, size_t maxFrames = SIZE_MAX) {
  if (data.size() < 13 || (std::memcmp(data.data(), "GIF87a", 6) != 0 && std::memcmp(data.data(), "GIF89a", 6) != 0))
    return false;
  ByteReader r(data, 6);
  s.screenWidth = r.u16le();
  s.screenHeight = r.u16le();
  uint8_t packed = r.u8();
  r.u8();  // background color index (ignored)
  r.u8();  // pixel aspect ratio
  if (packed & 0x80) {
    s.globalTableEntries = 2 << (packed & 7);
    s.globalTableOffset = r.position();
    r.skip(static_cast<size_t>(s.globalTableEntries) * 3);
    if (r.failed()) return false;
  }
  FrameInfo pending;  // state from the last Graphic Control Extension
  bool pendingValid = false;
  while (!r.atEnd() && s.frames.size() < maxFrames) {
    uint8_t intro = r.u8();
    if (intro == 0x3B) break;  // trailer
    if (intro == 0x21) {
      uint8_t label = r.u8();
      if (label == 0xF9) {  // Graphic Control Extension
        uint8_t size = r.u8();
        if (r.failed()) break;
        size_t end = r.position() + size;
        uint8_t flags = r.u8();
        uint16_t delay = r.u16le();
        uint8_t transparent = r.u8();
        if (r.failed()) break;
        r.seek(end);
        pending = FrameInfo();
        pending.disposal = (flags >> 2) & 7;
        pending.transparentIndex = (flags & 1) ? transparent : -1;
        // Chrome (following Firefox): delays of 10 ms or less become 100 ms.
        pending.delayMs = delay * 10 <= 10 ? 100 : delay * 10;
        pendingValid = true;
        if (!skipSubBlocks(r)) break;
      } else if (label == 0xFF) {  // Application Extension
        uint8_t size = r.u8();
        if (r.failed()) break;
        ByteSpan id = r.bytes(size);
        if (r.failed()) break;
        bool netscape = id.size() >= 11 && (std::memcmp(id.data(), "NETSCAPE2.0", 11) == 0 ||
                                            std::memcmp(id.data(), "ANIMEXTS1.0", 11) == 0);
        // Sub-blocks: first block {1, loop lo, loop hi}.
        while (true) {
          uint8_t n = r.u8();
          if (r.failed() || n == 0) break;
          ByteSpan block = r.bytes(n);
          if (r.failed()) break;
          if (netscape && n >= 3 && block[0] == 1 && s.loopField < 0) s.loopField = block[1] | (block[2] << 8);
        }
        if (r.failed()) break;
      } else {
        if (r.failed() || !skipSubBlocks(r)) break;
      }
      continue;
    }
    if (intro != 0x2C) continue;  // unknown byte between blocks: resynchronise like browsers do
    FrameInfo f = pendingValid ? pending : FrameInfo();
    pendingValid = false;
    f.left = r.u16le();
    f.top = r.u16le();
    f.width = r.u16le();
    f.height = r.u16le();
    uint8_t fp = r.u8();
    if (r.failed()) break;
    f.interlaced = (fp & 0x40) != 0;
    if (fp & 0x80) {
      f.localTableEntries = 2 << (fp & 7);
      f.localTableOffset = r.position();
      r.skip(static_cast<size_t>(f.localTableEntries) * 3);
    }
    f.minCodeSize = r.u8();
    f.dataOffset = r.position();
    if (r.failed()) break;
    bool complete = skipSubBlocks(r);
    if (f.width > 0 && f.height > 0) {
      if (f.transparentIndex >= 0) s.anyTransparency = true;
      s.frames.push_back(f);
    }
    if (!complete) break;
  }
  return !s.frames.empty();
}

// Canvas size: the logical screen, grown to contain every frame (Chrome does the same for
// frames outside the declared screen); a zero-sized screen takes the first frame's extent.
bool canvasSize(const Structure& s, int& w, int& h) {
  w = s.screenWidth;
  h = s.screenHeight;
  for (const FrameInfo& f : s.frames) {
    w = std::max(w, f.left + f.width);
    h = std::max(h, f.top + f.height);
  }
  return w > 0 && h > 0 && static_cast<size_t>(w) * h <= kMaxCanvasPixels;
}

// GIF89a Appendix F variable-length-code LZW. Returns the number of indices produced.
size_t lzwDecode(const Bytes& in, int minCode, uint8_t* out, size_t cap) {
  minCode = std::clamp(minCode, 2, 8);
  const int clear = 1 << minCode, eoi = clear + 1;
  uint16_t prefix[4096];
  uint8_t suffix[4096], first[4096];
  uint16_t length[4096];
  for (int i = 0; i < clear; ++i) {
    prefix[i] = 0;
    suffix[i] = first[i] = static_cast<uint8_t>(i);
    length[i] = 1;
  }
  int next = eoi + 1, size = minCode + 1, prev = -1;
  size_t pos = 0, inPos = 0;
  uint32_t bits = 0;
  int nbits = 0;
  while (pos < cap) {
    while (nbits < size && inPos < in.size()) {
      bits |= static_cast<uint32_t>(in[inPos++]) << nbits;
      nbits += 8;
    }
    if (nbits < size) break;  // truncated stream
    int code = static_cast<int>(bits & ((1u << size) - 1));
    bits >>= size;
    nbits -= size;
    if (code == clear) {
      next = eoi + 1;
      size = minCode + 1;
      prev = -1;
      continue;
    }
    if (code == eoi) break;
    if (prev < 0) {
      if (code >= clear) break;  // first code after a clear must be a literal
    } else {
      if (code > next || (code == next && next >= 4096)) break;  // invalid code
      if (next < 4096) {
        int fc = code < next ? first[code] : first[prev];
        prefix[next] = static_cast<uint16_t>(prev);
        suffix[next] = static_cast<uint8_t>(fc);
        first[next] = first[prev];
        length[next] = static_cast<uint16_t>(length[prev] + 1);
        ++next;
        if (next == (1 << size) && size < 12) ++size;
      }
    }
    size_t len = length[code];
    size_t emit = std::min(len, cap - pos);
    int c = code;
    for (size_t i = len; i-- > 0;) {
      if (pos + i < cap) out[pos + i] = suffix[c];
      c = prefix[c];
    }
    pos += emit;
    prev = code;
  }
  return pos;
}

// Joins the data sub-blocks of a frame; a truncated final block contributes what is present.
Bytes gatherData(ByteSpan data, size_t offset) {
  Bytes out;
  size_t pos = offset;
  while (pos < data.size()) {
    size_t n = data[pos++];
    if (n == 0) break;
    n = std::min(n, data.size() - pos);
    out.insert(out.end(), data.begin() + pos, data.begin() + pos + n);
    pos += n;
  }
  return out;
}

}  // namespace

std::optional<ImageHeader> readGifHeader(ByteSpan data) {
  Structure s;
  if (!parseStructure(data, s, 2)) return std::nullopt;
  int w, h;
  if (!canvasSize(s, w, h)) return std::nullopt;
  ImageHeader hdr;
  hdr.format = ImageFormat::Gif;
  hdr.width = w;
  hdr.height = h;
  hdr.animated = s.frames.size() > 1;
  hdr.hasAlpha = s.anyTransparency;
  return hdr;
}

RefPtr<gfx::BitmapImage> decodeGif(ByteSpan data) {
  Structure s;
  if (!parseStructure(data, s)) return nullptr;
  int cw, ch;
  if (!canvasSize(s, cw, ch)) return nullptr;
  auto canvas = gfx::Bitmap::create(cw, ch);
  std::vector<gfx::BitmapImage::Frame> out;
  RefPtr<gfx::Bitmap> restore;  // canvas before the previous frame, when it used disposal 3
  const FrameInfo* prevInfo = nullptr;
  size_t totalBytes = 0;
  std::vector<uint8_t> indices;
  for (const FrameInfo& f : s.frames) {
    // Palette: local table, else global. Both are optional (GIF89a §18, §20); with neither, every index is out of range
    // and paints opaque black while the transparent index stays transparent, as Chrome 157 decodes it (apple.com's
    // 1x1 lazy-load placeholder R0lGODlhAQABAHAAACH5BAEAAAAALAAAAAABAAEAAAICRAEAOw== is such a file).
    size_t tableOff = f.localTableOffset ? f.localTableOffset : s.globalTableOffset;
    int entries = !tableOff ? 0 : f.localTableOffset ? f.localTableEntries : s.globalTableEntries;
    totalBytes += static_cast<size_t>(cw) * ch * 4;
    if (totalBytes > kMaxTotalFrameBytes) break;
    // Nothing is drawn after the last kept frame, so it needs neither a restore copy nor its own copy of the canvas.
    // A 60-byte file can declare a 256 MB canvas, so each copy avoided matters.
    const bool last = &f == &s.frames.back() || totalBytes + static_cast<size_t>(cw) * ch * 4 > kMaxTotalFrameBytes;

    // Dispose of the previous frame before drawing this one.
    if (prevInfo) {
      if (prevInfo->disposal == 2) {
        for (int y = prevInfo->top; y < std::min(ch, prevInfo->top + prevInfo->height); ++y) {
          int x0 = prevInfo->left, x1 = std::min(cw, prevInfo->left + prevInfo->width);
          if (x1 > x0) std::memset(canvas->row(y) + x0 * 4, 0, static_cast<size_t>(x1 - x0) * 4);
        }
      } else if (prevInfo->disposal == 3 && restore) {
        canvas = std::move(restore);
      }
    }
    restore = nullptr;
    if (f.disposal == 3 && !last) restore = canvas->clone();

    size_t pixels = static_cast<size_t>(f.width) * f.height;
    indices.assign(pixels, 0);
    Bytes compressed = gatherData(data, f.dataOffset);
    size_t produced = lzwDecode(compressed, f.minCodeSize, indices.data(), pixels);
    if (produced == 0 && out.empty() && s.frames.size() == 1) return nullptr;

    // Row mapping: interlaced files store rows in 4 passes (GIF89a Appendix E).
    static const int passStart[4] = {0, 4, 2, 1}, passStep[4] = {8, 8, 4, 2};
    auto rowFor = [&](int storedRow) {
      if (!f.interlaced) return storedRow;
      int row = storedRow;
      for (int p = 0; p < 4; ++p) {
        int count = (f.height - passStart[p] + passStep[p] - 1) / passStep[p];
        if (count < 0) count = 0;
        if (row < count) return passStart[p] + row * passStep[p];
        row -= count;
      }
      return storedRow;
    };
    const uint8_t* table = data.data() + tableOff;
    for (int sy = 0; sy < f.height; ++sy) {
      size_t rowStart = static_cast<size_t>(sy) * f.width;
      if (rowStart >= produced) break;
      int y = f.top + rowFor(sy);
      if (y >= ch) continue;
      for (int sx = 0; sx < f.width; ++sx) {
        size_t i = rowStart + sx;
        if (i >= produced) break;
        int x = f.left + sx;
        if (x >= cw) break;
        int idx = indices[i];
        if (idx == f.transparentIndex) continue;  // leaves what is on the canvas
        uint8_t* d = canvas->row(y) + x * 4;
        if (idx < entries) {
          d[0] = table[idx * 3];
          d[1] = table[idx * 3 + 1];
          d[2] = table[idx * 3 + 2];
        } else {
          d[0] = d[1] = d[2] = 0;  // out-of-range index: black like libgif-based decoders
        }
        d[3] = 255;
      }
    }
    out.push_back({last ? std::move(canvas) : canvas->clone(), f.delayMs / 1000.0});
    if (last) break;
    prevInfo = &f;
  }
  if (out.empty()) return nullptr;
  if (out.size() == 1) return gfx::BitmapImage::create(out[0].bitmap);
  // No NETSCAPE extension: play once. Extension count N means N repeats after the first play
  // (0 = forever); BitmapImage counts total plays.
  int plays = s.loopField < 0 ? 1 : (s.loopField == 0 ? 0 : s.loopField + 1);
  return gfx::BitmapImage::createAnimated(std::move(out), plays);
}

}  // namespace web::codec
