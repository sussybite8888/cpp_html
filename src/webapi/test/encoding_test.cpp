// TextEncoder / TextDecoder (Encoding Standard §7).
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/encoding/text_encoding.h"

using namespace web;
using namespace web::webapi;

namespace {
RefPtr<dom::Document> makeDocument() { return dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/"))); }
Bytes b(std::initializer_list<uint8_t> v) { return Bytes(v); }
}  // namespace

TEST(TextEncoder, EncodeAndEncodeInto) {
  auto doc = makeDocument();
  ExceptionState es;
  auto e = TextEncoder::create(*doc, es);
  EXPECT_EQ(e->encoding(), String("utf-8"));
  EXPECT_EQ(e->encode(String(StringView(u"Aé€\U0001F600"))), b({0x41, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80}));
  EXPECT_EQ(e->encode(String(StringView(u"\xD800"))), b({0xEF, 0xBF, 0xBD}));
  uint8_t buf[5] = {};
  TextEncoderEncodeIntoResult r = e->encodeInto(String(StringView(u"Aé€")), std::span<uint8_t>(buf, 5));
  EXPECT_EQ(r.read, 2u);
  EXPECT_EQ(r.written, 3u);
  uint8_t four[4] = {};
  r = e->encodeInto(String(StringView(u"\U0001F600x")), std::span<uint8_t>(four, 4));
  EXPECT_EQ(r.read, 2u);
  EXPECT_EQ(r.written, 4u);
  r = e->encodeInto(String(StringView(u"\U0001F600")), std::span<uint8_t>(four, 3));
  EXPECT_EQ(r.written, 0u);
  r = e->encodeInto(String("abc"), std::span<uint8_t>());
  EXPECT_EQ(r.read, 0u);
  // The manifest impl reads the caller's storage through `view.bytes`.
  struct View {
    std::span<uint8_t> bytes;
  } view{std::span<uint8_t>(buf, 2)};
  EXPECT_EQ(textEncoderEncodeInto(*e, String("xyz"), view).written, 2u);
  EXPECT_EQ(buf[1], 'y');
}

TEST(TextDecoder, LabelsOptionsAndErrors) {
  auto doc = makeDocument();
  ExceptionState es;
  EXPECT_EQ(TextDecoder::create(*doc, " UTF8 ", {}, es)->encoding(), String("utf-8"));
  EXPECT_EQ(TextDecoder::create(*doc, "latin1", {}, es)->encoding(), String("windows-1252"));
  EXPECT_EQ(TextDecoder::create(*doc, "utf-16be", {}, es)->encoding(), String("utf-16be"));
  for (const char* label : {"bogus", "replacement", ""}) {
    ExceptionState bad;
    EXPECT_TRUE(TextDecoder::create(*doc, label, {}, bad) == nullptr) << label;
    EXPECT_TRUE(bad.kind() == ExceptionState::Kind::RangeError) << label;
  }
  auto fatal = TextDecoder::create(*doc, "utf-8", TextDecoderOptions{true, false}, es);
  EXPECT_TRUE(fatal->fatal());
  ExceptionState de;
  fatal->decode(b({0xFF}), {}, de);
  EXPECT_TRUE(de.kind() == ExceptionState::Kind::TypeError);
  ExceptionState ok;
  EXPECT_EQ(fatal->decode(b({0x41}), {}, ok), String("A"));
  EXPECT_FALSE(ok.hadException());
}

TEST(TextDecoder, BomAndStreaming) {
  auto doc = makeDocument();
  ExceptionState es;
  auto d = TextDecoder::create(*doc, "utf-8", {}, es);
  EXPECT_EQ(d->decode(b({0xEF, 0xBB, 0xBF, 0x41}), {}, es), String("A"));
  EXPECT_EQ(TextDecoder::create(*doc, "utf-8", TextDecoderOptions{false, true}, es)->decode(b({0xEF, 0xBB, 0xBF, 0x41}), {}, es),
            String(StringView(u"﻿A")));
  TextDecodeOptions stream{true};
  String out = d->decode(b({0xE2, 0x82}), stream, es);
  out = out + d->decode(b({0xAC}), stream, es);
  out = out + d->decode(b({0x42}), {}, es);
  EXPECT_EQ(out, String(StringView(u"€B")));
  EXPECT_TRUE(d->decode(b({0xE2}), stream, es).isEmpty());
  EXPECT_EQ(d->decode(std::nullopt, {}, es), String(StringView(u"�")));
  EXPECT_EQ(TextDecoder::create(*doc, "shift_jis", {}, es)->decode(b({0x82, 0xA0}), {}, es), String(StringView(u"あ")));
}

// Truncation and corruption sweep: arbitrary bytes never crash, whatever the encoding.
TEST(TextDecoder, CorruptInputNeverCrashes) {
  auto doc = makeDocument();
  ExceptionState es;
  uint32_t seed = 12345;
  for (const char* label : {"utf-8", "utf-16le", "gbk", "big5", "euc-jp", "shift_jis", "iso-2022-jp", "windows-1252", "gb18030"}) {
    for (bool fatal : {false, true}) {
      auto d = TextDecoder::create(*doc, label, TextDecoderOptions{fatal, false}, es);
      ASSERT_TRUE(d != nullptr);
      for (int round = 0; round < 40; ++round) {
        Bytes data(64);
        for (uint8_t& byte : data) {
          seed = seed * 1664525u + 1013904223u;
          byte = static_cast<uint8_t>(seed >> 24);
        }
        ExceptionState e;
        d->decode(Bytes(data.begin(), data.begin() + 1 + round % 63), TextDecodeOptions{round % 2 == 0}, e);
      }
    }
  }
}
