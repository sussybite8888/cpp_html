// Owner: fonts-containers-color. WOFF 1.0 container (zlib per table), sfnt assembly and bounded inflate.
#include "fonts/opentype/woff.h"

#include <algorithm>
#include <cstring>

namespace web::fonts::opentype {

namespace {

constexpr uint32_t kWoffSignature = 0x774F4646;  // 'wOFF'
constexpr uint32_t kHeadTag = 0x68656164;        // 'head'

void put16(Bytes& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}
void put32(Bytes& b, uint32_t v) {
  put16(b, static_cast<uint16_t>(v >> 16));
  put16(b, static_cast<uint16_t>(v));
}
void set32(Bytes& b, size_t at, uint32_t v) {
  b[at] = static_cast<uint8_t>(v >> 24);
  b[at + 1] = static_cast<uint8_t>(v >> 16);
  b[at + 2] = static_cast<uint8_t>(v >> 8);
  b[at + 3] = static_cast<uint8_t>(v);
}

// --- bounded inflate (RFC 1951; structure after zlib's contrib/puff.c) ---------------------------------------------

constexpr int kMaxBits = 15, kFixLCodes = 288, kMaxDCodes = 30;

struct Huffman {
  uint16_t count[kMaxBits + 1];
  uint16_t symbol[kFixLCodes];
};

struct BitSource {
  ByteSpan in;
  size_t pos = 0;
  uint32_t bitBuf = 0;
  int bitCnt = 0;
  bool bits(int need, uint32_t& out) {
    uint32_t val = bitBuf;
    while (bitCnt < need) {
      if (pos >= in.size()) return false;
      val |= static_cast<uint32_t>(in[pos++]) << bitCnt;
      bitCnt += 8;
    }
    bitBuf = val >> need;
    bitCnt -= need;
    out = val & ((1u << need) - 1);
    return true;
  }
};

// Builds canonical decoding tables from code lengths. Returns <0 for over-subscribed, >0 for incomplete, 0 complete.
int construct(Huffman& h, const uint16_t* length, int n) {
  std::fill(std::begin(h.count), std::end(h.count), uint16_t{0});
  for (int s = 0; s < n; ++s) ++h.count[length[s]];
  if (h.count[0] == n) return 0;
  int left = 1;
  for (int len = 1; len <= kMaxBits; ++len) {
    left <<= 1;
    left -= h.count[len];
    if (left < 0) return left;
  }
  uint16_t offs[kMaxBits + 1];
  offs[1] = 0;
  for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + h.count[len]);
  for (int s = 0; s < n; ++s)
    if (length[s] != 0) h.symbol[offs[length[s]]++] = static_cast<uint16_t>(s);
  return left;
}

int decodeSymbol(BitSource& s, const Huffman& h) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len <= kMaxBits; ++len) {
    uint32_t bit;
    if (!s.bits(1, bit)) return -1;
    code |= static_cast<int>(bit);
    int count = h.count[len];
    if (code - count < first) return h.symbol[index + (code - first)];
    index += count;
    first += count;
    first <<= 1;
    code <<= 1;
  }
  return -1;
}

