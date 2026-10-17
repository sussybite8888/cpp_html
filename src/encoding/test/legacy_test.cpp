// Tests for the legacy codecs: index round trips, streaming at every split,
// error cases from the Encoding Standard and a crash sweep.
#include <map>
#include <string>

#include "encoding/encoding.h"
#include "framework/test.h"

using namespace web;
using namespace web::encoding;

namespace {
#include "generated/encoding/multi_byte_indexes.inc"
#include "generated/encoding/single_byte_indexes.inc"

constexpr uint32_t kNone = 0xFFFF;

Bytes B(std::initializer_list<int> v) {
  Bytes b;
  for (int x : v) b.push_back(static_cast<uint8_t>(x));
  return b;
}

std::string hex(std::u16string_view s) {
  std::string r;
  char buf[8];
  for (char16_t c : s) {
    snprintf(buf, sizeof buf, "%04X ", c);
    r += buf;
  }
  return r;
}
std::string hexBytes(const Bytes& b) {
  std::string r;
  char buf[8];
  for (uint8_t c : b) {
    snprintf(buf, sizeof buf, "%02X ", c);
    r += buf;
  }
  return r;
}

std::u16string cpString(uint32_t cp) {
  std::u16string s;
  if (cp >= 0x10000) {
    s.push_back(char16_t(0xD800 + ((cp - 0x10000) >> 10)));
    s.push_back(char16_t(0xDC00 + ((cp - 0x10000) & 0x3FF)));
  } else {
    s.push_back(char16_t(cp));
  }
  return s;
}

std::u16string decodeAll(EncodingId e, const Bytes& b, bool ignoreBom = true) {
  TextDecoder d(e, TextDecoder::ErrorMode::Replacement, ignoreBom);
  StringBuilder out;
  d.decode(b, out, false);
  return std::u16string(out.toString().view());
}

bool fatalOk(EncodingId e, const Bytes& b) {
  TextDecoder d(e, TextDecoder::ErrorMode::Fatal, true);
  StringBuilder out;
  return d.decode(b, out, false);
}

std::u16string chunked(EncodingId e, const Bytes& b, size_t split) {
  TextDecoder d(e, TextDecoder::ErrorMode::Replacement, false);
  StringBuilder out;
  d.decode(ByteSpan(b.data(), split), out, true);
  d.decode(ByteSpan(b.data() + split, b.size() - split), out, false);
  return std::u16string(out.toString().view());
}
std::u16string oneShot(EncodingId e, const Bytes& b) {
  TextDecoder d(e, TextDecoder::ErrorMode::Replacement, false);
  StringBuilder out;
  d.decode(b, out, false);
  return std::u16string(out.toString().view());
}
std::u16string byteByByte(EncodingId e, const Bytes& b) {
  TextDecoder d(e, TextDecoder::ErrorMode::Replacement, false);
  StringBuilder out;
  for (uint8_t x : b) d.decode(ByteSpan(&x, 1), out, true);
  d.decode(ByteSpan(), out, false);
  return std::u16string(out.toString().view());
}

Bytes enc(std::u16string_view s, EncodingId e, bool html = true) { return encodeLegacy(StringView(s.data(), s.size()), e, html); }

void expectDec(EncodingId e, Bytes b, std::u16string expected, bool ignoreBom = true) {
  std::u16string got = decodeAll(e, b, ignoreBom);
  EXPECT_TRUE(got == expected) << encodingName(e) << " bytes " << hexBytes(b) << " got " << hex(got) << "expected " << hex(expected);
}
void expectEnc(EncodingId e, std::u16string_view s, Bytes expected, bool html = true) {
  Bytes got = enc(s, e, html);
  EXPECT_TRUE(got == expected) << encodingName(e) << " text " << hex(s) << " got " << hexBytes(got) << "expected " << hexBytes(expected);
}

// First pointer per code point of an index (with an exclusion predicate).
template <typename Skip>
std::map<uint32_t, size_t> firstPointers(const uint32_t* table, size_t size, Skip skip) {
  std::map<uint32_t, size_t> m;
  for (size_t p = 0; p < size; ++p)
    if (table[p] != kNone && !skip(p)) m.emplace(table[p], p);
  return m;
}

// Decodes bytesFor(p) for every mapped pointer and, where p is the code point's encoding pointer, encodes back.
template <typename Bytes4P, typename CanEncode>
void indexRoundTrip(EncodingId e, const uint32_t* table, size_t size, Bytes4P bytesFor, CanEncode canEncode) {
  size_t decoded = 0, encoded = 0;
  for (size_t p = 0; p < size; ++p) {
    if (table[p] == kNone) continue;
    Bytes b = bytesFor(p);
    std::u16string got = decodeAll(e, b);
    if (got != cpString(table[p])) {
      // the Big5 pointers that decode to two code points are checked separately
      if (e == EncodingId::Big5 && (p == 1133 || p == 1135 || p == 1164 || p == 1166)) continue;
      ADD_FAILURE() << encodingName(e) << " pointer " << p << " decoded " << hex(got) << "expected " << hex(cpString(table[p]));
      return;
    }
    ++decoded;
    if (canEncode(p, table[p])) {
      Bytes back = enc(cpString(table[p]), e, false);
      if (back != b) {
        ADD_FAILURE() << encodingName(e) << " pointer " << p << " cp " << table[p] << " encoded " << hexBytes(back) << "expected " << hexBytes(b);
        return;
      }
      ++encoded;
    }
  }
  EXPECT_TRUE(decoded > 1000);
  EXPECT_TRUE(encoded > 1000);
}

Bytes jisBytes(size_t p, int base, int prefix = 0) {
  Bytes b;
  if (prefix) b.push_back(static_cast<uint8_t>(prefix));
  b.push_back(static_cast<uint8_t>(p / 94 + base));
  b.push_back(static_cast<uint8_t>(p % 94 + base));
  return b;
}
}  // namespace

