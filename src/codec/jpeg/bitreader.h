// Entropy-coded segment bit reader (ITU T.81 B.1.1.5 and F.2.2.5). It mirrors
// libjpeg's jpeg_fill_bit_buffer / HUFF_DECODE state machine on purpose, because
// what a decoder does at the end of the data decides what a truncated file
// looks like, and Chrome (libjpeg-turbo fed through a suspending source) is
// the reference:
//   * a refill reads bytes until 57 bits are buffered (byte stuffing FF 00 -> FF);
//   * a marker stops the refill; asking for more bits than are left then
//     supplies zero bits and sets `insufficient` (the caller stops decoding
//     MCUs of that restart interval, leaving them zero, i.e. mid-gray);
//   * running out of data without a marker *suspends* the decoder: `suspended`
//     is set, the MCU in progress is discarded and nothing more is decoded.
//     Because the refill wants 57 bits, the last few bytes of a file that
//     lacks its EOI marker are never used, exactly like Chrome.
#pragma once

#include <cstddef>
#include <cstdint>

#include "codec/jpeg/tables.h"

namespace web::codec::jpeg {

class BitReader {
 public:
  BitReader(const uint8_t* begin, const uint8_t* end) : p_(begin), end_(end) {}

  // Next n (1..16) bits, MSB first (libjpeg CHECK_BIT_BUFFER + GET_BITS).
  uint32_t get(int n) {
    if (bits_ < n && !fill(n)) return 0;
    bits_ -= n;
    return static_cast<uint32_t>(buf_ >> bits_) & ((1u << n) - 1);
  }
  uint32_t bit() { return get(1); }

  // Annex F.2.2.3 DECODE: an 8-bit lookahead table, then the maxcode loop (jpeg_huff_decode).
  int decode(const HuffTable& t) {
    if (bits_ < HuffTable::kLookBits) {
      if (!fill(0)) return 0;
      if (bits_ < HuffTable::kLookBits) return slow(t, 1);
    }
    uint16_t e = t.look[static_cast<uint32_t>(buf_ >> (bits_ - HuffTable::kLookBits)) & ((1u << HuffTable::kLookBits) - 1)];
    if (e) {
      bits_ -= e >> 8;
      return e & 0xff;
    }
    return slow(t, HuffTable::kLookBits + 1);
  }

  // --- restart / marker support (B.2.5, libjpeg read_restart_marker) ---
  bool markerPending() const { return marker_ != 0; }
  int marker() const { return marker_; }
  void clearMarker() { marker_ = 0; }
  void discardBits() {
    bits_ = 0;
    buf_ = 0;
  }
  // libjpeg next_marker: skips to the next FF xx (xx not 0 or FF). False when the data ends first (suspension).
  bool nextMarker() {
    for (;;) {
      uint8_t c;
      if (!byte(c)) return false;
      while (c != 0xFF)
        if (!byte(c)) return false;
      do
        if (!byte(c)) return false;
      while (c == 0xFF);
      if (c != 0) {
        marker_ = c;
        markerPos_ = p_ - 2;
        return true;
      }
    }
  }
  // Where the caller continues parsing markers: at a pending marker, else at the read position.
  const uint8_t* resumePosition() const { return marker_ ? markerPos_ : p_; }

  bool insufficient = false;  // zero bits were supplied after a marker: the rest of the interval is skipped
  bool suspended = false;     // the data ended inside the entropy-coded segment

 private:
  static constexpr int kMinGetBits = 57;  // BIT_BUF_SIZE (64) - 7 on 64-bit builds

  bool byte(uint8_t& c) {
    if (p_ >= end_) {
      suspended = true;
      return false;
    }
    c = *p_++;
    return true;
  }

  // jpeg_fill_bit_buffer. Returns false when suspended.
  bool fill(int nbits) {
    if (suspended) return false;
    if (!marker_) {
      while (bits_ < kMinGetBits) {
        uint8_t c;
        if (!byte(c)) return false;
        if (c == 0xFF) {
          do {
            if (!byte(c)) return false;
          } while (c == 0xFF);
          if (c == 0) {
            c = 0xFF;  // stuffed byte
          } else {
            marker_ = c;  // a marker ends the segment
            markerPos_ = p_ - 2;
            break;
          }
        }
        buf_ = (buf_ << 8) | c;
        bits_ += 8;
      }
    }
    if (marker_ && nbits > bits_) {  // no_more_bytes: JWRN_HIT_MARKER, feed zeros
      insufficient = true;
      buf_ <<= (kMinGetBits - bits_);
      bits_ = kMinGetBits;
    }
    return true;
  }

  // jpeg_huff_decode: reads at least `minBits` bits, then one bit at a time until the code is complete.
  int slow(const HuffTable& t, int minBits) {
    int l = minBits;
    if (bits_ < l && !fill(l)) return 0;
    bits_ -= l;
    int32_t code = static_cast<int32_t>(buf_ >> bits_) & ((1 << l) - 1);
    while (code > t.maxcode[l]) {
      code <<= 1;
      if (bits_ < 1 && !fill(1)) return 0;
      bits_ -= 1;
      code |= static_cast<int32_t>(buf_ >> bits_) & 1;
      ++l;
    }
    if (l > 16) return 0;  // JWRN_HUFF_BAD_CODE: libjpeg warns and yields symbol 0
    return t.vals[(t.valoffset[l] + code) & 0xff];
  }

  const uint8_t* p_;
  const uint8_t* end_;
  const uint8_t* markerPos_ = nullptr;
  uint64_t buf_ = 0;
  int bits_ = 0;
  int marker_ = 0;
};

}  // namespace web::codec::jpeg