bool inflateCodes(BitSource& s, Bytes& out, size_t maxOut, const Huffman& lencode, const Huffman& distcode) {
  static const uint16_t lens[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static const uint16_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static const uint16_t dists[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  static const uint16_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  for (;;) {
    int symbol = decodeSymbol(s, lencode);
    if (symbol < 0) return false;
    if (symbol < 256) {
      if (out.size() >= maxOut) return false;
      out.push_back(static_cast<uint8_t>(symbol));
    } else if (symbol == 256) {
      return true;
    } else {
      symbol -= 257;
      if (symbol >= 29) return false;
      uint32_t extra;
      if (!s.bits(lext[symbol], extra)) return false;
      size_t len = lens[symbol] + extra;
      int dsym = decodeSymbol(s, distcode);
      if (dsym < 0 || dsym >= kMaxDCodes) return false;
      if (!s.bits(dext[dsym], extra)) return false;
      size_t dist = dists[dsym] + extra;
      if (dist > out.size() || out.size() + len > maxOut) return false;
      size_t from = out.size() - dist;
      for (size_t i = 0; i < len; ++i) out.push_back(out[from + i]);
    }
  }
}

bool inflateBlocks(BitSource& s, Bytes& out, size_t maxOut) {
  Huffman fixedLen, fixedDist;
  bool fixedBuilt = false;
  uint32_t last = 0;
  do {
    uint32_t type;
    if (!s.bits(1, last) || !s.bits(2, type)) return false;
    if (type == 0) {  // stored (RFC 1951 3.2.4)
      s.bitBuf = 0;
      s.bitCnt = 0;
      if (s.pos + 4 > s.in.size()) return false;
      uint32_t len = s.in[s.pos] | (s.in[s.pos + 1] << 8), nlen = s.in[s.pos + 2] | (s.in[s.pos + 3] << 8);
      s.pos += 4;
      if (len != (~nlen & 0xFFFF) || s.pos + len > s.in.size() || out.size() + len > maxOut) return false;
      out.insert(out.end(), s.in.begin() + static_cast<long>(s.pos), s.in.begin() + static_cast<long>(s.pos + len));
      s.pos += len;
    } else if (type == 1) {  // fixed codes (3.2.6)
      if (!fixedBuilt) {
        uint16_t lengths[kFixLCodes];
        int sym = 0;
        for (; sym < 144; ++sym) lengths[sym] = 8;
        for (; sym < 256; ++sym) lengths[sym] = 9;
        for (; sym < 280; ++sym) lengths[sym] = 7;
        for (; sym < kFixLCodes; ++sym) lengths[sym] = 8;
        construct(fixedLen, lengths, kFixLCodes);
        for (sym = 0; sym < kMaxDCodes; ++sym) lengths[sym] = 5;
        construct(fixedDist, lengths, kMaxDCodes);
        fixedBuilt = true;
      }
      if (!inflateCodes(s, out, maxOut, fixedLen, fixedDist)) return false;
    } else if (type == 2) {  // dynamic codes (3.2.7)
      static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
      uint32_t nlen, ndist, ncode;
      if (!s.bits(5, nlen) || !s.bits(5, ndist) || !s.bits(4, ncode)) return false;
      nlen += 257;
      ndist += 1;
      ncode += 4;
      if (nlen > 286 || ndist > kMaxDCodes) return false;
      uint16_t lengths[320];
      uint32_t v;
      uint32_t i = 0;
      for (; i < ncode; ++i) {
        if (!s.bits(3, v)) return false;
        lengths[order[i]] = static_cast<uint16_t>(v);
      }
      for (; i < 19; ++i) lengths[order[i]] = 0;
      Huffman lencode, distcode;
      if (construct(lencode, lengths, 19) != 0) return false;
      uint32_t idx = 0;
      while (idx < nlen + ndist) {
        int sym = decodeSymbol(s, lencode);
        if (sym < 0) return false;
        if (sym < 16) {
          lengths[idx++] = static_cast<uint16_t>(sym);
        } else {
          uint16_t len = 0;
          uint32_t rep;
          if (sym == 16) {
            if (idx == 0 || !s.bits(2, rep)) return false;
            len = lengths[idx - 1];
            rep += 3;
          } else if (sym == 17) {
            if (!s.bits(3, rep)) return false;
            rep += 3;
          } else {
            if (!s.bits(7, rep)) return false;
            rep += 11;
          }
          if (idx + rep > nlen + ndist) return false;
          while (rep--) lengths[idx++] = len;
        }
      }
      if (lengths[256] == 0) return false;
      int err = construct(lencode, lengths, static_cast<int>(nlen));
      if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) return false;
      err = construct(distcode, lengths + nlen, static_cast<int>(ndist));
      if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) return false;
      if (!inflateCodes(s, out, maxOut, lencode, distcode)) return false;
    } else {
      return false;
    }
  } while (!last);
  return true;
}

}  // namespace

std::optional<Bytes> inflateBounded(ByteSpan data, size_t maxOutput, bool zlibWrapper) {
  BitSource s{data};
  if (zlibWrapper) {  // RFC 1950: CMF/FLG, deflate method, 32K window, no preset dictionary, FCHECK
    if (data.size() < 2) return std::nullopt;
    unsigned cmf = data[0], flg = data[1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20)) return std::nullopt;
    s.pos = 2;
  }
  Bytes out;
  out.reserve(std::min<size_t>(maxOutput, data.size() * 4 + 64));
  if (!inflateBlocks(s, out, maxOutput)) return std::nullopt;
  return out;
}

uint32_t sfntChecksum(ByteSpan data) {
  uint32_t sum = 0;
  size_t i = 0;
  for (; i + 4 <= data.size(); i += 4)
    sum += (static_cast<uint32_t>(data[i]) << 24) | (static_cast<uint32_t>(data[i + 1]) << 16) | (data[i + 2] << 8) | data[i + 3];
  if (i < data.size()) {
    uint32_t last = 0;
    for (int k = 0; i < data.size(); ++i, ++k) last |= static_cast<uint32_t>(data[i]) << (24 - 8 * k);
    sum += last;
  }
  return sum;
}

