// Decoders and encoders of the WHATWG Encoding Standard (https://encoding.spec.whatwg.org/):
// section 9 (single-byte), 10 (legacy multi-byte Chinese: gb18030, GBK, Big5),
// 11 (legacy multi-byte Japanese: EUC-JP, ISO-2022-JP, Shift_JIS), 12 (Korean:
// EUC-KR), 13 (legacy miscellaneous: replacement, UTF-16BE/LE, x-user-defined)
// and 8 (UTF-8). Each decoder is the standard's per-byte "handler" turned into a
// resumable state machine, so streaming across chunks is exact by construction.
#include "encoding/codec.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "base/utf.h"

namespace web::encoding::detail {

#include "generated/encoding/single_byte_indexes.inc"
#include "generated/encoding/multi_byte_indexes.inc"

namespace {

constexpr uint32_t kNoCodePoint = 0xFFFF;  // "unmapped" in the multi-byte tables

inline bool inRange(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }
inline bool isAscii(uint32_t v) { return v < 0x80; }

// Table lookup that treats out-of-range pointers and holes as null.
inline uint32_t lookup(const uint32_t* table, size_t size, size_t pointer) {
  return pointer < size ? table[pointer] : kNoCodePoint;
}
inline uint32_t jis0208(size_t p) { return lookup(kIndex_Jis0208, kIndex_Jis0208_Size, p); }
inline uint32_t jis0212(size_t p) { return lookup(kIndex_Jis0212, kIndex_Jis0212_Size, p); }

// ---- gb18030 ranges (Encoding Standard 10.1) ----
constexpr uint32_t kNoRange = 0xFFFFFFFF;  // U+FFFF is a real result here, so it cannot be the sentinel

// "index gb18030 ranges code point": null (kNoRange) for out-of-table pointers.
uint32_t gb18030RangeCodePoint(uint32_t pointer) {
  if ((pointer > 39419 && pointer < 189000) || pointer > 1237575) return kNoRange;
  if (pointer == 7457) return 0xE7C7;
  size_t lo = 0, hi = kIndexGb18030RangesSize;  // last entry with range pointer <= pointer
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (kIndexGb18030Ranges[mid][0] <= pointer) lo = mid;
    else hi = mid;
  }
  return kIndexGb18030Ranges[lo][1] + pointer - kIndexGb18030Ranges[lo][0];
}
// "index gb18030 ranges pointer": the inverse, defined for every code point.
uint32_t gb18030RangePointer(uint32_t cp) {
  if (cp == 0xE7C7) return 7457;
  size_t lo = 0, hi = kIndexGb18030RangesSize;  // last entry with code point <= cp
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (kIndexGb18030Ranges[mid][1] <= cp) lo = mid;
    else hi = mid;
  }
  return kIndexGb18030Ranges[lo][0] + cp - kIndexGb18030Ranges[lo][1];
}

// ---- Decoders ----

class Utf8Decoder : public Decoder {
 public:
  void feed(ByteSpan input, Sink& sink) override {
    size_t i = 0;
    while (i < input.size() && !sink.failed) {
      if (needed_ == 0 && input[i] < 0x80) {  // ASCII run
        sink.emit(input[i++]);
        continue;
      }
      Decoder::feed(input.subspan(i, 1), sink);
      ++i;
    }
  }

