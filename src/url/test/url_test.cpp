// WHATWG URL hand cases; urltestdata, setters_tests, toascii and IdnaTestV2 run in tests/conformance/url.
#include <string>

#include "framework/test.h"
#include "url/url.h"

using namespace web;
using namespace web::url;

namespace {
URL P(const char* s, const URL* base = nullptr) { return URL::parse(std::string_view(s), base); }
std::string H(const char* s, const URL* base = nullptr) { return P(s, base).href(); }
}  // namespace

TEST(URL, BasicParse) {
  URL u = P("HTTP://User:pw@Example.COM:8080/a/./b/../c?x=1#frag");
  ASSERT_TRUE(u.isValid());
  EXPECT_EQ(u.scheme(), std::string("http"));
  EXPECT_EQ(u.hostname(), std::string("example.com"));
  EXPECT_EQ(u.portString(), std::string("8080"));
  EXPECT_EQ(u.pathname(), std::string("/a/c"));
  EXPECT_EQ(u.search(), std::string("?x=1"));
  EXPECT_EQ(u.hash(), std::string("#frag"));
  EXPECT_EQ(u.href(), std::string("http://User:pw@example.com:8080/a/c?x=1#frag"));
  EXPECT_EQ(u.origin(), std::string("http://example.com:8080"));
  EXPECT_EQ(H("https://example.com:443/"), std::string("https://example.com/"));
  EXPECT_EQ(H("  \t http://a\n/b\r  "), std::string("http://a/b"));  // trim C0/space, strip tab/newline (§4.4)
}

TEST(URL, Relative) {
  URL base = P("http://example.org/foo/bar?q#f");
  EXPECT_EQ(H("baz", &base), std::string("http://example.org/foo/baz"));
  EXPECT_EQ(H("/root", &base), std::string("http://example.org/root"));
  EXPECT_EQ(H("//other.org/x", &base), std::string("http://other.org/x"));
  EXPECT_EQ(H("?only", &base), std::string("http://example.org/foo/bar?only"));
  EXPECT_EQ(H("#h", &base), std::string("http://example.org/foo/bar?q#h"));
  EXPECT_EQ(H("", &base), std::string("http://example.org/foo/bar?q"));
  EXPECT_EQ(H("../../up", &base), std::string("http://example.org/up"));
  EXPECT_EQ(H("\\x\\y", &base), std::string("http://example.org/x/y"));  // backslash is a slash for special schemes
  EXPECT_EQ(H("http:rel", &base), std::string("http://example.org/foo/rel"));
  EXPECT_FALSE(P("relative").isValid());
  URL opaque = P("mailto:a@b");
  EXPECT_FALSE(P("x", &opaque).isValid());
  EXPECT_EQ(H("#f", &opaque), std::string("mailto:a@b#f"));
}

TEST(URL, FileAndData) {
  URL f = URL::fromFilePath("/tmp/a b/c.html");
  EXPECT_EQ(f.href(), std::string("file:///tmp/a%20b/c.html"));
  EXPECT_EQ(*f.toFilePath(), std::string("/tmp/a b/c.html"));
  URL d = P("data:text/plain;base64,aGVsbG8=");
  auto r = processDataURL(d);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->mimeType, std::string("text/plain"));
  EXPECT_EQ(std::string(r->body.begin(), r->body.end()), std::string("hello"));
  EXPECT_EQ(H("file:c:\\foo\\bar.html"), std::string("file:///c:/foo/bar.html"));
  EXPECT_EQ(H("file://localhost/etc"), std::string("file:///etc"));
  EXPECT_EQ(H("file:///C|/a/../.."), std::string("file:///C:/"));  // drive letters are never popped
  URL fileBase = P("file:///C:/dir/file");
  EXPECT_EQ(H("/x", &fileBase), std::string("file:///C:/x"));  // the base's drive letter is inherited
  EXPECT_EQ(H("D:/x", &fileBase), std::string("d:/x"));  // "D:" is a scheme, not a drive letter, outside file: parsing
}