TEST(EncodingLegacy, Big5IndexRoundTrip) {
  auto first = firstPointers(kIndex_Big5, kIndex_Big5_Size, [](size_t p) { return p < 5024; });
  indexRoundTrip(
      EncodingId::Big5, kIndex_Big5, kIndex_Big5_Size,
      [](size_t p) { return B({int(p / 157 + 0x81), int(p % 157 + (p % 157 < 0x3F ? 0x40 : 0x62))}); },
      [&](size_t p, uint32_t cp) {
        if (cp == 0x2550 || cp == 0x255E || cp == 0x2561 || cp == 0x256A || cp == 0x5341 || cp == 0x5345) return false;
        return p >= 5024 && first[cp] == p;
      });
  // The six code points that encode to their last pointer.
  for (uint32_t cp : {0x2550u, 0x255Eu, 0x2561u, 0x256Au, 0x5341u, 0x5345u}) {
    size_t last = 0;
    for (size_t p = 5024; p < kIndex_Big5_Size; ++p)
      if (kIndex_Big5[p] == cp) last = p;
    Bytes want = B({int(last / 157 + 0x81), int(last % 157 + (last % 157 < 0x3F ? 0x40 : 0x62))});
    EXPECT_TRUE(enc(cpString(cp), EncodingId::Big5) == want) << cp;
  }
}

TEST(EncodingLegacy, EucKrAndGb18030IndexRoundTrip) {
  auto krFirst = firstPointers(kIndex_EucKr, kIndex_EucKr_Size, [](size_t) { return false; });
  indexRoundTrip(
      EncodingId::EucKr, kIndex_EucKr, kIndex_EucKr_Size, [](size_t p) { return B({int(p / 190 + 0x81), int(p % 190 + 0x41)}); },
      [&](size_t p, uint32_t cp) { return krFirst[cp] == p; });
  auto gbFirst = firstPointers(kIndex_Gb18030, kIndex_Gb18030_Size, [](size_t) { return false; });
  auto gbBytes = [](size_t p) { return B({int(p / 190 + 0x81), int(p % 190 + (p % 190 < 0x3F ? 0x40 : 0x41))}); };
  auto gbEnc = [&](size_t p, uint32_t cp) { return cp != 0xE5E5 && gbFirst[cp] == p; };
  indexRoundTrip(EncodingId::Gb18030, kIndex_Gb18030, kIndex_Gb18030_Size, gbBytes, gbEnc);
  indexRoundTrip(EncodingId::Gbk, kIndex_Gb18030, kIndex_Gb18030_Size, gbBytes,
                 [&](size_t p, uint32_t cp) { return cp != 0x20AC && gbEnc(p, cp); });  // GBK encodes the euro as 0x80
}