 protected:
  // Section 8.1 "UTF-8 decoder".
  void handle(uint8_t b, Sink& sink) override {
    if (needed_ == 0) {
      if (b < 0x80) sink.emit(b);
      else if (inRange(b, 0xC2, 0xDF)) { needed_ = 1; cp_ = b & 0x1F; }
      else if (inRange(b, 0xE0, 0xEF)) {
        if (b == 0xE0) lower_ = 0xA0;
        if (b == 0xED) upper_ = 0x9F;
        needed_ = 2;
        cp_ = b & 0xF;
      } else if (inRange(b, 0xF0, 0xF4)) {
        if (b == 0xF0) lower_ = 0x90;
        if (b == 0xF4) upper_ = 0x8F;
        needed_ = 3;
        cp_ = b & 7;
      } else sink.error();
      return;
    }
    if (!inRange(b, lower_, upper_)) {
      cp_ = needed_ = seen_ = 0;
      lower_ = 0x80;
      upper_ = 0xBF;
      prepend({b});
      sink.error();
      return;
    }
    lower_ = 0x80;
    upper_ = 0xBF;
    cp_ = (cp_ << 6) | (b & 0x3F);
    if (++seen_ != needed_) return;
    uint32_t cp = cp_;
    cp_ = needed_ = seen_ = 0;
    sink.emit(cp);
  }
  bool eof(Sink& sink) override {
    if (needed_ != 0) {
      needed_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  uint32_t cp_ = 0;
  int needed_ = 0, seen_ = 0;
  uint8_t lower_ = 0x80, upper_ = 0xBF;
};

// Section 9.1 single-byte decoder.
class SingleByteDecoder : public Decoder {
 public:
  explicit SingleByteDecoder(const uint16_t* table) : table_(table) {}

 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (b < 0x80) return sink.emit(b);
    uint16_t cp = table_[b - 0x80];
    if (cp == 0xFFFD) sink.error();
    else sink.emit(cp);
  }
  bool eof(Sink&) override { return true; }

 private:
  const uint16_t* table_;
};

// Section 14.? x-user-defined decoder.
class XUserDefinedDecoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override { sink.emit(b < 0x80 ? b : 0xF780 + b - 0x80); }
  bool eof(Sink&) override { return true; }
};

// Section 13.1 replacement decoder: one error for the whole non-empty input.
class ReplacementDecoder : public Decoder {
 protected:
  void handle(uint8_t, Sink& sink) override {
    if (done_) return;
    done_ = true;
    sink.error();
  }
  bool eof(Sink&) override { return true; }

 private:
  bool done_ = false;
};