TEST(URL, HostsAndEncoding) {
  URL v4 = P("http://0x7f.1/");
  EXPECT_EQ(v4.hostname(), std::string("127.0.0.1"));
  EXPECT_EQ(P("http://192.168.0.1.:80/").hostname(), std::string("192.168.0.1"));
  EXPECT_EQ(P("http://4294967295/").hostname(), std::string("255.255.255.255"));
  EXPECT_FALSE(P("http://4294967296/").isValid());
  EXPECT_FALSE(P("http://1.2.3.4.5/").isValid());
  EXPECT_FALSE(P("http://256.1.1.1/").isValid());
  EXPECT_EQ(P("http://1.2.3.4.5.example/").hostname(), std::string("1.2.3.4.5.example"));  // last label is not a number
  URL v6 = P("http://[2001:db8::1]/");
  EXPECT_EQ(v6.hostname(), std::string("[2001:db8::1]"));
  EXPECT_EQ(P("http://[::ffff:1.2.3.4]/").hostname(), std::string("[::ffff:102:304]"));
  EXPECT_EQ(P("http://[0:0:0:0:0:0:0:0]/").hostname(), std::string("[::]"));
  EXPECT_EQ(P("http://[1:0:0:2:0:0:0:3]/").hostname(), std::string("[1:0:0:2::3]"));  // first longest run only
  EXPECT_FALSE(P("http://[1:2:3]/").isValid());
  EXPECT_FALSE(P("http://[::1/").isValid());
  EXPECT_FALSE(P("http://a b/").isValid());
  EXPECT_FALSE(P("http://a%25b/").isValid());
  EXPECT_FALSE(P("http://exa<mple/").isValid());
  EXPECT_EQ(P("http://%65xample.com/").hostname(), std::string("example.com"));  // percent-decoded host
  EXPECT_EQ(P("http://B\xC3\xBC" "cher.de/").hostname(), std::string("xn--bcher-kva.de"));
  EXPECT_EQ(P("foo://Ex%41mple/").hostname(), std::string("Ex%41mple"));           // opaque host keeps case
  EXPECT_FALSE(P("foo://ex<ample/").isValid());
  EXPECT_FALSE(P("http://:80/").isValid());
  EXPECT_FALSE(P("http://user@/").isValid());
  EXPECT_FALSE(P("http://h:99999/").isValid());
  EXPECT_EQ(percentEncode(std::string_view("a b/c"), EncodeSet::Path), std::string("a%20b/c"));
  EXPECT_EQ(percentEncode(std::string_view("^`{}"), EncodeSet::Path), std::string("%5E%60%7B%7D"));
  EXPECT_EQ(percentEncode(std::string_view("a'b"), EncodeSet::SpecialQuery), std::string("a%27b"));
  EXPECT_EQ(percentEncode(std::string_view("a'b"), EncodeSet::Query), std::string("a'b"));
  EXPECT_EQ(percentEncode(std::string_view("a b*~"), EncodeSet::FormUrlEncoded, true), std::string("a+b*%7E"));
  EXPECT_EQ(percentDecode("%41%20%zz%4"), std::string("A %zz%4"));
  auto tuples = parseFormUrlEncoded("a=1&b=x+y&c&&=v&d=%E2%82%AC");
  ASSERT_EQ(tuples.size(), 5u);
  EXPECT_EQ(tuples[1].second, String("x y"));
  EXPECT_EQ(tuples[2].second, String(""));
  EXPECT_EQ(tuples[4].second, String(u"\u20AC"));
  EXPECT_EQ(serializeFormUrlEncoded({{String("k"), String("v w")}}), std::string("k=v+w"));
}

TEST(URL, PathsAndOpaquePaths) {
  EXPECT_EQ(H("http://h/a/%2e/b/%2E%2e/c"), std::string("http://h/a/c"));
  EXPECT_EQ(H("http://h/a/.."), std::string("http://h/"));
  EXPECT_EQ(H("http://h"), std::string("http://h/"));
  EXPECT_EQ(H("web+demo:/.//not-a-host/"), std::string("web+demo:/.//not-a-host/"));  // "/." disambiguator
  EXPECT_EQ(H("a:/.//b").substr(0, 6), std::string("a:/.//"));
  EXPECT_EQ(P("javascript:alert(1) ").pathname(), std::string("alert(1)"));  // trailing spaces are trimmed first
  EXPECT_EQ(P("javascript:a b").pathname(), std::string("a b"));
  EXPECT_EQ(H("data:text/html,<b> ?x"), std::string("data:text/html,<b>%20?x"));
  EXPECT_TRUE(P("mailto:a@b").hasOpaquePath());
  EXPECT_EQ(H("http://h/\xE2\x82\xAC?\xE2\x82\xAC#\xE2\x82\xAC"), std::string("http://h/%E2%82%AC?%E2%82%AC#%E2%82%AC"));
  EXPECT_EQ(H("http://h/p?a'b"), std::string("http://h/p?a%27b"));
  EXPECT_EQ(H("foo://h/p?a'b"), std::string("foo://h/p?a'b"));
}

