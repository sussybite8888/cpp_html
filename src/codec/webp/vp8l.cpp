// VP8L decoder following the "WebP Lossless Bitstream Format" specification:
// section 3 (header), 4 (transforms), 5 (color cache), 6 (entropy coding) and
// 7 (overall structure). Pixels are 0xAARRGGBB throughout.
#include "codec/webp/vp8l.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "codec/webp/tables.h"

namespace web::codec::webp {

namespace {

// Deliberate deviation: images over 2^26 pixels (about 67 MP, e.g. 8193x8193) are rejected although the formats
// allow 16383x16383. The whole image is decoded up front into 4 bytes per pixel (plus YUV/ARGB work buffers), so
// this bounds one decode to well under 1 GB on the 8 GB target machine.
constexpr size_t kMaxPixels = size_t{1} << 26;
constexpr int kNumLiteralCodes = 256, kNumLengthCodes = 24, kNumDistanceCodes = 40;
constexpr int kMaxCacheBits = 11;
constexpr int kMaxAlphabet = kNumLiteralCodes + kNumLengthCodes + (1 << kMaxCacheBits);

// Spec 6.2.1: bits are consumed from the least significant end of each byte.
class BitReader {
 public:
  BitReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  // Next `count` (<= 32) bits without consuming them; zero padded at the end.
  uint32_t peek(int count) {
    refill();
    return static_cast<uint32_t>(val_ & ((uint64_t{1} << count) - 1));
  }
  void skip(int count) {
    if (count > bits_) {
      eos_ = true;
      val_ = 0;
      bits_ = 0;
    } else {
      val_ >>= count;
      bits_ -= count;
    }
  }
  uint32_t read(int count) {
    const uint32_t v = peek(count);
    skip(count);
    return v;
  }
  // True once a read needed more bits than the data held.
  bool eos() const { return eos_; }

 private:
  void refill() {
    while (bits_ <= 56 && pos_ < n_) {
      val_ |= static_cast<uint64_t>(p_[pos_++]) << bits_;
      bits_ += 8;
    }
  }
  const uint8_t* p_;
  size_t n_, pos_ = 0;
  uint64_t val_ = 0;
  int bits_ = 0;
  bool eos_ = false;
};

// Canonical prefix code (spec 6.2.4, deflate-style ordering) with an 8-bit
// first-level table; longer codes fall back to a bit-by-bit canonical decode.
class PrefixCode {
 public:
  static constexpr int kFastBits = 8;

  // False when the lengths do not describe a complete code (a code with a
  // single used symbol is allowed and costs zero bits).
  bool build(const uint8_t* lengths, int n) {
    memset(count_, 0, sizeof count_);
    memset(fast_, 0, sizeof fast_);
    int used = 0, last = 0;
    for (int i = 0; i < n; ++i)
      if (lengths[i]) {
        ++count_[lengths[i]];
        ++used;
        last = i;
      }
    if (used == 0) return false;
    if (used == 1) {
      single_ = last;
      return true;
    }
    single_ = -1;
    int left = 1;
    for (int len = 1; len <= 15; ++len) {
      left = (left << 1) - count_[len];
      if (left < 0) return false;  // over-subscribed
    }
    if (left != 0) return false;  // incomplete
    uint16_t offset[17];
    offset[1] = 0;
    for (int len = 1; len < 16; ++len) offset[len + 1] = static_cast<uint16_t>(offset[len] + count_[len]);
    symbols_.assign(used, 0);
    uint16_t next[17];
    memcpy(next, offset, sizeof next);
    for (int i = 0; i < n; ++i)
      if (lengths[i]) symbols_[next[lengths[i]]++] = static_cast<uint16_t>(i);
    uint32_t code = 0;
    for (int len = 1; len <= 15; ++len) {
      for (int k = 0; k < count_[len]; ++k, ++code) {
        if (len > kFastBits) continue;
        uint32_t rev = 0;  // codes are sent most significant bit first
        for (int b = 0; b < len; ++b) rev |= ((code >> b) & 1) << (len - 1 - b);
        for (uint32_t i = rev; i < (1u << kFastBits); i += 1u << len)
          fast_[i] = static_cast<uint16_t>((symbols_[offset[len] + k] << 4) | len);
      }
      code <<= 1;
    }
    return true;
  }

