#include "codec/png/partial_inflate.h"

#include <algorithm>
#include <cstdint>

namespace web::codec {

namespace {

struct Bits {
  ByteSpan data;
  size_t pos = 0;
  uint32_t buf = 0;
  int count = 0;
  bool overrun = false;
  uint32_t get(int n) {
    while (count < n) {
      if (pos >= data.size()) {
        overrun = true;
        return 0;
      }
      buf |= static_cast<uint32_t>(data[pos++]) << count;
      count += 8;
    }
    uint32_t v = buf & ((1u << n) - 1);
    buf >>= n;
    count -= n;
    return v;
  }
};

struct Code {
  uint16_t count[16] = {};
  uint16_t symbol[320] = {};
  // Builds from code lengths; rejects over-subscribed codes (incomplete codes are legal for distances).
  bool build(const uint8_t* lengths, int n) {
    for (int i = 0; i < 16; ++i) count[i] = 0;
    for (int i = 0; i < n; ++i) ++count[lengths[i]];
    int left = 1;
    for (int len = 1; len < 16; ++len) {
      left = (left << 1) - count[len];
      if (left < 0) return false;
    }
    uint16_t offs[16] = {};
    for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + count[len]);
    for (int i = 0; i < n; ++i)
      if (lengths[i]) symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
    return true;
  }
  int decode(Bits& b) const {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
      code |= static_cast<int>(b.get(1));
      if (b.overrun) return -1;
      int c = count[len];
      if (code - c < first) return symbol[index + (code - first)];
      index += c;
      first = (first + c) << 1;
      code <<= 1;
    }
    return -1;
  }
};

const uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// Decodes symbols until end-of-block, `out` reaching `limit`, or an error.
bool block(Bits& b, const Code& lit, const Code& dist, Bytes& out, size_t base, size_t limit) {
  while (out.size() < limit) {
    int sym = lit.decode(b);
    if (sym < 0) return false;
    if (sym < 256) {
      out.push_back(static_cast<uint8_t>(sym));
    } else if (sym == 256) {
      return true;
    } else {
      sym -= 257;
      if (sym >= 29) return false;
      size_t len = kLenBase[sym] + b.get(kLenExtra[sym]);
      int ds = dist.decode(b);
      if (ds < 0 || ds >= 30) return false;
      size_t d = kDistBase[ds] + b.get(kDistExtra[ds]);
      if (b.overrun || d > out.size() - base) return false;
      for (size_t i = 0; i < len && out.size() < limit; ++i) out.push_back(out[out.size() - d]);
    }
  }
  return true;
}

}  // namespace

bool inflateZlibPartial(ByteSpan zlib, size_t cap, Bytes& out) {
  if (zlib.size() < 2 || (zlib[0] & 0x0F) != 8 || ((zlib[0] << 8) | zlib[1]) % 31 != 0 || (zlib[1] & 0x20)) return false;
  Bits b;
  b.data = zlib.subspan(2);
  const size_t base = out.size(), limit = base + cap;
  bool final = false;
  while (!final && out.size() < limit) {
    final = b.get(1) != 0;
    uint32_t type = b.get(2);
    if (b.overrun) return false;
    if (type == 0) {
      b.buf = 0;  // discard bits up to the byte boundary
      b.count = 0;
      if (b.pos + 4 > b.data.size()) return false;
      size_t len = b.data[b.pos] | (b.data[b.pos + 1] << 8);
      b.pos += 4;
      size_t n = std::min({len, b.data.size() - b.pos, limit - out.size()});
      out.insert(out.end(), b.data.begin() + b.pos, b.data.begin() + b.pos + n);
      b.pos += n;
      if (n < len && out.size() < limit) return false;
    } else if (type == 1 || type == 2) {
      Code lit, dist;
      uint8_t lengths[320] = {};
      if (type == 1) {
        for (int i = 0; i < 288; ++i) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        lit.build(lengths, 288);
        for (int i = 0; i < 30; ++i) lengths[i] = 5;
        dist.build(lengths, 30);
      } else {
        int hlit = static_cast<int>(b.get(5)) + 257, hdist = static_cast<int>(b.get(5)) + 1, hclen = static_cast<int>(b.get(4)) + 4;
        if (b.overrun || hlit > 286 || hdist > 30) return false;
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        uint8_t cl[19] = {};
        for (int i = 0; i < hclen; ++i) cl[order[i]] = static_cast<uint8_t>(b.get(3));
        Code clc;
        if (!clc.build(cl, 19)) return false;
        for (int i = 0; i < hlit + hdist;) {
          int sym = clc.decode(b);
          if (sym < 0) return false;
          if (sym < 16) {
            lengths[i++] = static_cast<uint8_t>(sym);
            continue;
          }
          int rep = sym == 16 ? 3 + static_cast<int>(b.get(2)) : sym == 17 ? 3 + static_cast<int>(b.get(3)) : 11 + static_cast<int>(b.get(7));
          if (sym == 16 && i == 0) return false;
          uint8_t v = sym == 16 ? lengths[i - 1] : 0;
          if (b.overrun || i + rep > hlit + hdist) return false;
          while (rep--) lengths[i++] = v;
        }
        if (!lit.build(lengths, hlit) || !dist.build(lengths + hlit, hdist)) return false;
      }
      if (!block(b, lit, dist, out, base, limit)) return false;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace web::codec
