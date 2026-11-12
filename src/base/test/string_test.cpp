#include "base/atomic_string.h"
#include "base/string.h"
#include "base/string_utils.h"
#include "framework/test.h"

using namespace web;

TEST(String, NullAndEmpty) {
  String n;
  EXPECT_TRUE(n.isNull());
  EXPECT_TRUE(n.isEmpty());
  String e = String::emptyString();
  EXPECT_FALSE(e.isNull());
  EXPECT_TRUE(e.isEmpty());
  EXPECT_EQ(String(""), e);
  EXPECT_NE(n, e);
}

TEST(String, Utf8RoundTrip) {
  String s = String::fromUtf8("h\xC3\xA9llo \xF0\x9F\x98\x80");
  EXPECT_EQ(s.length(), 8u);  // 'h' e-acute 'l' 'l' 'o' ' ' + surrogate pair
  EXPECT_EQ(s.toUtf8(), std::string("h\xC3\xA9llo \xF0\x9F\x98\x80"));
  EXPECT_EQ(utf16CodePointCount(s.view()), 7u);
}

TEST(String, LoneSurrogateToUtf8) {
  const char16_t raw[] = {u'a', 0xD800, u'b', 0};
  String s(raw);
  EXPECT_EQ(s.length(), 3u);
  EXPECT_EQ(s.toUtf8(), std::string("a\xEF\xBF\xBD" "b"));
  const char16_t fixed[] = {u'a', 0xFFFD, u'b', 0};
  EXPECT_EQ(s.toWellFormed(), String(fixed));
}

TEST(String, SubstringAndSearch) {
  String s("hello world");
  EXPECT_EQ(s.substring(6), String("world"));
  EXPECT_EQ(s.substring(0, 5), String("hello"));
  EXPECT_EQ(s.find(u"world"), 6u);
  EXPECT_TRUE(s.startsWith(u"hello"));
  EXPECT_TRUE(s.endsWith(u"world"));
  EXPECT_TRUE(s.contains(u' '));
  EXPECT_TRUE(String("HeLLo").equalsIgnoringASCIICase(u"hello"));
  EXPECT_EQ(String("MiXed").toLowerASCII(), String("mixed"));
}

TEST(String, WhitespaceHelpers) {
  EXPECT_EQ(String("  a b  ").stripWhitespace(), String("a b"));
  auto tokens = String(" one  two\tthree\n").splitOnWhitespace();
  ASSERT_EQ(tokens.size(), 3u);
  EXPECT_EQ(tokens[1], String("two"));
  auto parts = String("a,,b").split(u',', true);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_TRUE(parts[1].isEmpty());
}

TEST(String, Numbers) {
  EXPECT_EQ(String::number(42), String("42"));
  EXPECT_EQ(String::number(-7), String("-7"));
  EXPECT_EQ(String::number(1.5), String("1.5"));
  EXPECT_EQ(String::number(0.1 + 0.2), String("0.30000000000000004"));
  EXPECT_EQ(String::number(1e21), String("1e+21"));
  EXPECT_EQ(String::number(1e-7), String("1e-7"));
  EXPECT_EQ(String::number(123456789012.0), String("123456789012"));
  EXPECT_EQ(String::number(0.000001), String("0.000001"));
  EXPECT_EQ(String::number(-0.0), String("0"));
}

TEST(String, HtmlIntegerParsing) {
  EXPECT_EQ(parseHTMLInteger(u" 12px"), 12);
  EXPECT_EQ(parseHTMLInteger(u"-3"), -3);
  EXPECT_EQ(parseHTMLInteger(u"+9"), 9);
  EXPECT_FALSE(parseHTMLInteger(u"abc").has_value());
  EXPECT_FALSE(parseHTMLInteger(u"").has_value());
  EXPECT_EQ(parseHTMLFloatingPointNumber(u" 1.5e2x"), 150.0);
  EXPECT_FALSE(parseHTMLFloatingPointNumber(u".").has_value());
  auto dim = parseHTMLDimension(u"50%");
  ASSERT_TRUE(dim.has_value());
  EXPECT_TRUE(dim->isPercentage);
  EXPECT_EQ(dim->value, 50.0);
  // HTML "rules for parsing dimension values": zero is a value ("cellspacing=0", "width=0"), a missing digit is the error.
  for (const char16_t* zero : {u"0", u"00", u"+0", u" 0 ", u"0px"}) {
    auto d = parseHTMLDimension(zero);
    ASSERT_TRUE(d.has_value());
    EXPECT_EQ(d->value, 0.0);
    EXPECT_FALSE(d->isPercentage);
  }
  auto zeroPercent = parseHTMLDimension(u"0%");
  ASSERT_TRUE(zeroPercent.has_value());
  EXPECT_TRUE(zeroPercent->isPercentage);
  EXPECT_EQ(parseHTMLDimension(u"007.5")->value, 7.5);
  EXPECT_FALSE(parseHTMLDimension(u"").has_value());
  EXPECT_FALSE(parseHTMLDimension(u"+").has_value());
  EXPECT_FALSE(parseHTMLDimension(u".5").has_value());
  EXPECT_FALSE(parseHTMLDimension(u"px").has_value());
}

TEST(String, Builder) {
  StringBuilder b;
  b.append("abc");
  b.appendCodePoint(0x1F600);
  b.appendNumber(7);
  String s = b.releaseString();
  EXPECT_EQ(s.length(), 6u);
  EXPECT_TRUE(b.isEmpty());
  EXPECT_EQ(s.toUtf8(), std::string("abc\xF0\x9F\x98\x80" "7"));
}

TEST(AtomicString, Interning) {
  AtomicString a("div");
  AtomicString b(String("div"));
  AtomicString c("span");
  EXPECT_EQ(a, b);
  EXPECT_TRUE(a.impl() == b.impl());
  EXPECT_FALSE(a == c);
  EXPECT_EQ(a.toLowerASCII(), a);
  EXPECT_EQ(AtomicString("DIV").toLowerASCII(), a);
  EXPECT_TRUE(AtomicString().isNull());
  EXPECT_TRUE(AtomicString::empty().isEmpty());
  EXPECT_FALSE(AtomicString::empty().isNull());
}
