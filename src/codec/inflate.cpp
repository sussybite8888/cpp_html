#include "codec/inflate.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace web::codec {

namespace {

// --- Bit reader -----------------------------------------------------------------

struct BitReader {
  ByteSpan data;
  size_t pos = 0;  // byte position
  uint32_t bitBuf = 0;
  int bitCount = 0;
  bool overrun = false;

  bool need(int n) {
    while (bitCount < n) {
      if (pos >= data.size()) {
        overrun = true;
        return false;
      }
      bitBuf |= static_cast<uint32_t>(data[pos++]) << bitCount;
      bitCount += 8;
    }
    return true;
  }
  uint32_t bits(int n) {
    if (n == 0) return 0;
    if (!need(n)) return 0;
    uint32_t v = bitBuf & ((1u << n) - 1);
    bitBuf >>= n;
    bitCount -= n;
    return v;
  }
  void alignToByte() {
    bitBuf = 0;
    bitCount = 0;
  }
};

// Canonical Huffman decoding table (RFC 1951 §3.2.2 style, counts + symbols).
struct Huffman {
  std::array<uint16_t, 16> counts{};
  std::array<uint16_t, 320> symbols{};

  bool build(const uint8_t* lengths, int n) {
    counts.fill(0);
    for (int i = 0; i < n; ++i) counts[lengths[i]]++;
    counts[0] = 0;
    int left = 1;
    for (int len = 1; len < 16; ++len) {
      left <<= 1;
      left -= counts[len];
      if (left < 0) return false;  // over-subscribed
    }
    std::array<uint16_t, 16> offs{};
    for (int len = 1; len < 15; ++len) offs[len + 1] = offs[len] + counts[len];
    for (int i = 0; i < n; ++i)
      if (lengths[i]) symbols[offs[lengths[i]]++] = static_cast<uint16_t>(i);
    return true;
  }
  int decode(BitReader& br) const {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
      code |= static_cast<int>(br.bits(1));
      if (br.overrun) return -1;
      int count = counts[len];
      if (code - count < first) return symbols[index + (code - first)];
      index += count;
      first += count;
      first <<= 1;
      code <<= 1;
    }
    return -1;
  }
};