  int decode(BitReader& br) const {
    if (single_ >= 0) return single_;
    const uint32_t bits = br.peek(15);
    const uint16_t e = fast_[bits & ((1u << kFastBits) - 1)];
    if (e) {
      br.skip(e & 15);
      return e >> 4;
    }
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; ++len) {
      code |= (bits >> (len - 1)) & 1;
      const int cnt = count_[len];
      if (code - first < cnt) {
        br.skip(len);
        return symbols_[index + code - first];
      }
      index += cnt;
      first = (first + cnt) << 1;
      code <<= 1;
    }
    return -1;
  }

 private:
  uint16_t fast_[1 << kFastBits];  // (symbol << 4) | length, 0 = not in the table
  uint16_t count_[16];
  std::vector<uint16_t> symbols_;
  int single_ = -1;
};

// The five codes of a prefix-code group: green+length+cache, red, blue, alpha, distance.
struct PrefixGroup {
  PrefixCode code[5];
};

// Spec 4: transform kinds in bitstream order.
enum TransformType { kPredictor = 0, kCrossColor = 1, kSubtractGreen = 2, kColorIndexing = 3 };

struct Transform {
  int type = 0;
  int bits = 0;           // tile size log2 (predictor, cross-color) or pixel bundling (color indexing)
  int xsize = 0, ysize = 0;  // dimensions of the image this transform applies to
  std::vector<uint32_t> data;
};

inline int subSampleSize(int size, int bits) { return (size + (1 << bits) - 1) >> bits; }

inline uint32_t addPixels(uint32_t a, uint32_t b) {
  return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) | (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu);
}
inline uint32_t average2(uint32_t a, uint32_t b) { return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b); }
inline int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// Spec 4.1, predictor 11.
inline uint32_t select(uint32_t left, uint32_t top, uint32_t topLeft) {
  int pL = 0, pT = 0;
  for (int s = 0; s < 32; s += 8) {
    const int l = (left >> s) & 0xff, t = (top >> s) & 0xff, tl = (topLeft >> s) & 0xff;
    const int p = l + t - tl;
    pL += std::abs(p - l);
    pT += std::abs(p - t);
  }
  return pL < pT ? left : top;
}
inline uint32_t clampAddSubtractFull(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t out = 0;
  for (int s = 0; s < 32; s += 8)
    out |= static_cast<uint32_t>(clamp255(static_cast<int>((a >> s) & 0xff) + static_cast<int>((b >> s) & 0xff) -
                                          static_cast<int>((c >> s) & 0xff)))
           << s;
  return out;
}
inline uint32_t clampAddSubtractHalf(uint32_t avg, uint32_t b) {
  uint32_t out = 0;
  for (int s = 0; s < 32; s += 8) {
    const int a = (avg >> s) & 0xff, c = (b >> s) & 0xff;
    out |= static_cast<uint32_t>(clamp255(a + (a - c) / 2)) << s;
  }
  return out;
}

// Spec 4.1: the prediction for mode 0..13 (14 and 15 behave like 0, as in libwebp).
inline uint32_t predict(int mode, uint32_t left, const uint32_t* up) {
  const uint32_t top = up[0], topLeft = up[-1], topRight = up[1];
  switch (mode) {
    case 1: return left;
    case 2: return top;
    case 3: return topRight;
    case 4: return topLeft;
    case 5: return average2(average2(left, topRight), top);
    case 6: return average2(left, topLeft);
    case 7: return average2(left, top);
    case 8: return average2(topLeft, top);
    case 9: return average2(top, topRight);
    case 10: return average2(average2(left, topLeft), average2(top, topRight));
    case 11: return select(left, top, topLeft);
    case 12: return clampAddSubtractFull(left, top, topLeft);
    case 13: return clampAddSubtractHalf(average2(left, top), topLeft);
    default: return 0xff000000u;
  }
}

class Decoder {
 public:
  Decoder(const uint8_t* p, size_t n) : br_(p, n) {}
  LosslessStatus decodeMain(int width, int height, std::vector<uint32_t>& out, int& rowsDecoded);