// Section 14.2 UTF-16BE / UTF-16LE decoder.
class Utf16Decoder : public Decoder {
 public:
  explicit Utf16Decoder(bool bigEndian) : be_(bigEndian) {}

 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (!haveLead_) {
      lead_ = b;
      haveLead_ = true;
      return;
    }
    uint32_t cu = be_ ? (uint32_t(lead_) << 8) + b : (uint32_t(b) << 8) + lead_;
    haveLead_ = false;
    if (leadSurrogate_) {
      uint32_t ls = leadSurrogate_;
      leadSurrogate_ = 0;
      if (inRange(cu, 0xDC00, 0xDFFF)) return sink.emit(0x10000 + ((ls - 0xD800) << 10) + (cu - 0xDC00));
      // Not a trail surrogate: reprocess the two bytes of cu (in stream order).
      prepend({lead_, b});
      return sink.error();
    }
    if (inRange(cu, 0xD800, 0xDBFF)) {
      leadSurrogate_ = cu;
      return;
    }
    if (inRange(cu, 0xDC00, 0xDFFF)) return sink.error();
    sink.emit(cu);
  }
  bool eof(Sink& sink) override {
    if (haveLead_ || leadSurrogate_) {
      haveLead_ = false;
      leadSurrogate_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  bool be_;
  bool haveLead_ = false;
  uint8_t lead_ = 0;
  uint32_t leadSurrogate_ = 0;
};

// Section 10.1 gb18030 decoder (GBK shares it: the standard defines GBK's decoder as gb18030's).
class Gb18030Decoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (third_) {
      if (!inRange(b, 0x30, 0x39)) {
        uint8_t s = second_, t = third_;
        first_ = second_ = third_ = 0;
        prepend({s, t, b});
        return sink.error();
      }
      uint32_t pointer = (first_ - 0x81u) * 10 * 126 * 10 + (second_ - 0x30u) * 10 * 126 + (third_ - 0x81u) * 10 + (b - 0x30u);
      uint32_t cp = gb18030RangeCodePoint(pointer);
      first_ = second_ = third_ = 0;
      if (cp == kNoRange) return sink.error();
      return sink.emit(cp);
    }
    if (second_) {
      if (inRange(b, 0x81, 0xFE)) {
        third_ = b;
        return;
      }
      uint8_t s = second_;
      first_ = second_ = 0;
      prepend({s, b});
      return sink.error();
    }
    if (first_) {
      if (inRange(b, 0x30, 0x39)) {
        second_ = b;
        return;
      }
      uint8_t lead = first_;
      first_ = 0;
      uint32_t cp = kNoCodePoint;
      uint32_t offset = b < 0x7F ? 0x40 : 0x41;
      if (inRange(b, 0x40, 0x7E) || inRange(b, 0x80, 0xFE))
        cp = lookup(kIndex_Gb18030, kIndex_Gb18030_Size, (lead - 0x81u) * 190 + (b - offset));
      if (cp != kNoCodePoint) return sink.emit(cp);
      if (isAscii(b)) prepend({b});
      return sink.error();
    }
    if (isAscii(b)) return sink.emit(b);
    if (b == 0x80) return sink.emit(0x20AC);
    if (b == 0xFF) return sink.error();
    first_ = b;
  }
  bool eof(Sink& sink) override {
    if (first_ || second_ || third_) {
      first_ = second_ = third_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  uint8_t first_ = 0, second_ = 0, third_ = 0;
};

// Section 10.2 Big5 decoder.
class Big5Decoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (lead_) {
      uint8_t lead = lead_;
      lead_ = 0;
      uint32_t offset = b < 0x7F ? 0x40 : 0x62;
      size_t pointer = SIZE_MAX;
      if (inRange(b, 0x40, 0x7E) || inRange(b, 0xA1, 0xFE)) pointer = (lead - 0x81u) * 157 + (b - offset);
      switch (pointer) {  // the four pointers that decode to a base letter plus a combining mark
        case 1133: sink.emit(0xCA); return sink.emit(0x304);
        case 1135: sink.emit(0xCA); return sink.emit(0x30C);
        case 1164: sink.emit(0xEA); return sink.emit(0x304);
        case 1166: sink.emit(0xEA); return sink.emit(0x30C);
        default: break;
      }
      uint32_t cp = pointer == SIZE_MAX ? kNoCodePoint : lookup(kIndex_Big5, kIndex_Big5_Size, pointer);
      if (cp != kNoCodePoint) return sink.emit(cp);
      if (isAscii(b)) prepend({b});
      return sink.error();
    }
    if (isAscii(b)) return sink.emit(b);
    if (inRange(b, 0x81, 0xFE)) {
      lead_ = b;
      return;
    }
    sink.error();
  }
  bool eof(Sink& sink) override {
    if (lead_) {
      lead_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  uint8_t lead_ = 0;
};

// Section 11.1 EUC-JP decoder.
class EucJpDecoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (lead_ == 0x8E && inRange(b, 0xA1, 0xDF)) {
      lead_ = 0;
      return sink.emit(0xFF61 - 0xA1 + b);
    }
    if (lead_ == 0x8F && inRange(b, 0xA1, 0xFE)) {
      jis0212_ = true;
      lead_ = b;
      return;
    }
    if (lead_) {
      uint8_t lead = lead_;
      lead_ = 0;
      uint32_t cp = kNoCodePoint;
      if (inRange(lead, 0xA1, 0xFE) && inRange(b, 0xA1, 0xFE)) {
        size_t pointer = (lead - 0xA1u) * 94 + (b - 0xA1u);
        cp = jis0212_ ? jis0212(pointer) : jis0208(pointer);
      }
      jis0212_ = false;
      if (cp != kNoCodePoint) return sink.emit(cp);
      if (isAscii(b)) prepend({b});
      return sink.error();
    }
    if (isAscii(b)) return sink.emit(b);
    if (b == 0x8E || b == 0x8F || inRange(b, 0xA1, 0xFE)) {
      lead_ = b;
      return;
    }
    sink.error();
  }
  bool eof(Sink& sink) override {
    if (lead_) {
      lead_ = 0;
      jis0212_ = false;
      sink.error();
    }
    return true;
  }

 private:
  uint8_t lead_ = 0;
  bool jis0212_ = false;
};