const uint16_t kLengthBase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLengthExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const uint8_t kCodeLengthOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct InflateState {
  BitReader br;
  Bytes* out;
  bool done = false;
  bool error = false;

  bool inflateBlockData(const Huffman& lit, const Huffman& dist) {
    while (true) {
      int sym = lit.decode(br);
      if (sym < 0) return false;
      if (sym < 256) {
        out->push_back(static_cast<uint8_t>(sym));
      } else if (sym == 256) {
        return true;
      } else {
        sym -= 257;
        if (sym >= 29) return false;
        size_t len = kLengthBase[sym] + br.bits(kLengthExtra[sym]);
        int dsym = dist.decode(br);
        if (dsym < 0 || dsym >= 30) return false;
        size_t d = kDistBase[dsym] + br.bits(kDistExtra[dsym]);
        if (br.overrun || d > out->size()) return false;
        size_t start = out->size() - d;
        for (size_t i = 0; i < len; ++i) out->push_back((*out)[start + i]);
      }
    }
  }

  bool run() {
    while (!done) {
      int final = static_cast<int>(br.bits(1));
      int type = static_cast<int>(br.bits(2));
      if (br.overrun) return false;
      if (type == 0) {
        br.alignToByte();
        if (br.pos + 4 > br.data.size()) return false;
        uint16_t len = static_cast<uint16_t>(br.data[br.pos] | (br.data[br.pos + 1] << 8));
        uint16_t nlen = static_cast<uint16_t>(br.data[br.pos + 2] | (br.data[br.pos + 3] << 8));
        br.pos += 4;
        if (static_cast<uint16_t>(~len) != nlen || br.pos + len > br.data.size()) return false;
        out->insert(out->end(), br.data.begin() + br.pos, br.data.begin() + br.pos + len);
        br.pos += len;
      } else if (type == 1) {
        static Huffman fixedLit, fixedDist;
        static bool init = false;
        if (!init) {
          uint8_t lengths[288];
          for (int i = 0; i < 144; ++i) lengths[i] = 8;
          for (int i = 144; i < 256; ++i) lengths[i] = 9;
          for (int i = 256; i < 280; ++i) lengths[i] = 7;
          for (int i = 280; i < 288; ++i) lengths[i] = 8;
          fixedLit.build(lengths, 288);
          uint8_t dl[30];
          for (int i = 0; i < 30; ++i) dl[i] = 5;
          fixedDist.build(dl, 30);
          init = true;
        }
        if (!inflateBlockData(fixedLit, fixedDist)) return false;
      } else if (type == 2) {
        int hlit = static_cast<int>(br.bits(5)) + 257;
        int hdist = static_cast<int>(br.bits(5)) + 1;
        int hclen = static_cast<int>(br.bits(4)) + 4;
        if (br.overrun || hlit > 286 || hdist > 30) return false;
        uint8_t clen[19] = {0};
        for (int i = 0; i < hclen; ++i) clen[kCodeLengthOrder[i]] = static_cast<uint8_t>(br.bits(3));
        Huffman codeLen;
        if (!codeLen.build(clen, 19)) return false;
        uint8_t lengths[320] = {0};
        int i = 0;
        while (i < hlit + hdist) {
          int sym = codeLen.decode(br);
          if (sym < 0) return false;
          if (sym < 16) {
            lengths[i++] = static_cast<uint8_t>(sym);
          } else {
            int repeat;
            uint8_t value = 0;
            if (sym == 16) {
              if (i == 0) return false;
              value = lengths[i - 1];
              repeat = 3 + static_cast<int>(br.bits(2));
            } else if (sym == 17) {
              repeat = 3 + static_cast<int>(br.bits(3));
            } else {
              repeat = 11 + static_cast<int>(br.bits(7));
            }
            if (i + repeat > hlit + hdist) return false;
            while (repeat--) lengths[i++] = value;
          }
        }
        if (lengths[256] == 0) return false;
        Huffman lit, dist;
        if (!lit.build(lengths, hlit)) return false;
        if (!dist.build(lengths + hlit, hdist)) return false;
        if (!inflateBlockData(lit, dist)) return false;
      } else {
        return false;
      }
      if (final) done = true;
    }
    return true;
  }
};

bool inflateInto(ByteSpan data, Bytes& out, size_t* consumed) {
  InflateState st;
  st.br.data = data;
  st.out = &out;
  bool ok = st.run();
  if (consumed) {
    // Bytes fully consumed: whole bytes read minus any buffered unused ones.
    size_t pos = st.br.pos - static_cast<size_t>(st.br.bitCount / 8);
    *consumed = pos;
  }
  return ok;
}

// --- Deflate encoder -------------------------------------------------------------

struct BitWriter {
  Bytes out;
  uint32_t buf = 0;
  int count = 0;
  void put(uint32_t value, int bits) {
    buf |= value << count;
    count += bits;
    while (count >= 8) {
      out.push_back(static_cast<uint8_t>(buf & 0xFF));
      buf >>= 8;
      count -= 8;
    }
  }
  // Huffman codes are written MSB-first within the code.
  void putCode(uint32_t code, int len) {
    uint32_t rev = 0;
    for (int i = 0; i < len; ++i) rev |= ((code >> i) & 1) << (len - 1 - i);
    put(rev, len);
  }
  void flush() {
    if (count > 0) {
      out.push_back(static_cast<uint8_t>(buf & 0xFF));
      buf = 0;
      count = 0;
    }
  }
};

struct Token {
  uint16_t literalOrLength;  // <256 literal, else 257.. length symbol with length
  uint16_t length;
  uint16_t distance;  // 0 for literal
};