 private:
  LosslessStatus decodeImageStream(int xsize, int ysize, bool level0, std::vector<uint32_t>& out, int& rowsDecoded);
  bool readTransform(int& xsize, int& ysize);
  bool readCode(int alphabetSize, PrefixCode& code);
  bool readGroups(int numGroups, int cacheBits, std::vector<PrefixGroup>& groups);
  LosslessStatus decodePixels(int xsize, int ysize, int cacheBits, const std::vector<PrefixGroup>& groups,
                              const std::vector<uint32_t>& entropy, int metaBits, std::vector<uint32_t>& out, size_t& decoded);
  void inverseTransforms(std::vector<uint32_t>& pixels, int& rows);

  BitReader br_;
  std::vector<Transform> transforms_;
  unsigned seen_ = 0;
};

// Spec 6.2.2: reads one prefix code (simple or normal code-length coded).
bool Decoder::readCode(int alphabetSize, PrefixCode& code) {
  uint8_t lengths[kMaxAlphabet] = {};
  if (br_.read(1)) {  // simple code length code
    const int numSymbols = static_cast<int>(br_.read(1)) + 1;
    const bool first8 = br_.read(1);
    const int s0 = static_cast<int>(br_.read(first8 ? 8 : 1));
    if (s0 >= alphabetSize) return false;
    lengths[s0] = 1;
    if (numSymbols == 2) {
      const int s1 = static_cast<int>(br_.read(8));
      if (s1 >= alphabetSize) return false;
      lengths[s1] = 1;
    }
  } else {  // normal code length code
    uint8_t clLengths[19] = {};
    const int numCodes = static_cast<int>(br_.read(4)) + 4;
    for (int i = 0; i < numCodes; ++i) clLengths[kCodeLengthOrder[i]] = static_cast<uint8_t>(br_.read(3));
    PrefixCode clCode;
    if (!clCode.build(clLengths, 19)) return false;
    int maxSymbol = alphabetSize;
    if (br_.read(1)) {
      const int lengthNBits = 2 + 2 * static_cast<int>(br_.read(3));
      maxSymbol = 2 + static_cast<int>(br_.read(lengthNBits));
      if (maxSymbol > alphabetSize) return false;
    }
    int symbol = 0, prevLen = 8;
    while (symbol < alphabetSize) {
      if (maxSymbol-- == 0) break;
      if (br_.eos()) return false;
      const int len = clCode.decode(br_);
      if (len < 0) return false;
      if (len < 16) {
        lengths[symbol++] = static_cast<uint8_t>(len);
        if (len) prevLen = len;
      } else {
        const int slot = len - 16;
        static const int kExtraBits[3] = {2, 3, 7}, kOffset[3] = {3, 3, 11};
        const int repeat = static_cast<int>(br_.read(kExtraBits[slot])) + kOffset[slot];
        if (symbol + repeat > alphabetSize) return false;
        const uint8_t value = len == 16 ? static_cast<uint8_t>(prevLen) : 0;
        for (int i = 0; i < repeat; ++i) lengths[symbol++] = value;
      }
    }
  }
  if (br_.eos()) return false;
  return code.build(lengths, alphabetSize);
}

bool Decoder::readGroups(int numGroups, int cacheBits, std::vector<PrefixGroup>& groups) {
  const int alphabet[5] = {kNumLiteralCodes + kNumLengthCodes + (cacheBits > 0 ? 1 << cacheBits : 0), kNumLiteralCodes,
                           kNumLiteralCodes, kNumLiteralCodes, kNumDistanceCodes};
  groups.clear();
  for (int g = 0; g < numGroups; ++g) {
    groups.emplace_back();  // grown lazily so a short stream cannot force a huge allocation
    for (int j = 0; j < 5; ++j)
      if (!readCode(alphabet[j], groups.back().code[j])) return false;
  }
  return true;
}