Bytes assembleSfnt(uint32_t flavor, std::vector<SfntTableData> tables, bool fixHeadAdjustment) {
  std::stable_sort(tables.begin(), tables.end(), [](const SfntTableData& a, const SfntTableData& b) { return a.tag < b.tag; });
  const size_t n = tables.size();
  Bytes out;
  size_t total = 12 + 16 * n;
  for (const SfntTableData& t : tables) total += (t.data.size() + 3) & ~size_t{3};
  out.reserve(total);
  put32(out, flavor);
  put16(out, static_cast<uint16_t>(n));
  uint16_t entrySelector = 0;
  while ((2u << entrySelector) <= n) ++entrySelector;
  uint16_t searchRange = static_cast<uint16_t>(16u << entrySelector);
  put16(out, searchRange);
  put16(out, entrySelector);
  put16(out, static_cast<uint16_t>(n * 16 - searchRange));
  size_t offset = 12 + 16 * n, headOffset = 0;
  for (SfntTableData& t : tables) {
    bool isHead = t.tag == kHeadTag && t.data.size() >= 12;
    if (isHead && fixHeadAdjustment) std::fill(t.data.begin() + 8, t.data.begin() + 12, uint8_t{0});
    put32(out, t.tag);
    put32(out, t.checksum && !(isHead && fixHeadAdjustment) ? *t.checksum : sfntChecksum(t.data));
    put32(out, static_cast<uint32_t>(offset));
    put32(out, static_cast<uint32_t>(t.data.size()));
    if (isHead) headOffset = offset;
    offset += (t.data.size() + 3) & ~size_t{3};
  }
  for (const SfntTableData& t : tables) {
    out.insert(out.end(), t.data.begin(), t.data.end());
    out.resize((out.size() + 3) & ~size_t{3}, 0);
  }
  if (fixHeadAdjustment && headOffset) set32(out, headOffset + 8, 0xB1B0AFBAu - sfntChecksum(out));
  return out;
}

bool isWoff(ByteSpan b) { return b.size() >= 4 && ByteReader(b).u32be() == kWoffSignature; }

// WOFF 1.0 section 5 (header) and 6 (table directory).
std::optional<Bytes> decodeWoff(ByteSpan woff) {
  if (woff.size() < 44) return std::nullopt;
  ByteReader r(woff);
  if (r.u32be() != kWoffSignature) return std::nullopt;
  uint32_t flavor = r.u32be(), length = r.u32be();
  uint16_t numTables = r.u16be(), reserved = r.u16be();
  uint32_t totalSfntSize = r.u32be();
  (void)reserved;  // must be zero; Chrome (OTS) does not enforce it either, so neither do we
  r.skip(4 + 20);  // major/minor version, metadata and private block descriptors (ignored)
  if (r.failed() || numTables == 0 || length > woff.size() || length < 44 + 20u * numTables) return std::nullopt;
  if (totalSfntSize < 12 + 16u * numTables || totalSfntSize > kMaxDecodedFontSize) return std::nullopt;
  ByteSpan file = woff.first(length);
  const size_t dirEnd = 44 + 20 * static_cast<size_t>(numTables);

  struct Entry {
    uint32_t tag, offset, compLength, origLength, checksum;
  };
  std::vector<Entry> entries;
  entries.reserve(numTables);
  size_t decodedTotal = 0;
  for (uint16_t i = 0; i < numTables; ++i) {
    Entry e{r.u32be(), r.u32be(), r.u32be(), r.u32be(), r.u32be()};
    if (r.failed()) return std::nullopt;
    // The directory is sorted by tag, ascending and unique (section 6); the offset is four-byte aligned, past the
    // directory and within the file; a stored table has compLength == origLength, a compressed one is smaller.
    if (!entries.empty() && e.tag <= entries.back().tag) return std::nullopt;
    if (e.offset < dirEnd || e.offset > length || e.compLength > length - e.offset) return std::nullopt;
    if (e.compLength > e.origLength) return std::nullopt;
    decodedTotal += (static_cast<size_t>(e.origLength) + 3) & ~size_t{3};
    if (decodedTotal > kMaxDecodedFontSize) return std::nullopt;
    entries.push_back(e);
  }
  // Table data blocks must not overlap (section 6: "the blocks ... must not overlap").
  std::vector<std::pair<uint32_t, uint32_t>> spans;
  for (const Entry& e : entries) spans.emplace_back(e.offset, e.offset + e.compLength);
  std::sort(spans.begin(), spans.end());
  for (size_t i = 1; i < spans.size(); ++i)
    if (spans[i].first < spans[i - 1].second) return std::nullopt;

  std::vector<SfntTableData> tables;
  for (const Entry& e : entries) {
    ByteSpan raw = file.subspan(e.offset, e.compLength);
    SfntTableData t;
    t.tag = e.tag;
    t.checksum = e.checksum;
    if (e.compLength == e.origLength) {
      t.data.assign(raw.begin(), raw.end());
    } else {
      auto inflated = inflateBounded(raw, e.origLength, true);
      if (!inflated || inflated->size() != e.origLength) return std::nullopt;
      t.data = std::move(*inflated);
    }
    tables.push_back(std::move(t));
  }
  return assembleSfnt(flavor, std::move(tables), false);
}

}  // namespace web::fonts::opentype