// Package-merge-free length-limited Huffman: build from frequencies, limit to
// maxBits by the simple "heap + overflow fix" approach.
void buildLengths(const std::vector<uint32_t>& freq, int maxBits, std::vector<uint8_t>& lengths) {
  size_t n = freq.size();
  lengths.assign(n, 0);
  struct Node {
    uint32_t weight;
    int left, right;
    int symbol;
  };
  std::vector<Node> nodes;
  std::vector<int> active;
  for (size_t i = 0; i < n; ++i)
    if (freq[i]) {
      nodes.push_back({freq[i], -1, -1, static_cast<int>(i)});
      active.push_back(static_cast<int>(nodes.size() - 1));
    }
  if (active.empty()) return;
  if (active.size() == 1) {
    // A lone code of length 1 is an incomplete prefix code, which zlib (and so Chrome) rejects for the code length
    // alphabet ("invalid code lengths set"). As zlib's trees.c does, give a second, never-emitted symbol length 1.
    int s = nodes[active[0]].symbol;
    lengths[s] = 1;
    lengths[s == 0 ? 1 : 0] = 1;
    return;
  }
  while (active.size() > 1) {
    std::sort(active.begin(), active.end(), [&](int a, int b) { return nodes[a].weight > nodes[b].weight; });
    int a = active.back();
    active.pop_back();
    int b = active.back();
    active.pop_back();
    nodes.push_back({nodes[a].weight + nodes[b].weight, a, b, -1});
    active.push_back(static_cast<int>(nodes.size() - 1));
  }
  // Depth-first assign depths.
  std::vector<std::pair<int, int>> stack{{active[0], 0}};
  while (!stack.empty()) {
    auto [idx, depth] = stack.back();
    stack.pop_back();
    const Node& nd = nodes[idx];
    if (nd.symbol >= 0) {
      lengths[nd.symbol] = static_cast<uint8_t>(std::max(1, depth));
    } else {
      stack.push_back({nd.left, depth + 1});
      stack.push_back({nd.right, depth + 1});
    }
  }
  // Enforce the length limit and keep the code complete (Kraft sum exactly 1; RFC 1951 §3.2.2). zlib's inflate
  // rejects over-subscribed and incomplete code sets, so both directions are fixed, in units of 2^-maxBits.
  const uint32_t full = 1u << maxBits;
  uint32_t kraft = 0;
  for (size_t i = 0; i < n; ++i) {
    if (lengths[i] > maxBits) lengths[i] = static_cast<uint8_t>(maxBits);
    if (lengths[i]) kraft += full >> lengths[i];
  }
  // Over-subscribed: lengthen the longest code that is still below maxBits (the smallest Kraft decrease).
  while (kraft > full) {
    int best = -1;
    for (size_t i = 0; i < n; ++i)
      if (lengths[i] && lengths[i] < maxBits && (best < 0 || lengths[i] > lengths[best])) best = static_cast<int>(i);
    if (best < 0) break;  // unreachable: n <= 2^maxBits for every deflate alphabet
    kraft -= full >> (lengths[best] + 1);
    lengths[best]++;
  }
  // Incomplete: shorten the longest code whose shortening still fits. Every term is a multiple of the unit of the
  // longest code, so the deficit always is too, and this ends at exactly 1.
  while (kraft < full) {
    int best = -1;
    for (size_t i = 0; i < n; ++i)
      if (lengths[i] > 1 && kraft + (full >> lengths[i]) <= full && (best < 0 || lengths[i] > lengths[best]))
        best = static_cast<int>(i);
    if (best < 0) break;
    kraft += full >> lengths[best];
    lengths[best]--;
  }
}

void buildCodes(const std::vector<uint8_t>& lengths, std::vector<uint16_t>& codes) {
  codes.assign(lengths.size(), 0);
  uint16_t blCount[16] = {0};
  for (uint8_t l : lengths) blCount[l]++;
  blCount[0] = 0;
  uint16_t next[16] = {0};
  uint32_t code = 0;
  for (int bits = 1; bits < 16; ++bits) {
    code = (code + blCount[bits - 1]) << 1;
    next[bits] = static_cast<uint16_t>(code);
  }
  for (size_t i = 0; i < lengths.size(); ++i)
    if (lengths[i]) codes[i] = next[lengths[i]]++;
}