// Spec 4: reads one transform header and its data.
bool Decoder::readTransform(int& xsize, int& ysize) {
  const int type = static_cast<int>(br_.read(2));
  if (seen_ & (1u << type)) return false;  // each transform may be used once
  seen_ |= 1u << type;
  Transform t;
  t.type = type;
  t.xsize = xsize;
  t.ysize = ysize;
  int rows = 0;
  switch (type) {
    case kPredictor:
    case kCrossColor:
      t.bits = static_cast<int>(br_.read(3)) + 2;
      if (decodeImageStream(subSampleSize(xsize, t.bits), subSampleSize(ysize, t.bits), false, t.data, rows) != LosslessStatus::Ok)
        return false;
      break;
    case kColorIndexing: {
      const int numColors = static_cast<int>(br_.read(8)) + 1;
      t.bits = numColors > 16 ? 0 : numColors > 4 ? 1 : numColors > 2 ? 2 : 3;
      std::vector<uint32_t> table;
      if (decodeImageStream(numColors, 1, false, table, rows) != LosslessStatus::Ok) return false;
      // The palette is stored as per-channel differences; unused entries are transparent black.
      t.data.assign(static_cast<size_t>(1) << (8 >> t.bits), 0);
      t.data[0] = table[0];
      for (int i = 1; i < numColors && i < static_cast<int>(t.data.size()); ++i) t.data[i] = addPixels(table[i], t.data[i - 1]);
      xsize = subSampleSize(xsize, t.bits);
      break;
    }
    default: break;
  }
  transforms_.push_back(std::move(t));
  return true;
}

// Spec 5 and 6: decodes entropy-coded ARGB pixels (literals, backward
// references, color cache lookups). `decoded` is the number of pixels produced.
LosslessStatus Decoder::decodePixels(int xsize, int ysize, int cacheBits, const std::vector<PrefixGroup>& groups,
                                     const std::vector<uint32_t>& entropy, int metaBits, std::vector<uint32_t>& out,
                                     size_t& decoded) {
  const size_t total = static_cast<size_t>(xsize) * ysize;
  out.assign(total, 0);
  std::vector<uint32_t> cache;
  if (cacheBits > 0) cache.assign(static_cast<size_t>(1) << cacheBits, 0);
  const int cacheShift = 32 - cacheBits;
  const int tilesPerRow = metaBits ? subSampleSize(xsize, metaBits) : 0;
  const int mask = metaBits ? (1 << metaBits) - 1 : -1;
  auto groupAt = [&](int x, int y) -> const PrefixGroup* {
    if (!metaBits) return &groups[0];
    const uint32_t idx = (entropy[static_cast<size_t>(y >> metaBits) * tilesPerRow + (x >> metaBits)] >> 8) & 0xffff;
    return idx < groups.size() ? &groups[idx] : nullptr;
  };
  size_t pos = 0;
  int col = 0, row = 0;
  const PrefixGroup* group = groupAt(0, 0);
  if (!group) return LosslessStatus::Error;
  decoded = 0;
  auto store = [&](uint32_t argb) {
    out[pos++] = argb;
    if (cacheBits) cache[(argb * 0x1e35a7bdu) >> cacheShift] = argb;
    if (++col >= xsize) col = 0, ++row;
  };
  while (pos < total) {
    if (br_.eos()) {
      decoded = pos;
      return LosslessStatus::Partial;
    }
    if (!(col & mask) && pos) {
      group = groupAt(col, row);
      if (!group) return LosslessStatus::Error;
    }
    const int s = group->code[0].decode(br_);
    if (s < 0) return LosslessStatus::Error;
    if (s < kNumLiteralCodes) {
      const int r = group->code[1].decode(br_);
      const int b = group->code[2].decode(br_);
      const int a = group->code[3].decode(br_);
      if (r < 0 || b < 0 || a < 0) return LosslessStatus::Error;
      store((static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(s) << 8) | static_cast<uint32_t>(b));
    } else if (s < kNumLiteralCodes + kNumLengthCodes) {
      // Spec 5.2.2: length and distance prefix codes with extra bits.
      auto prefixValue = [&](int sym) {
        if (sym < 4) return sym + 1;
        const int extra = (sym - 2) >> 1;
        const int offset = (2 + (sym & 1)) << extra;
        return offset + static_cast<int>(br_.read(extra)) + 1;
      };
      const int length = prefixValue(s - kNumLiteralCodes);
      const int dsym = group->code[4].decode(br_);
      if (dsym < 0) return LosslessStatus::Error;
      const int dcode = prefixValue(dsym);
      // Spec 5.2.2: the first 120 distance codes are (dx, dy) neighbourhood offsets.
      int dist;
      if (dcode > 120) {
        dist = dcode - 120;
      } else {
        const int v = kPlaneCodeMap[dcode - 1];
        dist = (v >> 4) * xsize + (8 - (v & 15));
        if (dist < 1) dist = 1;
      }
      if (static_cast<size_t>(dist) > pos || total - pos < static_cast<size_t>(length)) return LosslessStatus::Error;
      for (int i = 0; i < length; ++i) store(out[pos - dist]);
      if (pos < total) {
        group = groupAt(col, row);
        if (!group) return LosslessStatus::Error;
      }
    } else {
      const int key = s - (kNumLiteralCodes + kNumLengthCodes);
      if (!cacheBits || key >= (1 << cacheBits)) return LosslessStatus::Error;
      store(cache[key]);
    }
  }
  decoded = total;
  return br_.eos() ? LosslessStatus::Partial : LosslessStatus::Ok;
}

