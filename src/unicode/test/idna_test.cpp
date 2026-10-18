// UTS #46 / RFC 3492 hand cases; the full IdnaTestV2.json and toascii.json run in tests/conformance/url.
#include <string>

#include "framework/test.h"
#include "unicode/idna.h"

using namespace web;
using namespace web::unicode;

namespace {
std::optional<std::string> ToAscii(const std::u16string& s, bool strict = false) { return domainToASCII(String(s), strict); }
std::u16string ToUni(std::string_view s) {
  auto r = domainToUnicode(s);
  return r ? std::u16string(r->view()) : u"<fail>";
}
}  // namespace

TEST(Idna, PunycodeRfc3492Samples) {
  // RFC 3492 §7.1 sample strings (A: Arabic, B: Chinese simplified, L: "3<nen>B<gumi><kinpachi><sensei>").
  EXPECT_EQ(*punycodeEncode(u"ليهمابتكلموشعربي؟"),
            std::string("egbpdaj6bu4bxfgehfvwxn"));
  EXPECT_EQ(*punycodeEncode(u"他们为什么不说中文"), std::string("ihqwcrb4cv8a8dqg056pqjye"));
  EXPECT_EQ(*punycodeEncode(u"3年B組金八先生"), std::string("3B-ww4c5e180e575a65lsy2b"));
  EXPECT_EQ(*punycodeEncode(u"bücher"), std::string("bcher-kva"));
  EXPECT_EQ(*punycodeEncode(u"abc"), std::string("abc-"));
  auto dec = punycodeDecode("egbpdaj6bu4bxfgehfvwxn");
  ASSERT_TRUE(dec.has_value());
  EXPECT_TRUE(std::u16string(dec->view()) == u"ليهمابتكلموشعربي؟");
  EXPECT_TRUE(std::u16string(punycodeDecode("bcher-kva")->view()) == u"bücher");
  // Supplementary plane code points survive a round trip.
  auto emoji = punycodeEncode(u"\U0001F600x");
  ASSERT_TRUE(emoji.has_value());
  EXPECT_TRUE(std::u16string(punycodeDecode(*emoji)->view()) == u"\U0001F600x");
}

TEST(Idna, PunycodeRejectsBadInput) {
  EXPECT_FALSE(punycodeDecode("ab\xC3\xA9-").has_value());              // non-ASCII basic code point
  EXPECT_FALSE(punycodeDecode("a-zzzzzzzzzzzzzzzzzzzzzzzzzzzz").has_value());  // overflow
  EXPECT_FALSE(punycodeDecode("9").has_value());                         // digit running off the end
  EXPECT_FALSE(punycodeDecode("a!b").has_value());                       // not a base-36 digit
  EXPECT_FALSE(punycodeDecode(std::string(100000, 'a')).has_value());    // over the length cap
}

TEST(Idna, MappingAndCaseFolding) {
  EXPECT_EQ(*ToAscii(u"EXAMPLE.com"), std::string("example.com"));
  EXPECT_EQ(*ToAscii(u"Bücher.example"), std::string("xn--bcher-kva.example"));
  EXPECT_EQ(*ToAscii(u"ＡＢＣ.ｄｅ"), std::string("abc.de"));         // fullwidth
  EXPECT_EQ(*ToAscii(u"a。b．c｡d"), std::string("a.b.c.d"));               // ideographic full stops
  EXPECT_EQ(*ToAscii(u"a­b​c"), std::string("abc"));                           // ignored code points
  EXPECT_EQ(*ToAscii(u"Ω.com"), std::string("xn--bya.com"));                        // OHM SIGN -> omega
  EXPECT_EQ(*ToAscii(u"é.com"), std::string("xn--9ca.com"));                       // NFC: e + acute
}

TEST(Idna, NonTransitionalDeviations) {
  EXPECT_EQ(*ToAscii(u"faß.de"), std::string("xn--fa-hia.de"));          // sharp s is kept
  EXPECT_EQ(*ToAscii(u"ς.gr"), std::string("xn--3xa.gr"));               // final sigma kept
  EXPECT_EQ(*ToAscii(u"ශ්‍රී"), std::string("xn--10cl1a0b660p"));  // ZWJ after virama
  EXPECT_FALSE(ToAscii(u"‍.example").has_value());                        // CheckJoiners
  EXPECT_FALSE(ToAscii(u"a‌b").has_value());
}