int lengthSymbol(size_t len, int& extraBits, uint32_t& extra) {
  for (int i = 28; i >= 0; --i)
    if (len >= kLengthBase[i]) {
      extraBits = kLengthExtra[i];
      extra = static_cast<uint32_t>(len - kLengthBase[i]);
      return 257 + i;
    }
  return 257;
}

int distSymbol(size_t d, int& extraBits, uint32_t& extra) {
  for (int i = 29; i >= 0; --i)
    if (d >= kDistBase[i]) {
      extraBits = kDistExtra[i];
      extra = static_cast<uint32_t>(d - kDistBase[i]);
      return i;
    }
  return 0;
}

std::vector<Token> lz77(ByteSpan data, int level) {
  std::vector<Token> tokens;
  const size_t n = data.size();
  const int maxChain = level <= 2 ? 4 : level <= 5 ? 32 : 128;
  constexpr size_t kWindow = 32768, kMinMatch = 3, kMaxMatch = 258, kHashSize = 1 << 15;
  std::vector<int32_t> head(kHashSize, -1), prev(n, -1);
  auto hash3 = [&](size_t i) { return ((data[i] * 2654435761u) ^ (data[i + 1] * 40503u) ^ (data[i + 2] * 2246822519u)) & (kHashSize - 1); };
  size_t i = 0;
  while (i < n) {
    size_t bestLen = 0, bestDist = 0;
    if (level >= 1 && i + kMinMatch <= n) {
      uint32_t h = hash3(i);
      int32_t cand = head[h];
      int chain = maxChain;
      while (cand >= 0 && chain-- > 0 && i - cand <= kWindow) {
        size_t len = 0;
        size_t maxLen = std::min(kMaxMatch, n - i);
        while (len < maxLen && data[cand + len] == data[i + len]) ++len;
        if (len > bestLen) {
          bestLen = len;
          bestDist = i - cand;
          if (len == maxLen) break;
        }
        cand = prev[cand];
      }
      prev[i] = head[h];
      head[h] = static_cast<int32_t>(i);
    }
    if (bestLen >= kMinMatch) {
      tokens.push_back({0, static_cast<uint16_t>(bestLen), static_cast<uint16_t>(bestDist)});
      for (size_t k = 1; k < bestLen; ++k) {
        if (i + k + kMinMatch <= n) {
          uint32_t h = hash3(i + k);
          prev[i + k] = head[h];
          head[h] = static_cast<int32_t>(i + k);
        }
      }
      i += bestLen;
    } else {
      tokens.push_back({data[i], 0, 0});
      ++i;
    }
  }
  return tokens;
}

}  // namespace

std::optional<Bytes> inflateRaw(ByteSpan data) {
  Bytes out;
  if (!inflateInto(data, out, nullptr)) return std::nullopt;
  return out;
}

std::optional<Bytes> inflateZlib(ByteSpan data) {
  if (data.size() < 6) return std::nullopt;
  uint8_t cmf = data[0], flg = data[1];
  if ((cmf & 0x0F) != 8 || ((cmf << 8) | flg) % 31 != 0) return std::nullopt;
  size_t start = 2;
  if (flg & 0x20) start += 4;  // preset dictionary (unsupported, skip id)
  Bytes out;
  size_t consumed = 0;
  if (!inflateInto(data.subspan(start), out, &consumed)) return std::nullopt;
  if (start + consumed + 4 <= data.size()) {
    size_t p = start + consumed;
    uint32_t expected = (static_cast<uint32_t>(data[p]) << 24) | (data[p + 1] << 16) | (data[p + 2] << 8) | data[p + 3];
    if (adler32(out) != expected) return std::nullopt;
  }
  return out;
}