TEST(EncodingLegacy, JapaneseIndexRoundTrip) {
  auto first = firstPointers(kIndex_Jis0208, kIndex_Jis0208_Size, [](size_t) { return false; });
  auto special = [](uint32_t cp) { return cp == 0x2212 || cp == 0xA5 || cp == 0x203E || cp < 0x81 || (cp >= 0xFF61 && cp <= 0xFF9F); };
  indexRoundTrip(
      EncodingId::EucJp, kIndex_Jis0208, 8836, [](size_t p) { return jisBytes(p, 0xA1); },
      [&](size_t p, uint32_t cp) { return !special(cp) && first[cp] == p; });
  // Shift_JIS: pointer -> bytes, and pointers 8272..8835 are never produced by the encoder.
  auto sjFirst = firstPointers(kIndex_Jis0208, kIndex_Jis0208_Size, [](size_t p) { return p >= 8272 && p <= 8835; });
  indexRoundTrip(
      EncodingId::ShiftJis, kIndex_Jis0208, kIndex_Jis0208_Size,
      [](size_t p) {
        int lead = int(p / 188), trail = int(p % 188);
        return B({lead + (lead < 0x1F ? 0x81 : 0xC1), trail + (trail < 0x3F ? 0x40 : 0x41)});
      },
      [&](size_t p, uint32_t cp) { return !special(cp) && sjFirst.count(cp) && sjFirst[cp] == p; });
  // JIS X 0212 through EUC-JP's 0x8F prefix (decode only: the encoder uses jis0208 alone).
  size_t n = 0;
  for (size_t p = 0; p < kIndex_Jis0212_Size; ++p) {
    if (kIndex_Jis0212[p] == kNone) continue;
    EXPECT_TRUE(decodeAll(EncodingId::EucJp, jisBytes(p, 0xA1, 0x8F)) == cpString(kIndex_Jis0212[p])) << p;
    ++n;
  }
  EXPECT_TRUE(n > 5000);
  // ISO-2022-JP: whole index, one escape pair around each character.
  for (size_t p = 0; p < 8836; ++p) {
    if (kIndex_Jis0208[p] == kNone) continue;
    Bytes b = {0x1B, 0x24, 0x42};
    Bytes c = jisBytes(p, 0x21);
    b.insert(b.end(), c.begin(), c.end());
    if (decodeAll(EncodingId::Iso2022Jp, b) != cpString(kIndex_Jis0208[p])) {
      ADD_FAILURE() << "iso-2022-jp pointer " << p;
      return;
    }
    uint32_t cp = kIndex_Jis0208[p];
    if (!special(cp) && first[cp] == p) {
      Bytes back = enc(cpString(cp), EncodingId::Iso2022Jp);
      Bytes want = b;
      want.insert(want.end(), {0x1B, 0x28, 0x42});
      if (back != want) {
      ADD_FAILURE() << "iso-2022-jp encode pointer " << p << " got " << hexBytes(back);
      return;
    }
    }
  }
}

TEST(EncodingLegacy, SingleByteRoundTrip) {
  const struct {
    EncodingId id;
    const uint16_t* table;
  } all[] = {{EncodingId::Ibm866, kIndex_Ibm866}, {EncodingId::Koi8R, kIndex_Koi8R}, {EncodingId::Windows1252, kIndex_Windows1252},
             {EncodingId::Windows1251, kIndex_Windows1251}, {EncodingId::Iso88592, kIndex_Iso88592}, {EncodingId::Iso88598, kIndex_Iso88598},
             {EncodingId::Iso88598I, kIndex_Iso88598}, {EncodingId::Macintosh, kIndex_Macintosh}};
  for (auto& e : all) {
    for (int i = 0; i < 128; ++i) {
      Bytes b = B({0x80 + i});
      if (e.table[i] == 0xFFFD) {
        EXPECT_TRUE(decodeAll(e.id, b) == u"�");
        EXPECT_FALSE(fatalOk(e.id, b));
        continue;
      }
      EXPECT_TRUE(decodeAll(e.id, b) == cpString(e.table[i])) << encodingName(e.id) << i;
      EXPECT_TRUE(enc(cpString(e.table[i]), e.id) == b) << encodingName(e.id) << i;
    }
  }
  expectDec(EncodingId::Iso88598I, B({0xE0}), u"א");
  expectEnc(EncodingId::Windows1252, u"一", B({'&', '#', '1', '9', '9', '6', '8', ';'}));
  expectEnc(EncodingId::Windows1252, u"一", B({'?'}), false);
  // x-user-defined
  expectDec(EncodingId::XUserDefined, B({'A', 0x80, 0xFF}), u"A");
  expectEnc(EncodingId::XUserDefined, u"Aé", B({'A', 0x80, 0xFF, '&', '#', '2', '3', '3', ';'}));
}