// Section 11.2 ISO-2022-JP decoder.
class Iso2022JpDecoder : public Decoder {
 protected:
  enum State : uint8_t { Ascii, Roman, Katakana, LeadByte, TrailByte, EscapeStart, Escape };

  void handle(uint8_t b, Sink& sink) override {
    switch (state_) {
      case Ascii:
        if (b == 0x1B) { state_ = EscapeStart; return; }
        if (isAscii(b) && b != 0x0E && b != 0x0F) { outputFlag_ = false; return sink.emit(b); }
        outputFlag_ = false;
        return sink.error();
      case Roman:
        if (b == 0x1B) { state_ = EscapeStart; return; }
        if (b == 0x5C) { outputFlag_ = false; return sink.emit(0xA5); }
        if (b == 0x7E) { outputFlag_ = false; return sink.emit(0x203E); }
        if (isAscii(b) && b != 0x0E && b != 0x0F) { outputFlag_ = false; return sink.emit(b); }
        outputFlag_ = false;
        return sink.error();
      case Katakana:
        if (b == 0x1B) { state_ = EscapeStart; return; }
        if (inRange(b, 0x21, 0x5F)) { outputFlag_ = false; return sink.emit(0xFF61 - 0x21 + b); }
        outputFlag_ = false;
        return sink.error();
      case LeadByte:
        if (b == 0x1B) { state_ = EscapeStart; return; }
        if (inRange(b, 0x21, 0x7E)) {
          outputFlag_ = false;
          lead_ = b;
          state_ = TrailByte;
          return;
        }
        outputFlag_ = false;
        return sink.error();
      case TrailByte: {
        if (b == 0x1B) {
          state_ = EscapeStart;
          return sink.error();
        }
        state_ = LeadByte;
        if (inRange(b, 0x21, 0x7E)) {
          uint32_t cp = jis0208((lead_ - 0x21u) * 94 + (b - 0x21u));
          if (cp == kNoCodePoint) return sink.error();
          return sink.emit(cp);
        }
        return sink.error();
      }
      case EscapeStart:
        if (b == 0x24 || b == 0x28) {
          lead_ = b;
          state_ = Escape;
          return;
        }
        prepend({b});
        outputFlag_ = false;
        state_ = output_;
        return sink.error();
      case Escape: {
        uint8_t l = lead_;
        lead_ = 0;
        int next = -1;
        if (l == 0x28 && b == 0x42) next = Ascii;
        else if (l == 0x28 && b == 0x4A) next = Roman;
        else if (l == 0x28 && b == 0x49) next = Katakana;
        else if (l == 0x24 && (b == 0x40 || b == 0x42)) next = LeadByte;
        if (next >= 0) {
          state_ = output_ = static_cast<State>(next);
          bool wasOutput = outputFlag_;
          outputFlag_ = true;
          if (wasOutput) sink.error();  // two escapes in a row without text between them
          return;
        }
        prepend({l, b});
        outputFlag_ = false;
        state_ = output_;
        return sink.error();
      }
    }
  }
  bool eof(Sink& sink) override {
    switch (state_) {
      case TrailByte:
        state_ = LeadByte;
        sink.error();
        return true;
      case EscapeStart:
        state_ = output_;
        sink.error();
        return true;
      case Escape: {
        uint8_t l = lead_;
        lead_ = 0;
        state_ = output_;
        outputFlag_ = false;
        prepend({l});
        sink.error();
        return false;  // the prepended lead byte is handled in the output state, then end-of-queue again
      }
      default:
        return true;
    }
  }

 private:
  State state_ = Ascii, output_ = Ascii;
  uint8_t lead_ = 0;
  bool outputFlag_ = false;
};