// Spec 7: transforms (level 0 only), color cache, prefix codes, pixel data.
LosslessStatus Decoder::decodeImageStream(int xsize, int ysize, bool level0, std::vector<uint32_t>& out, int& rowsDecoded) {
  if (xsize <= 0 || ysize <= 0 || static_cast<size_t>(xsize) * ysize > kMaxPixels) return LosslessStatus::Error;
  if (level0) {
    while (br_.read(1)) {
      if (br_.eos() || !readTransform(xsize, ysize)) return LosslessStatus::Error;
    }
  }
  int cacheBits = 0;
  if (br_.read(1)) {
    cacheBits = static_cast<int>(br_.read(4));
    if (cacheBits < 1 || cacheBits > kMaxCacheBits) return LosslessStatus::Error;
  }
  std::vector<uint32_t> entropy;
  int metaBits = 0, numGroups = 1;
  if (level0 && br_.read(1)) {
    metaBits = static_cast<int>(br_.read(3)) + 2;
    int dummy = 0;
    if (decodeImageStream(subSampleSize(xsize, metaBits), subSampleSize(ysize, metaBits), false, entropy, dummy) != LosslessStatus::Ok)
      return LosslessStatus::Error;
    uint32_t maxIndex = 0;
    for (uint32_t p : entropy) maxIndex = std::max(maxIndex, (p >> 8) & 0xffff);
    numGroups = static_cast<int>(maxIndex) + 1;
  }
  if (br_.eos()) return LosslessStatus::Error;
  std::vector<PrefixGroup> groups;
  if (!readGroups(numGroups, cacheBits, groups)) return LosslessStatus::Error;
  size_t decoded = 0;
  LosslessStatus st = decodePixels(xsize, ysize, cacheBits, groups, entropy, metaBits, out, decoded);
  if (st == LosslessStatus::Error) return st;
  rowsDecoded = static_cast<int>(decoded / static_cast<size_t>(xsize));
  if (level0 && !transforms_.empty()) {
    inverseTransforms(out, rowsDecoded);
  }
  if (st == LosslessStatus::Partial && rowsDecoded == 0) return LosslessStatus::Error;
  return st;
}

