#include "loader/http/stream_inflate.h"

#include <algorithm>
#include <array>

namespace web::loader {
namespace {

const uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const uint8_t kClOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

const std::array<uint32_t, 256>& crcTable() {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  return table;
}

}  // namespace

StreamInflater::StreamInflater(Format format) : format_(format) {}

bool StreamInflater::readBits(unsigned n, uint32_t& value) {
  if (bitPos_ + n > buf_.size() * 8) return false;
  value = 0;
  for (unsigned i = 0; i < n; ++i, ++bitPos_) value |= static_cast<uint32_t>((buf_[bitPos_ >> 3] >> (bitPos_ & 7)) & 1) << i;
  return true;
}

// Canonical Huffman decoding one bit at a time (RFC 1951 §3.2.2).
int StreamInflater::decodeSymbol(const Huffman& h) {
  int code = 0, first = 0, index = 0;
  for (int len = 1; len <= 15; ++len) {
    uint32_t bit;
    if (!readBits(1, bit)) return -1;
    code |= static_cast<int>(bit);
    int count = h.count[len];
    if (code - count < first) return h.symbol[index + (code - first)];
    index += count;
    first = (first + count) << 1;
    code <<= 1;
  }
  return -2;
}

bool StreamInflater::buildHuffman(Huffman& h, const uint8_t* lengths, unsigned n) {
  std::fill(std::begin(h.count), std::end(h.count), 0);
  for (unsigned i = 0; i < n; ++i) h.count[lengths[i]]++;
  int left = 1;  // an over-subscribed set is corrupt; an incomplete one is tolerated
  for (int len = 1; len <= 15; ++len) {
    left = (left << 1) - h.count[len];
    if (left < 0) return false;
  }
  uint16_t offs[16] = {};
  for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<uint16_t>(offs[len] + h.count[len]);
  for (unsigned i = 0; i < n; ++i)
    if (lengths[i]) h.symbol[offs[lengths[i]]++] = static_cast<uint16_t>(i);
  return true;
}

// Returns 1 when the framing header was consumed, 0 when more input is needed, -1 when corrupt.
int StreamInflater::parseStreamHeader() {
  const std::vector<uint8_t>& b = buf_;
  if (format_ == Format::Gzip) {
    if (b.size() < 10) return 0;
    if (b[0] != 0x1f || b[1] != 0x8b || b[2] != 8 || (b[3] & 0xe0)) return -1;
    size_t p = 10;
    if (b[3] & 4) {  // FEXTRA
      if (b.size() < p + 2) return 0;
      p += 2 + (b[p] | (b[p + 1] << 8));
    }
    for (uint8_t flag : {uint8_t(8), uint8_t(16)})  // FNAME, FCOMMENT: zero-terminated
      if (b[3] & flag) {
        while (p < b.size() && b[p]) ++p;
        if (p >= b.size()) return 0;
        ++p;
      }
    if (b[3] & 2) p += 2;  // FHCRC
    if (b.size() < p) return 0;
    bitPos_ = p * 8;
    return 1;
  }
  if (b.size() < 2) return 0;
  zlib_ = (b[0] & 0x0f) == 8 && (b[0] >> 4) <= 7 && ((b[0] << 8) | b[1]) % 31 == 0 && !(b[1] & 0x20);
  if (zlib_) bitPos_ = 16;
  return 1;
}

// Reads a deflate block header (and, for dynamic blocks, the code tables) atomically.
int StreamInflater::readBlockHeader() {
  uint32_t fin, type;
  if (!readBits(1, fin) || !readBits(2, type)) return 0;
  if (type == 0) {
    bitPos_ = (bitPos_ + 7) & ~size_t(7);
    uint32_t len, nlen;
    if (!readBits(16, len) || !readBits(16, nlen)) return 0;
    if ((len ^ 0xffff) != nlen) return -1;
    storedLeft_ = len;
    final_ = fin;
    stage_ = Stage::Stored;
    return 1;
  }
  if (type == 3) return -1;
  uint8_t lengths[320] = {};
  if (type == 1) {
    for (int i = 0; i < 288; ++i) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    if (!buildHuffman(lit_, lengths, 288)) return -1;
    uint8_t dl[30];
    std::fill(dl, dl + 30, 5);
    if (!buildHuffman(dist_, dl, 30)) return -1;
  } else {
    uint32_t hlit, hdist, hclen;
    if (!readBits(5, hlit) || !readBits(5, hdist) || !readBits(4, hclen)) return 0;
    hlit += 257, hdist += 1, hclen += 4;
    if (hlit > 286 || hdist > 30) return -1;
    uint8_t cl[19] = {};
    for (uint32_t i = 0; i < hclen; ++i) {
      uint32_t v;
      if (!readBits(3, v)) return 0;
      cl[kClOrder[i]] = static_cast<uint8_t>(v);
    }
    Huffman clh;
    if (!buildHuffman(clh, cl, 19)) return -1;
    for (uint32_t i = 0; i < hlit + hdist;) {
      int sym = decodeSymbol(clh);
      if (sym < 0) return sym == -1 ? 0 : -1;
      if (sym < 16) {
        lengths[i++] = static_cast<uint8_t>(sym);
        continue;
      }
      uint32_t rep, extra;
      uint8_t value = 0;
      if (sym == 16) {
        if (i == 0) return -1;
        value = lengths[i - 1];
        if (!readBits(2, extra)) return 0;
        rep = 3 + extra;
      } else if (sym == 17) {
        if (!readBits(3, extra)) return 0;
        rep = 3 + extra;
      } else {
        if (!readBits(7, extra)) return 0;
        rep = 11 + extra;
      }
      if (i + rep > hlit + hdist) return -1;
      while (rep--) lengths[i++] = value;
    }
    if (lengths[256] == 0) return -1;  // no end-of-block code
    if (!buildHuffman(lit_, lengths, hlit) || !buildHuffman(dist_, lengths + hlit, hdist)) return -1;
  }
  final_ = fin;
  stage_ = Stage::Codes;
  return 1;
}

void StreamInflater::emit(uint8_t byte, Bytes& out) {
  out.push_back(byte);
  window_[windowPos_] = byte;
  windowPos_ = (windowPos_ + 1) & 32767;
  if (windowFill_ < 32768) ++windowFill_;
}

bool StreamInflater::run(Bytes& out) {
  while (true) {
    switch (stage_) {
      case Stage::Header: {
        int r = parseStreamHeader();
        if (r <= 0) return r == 0;
        stage_ = Stage::BlockHeader;
        break;
      }
      case Stage::BlockHeader: {
        size_t save = bitPos_;
        int r = readBlockHeader();
        if (r < 0) return false;
        if (r == 0) {
          bitPos_ = save;
          return true;
        }
        break;
      }
      case Stage::Stored: {
        size_t at = bitPos_ >> 3;
        size_t n = std::min<size_t>(storedLeft_, buf_.size() - at);
        for (size_t i = 0; i < n; ++i) emit(buf_[at + i], out);
        bitPos_ += n * 8;
        storedLeft_ -= static_cast<uint32_t>(n);
        if (storedLeft_) return true;
        stage_ = final_ ? Stage::Trailer : Stage::BlockHeader;
        break;
      }
      case Stage::Codes: {
        size_t save = bitPos_;
        int sym = decodeSymbol(lit_);
        if (sym == -2) return false;
        if (sym == -1) {
          bitPos_ = save;
          return true;
        }
        if (sym < 256) {
          emit(static_cast<uint8_t>(sym), out);
          break;
        }
        if (sym == 256) {
          stage_ = final_ ? Stage::Trailer : Stage::BlockHeader;
          break;
        }
        sym -= 257;
        if (sym >= 29) return false;
        uint32_t extra = 0, dextra = 0;
        if (!readBits(kLenExtra[sym], extra)) { bitPos_ = save; return true; }
        unsigned length = kLenBase[sym] + extra;
        int dsym = decodeSymbol(dist_);
        if (dsym == -2 || dsym >= 30) return false;
        if (dsym == -1 || !readBits(kDistExtra[dsym], dextra)) { bitPos_ = save; return true; }
        unsigned distance = kDistBase[dsym] + dextra;
        if (distance > windowFill_) return false;  // reaches before the start of the output
        for (unsigned i = 0; i < length; ++i) emit(window_[(windowPos_ - distance) & 32767], out);
        break;
      }
      case Stage::Trailer: {
        if (!checksummed_) return true;  // feed() updates the checksums with this call's output, then re-enters
        size_t at = (bitPos_ + 7) >> 3;
        if (format_ == Format::Gzip) {
          if (buf_.size() < at + 8) return true;
          auto le = [&](size_t o) { return buf_[at + o] | (buf_[at + o + 1] << 8) | (buf_[at + o + 2] << 16) | (static_cast<uint32_t>(buf_[at + o + 3]) << 24); };
          if (le(0) != (crc_ ^ 0xffffffffu) || le(4) != static_cast<uint32_t>(total_)) return false;
        } else if (zlib_) {
          if (buf_.size() < at + 4) return true;
          uint32_t want = (static_cast<uint32_t>(buf_[at]) << 24) | (buf_[at + 1] << 16) | (buf_[at + 2] << 8) | buf_[at + 3];
          if (want != ((adlerB_ << 16) | adlerA_)) return false;
        }
        stage_ = Stage::Done;
        return true;
      }
      case Stage::Done: return true;
    }
  }
}

bool StreamInflater::feed(ByteSpan in, Bytes& out) {
  if (failed_) return false;
  if (stage_ == Stage::Done) return true;  // trailing bytes after the stream are ignored
  buf_.insert(buf_.end(), in.begin(), in.end());
  size_t start = out.size();
  checksummed_ = false;
  bool ok = run(out);
  // Checksums over what this call produced.
  const auto& table = crcTable();
  for (size_t i = start; i < out.size(); ++i) {
    crc_ = table[(crc_ ^ out[i]) & 255] ^ (crc_ >> 8);
    adlerA_ = (adlerA_ + out[i]) % 65521;
    adlerB_ = (adlerB_ + adlerA_) % 65521;
  }
  total_ += out.size() - start;
  size_t drop = std::min(bitPos_ >> 3, buf_.size());
  buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(drop));
  bitPos_ -= drop * 8;
  checksummed_ = true;
  if (ok && stage_ == Stage::Trailer) ok = run(out);  // verify the trailer against the final checksums
  if (!ok) failed_ = true;
  return ok;
}

}  // namespace web::loader