// Section 11.3 Shift_JIS decoder.
class ShiftJisDecoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (lead_) {
      uint8_t lead = lead_;
      lead_ = 0;
      uint32_t offset = b < 0x7F ? 0x40 : 0x41;
      uint32_t leadOffset = lead < 0xA0 ? 0x81 : 0xC1;
      size_t pointer = SIZE_MAX;
      if (inRange(b, 0x40, 0x7E) || inRange(b, 0x80, 0xFC)) pointer = (lead - leadOffset) * 188 + b - offset;
      if (pointer != SIZE_MAX && inRange(pointer, 8836, 10715)) return sink.emit(0xE000 - 8836 + pointer);
      uint32_t cp = pointer == SIZE_MAX ? kNoCodePoint : jis0208(pointer);
      if (cp != kNoCodePoint) return sink.emit(cp);
      if (isAscii(b)) prepend({b});
      return sink.error();
    }
    if (isAscii(b) || b == 0x80) return sink.emit(b);
    if (inRange(b, 0xA1, 0xDF)) return sink.emit(0xFF61 - 0xA1 + b);
    if (inRange(b, 0x81, 0x9F) || inRange(b, 0xE0, 0xFC)) {
      lead_ = b;
      return;
    }
    sink.error();
  }
  bool eof(Sink& sink) override {
    if (lead_) {
      lead_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  uint8_t lead_ = 0;
};

// Section 12.1 EUC-KR decoder.
class EucKrDecoder : public Decoder {
 protected:
  void handle(uint8_t b, Sink& sink) override {
    if (lead_) {
      uint8_t lead = lead_;
      lead_ = 0;
      uint32_t cp = kNoCodePoint;
      if (inRange(b, 0x41, 0xFE)) cp = lookup(kIndex_EucKr, kIndex_EucKr_Size, (lead - 0x81u) * 190 + (b - 0x41u));
      if (cp != kNoCodePoint) return sink.emit(cp);
      if (isAscii(b)) prepend({b});
      return sink.error();
    }
    if (isAscii(b)) return sink.emit(b);
    if (inRange(b, 0x81, 0xFE)) {
      lead_ = b;
      return;
    }
    sink.error();
  }
  bool eof(Sink& sink) override {
    if (lead_) {
      lead_ = 0;
      sink.error();
    }
    return true;
  }

 private:
  uint8_t lead_ = 0;
};

// ---- Encoders ----

// Sorted (code point << 16 | pointer) pairs of an index, optionally skipping entries.
class ReverseIndex {
 public:
  template <typename Skip>
  ReverseIndex(const uint32_t* table, size_t size, Skip skip) {
    for (size_t p = 0; p < size; ++p)
      if (table[p] != kNoCodePoint && !skip(p)) keys_.push_back((uint64_t(table[p]) << 16) | p);
    std::sort(keys_.begin(), keys_.end());
  }
  // "index pointer for code point" (first pointer), or -1.
  int64_t first(uint32_t cp) const {
    auto it = std::lower_bound(keys_.begin(), keys_.end(), uint64_t(cp) << 16);
    return (it != keys_.end() && (*it >> 16) == cp) ? int64_t(*it & 0xFFFF) : -1;
  }
  int64_t last(uint32_t cp) const {
    auto it = std::lower_bound(keys_.begin(), keys_.end(), uint64_t(cp + 1) << 16);
    if (it == keys_.begin()) return -1;
    --it;
    return (*it >> 16) == cp ? int64_t(*it & 0xFFFF) : -1;
  }

 private:
  std::vector<uint64_t> keys_;
};

const ReverseIndex& jis0208Reverse() {
  static const ReverseIndex r(kIndex_Jis0208, kIndex_Jis0208_Size, [](size_t) { return false; });
  return r;
}
// Shift_JIS never encodes to the (user-defined / NEC row 13 / IBM extension) pointers 8272..8835.
const ReverseIndex& shiftJisReverse() {
  static const ReverseIndex r(kIndex_Jis0208, kIndex_Jis0208_Size, [](size_t p) { return inRange(p, 8272, 8835); });
  return r;
}
const ReverseIndex& eucKrReverse() {
  static const ReverseIndex r(kIndex_EucKr, kIndex_EucKr_Size, [](size_t) { return false; });
  return r;
}
const ReverseIndex& gb18030Reverse() {
  static const ReverseIndex r(kIndex_Gb18030, kIndex_Gb18030_Size, [](size_t) { return false; });
  return r;
}
// Big5 encoding ignores the HKSCS-only pointers before (0xA1 - 0x81) * 157.
const ReverseIndex& big5Reverse() {
  static const ReverseIndex r(kIndex_Big5, kIndex_Big5_Size, [](size_t p) { return p < (0xA1 - 0x81) * 157; });
  return r;
}

inline void put(Bytes& out, uint32_t a) { out.push_back(uint8_t(a)); }
inline void put(Bytes& out, uint32_t a, uint32_t b) { put(out, a); put(out, b); }

// Each encoder appends the bytes for `cp` and returns false for "error".
bool encodeGb18030(uint32_t cp, bool gbk, Bytes& out) {
  if (isAscii(cp)) return put(out, cp), true;
  if (cp == 0xE5E5) return false;
  if (gbk && cp == 0x20AC) return put(out, 0x80), true;
  int64_t pointer = gb18030Reverse().first(cp);
  if (pointer >= 0) {
    uint32_t trail = pointer % 190;
    put(out, pointer / 190 + 0x81, trail + (trail < 0x3F ? 0x40 : 0x41));
    return true;
  }
  if (gbk) return false;
  uint32_t p = gb18030RangePointer(cp);
  put(out, p / 12600 + 0x81, (p % 12600) / 1260 + 0x30);
  put(out, (p % 1260) / 10 + 0x81, p % 10 + 0x30);
  return true;
}

bool encodeBig5(uint32_t cp, Bytes& out) {
  if (isAscii(cp)) return put(out, cp), true;
  bool useLast = cp == 0x2550 || cp == 0x255E || cp == 0x2561 || cp == 0x256A || cp == 0x5341 || cp == 0x5345;
  int64_t pointer = useLast ? big5Reverse().last(cp) : big5Reverse().first(cp);
  if (pointer < 0) return false;
  uint32_t trail = pointer % 157;
  put(out, pointer / 157 + 0x81, trail + (trail < 0x3F ? 0x40 : 0x62));
  return true;
}

bool encodeEucJp(uint32_t cp, Bytes& out) {
  if (isAscii(cp)) return put(out, cp), true;
  if (cp == 0xA5) return put(out, 0x5C), true;
  if (cp == 0x203E) return put(out, 0x7E), true;
  if (inRange(cp, 0xFF61, 0xFF9F)) return put(out, 0x8E, cp - 0xFF61 + 0xA1), true;
  if (cp == 0x2212) cp = 0xFF0D;
  int64_t pointer = jis0208Reverse().first(cp);
  if (pointer < 0) return false;
  put(out, pointer / 94 + 0xA1, pointer % 94 + 0xA1);
  return true;
}

bool encodeShiftJis(uint32_t cp, Bytes& out) {
  if (isAscii(cp) || cp == 0x80) return put(out, cp), true;
  if (cp == 0xA5) return put(out, 0x5C), true;
  if (cp == 0x203E) return put(out, 0x7E), true;
  if (inRange(cp, 0xFF61, 0xFF9F)) return put(out, cp - 0xFF61 + 0xA1), true;
  if (cp == 0x2212) cp = 0xFF0D;
  int64_t pointer = shiftJisReverse().first(cp);
  if (pointer < 0) return false;
  uint32_t lead = pointer / 188, trail = pointer % 188;
  put(out, lead + (lead < 0x1F ? 0x81 : 0xC1), trail + (trail < 0x3F ? 0x40 : 0x41));
  return true;
}

bool encodeEucKr(uint32_t cp, Bytes& out) {
  if (isAscii(cp)) return put(out, cp), true;
  int64_t pointer = eucKrReverse().first(cp);
  if (pointer < 0) return false;
  put(out, pointer / 190 + 0x81, pointer % 190 + 0x41);
  return true;
}

bool encodeSingleByte(uint32_t cp, const uint16_t* table, Bytes& out) {
  if (isAscii(cp)) return put(out, cp), true;
  for (int k = 0; k < 128; ++k)
    if (table[k] == cp) return put(out, 0x80 + k), true;
  return false;
}

// "index ISO-2022-JP katakana": U+FF61..U+FF9F to the full-width katakana ISO-2022-JP can encode
// (not in the generated tables; copied from the Encoding Standard's index).
const uint16_t kIso2022JpKatakana[63] = {
0x3002,0x300C,0x300D,0x3001,0x30FB,0x30F2,0x30A1,0x30A3,0x30A5,0x30A7,0x30A9,0x30E3,0x30E5,0x30E7,0x30C3,0x30FC,0x30A2,0x30A4,0x30A6,0x30A8,0x30AA,0x30AB,0x30AD,0x30AF,0x30B1,0x30B3,0x30B5,0x30B7,0x30B9,0x30BB,0x30BD,0x30BF,0x30C1,0x30C4,0x30C6,0x30C8,0x30CA,0x30CB,0x30CC,0x30CD,0x30CE,0x30CF,0x30D2,0x30D5,0x30D8,0x30DB,0x30DE,0x30DF,0x30E0,0x30E1,0x30E2,0x30E4,0x30E6,0x30E8,0x30E9,0x30EA,0x30EB,0x30EC,0x30ED,0x30EF,0x30F3,0x309B,0x309C
};

// Section 11.2 ISO-2022-JP encoder, including its state; `errCp` receives the
// code point an error is reported for (U+FFFD for the control characters).
class Iso2022JpEncoder {
 public:
  enum State { Ascii, Roman, Jis0208 };
  bool encode(uint32_t cp, Bytes& out, uint32_t& errCp) {
    errCp = cp;
    for (;;) {  // each "prepend cp" of the standard is a `continue` after emitting the escape
      if ((state_ == Ascii || state_ == Roman) && (cp == 0x0E || cp == 0x0F || cp == 0x1B)) {
        errCp = 0xFFFD;
        return false;
      }
      if (state_ == Ascii && isAscii(cp)) return put(out, cp), true;
      if (state_ == Roman && ((isAscii(cp) && cp != 0x5C && cp != 0x7E) || cp == 0xA5 || cp == 0x203E))
        return put(out, cp == 0xA5 ? 0x5C : cp == 0x203E ? 0x7E : cp), true;
      if (isAscii(cp) && state_ != Ascii) {
        switchTo(Ascii, out);
        continue;
      }
      if ((cp == 0xA5 || cp == 0x203E) && state_ != Roman) {
        switchTo(Roman, out);
        continue;
      }
      break;
    }
    if (cp == 0x2212) cp = 0xFF0D;
    if (inRange(cp, 0xFF61, 0xFF9F)) cp = kIso2022JpKatakana[cp - 0xFF61];
    int64_t pointer = jis0208Reverse().first(cp);
    if (pointer < 0) return false;
    if (state_ != Jis0208) switchTo(Jis0208, out);
    put(out, pointer / 94 + 0x21, pointer % 94 + 0x21);
    return true;
  }
  void switchTo(State s, Bytes& out) {
    static const uint8_t esc[3][2] = {{0x28, 0x42}, {0x28, 0x4A}, {0x24, 0x42}};
    put(out, 0x1B, esc[s][0]);
    put(out, esc[s][1]);
    state_ = s;
  }
  State state() const { return state_; }

 private:
  State state_ = Ascii;
};

}  // namespace