// Spec 4: undoes the transforms in reverse order on the first `rows` rows.
void Decoder::inverseTransforms(std::vector<uint32_t>& pixels, int& rows) {
  for (size_t ti = transforms_.size(); ti-- > 0;) {
    const Transform& t = transforms_[ti];
    const int width = t.xsize;
    switch (t.type) {
      case kSubtractGreen:  // 4.4
        for (size_t i = 0, n = static_cast<size_t>(width) * rows; i < n; ++i) {
          const uint32_t argb = pixels[i];
          const uint32_t green = (argb >> 8) & 0xff;
          const uint32_t rb = ((argb & 0x00ff00ffu) + ((green << 16) | green)) & 0x00ff00ffu;
          pixels[i] = (argb & 0xff00ff00u) | rb;
        }
        break;
      case kCrossColor: {  // 4.3: red and blue gain multiples of green (and red for blue)
        const int tilesPerRow = subSampleSize(width, t.bits);
        for (int y = 0; y < rows; ++y) {
          uint32_t* row = &pixels[static_cast<size_t>(y) * width];
          for (int x = 0; x < width; ++x) {
            const uint32_t code = t.data[static_cast<size_t>(y >> t.bits) * tilesPerRow + (x >> t.bits)];
            const int8_t g2r = static_cast<int8_t>(code & 0xff), g2b = static_cast<int8_t>((code >> 8) & 0xff),
                         r2b = static_cast<int8_t>((code >> 16) & 0xff);
            const uint32_t argb = row[x];
            const int8_t green = static_cast<int8_t>((argb >> 8) & 0xff);
            int newRed = (argb >> 16) & 0xff;
            int newBlue = argb & 0xff;
            newRed = (newRed + ((g2r * green) >> 5)) & 0xff;
            newBlue += (g2b * green) >> 5;
            newBlue += (r2b * static_cast<int8_t>(newRed)) >> 5;
            row[x] = (argb & 0xff00ff00u) | (static_cast<uint32_t>(newRed) << 16) | static_cast<uint32_t>(newBlue & 0xff);
          }
        }
        break;
      }
      case kPredictor: {  // 4.1
        const int tilesPerRow = subSampleSize(width, t.bits);
        for (int y = 0; y < rows; ++y) {
          uint32_t* row = &pixels[static_cast<size_t>(y) * width];
          if (y == 0) {
            row[0] = addPixels(row[0], 0xff000000u);
            for (int x = 1; x < width; ++x) row[x] = addPixels(row[x], row[x - 1]);
            continue;
          }
          const uint32_t* up = row - width;
          row[0] = addPixels(row[0], up[0]);
          for (int x = 1; x < width;) {
            const int mode = (t.data[static_cast<size_t>(y >> t.bits) * tilesPerRow + (x >> t.bits)] >> 8) & 0xf;
            const int end = std::min(width, ((x >> t.bits) + 1) << t.bits);
            for (; x < end; ++x) row[x] = addPixels(row[x], predict(mode, row[x - 1], up + x));
          }
        }
        break;
      }
      default: {  // 4.5 color indexing, with several pixels packed per input pixel
        const int packedWidth = subSampleSize(width, t.bits);
        std::vector<uint32_t> expanded(static_cast<size_t>(width) * rows);
        const int bitsPerPixel = 8 >> t.bits;
        const uint32_t pixelMask = (1u << bitsPerPixel) - 1;
        for (int y = 0; y < rows; ++y) {
          const uint32_t* src = &pixels[static_cast<size_t>(y) * packedWidth];
          uint32_t* dst = &expanded[static_cast<size_t>(y) * width];
          uint32_t packed = 0;
          for (int x = 0; x < width; ++x) {
            if (t.bits == 0 || (x & ((1 << t.bits) - 1)) == 0) packed = (src[x >> t.bits] >> 8) & 0xff;
            dst[x] = t.data[packed & pixelMask];
            packed >>= bitsPerPixel;
          }
        }
        pixels.swap(expanded);
        break;
      }
    }
  }
  pixels.resize(static_cast<size_t>(transforms_.front().xsize) * (transforms_.front().ysize));
}

LosslessStatus Decoder::decodeMain(int width, int height, std::vector<uint32_t>& out, int& rowsDecoded) {
  return decodeImageStream(width, height, true, out, rowsDecoded);
}

}  // namespace

bool parseVp8lHeader(ByteSpan data, Vp8lHeader& out) {
  if (data.size() < 5 || data[0] != 0x2f) return false;
  const uint32_t bits = data[1] | (data[2] << 8) | (data[3] << 16) | (static_cast<uint32_t>(data[4]) << 24);
  const int w = static_cast<int>(bits & 0x3fff) + 1;
  const int h = static_cast<int>((bits >> 14) & 0x3fff) + 1;
  if ((bits >> 29) != 0) return false;  // version must be 0
  if (static_cast<size_t>(w) * h > kMaxPixels) return false;
  out.width = w;
  out.height = h;
  out.hasAlpha = (bits >> 28) & 1;
  return true;
}

LosslessStatus decodeVp8l(ByteSpan data, Vp8lHeader& header, std::vector<uint32_t>& argb, int& rowsDecoded) {
  if (!parseVp8lHeader(data, header)) return LosslessStatus::Error;
  Decoder dec(data.data() + 5, data.size() - 5);
  return dec.decodeMain(header.width, header.height, argb, rowsDecoded);
}

LosslessStatus decodeVp8lStream(ByteSpan data, int width, int height, std::vector<uint32_t>& argb, int& rowsDecoded) {
  Decoder dec(data.data(), data.size());
  return dec.decodeMain(width, height, argb, rowsDecoded);
}

}  // namespace web::codec::webp