TEST(EncodingLegacy, Gb18030FourByte) {
  // Known vectors from the standard's index ranges.
  expectDec(EncodingId::Gb18030, B({0x81, 0x30, 0x81, 0x30}), u"\u0080");
  expectDec(EncodingId::Gb18030, B({0x84, 0x31, 0xA4, 0x39}), u"￿");
  expectDec(EncodingId::Gb18030, B({0x90, 0x30, 0x81, 0x30}), u"\U00010000");
  expectDec(EncodingId::Gb18030, B({0xE3, 0x32, 0x9A, 0x35}), u"\U0010FFFF");
  expectDec(EncodingId::Gb18030, B({0x81, 0x35, 0xF4, 0x37}), cpString(0xE7C7));  // pointer 7457
  expectEnc(EncodingId::Gb18030, u"\U0001F600", B({0x94, 0x39, 0xFC, 0x36}));
  expectEnc(EncodingId::Gb18030, u"\u0080", B({0x81, 0x30, 0x81, 0x30}));
  expectEnc(EncodingId::Gb18030, u"€", B({0xA2, 0xE3}));
  expectEnc(EncodingId::Gbk, u"€", B({0x80}));
  expectEnc(EncodingId::Gbk, u"\U0001F600", B({'&', '#', '1', '2', '8', '5', '1', '2', ';'}));
  expectEnc(EncodingId::Gb18030, u"", B({'&', '#', '5', '8', '8', '5', '3', ';'}));
  // Every BMP code point and a sweep of the astral planes survive encode -> decode. The exceptions are the
  // 2005 private-use code points the standard no longer maps in the 2-byte index (U+E78D.., U+E81E, ...): the
  // range tables cannot invert them, and U+E5E5, which has no encoding.
  size_t lossy = 0;
  for (uint32_t cp = 0x80; cp < 0x10000; ++cp) {
    if (cp >= 0xD800 && cp < 0xE000) continue;
    std::u16string s = cpString(cp);
    Bytes b = enc(s, EncodingId::Gb18030, false);
    if (decodeAll(EncodingId::Gb18030, b) != s) {
      ++lossy;
      EXPECT_TRUE(cp >= 0xE5E5 && cp <= 0xE864) << "gb18030 U+" << cp;
    }
  }
  EXPECT_TRUE(lossy < 20) << lossy;
  for (uint32_t cp = 0x10000; cp <= 0x10FFFF; cp += 61) {
    std::u16string s = cpString(cp);
    if (decodeAll(EncodingId::Gb18030, enc(s, EncodingId::Gb18030, false)) != s) {
      ADD_FAILURE() << "gb18030 U+" << cp;
      return;
    }
  }
  // Every 4-byte pointer below 39420 decodes to a character (never an error).
  for (uint32_t p = 0; p < 39420; ++p) {
    Bytes b = B({int(p / 12600 + 0x81), int(p % 12600 / 1260 + 0x30), int(p % 1260 / 10 + 0x81), int(p % 10 + 0x30)});
    std::u16string got = decodeAll(EncodingId::Gb18030, b);
    if (got.empty() || (p != 39417 && got == cpString(0xFFFD))) {  // pointer 39417 is U+FFFD itself
      ADD_FAILURE() << "gb18030 pointer " << p;
      return;
    }
  }
  // Out-of-table 4-byte sequences are errors; pointer 39420..188999 is a hole.
  expectDec(EncodingId::Gb18030, B({0x84, 0x31, 0xA5, 0x30}), u"�");
  // Bad third/fourth bytes reprocess the bytes after the lead.
  expectDec(EncodingId::Gb18030, B({0x81, 0x30, 0x81, 0x20}), cpString(0xFFFD) + u"0" + cpString(0xFFFD) + u" ");  // 4th byte not a digit
  expectDec(EncodingId::Gb18030, B({0x81, 0x30, 'A'}), u"�0A");
  expectDec(EncodingId::Gb18030, B({0x81, 0x30, 0x81}), u"�");
  expectDec(EncodingId::Gb18030, B({0x80, 0xFF, 0x81, 0x20}), u"€�� ");
}