// ---- Decoder base ----

void Decoder::prepend(std::initializer_list<uint8_t> bytes) {
  for (auto it = bytes.end(); it != bytes.begin();)
    if (depth_ < sizeof stack_) stack_[depth_++] = *--it;
    else --it;
}

void Decoder::drain(Sink& sink) {
  while (depth_ > 0 && !sink.failed) handle(stack_[--depth_], sink);
}

void Decoder::feed(ByteSpan input, Sink& sink) {
  for (uint8_t b : input) {
    if (sink.failed) return;
    handle(b, sink);
    drain(sink);
  }
}

void Decoder::finish(Sink& sink) {
  while (!sink.failed) {
    if (eof(sink)) break;
    drain(sink);
  }
}

const uint16_t* singleByteTable(EncodingId id) {
  switch (id) {
#define SINGLE_BYTE_INDEX(ident, table) \
  case EncodingId::ident: return table;
#include "generated/encoding/single_byte_indexes.inc"
#undef SINGLE_BYTE_INDEX
    case EncodingId::Iso88598I: return kIndex_Iso88598;  // same index as ISO-8859-8
    default: return nullptr;
  }
}

std::unique_ptr<Decoder> makeDecoder(EncodingId id) {
  switch (id) {
    case EncodingId::Utf8: return std::make_unique<Utf8Decoder>();
    case EncodingId::Gbk:
    case EncodingId::Gb18030: return std::make_unique<Gb18030Decoder>();
    case EncodingId::Big5: return std::make_unique<Big5Decoder>();
    case EncodingId::EucJp: return std::make_unique<EucJpDecoder>();
    case EncodingId::Iso2022Jp: return std::make_unique<Iso2022JpDecoder>();
    case EncodingId::ShiftJis: return std::make_unique<ShiftJisDecoder>();
    case EncodingId::EucKr: return std::make_unique<EucKrDecoder>();
    case EncodingId::Replacement: return std::make_unique<ReplacementDecoder>();
    case EncodingId::Utf16be: return std::make_unique<Utf16Decoder>(true);
    case EncodingId::Utf16le: return std::make_unique<Utf16Decoder>(false);
    case EncodingId::XUserDefined: return std::make_unique<XUserDefinedDecoder>();
    default: break;
  }
  if (const uint16_t* table = singleByteTable(id)) return std::make_unique<SingleByteDecoder>(table);
  return std::make_unique<Utf8Decoder>();
}