std::optional<Bytes> inflateGzip(ByteSpan data) {
  if (data.size() < 18 || data[0] != 0x1F || data[1] != 0x8B || data[2] != 8) return std::nullopt;
  uint8_t flags = data[3];
  size_t pos = 10;
  if (flags & 4) {
    if (pos + 2 > data.size()) return std::nullopt;
    size_t xlen = data[pos] | (data[pos + 1] << 8);
    pos += 2 + xlen;
  }
  if (flags & 8) {
    while (pos < data.size() && data[pos]) ++pos;
    ++pos;
  }
  if (flags & 16) {
    while (pos < data.size() && data[pos]) ++pos;
    ++pos;
  }
  if (flags & 2) pos += 2;
  if (pos >= data.size()) return std::nullopt;
  Bytes out;
  size_t consumed = 0;
  if (!inflateInto(data.subspan(pos), out, &consumed)) return std::nullopt;
  size_t p = pos + consumed;
  if (p + 8 <= data.size()) {
    uint32_t crc = data[p] | (data[p + 1] << 8) | (static_cast<uint32_t>(data[p + 2]) << 16) | (static_cast<uint32_t>(data[p + 3]) << 24);
    if (crc32(out) != crc) return std::nullopt;
  }
  return out;
}

std::optional<Bytes> inflateAuto(ByteSpan data) {
  if (data.size() >= 2 && data[0] == 0x1F && data[1] == 0x8B) return inflateGzip(data);
  if (data.size() >= 2 && (data[0] & 0x0F) == 8 && ((data[0] << 8) | data[1]) % 31 == 0) return inflateZlib(data);
  return inflateRaw(data);
}

Bytes deflateRaw(ByteSpan data, int level) {
  BitWriter bw;
  if (level <= 0 || data.empty()) {
    // Stored blocks of up to 65535 bytes.
    size_t pos = 0;
    do {
      size_t len = std::min<size_t>(65535, data.size() - pos);
      bool final = pos + len >= data.size();
      bw.put(final ? 1 : 0, 1);
      bw.put(0, 2);
      bw.flush();
      bw.out.push_back(static_cast<uint8_t>(len & 0xFF));
      bw.out.push_back(static_cast<uint8_t>(len >> 8));
      bw.out.push_back(static_cast<uint8_t>(~len & 0xFF));
      bw.out.push_back(static_cast<uint8_t>((~len >> 8) & 0xFF));
      bw.out.insert(bw.out.end(), data.begin() + pos, data.begin() + pos + len);
      pos += len;
    } while (pos < data.size());
    return bw.out;
  }

  std::vector<Token> tokens = lz77(data, level);
  // Frequencies.
  std::vector<uint32_t> litFreq(286, 0), distFreq(30, 0);
  for (const Token& t : tokens) {
    if (t.length == 0) {
      litFreq[t.literalOrLength]++;
    } else {
      int eb;
      uint32_t ex;
      litFreq[lengthSymbol(t.length, eb, ex)]++;
      distFreq[distSymbol(t.distance, eb, ex)]++;
    }
  }
  litFreq[256] = 1;
  bool useFixed = level == 1;
  std::vector<uint8_t> litLen, distLen;
  std::vector<uint16_t> litCode, distCode;
  if (useFixed) {
    litLen.assign(288, 0);
    for (int i = 0; i < 144; ++i) litLen[i] = 8;
    for (int i = 144; i < 256; ++i) litLen[i] = 9;
    for (int i = 256; i < 280; ++i) litLen[i] = 7;
    for (int i = 280; i < 288; ++i) litLen[i] = 8;
    distLen.assign(30, 5);
    bw.put(1, 1);
    bw.put(1, 2);
  } else {
    if (std::count_if(distFreq.begin(), distFreq.end(), [](uint32_t f) { return f > 0; }) == 0) distFreq[0] = 1;
    buildLengths(litFreq, 15, litLen);
    buildLengths(distFreq, 15, distLen);
    int hlit = 286, hdist = 30;
    while (hlit > 257 && litLen[hlit - 1] == 0) --hlit;
    while (hdist > 1 && distLen[hdist - 1] == 0) --hdist;
    // Code length alphabet (no run-length encoding of lengths: simple and valid).
    std::vector<uint8_t> all(litLen.begin(), litLen.begin() + hlit);
    all.insert(all.end(), distLen.begin(), distLen.begin() + hdist);
    std::vector<uint32_t> clFreq(19, 0);
    for (uint8_t l : all) clFreq[l]++;
    std::vector<uint8_t> clLen;
    buildLengths(clFreq, 7, clLen);
    std::vector<uint16_t> clCode;
    buildCodes(clLen, clCode);
    int hclen = 19;
    while (hclen > 4 && clLen[kCodeLengthOrder[hclen - 1]] == 0) --hclen;
    bw.put(1, 1);
    bw.put(2, 2);
    bw.put(static_cast<uint32_t>(hlit - 257), 5);
    bw.put(static_cast<uint32_t>(hdist - 1), 5);
    bw.put(static_cast<uint32_t>(hclen - 4), 4);
    for (int i = 0; i < hclen; ++i) bw.put(clLen[kCodeLengthOrder[i]], 3);
    for (uint8_t l : all) bw.putCode(clCode[l], clLen[l]);
  }
  buildCodes(litLen, litCode);
  buildCodes(distLen, distCode);
  for (const Token& t : tokens) {
    if (t.length == 0) {
      bw.putCode(litCode[t.literalOrLength], litLen[t.literalOrLength]);
    } else {
      int eb;
      uint32_t ex;
      int ls = lengthSymbol(t.length, eb, ex);
      bw.putCode(litCode[ls], litLen[ls]);
      if (eb) bw.put(ex, eb);
      int ds = distSymbol(t.distance, eb, ex);
      bw.putCode(distCode[ds], distLen[ds]);
      if (eb) bw.put(ex, eb);
    }
  }
  bw.putCode(litCode[256], litLen[256]);
  bw.flush();
  return bw.out;
}