TEST(URL, Setters) {
  URL u = P("http://example.net:8080/path?q#f");
  u.setHost(StringView(u"example.com:81"));
  EXPECT_EQ(u.href(), std::string("http://example.com:81/path?q#f"));
  u.setHost(StringView(u"example.org:bogus"));  // host applies, bad port leaves the port
  EXPECT_EQ(u.href(), std::string("http://example.org:81/path?q#f"));
  u.setHostname(StringView(u"x.example:99"));  // hostname setter refuses a ':'
  EXPECT_EQ(u.href(), std::string("http://example.org:81/path?q#f"));
  u.setHostname(StringView(u"a.example"));
  EXPECT_EQ(u.href(), std::string("http://a.example:81/path?q#f"));
  u.setPort(StringView(u"80"));
  EXPECT_EQ(u.portString(), std::string(""));
  u.setPort(StringView(u"70000"));
  EXPECT_EQ(u.portString(), std::string(""));
  u.setProtocol(StringView(u"https"));
  EXPECT_EQ(u.scheme(), std::string("https"));
  u.setProtocol(StringView(u"foo"));  // special -> non-special is refused
  EXPECT_EQ(u.scheme(), std::string("https"));
  u.setPathname(StringView(u"/a b/../c?"));
  EXPECT_EQ(u.pathname(), std::string("/c%3F"));
  u.setSearch(StringView(u"?x y"));
  EXPECT_EQ(u.search(), std::string("?x%20y"));
  u.setHash(StringView(u"#h h"));
  EXPECT_EQ(u.hash(), std::string("#h%20h"));
  u.setSearch(StringView(u""));
  u.setHash(StringView(u""));
  EXPECT_EQ(u.href(), std::string("https://a.example/c%3F"));
  u.setUsername(StringView(u"us er"));
  u.setPassword(StringView(u"p:w"));
  EXPECT_EQ(u.href(), std::string("https://us%20er:p%3Aw@a.example/c%3F"));
  URL file = P("file:///x");
  file.setUsername(StringView(u"u"));  // file URLs cannot have credentials
  file.setPort(StringView(u"1"));
  EXPECT_EQ(file.href(), std::string("file:///x"));
  URL opaque = P("mailto:a@b");
  opaque.setHost(StringView(u"x"));
  opaque.setPathname(StringView(u"y"));
  EXPECT_EQ(opaque.href(), std::string("mailto:a@b"));
  URL href = P("http://a/");
  EXPECT_FALSE(href.setHref(StringView(u"not a url")));
  EXPECT_EQ(href.href(), std::string("http://a/"));
  EXPECT_TRUE(href.setHref(StringView(u"http://b/")));
  EXPECT_EQ(href.href(), std::string("http://b/"));
}