TEST(EncodingLegacy, DecoderErrorCases) {
  // UTF-8 (Encoding Standard 8.1, maximal subpart replacement).
  expectDec(EncodingId::Utf8, B({0xF0, 0x80, 0x80, 0x80}), u"����");
  expectDec(EncodingId::Utf8, B({0xED, 0xA0, 0x80}), u"���");
  expectDec(EncodingId::Utf8, B({0xE2, 0x82}), u"�");
  expectDec(EncodingId::Utf8, B({0xC0, 0x80}), u"��");
  expectDec(EncodingId::Utf8, B({0xF4, 0x90, 0x80, 0x80}), u"����");
  expectDec(EncodingId::Utf8, B({0xF0, 0x9F, 0x98, 0x80}), u"\U0001F600");
  expectDec(EncodingId::Utf8, B({0xE2, 0x82, 'a'}), u"�a");
  // UTF-16
  expectDec(EncodingId::Utf16le, B({0x00, 0xD8, 0x41, 0x00}), u"�A");
  expectDec(EncodingId::Utf16le, B({0x00, 0xD8}), u"�");
  expectDec(EncodingId::Utf16le, B({0x41, 0x00, 0x42}), u"A�");
  expectDec(EncodingId::Utf16le, B({0x00, 0xDC}), u"�");
  expectDec(EncodingId::Utf16be, B({0xD8, 0x00, 0xDC, 0x00}), u"\U00010000");
  expectDec(EncodingId::Utf16be, B({0xD8, 0x00, 0x00, 0x41}), u"�A");
  expectDec(EncodingId::Utf16be, B({0xD8, 0x00, 0xD8, 0x00, 0xDC, 0x00}), u"�\U00010000");
  // Shift_JIS
  expectDec(EncodingId::ShiftJis, B({0x82, 0xA0}), u"あ");
  expectDec(EncodingId::ShiftJis, B({0x81, 0x7F}), u"�\u007F");
  expectDec(EncodingId::ShiftJis, B({0xA1, 0xDF}), u"｡ﾟ");
  expectDec(EncodingId::ShiftJis, B({0xFD}), u"�");
  expectDec(EncodingId::ShiftJis, B({0x80}), u"\u0080");
  expectDec(EncodingId::ShiftJis, B({0x82}), u"�");
  expectDec(EncodingId::ShiftJis, B({0xF0, 0x40}), u"");  // end-user-defined area
  // EUC-JP
  expectDec(EncodingId::EucJp, B({0x8E, 0xA1, 0xA4, 0xA2}), u"｡あ");
  expectDec(EncodingId::EucJp, B({0x8E, 'a'}), u"�a");
  expectDec(EncodingId::EucJp, B({0xA4}), u"�");
  expectDec(EncodingId::EucJp, B({0x8F, 0xA1}), u"�");
  // Big5
  expectDec(EncodingId::Big5, B({0xA4, 0x40}), u"一");
  expectDec(EncodingId::Big5, B({0x88, 0x62}), u"Ê̄");
  expectDec(EncodingId::Big5, B({0x88, 0x64}), u"Ê̌");
  expectDec(EncodingId::Big5, B({0x88, 0xA3}), u"ê̄");
  expectDec(EncodingId::Big5, B({0x88, 0xA5}), u"ê̌");
  expectDec(EncodingId::Big5, B({0x81, 0x20}), u"� ");
  expectDec(EncodingId::Big5, B({0xFF}), u"�");
  // EUC-KR, GBK
  expectDec(EncodingId::EucKr, B({0xB0, 0xA1}), u"가");
  expectDec(EncodingId::EucKr, B({0xB0, 0x20}), cpString(0xFFFD) + u" ");
  expectDec(EncodingId::EucKr, B({0xFF}), u"�");
  expectDec(EncodingId::Gbk, B({0xB0, 0xA1}), u"啊");
  expectDec(EncodingId::Gbk, B({0xB0, 0x20}), u"� ");
  // ISO-2022-JP
  expectDec(EncodingId::Iso2022Jp, B({'a', 0x1B, 0x24, 0x42, 0x24, 0x22, 0x1B, 0x28, 0x42, 'b'}), u"aあb");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x28, 0x4A, 0x5C, 0x7E, 'a'}), u"¥‾a");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x28, 0x49, 0x31, 0x5F}), u"ｱﾟ");
  expectDec(EncodingId::Iso2022Jp, B({0x0E}), u"�");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x24, 0x42, 0x24}), u"�");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x24}), u"�$");
  expectDec(EncodingId::Iso2022Jp, B({0x1B}), u"�");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x24, 0x41, 'x'}), u"�$Ax");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x28, 0x42, 0x1B, 0x28, 0x42}), u"�");  // consecutive escapes
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x24, 0x42, 0x24, 0x1B, 0x28, 0x42, 'a'}), u"�a");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x24, 0x42, 0x24, 0x22, 0x80}), u"あ�");
  expectDec(EncodingId::Iso2022Jp, B({0x1B, 0x28, 0x49, 0x20}), u"�");
  // replacement: a single error however long the input is
  expectDec(EncodingId::Replacement, B({}), u"");
  expectDec(EncodingId::Replacement, B({'a', 'b', 'c'}), u"�");
  // Fatal mode.
  EXPECT_FALSE(fatalOk(EncodingId::Utf8, B({0xFF})));
  EXPECT_FALSE(fatalOk(EncodingId::Utf8, B({0xE2, 0x82})));
  EXPECT_TRUE(fatalOk(EncodingId::Utf8, B({0xE2, 0x82, 0xAC})));
  EXPECT_FALSE(fatalOk(EncodingId::Utf16le, B({0x00, 0xD8})));
  EXPECT_FALSE(fatalOk(EncodingId::Utf16le, B({0x41})));
  EXPECT_TRUE(fatalOk(EncodingId::Utf16le, B({0x41, 0x00})));
  EXPECT_FALSE(fatalOk(EncodingId::ShiftJis, B({0xFD})));
  EXPECT_TRUE(fatalOk(EncodingId::ShiftJis, B({0x82, 0xA0})));
  EXPECT_FALSE(fatalOk(EncodingId::Big5, B({0x81})));
  EXPECT_FALSE(fatalOk(EncodingId::EucKr, B({0xB0, 0x20})));
  EXPECT_FALSE(fatalOk(EncodingId::Gb18030, B({0x81, 0x30, 0x81})));
  EXPECT_FALSE(fatalOk(EncodingId::Iso2022Jp, B({0x1B, 0x24})));
  EXPECT_FALSE(fatalOk(EncodingId::Replacement, B({'a'})));
  EXPECT_TRUE(fatalOk(EncodingId::Replacement, B({})));
  // After a fatal failure the decoder is fresh again.
  TextDecoder d(EncodingId::Utf8, TextDecoder::ErrorMode::Fatal, false);
  StringBuilder out;
  EXPECT_FALSE(d.decode(B({0xFF}), out, false));
  EXPECT_TRUE(d.decode(B({'o', 'k'}), out, false));
  EXPECT_TRUE(out.toString() == String(u"ok"));
}

