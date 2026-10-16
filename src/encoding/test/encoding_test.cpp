#include "encoding/encoding.h"
#include "framework/test.h"

using namespace web;
using namespace web::encoding;

TEST(Encoding, Labels) {
  EXPECT_EQ(*encodingForLabel(" UTF8 "), EncodingId::Utf8);
  EXPECT_EQ(*encodingForLabel("latin1"), EncodingId::Windows1252);
  EXPECT_EQ(*encodingForLabel("iso-8859-1"), EncodingId::Windows1252);
  EXPECT_EQ(*encodingForLabel("shift_jis"), EncodingId::ShiftJis);
  EXPECT_FALSE(encodingForLabel("nope").has_value());
  EXPECT_EQ(std::string(encodingName(EncodingId::Windows1252)), std::string("windows-1252"));
  EXPECT_TRUE(isSingleByte(EncodingId::Koi8R));
  EXPECT_FALSE(isSingleByte(EncodingId::Utf8));
}

TEST(Encoding, Utf8Streaming) {
  TextDecoder d(EncodingId::Utf8);
  StringBuilder out;
  const uint8_t part1[] = {0xEF, 0xBB, 0xBF, 'a', 0xE2};
  const uint8_t part2[] = {0x82, 0xAC, 'b'};
  EXPECT_TRUE(d.decode(ByteSpan(part1, sizeof part1), out, true));
  EXPECT_TRUE(d.decode(ByteSpan(part2, sizeof part2), out, false));
  EXPECT_EQ(out.toString(), String(u"a€b"));
  const uint8_t bad[] = {'x', 0xFF, 'y'};
  TextDecoder fatal(EncodingId::Utf8, TextDecoder::ErrorMode::Fatal);
  StringBuilder o2;
  EXPECT_FALSE(fatal.decode(ByteSpan(bad, 3), o2, false));
  EXPECT_EQ(decode(ByteSpan(bad, 3)), String(u"x�y"));
}

TEST(Encoding, SingleByteAndBOM) {
  const uint8_t bytes[] = {0x80, 'a', 0xE9};
  TextDecoder d(EncodingId::Windows1252);
  EXPECT_EQ(d.decode(ByteSpan(bytes, 3)), String(u"€aé"));
  const uint8_t bom16[] = {0xFF, 0xFE, 'a', 0};
  size_t len = 0;
  EXPECT_EQ(*sniffBOM(ByteSpan(bom16, 4), &len), EncodingId::Utf16le);
  EXPECT_EQ(len, 2u);
  Bytes enc = encodeLegacy(u"aé一", EncodingId::Windows1252, true);
  EXPECT_EQ(std::string(enc.begin(), enc.end()), std::string("a\xE9&#19968;"));
}