TEST(URL, OriginsAndDataUrls) {
  EXPECT_EQ(P("blob:https://example.com/uuid").origin(), std::string("https://example.com"));
  EXPECT_EQ(P("blob:ftp://example.com/uuid").origin(), std::string("null"));
  EXPECT_EQ(P("file:///x").origin(), std::string("null"));
  EXPECT_TRUE(P("http://a:80/x").isSameOrigin(P("http://a/y")));
  EXPECT_FALSE(P("http://a/").isSameOrigin(P("https://a/")));
  auto png = processDataURL(P("data:IMAGE/PNG;charset=\"x y\";a=b,%01%02"));
  ASSERT_TRUE(png.has_value());
  EXPECT_EQ(png->mimeType, std::string("image/png;charset=\"x y\";a=b"));
  EXPECT_EQ(png->body.size(), 2u);
  auto fallback = processDataURL(P("data:,hello"));
  EXPECT_EQ(fallback->mimeType, std::string("text/plain;charset=US-ASCII"));
  auto semi = processDataURL(P("data:;charset=utf-8;base64, aGk"));
  ASSERT_TRUE(semi.has_value());
  EXPECT_EQ(semi->mimeType, std::string("text/plain;charset=utf-8"));
  EXPECT_EQ(std::string(semi->body.begin(), semi->body.end()), std::string("hi"));
  EXPECT_FALSE(processDataURL(P("data:text/plain;base64,a")).has_value());
  EXPECT_FALSE(processDataURL(P("data:nocomma")).has_value());
  EXPECT_FALSE(processDataURL(P("http://a/")).has_value());
}

TEST(URL, QueryEncoding) {
  URL u = URL::parse(StringView(u"http://h/?\u00E9\u4E2D"), nullptr, encoding::EncodingId::Windows1252);
  EXPECT_EQ(u.search(), std::string("?%E9&%2320013;"));  // unmappable code points become &#N; (html error mode)
  URL ws = URL::parse(StringView(u"ws://h/?\u00E9"), nullptr, encoding::EncodingId::Windows1252);
  EXPECT_EQ(ws.search(), std::string("?%C3%A9"));  // ws(s) and non-special schemes always use UTF-8
}

TEST(URL, ParseSerializeIsIdempotentAndNeverCrashes) {
  const char* seeds[] = {
      "http://user:pa%20ss@[2001:db8::1]:8080/a/b/../c?x=1&y=%zz#frag",
      "file:///C:/dir/../file.txt?q#h",
      "web+demo:/.//weird//path",
      "mailto:someone@example.com?subject=hi there#top",
      "http://\xE2\x91\xA0.example/\xF0\x9F\x98\x80?\xC3\xA9#\xE2\x82\xAC",
      "https://xn--bcher-kva.example:443/%7e/%2e%2E/x",
      "data:text/plain;base64,aGVsbG8=#x",
      "http://0x7f.0.0.1.:80/\\a\\b",
      "blob:https://example.com/0b1d-4c",
      "foo://host:/p?q=a'b",
  };
  uint32_t rng = 7;
  auto next = [&] { return rng = rng * 1664525u + 1013904223u; };
  int idempotent = 0;
  for (const char* seed : seeds) {
    std::string s = seed;
    auto check = [&](const std::string& in) {
      URL u = URL::parse(std::string_view(in));
      if (!u.isValid()) return;
      std::string href = u.href();
      URL again = URL::parse(std::string_view(href));
      ASSERT_TRUE(again.isValid());
      EXPECT_EQ(again.href(), href);
      ++idempotent;
    };
    for (size_t n = 0; n <= s.size(); ++n) {  // truncation sweep, both ends
      check(s.substr(0, n));
      check(s.substr(n));
    }
    for (int round = 0; round < 300; ++round) {  // corruption sweep
      std::string m = s;
      for (int k = 0; k < 3; ++k) m[next() % m.size()] = static_cast<char>(next() >> 13);
      check(m);
      URL base = P("http://base.example/dir/file?q");
      URL rel = URL::parse(std::string_view(m), &base);
      if (rel.isValid()) (void)rel.href();
      URL setter = P(seed);
      if (setter.isValid()) {
        std::u16string v(m.begin(), m.end());
        setter.setHost(StringView(v));
        setter.setProtocol(StringView(v));
        setter.setPathname(StringView(v));
        setter.setPort(StringView(v));
        setter.setSearch(StringView(v));
        setter.setHash(StringView(v));
        (void)setter.href();
      }
    }
  }
  EXPECT_GT(idempotent, 500);
  // Lone surrogates become U+FFFD, a long hostile input stays linear.
  EXPECT_EQ(URL::parse(StringView(u"http://h/\xD800")).pathname(), std::string("/%EF%BF%BD"));
  std::string big = "http://" + std::string(200000, '@') + "h/" + std::string(200000, '.');
  (void)URL::parse(std::string_view(big));
  (void)URL::parse(std::string_view("http://" + std::string(100000, '1') + "/"));
}