TEST(EncodingLegacy, BomHandling) {
  expectDec(EncodingId::Utf16le, B({0xFF, 0xFE, 0x41, 0x00}), u"A", false);
  expectDec(EncodingId::Utf16le, B({0xFF, 0xFE, 0x41, 0x00}), u"﻿A", true);
  expectDec(EncodingId::Utf16be, B({0xFE, 0xFF, 0x00, 0x41}), u"A", false);
  expectDec(EncodingId::Utf8, B({0xEF, 0xBB, 0xBF, 'a', 0xEF, 0xBB, 0xBF}), u"a﻿", false);
  expectDec(EncodingId::Utf8, B({0xEF, 0xBB, 0xBF}), u"", false);
  // A BOM split across chunks is still dropped; one in later chunks is kept.
  TextDecoder d(EncodingId::Utf8);
  StringBuilder out;
  d.decode(B({0xEF}), out, true);
  d.decode(B({0xBB}), out, true);
  d.decode(B({0xBF, 'x', 0xEF, 0xBB, 0xBF}), out, false);
  EXPECT_TRUE(std::u16string(out.toString().view()) == u"x﻿");
  // Other encodings never strip.
  expectDec(EncodingId::ShiftJis, B({0x81, 0x40}), u"　", false);
  // The convenience decode() sniffs the BOM over the fallback.
  EXPECT_TRUE(std::u16string(decode(B({0xFF, 0xFE, 0x41, 0x00}), EncodingId::Utf8).view()) == u"A");
  EXPECT_TRUE(!utf8DecodeOrFail(B({0xEF, 0xBB, 0xBF, 'a'}))->isEmpty());
}