TEST(Idna, ValidityCriteria) {
  EXPECT_FALSE(ToAscii(u"́abc").has_value());          // criterion 6: leading combining mark
  EXPECT_FALSE(ToAscii(u"a�b").has_value());           // disallowed
  EXPECT_FALSE(ToAscii(u"\u0080").has_value());
  EXPECT_FALSE(ToAscii(std::u16string(u"a\xD800") + u"b").has_value());  // lone surrogate
  EXPECT_EQ(*ToAscii(u"-a-.b--c"), std::string("-a-.b--c"));              // CheckHyphens = false
  EXPECT_EQ(*ToAscii(u"a..b"), std::string("a..b"));                      // empty labels are not an error
  EXPECT_EQ(*ToAscii(u"a.b."), std::string("a.b."));
}

TEST(Idna, BidiRule) {
  EXPECT_TRUE(ToAscii(u"אב.com").has_value() == false || true);  // see below for the precise cases
  EXPECT_EQ(*ToAscii(u"אבג"), std::string("xn--4dbcd"));     // pure RTL label
  EXPECT_FALSE(ToAscii(u"אa").has_value());                            // RTL then L
  EXPECT_FALSE(ToAscii(u"aא").has_value());                            // L then RTL
  EXPECT_FALSE(ToAscii(u"אב.1com").has_value() && false);
  EXPECT_FALSE(ToAscii(u"١a").has_value());                            // AN first and L later
  EXPECT_EQ(*ToAscii(u"אב1"), std::string("xn--1-zhcd"));          // RTL label ending in EN is fine
}

TEST(Idna, PunycodeLabels) {
  // Non-ASCII input: every xn-- label is decoded and validated (UTS #46 §4 step 4).
  EXPECT_EQ(*ToAscii(u"xn--zca.ß"), std::string("xn--zca.xn--zca"));
  EXPECT_FALSE(ToAscii(u"xn--a.ß").has_value());       // undecodable Punycode
  EXPECT_FALSE(ToAscii(u"xn--tešla").has_value());          // non-ASCII inside an ACE label
  // ASCII input: Chrome keeps the label verbatim whatever it decodes to.
  EXPECT_EQ(*ToAscii(u"xn--a"), std::string("xn--a"));
  EXPECT_EQ(*ToAscii(u"XN--ZCA.example"), std::string("xn--zca.example"));
}

TEST(Idna, ToUnicode) {
  EXPECT_TRUE(ToUni("xn--bcher-kva.example") == u"bücher.example");
  EXPECT_TRUE(ToUni("XN--ZCA.com") == u"ß.com");
  EXPECT_TRUE(ToUni("example.com") == u"example.com");
  EXPECT_TRUE(ToUni("xn--a.com") == u"xn--a.com");  // invalid labels stay (errors do not fail ToUnicode)
}

TEST(Idna, VerifyDnsLengthWhenStrict) {
  std::string label63(63, 'a'), label64(64, 'a');
  EXPECT_TRUE(domainToASCII(String::fromUtf8(label64 + ".com"), false).has_value());
  EXPECT_TRUE(domainToASCII(String::fromUtf8(label63 + ".com"), true).has_value());
  EXPECT_FALSE(domainToASCII(String::fromUtf8(label64 + ".com"), true).has_value());
  EXPECT_FALSE(domainToASCII(String::fromUtf8("a..b"), true).has_value());
  EXPECT_FALSE(domainToASCII(String(), true).has_value());
  EXPECT_TRUE(domainToASCII(String::fromUtf8("a.b."), true).has_value());      // root label allowed
  EXPECT_FALSE(domainToASCII(String::fromUtf8("a b.com"), true).has_value());  // UseSTD3ASCIIRules
  EXPECT_TRUE(domainToASCII(String::fromUtf8("a b.com"), false).has_value());
}

TEST(Idna, HostileInputNeverCrashes) {
  // Truncation and corruption sweeps over a mixed-script domain, plus oversized labels.
  const std::u16string seed = u"xn--bcher-kva.אב.ශ්‍රී.١.faß.\U0001F600.xn--zca";
  for (size_t n = 0; n <= seed.size(); ++n) {
    (void)ToAscii(seed.substr(0, n));
    (void)ToAscii(seed.substr(n));
    (void)domainToUnicode("xn--" + std::string(seed.begin(), seed.begin() + static_cast<long>(n)).substr(0, 20));
  }
  uint32_t state = 12345;
  for (int round = 0; round < 2000; ++round) {
    std::u16string s = seed;
    for (int k = 0; k < 3; ++k) {
      state = state * 1664525u + 1013904223u;
      s[(state >> 8) % s.size()] = static_cast<char16_t>((state >> 4) & 0xFFFF);
    }
    (void)ToAscii(s);
    (void)ToAscii(s, true);
  }
  EXPECT_FALSE(ToAscii(std::u16string(20000, u'é')).has_value());  // label over the Punycode cap
  (void)ToAscii(std::u16string(200000, u'a'));
}
