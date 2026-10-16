// Byte buffers and a bounds-checked big-endian/little-endian reader for
// binary formats (fonts, images, WOFF, PNG chunks). Every read past the end
// returns 0 and sets failed(); callers check failed() once at the end rather
// than after every read.
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/ref_counted.h"

namespace web {

using Bytes = std::vector<uint8_t>;
using ByteSpan = std::span<const uint8_t>;

inline ByteSpan asBytes(std::string_view s) { return ByteSpan(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
inline std::string_view asStringView(ByteSpan b) { return std::string_view(reinterpret_cast<const char*>(b.data()), b.size()); }

// Immutable shared buffer: resources, font files and image data are held by
// several objects (cache, decoder, element) without copying.
class SharedBuffer : public ThreadSafeRefCounted<SharedBuffer> {
 public:
  static RefPtr<SharedBuffer> create(Bytes bytes) { return adoptRef(new SharedBuffer(std::move(bytes))); }
  static RefPtr<SharedBuffer> create(ByteSpan bytes) { return create(Bytes(bytes.begin(), bytes.end())); }
  static RefPtr<SharedBuffer> create(std::string_view s) { return create(asBytes(s)); }
  ByteSpan span() const { return bytes_; }
  const uint8_t* data() const { return bytes_.data(); }
  size_t size() const { return bytes_.size(); }
  const Bytes& bytes() const { return bytes_; }

 private:
  explicit SharedBuffer(Bytes b) : bytes_(std::move(b)) {}
  Bytes bytes_;
};

class ByteReader {
 public:
  explicit ByteReader(ByteSpan data, size_t offset = 0) : data_(data), pos_(offset) {}

  bool failed() const { return failed_; }
  size_t position() const { return pos_; }
  size_t remaining() const { return pos_ <= data_.size() ? data_.size() - pos_ : 0; }
  bool atEnd() const { return remaining() == 0; }
  void seek(size_t pos) {
    pos_ = pos;
    if (pos_ > data_.size()) failed_ = true;
  }
  void skip(size_t n) { seek(pos_ + n); }
  ByteSpan data() const { return data_; }

  uint8_t u8() {
    if (pos_ + 1 > data_.size()) return fail();
    return data_[pos_++];
  }
  uint16_t u16be() {
    if (pos_ + 2 > data_.size()) return fail();
    uint16_t v = static_cast<uint16_t>((data_[pos_] << 8) | data_[pos_ + 1]);
    pos_ += 2;
    return v;
  }
  int16_t i16be() { return static_cast<int16_t>(u16be()); }
  uint32_t u24be() {
    if (pos_ + 3 > data_.size()) return fail();
    uint32_t v = (static_cast<uint32_t>(data_[pos_]) << 16) | (data_[pos_ + 1] << 8) | data_[pos_ + 2];
    pos_ += 3;
    return v;
  }
  uint32_t u32be() {
    if (pos_ + 4 > data_.size()) return fail();
    uint32_t v = (static_cast<uint32_t>(data_[pos_]) << 24) | (static_cast<uint32_t>(data_[pos_ + 1]) << 16) |
                 (data_[pos_ + 2] << 8) | data_[pos_ + 3];
    pos_ += 4;
    return v;
  }
  int32_t i32be() { return static_cast<int32_t>(u32be()); }
  uint64_t u64be() {
    uint64_t hi = u32be();
    return (hi << 32) | u32be();
  }
  uint16_t u16le() {
    if (pos_ + 2 > data_.size()) return fail();
    uint16_t v = static_cast<uint16_t>(data_[pos_] | (data_[pos_ + 1] << 8));
    pos_ += 2;
    return v;
  }
  uint32_t u32le() {
    if (pos_ + 4 > data_.size()) return fail();
    uint32_t v = data_[pos_] | (data_[pos_ + 1] << 8) | (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
                 (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
    pos_ += 4;
    return v;
  }
  // OpenType 16.16 fixed and 2.14 fixed.
  double fixed16_16() { return i32be() / 65536.0; }
  double f2dot14() { return i16be() / 16384.0; }
  uint32_t tag() { return u32be(); }

  ByteSpan bytes(size_t n) {
    if (pos_ + n > data_.size()) {
      fail();
      return {};
    }
    ByteSpan out = data_.subspan(pos_, n);
    pos_ += n;
    return out;
  }
  std::string_view ascii(size_t n) { return asStringView(bytes(n)); }

  // Random access without moving the cursor.
  uint8_t u8At(size_t at) const { return at < data_.size() ? data_[at] : 0; }
  uint16_t u16beAt(size_t at) const { return at + 2 <= data_.size() ? static_cast<uint16_t>((data_[at] << 8) | data_[at + 1]) : 0; }
  int16_t i16beAt(size_t at) const { return static_cast<int16_t>(u16beAt(at)); }
  uint32_t u32beAt(size_t at) const {
    return at + 4 <= data_.size() ? (static_cast<uint32_t>(data_[at]) << 24) | (static_cast<uint32_t>(data_[at + 1]) << 16) |
                                        (data_[at + 2] << 8) | data_[at + 3]
                                  : 0;
  }

 private:
  uint8_t fail() {
    failed_ = true;
    pos_ = data_.size();
    return 0;
  }
  ByteSpan data_;
  size_t pos_ = 0;
  bool failed_ = false;
};

// Growable little/big-endian writer for encoders (PNG, WOFF tests).
class ByteWriter {
 public:
  Bytes& bytes() { return out_; }
  size_t size() const { return out_.size(); }
  void u8(uint8_t v) { out_.push_back(v); }
  void u16be(uint16_t v) {
    out_.push_back(static_cast<uint8_t>(v >> 8));
    out_.push_back(static_cast<uint8_t>(v));
  }
  void u32be(uint32_t v) {
    u16be(static_cast<uint16_t>(v >> 16));
    u16be(static_cast<uint16_t>(v));
  }
  void u16le(uint16_t v) {
    out_.push_back(static_cast<uint8_t>(v));
    out_.push_back(static_cast<uint8_t>(v >> 8));
  }
  void u32le(uint32_t v) {
    u16le(static_cast<uint16_t>(v));
    u16le(static_cast<uint16_t>(v >> 16));
  }
  void append(ByteSpan b) { out_.insert(out_.end(), b.begin(), b.end()); }
  void append(std::string_view s) { append(asBytes(s)); }

 private:
  Bytes out_;
};

// CRC-32 (IEEE) and Adler-32, used by PNG and zlib.
uint32_t crc32(ByteSpan data, uint32_t seed = 0);
uint32_t adler32(ByteSpan data, uint32_t seed = 1);

}  // namespace web