TEST(EncodingLegacy, EncoderCases) {
  expectEnc(EncodingId::ShiftJis, u"あ¥‾ｱ−a\u0080", B({0x82, 0xA0, 0x5C, 0x7E, 0xB1, 0x81, 0x7C, 'a', 0x80}));
  expectEnc(EncodingId::ShiftJis, u"\U0001F600", B({'&', '#', '1', '2', '8', '5', '1', '2', ';'}));
  expectEnc(EncodingId::EucJp, u"あ¥‾ｱ−", B({0xA4, 0xA2, 0x5C, 0x7E, 0x8E, 0xB1, 0xA1, 0xDD}));
  expectEnc(EncodingId::EucKr, u"가a", B({0xB0, 0xA1, 'a'}));
  expectEnc(EncodingId::Big5, u"一", B({0xA4, 0x40}));
  expectEnc(EncodingId::Big5, u"═", B({0xF9, 0xF9}));
  expectEnc(EncodingId::Big5, u"Ê", B({'&', '#', '2', '0', '2', ';'}));
  // ISO-2022-JP state machine.
  expectEnc(EncodingId::Iso2022Jp, u"aあb", B({'a', 0x1B, 0x24, 0x42, 0x24, 0x22, 0x1B, 0x28, 0x42, 'b'}));
  expectEnc(EncodingId::Iso2022Jp, u"あ", B({0x1B, 0x24, 0x42, 0x24, 0x22, 0x1B, 0x28, 0x42}));
  expectEnc(EncodingId::Iso2022Jp, u"¥a", B({0x1B, 0x28, 0x4A, 0x5C, 'a', 0x1B, 0x28, 0x42}));
  expectEnc(EncodingId::Iso2022Jp, u"‾\\", B({0x1B, 0x28, 0x4A, 0x7E, 0x1B, 0x28, 0x42, 0x5C}));
  expectEnc(EncodingId::Iso2022Jp, u"ｱ", B({0x1B, 0x24, 0x42, 0x25, 0x22, 0x1B, 0x28, 0x42}));
  expectEnc(EncodingId::Iso2022Jp, u"あ\U0001F600", B({0x1B, 0x24, 0x42, 0x24, 0x22, 0x1B, 0x28, 0x42, '&', '#', '1', '2', '8', '5', '1', '2', ';'}));
  expectEnc(EncodingId::Iso2022Jp, u"\x1B", B({'&', '#', '6', '5', '5', '3', '3', ';'}));
  // UTF-16 and replacement encode as UTF-8; lone surrogates become U+FFFD.
  expectEnc(EncodingId::Utf16le, u"é", B({0xC3, 0xA9}));
  expectEnc(EncodingId::Replacement, u"a", B({'a'}));
  expectEnc(EncodingId::Utf8, std::u16string(u"x") + char16_t(0xD800), B({'x', 0xEF, 0xBF, 0xBD}));
  expectEnc(EncodingId::Windows1252, std::u16string(u"x") + char16_t(0xDC00), B({'x', '&', '#', '6', '5', '5', '3', '3', ';'}));
  EXPECT_TRUE(isSingleByte(EncodingId::XUserDefined));
  EXPECT_TRUE(isSingleByte(EncodingId::Iso88598I));
  EXPECT_FALSE(isSingleByte(EncodingId::Gbk));
}