Bytes deflateZlib(ByteSpan data, int level) {
  Bytes out = {0x78, 0x9C};
  Bytes body = deflateRaw(data, level);
  out.insert(out.end(), body.begin(), body.end());
  uint32_t a = adler32(data);
  out.push_back(static_cast<uint8_t>(a >> 24));
  out.push_back(static_cast<uint8_t>(a >> 16));
  out.push_back(static_cast<uint8_t>(a >> 8));
  out.push_back(static_cast<uint8_t>(a));
  return out;
}

Bytes deflateGzip(ByteSpan data, int level) {
  Bytes out = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3};
  Bytes body = deflateRaw(data, level);
  out.insert(out.end(), body.begin(), body.end());
  uint32_t c = crc32(data);
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(c >> (8 * i)));
  uint32_t n = static_cast<uint32_t>(data.size());
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(n >> (8 * i)));
  return out;
}

// Streaming inflater: buffers input and re-runs the one-shot decoder when the
// stream completes. A truly incremental implementation is part of the
// loader package; the interface is stable.
struct Inflater::Impl {
  Format format;
  Bytes buffered;
  bool finished = false;
  bool failed = false;
  size_t emitted = 0;
};

Inflater::Inflater(Format format) : impl_(std::make_unique<Impl>()) { impl_->format = format; }
Inflater::~Inflater() = default;

bool Inflater::feed(ByteSpan input, Bytes& out) {
  if (impl_->failed || impl_->finished) return !impl_->failed;
  impl_->buffered.insert(impl_->buffered.end(), input.begin(), input.end());
  std::optional<Bytes> result;
  switch (impl_->format) {
    case Format::Raw: result = inflateRaw(impl_->buffered); break;
    case Format::Zlib: result = inflateZlib(impl_->buffered); break;
    case Format::Gzip: result = inflateGzip(impl_->buffered); break;
    case Format::Auto: result = inflateAuto(impl_->buffered); break;
  }
  if (result) {
    out.insert(out.end(), result->begin() + static_cast<long>(impl_->emitted), result->end());
    impl_->emitted = result->size();
    impl_->finished = true;
  }
  return true;
}

bool Inflater::finished() const { return impl_->finished; }
bool Inflater::failed() const { return impl_->failed; }

}  // namespace web::codec