Bytes encodeText(StringView s, EncodingId id, bool html) {
  EncodingId target = outputEncoding(id);
  Bytes out;
  if (target == EncodingId::Utf8) {
    std::string u = utf16ToUtf8(s);
    return Bytes(u.begin(), u.end());
  }
  const uint16_t* table = singleByteTable(target);
  Iso2022JpEncoder jp;
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = decodeUtf16(s, i);
    if (inRange(cp, 0xD800, 0xDFFF)) cp = 0xFFFD;  // lone surrogate (USVString conversion)
    uint32_t errCp = cp;
    bool ok;
    switch (target) {
      case EncodingId::Gbk:
      case EncodingId::Gb18030: ok = encodeGb18030(cp, target == EncodingId::Gbk, out); break;
      case EncodingId::Big5: ok = encodeBig5(cp, out); break;
      case EncodingId::EucJp: ok = encodeEucJp(cp, out); break;
      case EncodingId::ShiftJis: ok = encodeShiftJis(cp, out); break;
      case EncodingId::EucKr: ok = encodeEucKr(cp, out); break;
      case EncodingId::Iso2022Jp: ok = jp.encode(cp, out, errCp); break;
      case EncodingId::XUserDefined:
        ok = isAscii(cp) || inRange(cp, 0xF780, 0xF7FF);
        if (ok) put(out, isAscii(cp) ? cp : cp - 0xF780 + 0x80);
        break;
      default: ok = table && encodeSingleByte(cp, table, out); break;
    }
    if (ok) continue;
    if (target == EncodingId::Iso2022Jp && jp.state() != Iso2022JpEncoder::Ascii) jp.switchTo(Iso2022JpEncoder::Ascii, out);
    if (html) {
      std::string ref = "&#" + std::to_string(errCp) + ";";
      out.insert(out.end(), ref.begin(), ref.end());
    } else {
      out.push_back('?');
    }
  }
  if (target == EncodingId::Iso2022Jp && jp.state() != Iso2022JpEncoder::Ascii) jp.switchTo(Iso2022JpEncoder::Ascii, out);
  return out;
}

}  // namespace web::encoding::detail