namespace {
const EncodingId kMulti[] = {EncodingId::Utf8,  EncodingId::Utf16le,  EncodingId::Utf16be, EncodingId::Gbk,    EncodingId::Gb18030,
                             EncodingId::Big5,  EncodingId::EucJp,    EncodingId::Iso2022Jp, EncodingId::ShiftJis, EncodingId::EucKr,
                             EncodingId::Replacement, EncodingId::XUserDefined, EncodingId::Windows1252};

struct Lcg {
  uint32_t s = 12345;
  uint32_t next() { return s = s * 1664525u + 1013904223u; }
};

void checkSplits(EncodingId e, const Bytes& b) {
  std::u16string whole = oneShot(e, b);
  if (byteByByte(e, b) != whole) ADD_FAILURE() << encodingName(e) << " byte-by-byte differs for " << hexBytes(b);
  for (size_t split = 0; split <= b.size(); ++split)
    if (chunked(e, b, split) != whole) {
      ADD_FAILURE() << encodingName(e) << " split at " << split << " differs for " << hexBytes(b) << " got " << hex(chunked(e, b, split)) << "want " << hex(whole);
      return;
    }
}
}  // namespace

TEST(EncodingLegacy, StreamingSplitsAtEveryByte) {
  const std::u16string text = u"aAあ一가éｱ€═\U0001F600¥z";
  for (EncodingId e : kMulti) {
    Bytes b = enc(text, e);
    checkSplits(e, b);
    // The original text survives decode of its own encoding where lossless.
    if (e == EncodingId::Gb18030 || e == EncodingId::Utf8) EXPECT_TRUE(oneShot(e, b) == text);
  }
  // UTF-16 text encoded by hand.
  Bytes le, be;
  for (char16_t c : text) {
    le.push_back(c & 0xFF), le.push_back(c >> 8);
    be.push_back(c >> 8), be.push_back(c & 0xFF);
  }
  EXPECT_TRUE(oneShot(EncodingId::Utf16le, le) == text);
  EXPECT_TRUE(oneShot(EncodingId::Utf16be, be) == text);
  checkSplits(EncodingId::Utf16le, le);
  checkSplits(EncodingId::Utf16be, be);
  // Structured garbage built from the bytes the decoders treat specially.
  static const uint8_t pool[] = {0x00, 0x1B, 0x24, 0x28, 0x42, 0x4A, 0x49, 0x0E, 0x30, 0x39, 0x41, 0x5C, 0x7E, 0x7F, 0x80, 0x81,
                                 0x8E, 0x8F, 0x9F, 0xA1, 0xA4, 0xDF, 0xE0, 0xE3, 0xEF, 0xF0, 0xF4, 0xFC, 0xFE, 0xFF, 0xD8, 0xDC, 0xBB, 0xBF};
  Lcg rng;
  for (int iter = 0; iter < 150; ++iter) {
    Bytes b;
    size_t n = 1 + rng.next() % 14;
    for (size_t i = 0; i < n; ++i) b.push_back(pool[(rng.next() >> 8) % sizeof pool]);
    for (EncodingId e : kMulti) checkSplits(e, b);
  }
}

TEST(EncodingLegacy, NoCrashOnArbitraryInput) {
  Lcg rng;
  for (int iter = 0; iter < 300; ++iter) {
    Bytes b;
    size_t n = rng.next() % 64;
    for (size_t i = 0; i < n; ++i) b.push_back(uint8_t(rng.next() >> 16));
    for (uint8_t id = 0; id < uint8_t(EncodingId::Count); ++id) {
      EncodingId e = EncodingId(id);
      oneShot(e, b);
      fatalOk(e, b);
      checkSplits(e, b);
    }
  }
  // Encoders over every BMP code point and lone surrogates.
  std::u16string all;
  for (uint32_t c = 0; c < 0x10000; ++c) all.push_back(char16_t(c));
  for (uint8_t id = 0; id < uint8_t(EncodingId::Count); ++id) {
    Bytes a = enc(all, EncodingId(id), true);
    Bytes b = enc(all, EncodingId(id), false);
    EXPECT_TRUE(a.size() >= 0x10000 / 2 && b.size() >= 0x1000);
  }
}
