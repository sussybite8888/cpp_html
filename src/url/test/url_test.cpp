#include "framework/test.h"
#include "url/url.h"

using namespace web;
using namespace web::url;

TEST(URL, BasicParse) {
  URL u = URL::parse(std::string_view("HTTP://User:pw@Example.COM:8080/a/./b/../c?x=1#frag"));
  ASSERT_TRUE(u.isValid());
  EXPECT_EQ(u.scheme(), std::string("http"));
  EXPECT_EQ(u.hostname(), std::string("example.com"));
  EXPECT_EQ(u.portString(), std::string("8080"));
  EXPECT_EQ(u.pathname(), std::string("/a/c"));
  EXPECT_EQ(u.search(), std::string("?x=1"));
  EXPECT_EQ(u.hash(), std::string("#frag"));
  EXPECT_EQ(u.href(), std::string("http://User:pw@example.com:8080/a/c?x=1#frag"));
  EXPECT_EQ(u.origin(), std::string("http://example.com:8080"));
  EXPECT_EQ(URL::parse(std::string_view("https://example.com:443/")).href(), std::string("https://example.com/"));
}

TEST(URL, Relative) {
  URL base = URL::parse(std::string_view("http://example.org/foo/bar?q#f"));
  EXPECT_EQ(URL::parse(std::string_view("baz"), &base).href(), std::string("http://example.org/foo/baz"));
  EXPECT_EQ(URL::parse(std::string_view("/root"), &base).href(), std::string("http://example.org/root"));
  EXPECT_EQ(URL::parse(std::string_view("//other.org/x"), &base).href(), std::string("http://other.org/x"));
  EXPECT_EQ(URL::parse(std::string_view("?only"), &base).href(), std::string("http://example.org/foo/bar?only"));
  EXPECT_EQ(URL::parse(std::string_view("#h"), &base).href(), std::string("http://example.org/foo/bar?q#h"));
  EXPECT_FALSE(URL::parse(std::string_view("relative")).isValid());
}

TEST(URL, FileAndData) {
  URL f = URL::fromFilePath("/tmp/a b/c.html");
  EXPECT_EQ(f.href(), std::string("file:///tmp/a%20b/c.html"));
  EXPECT_EQ(*f.toFilePath(), std::string("/tmp/a b/c.html"));
  URL d = URL::parse(std::string_view("data:text/plain;base64,aGVsbG8="));
  auto r = processDataURL(d);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->mimeType, std::string("text/plain"));
  EXPECT_EQ(std::string(r->body.begin(), r->body.end()), std::string("hello"));
}

TEST(URL, HostsAndEncoding) {
  URL v4 = URL::parse(std::string_view("http://0x7f.1/"));
  EXPECT_EQ(v4.hostname(), std::string("127.0.0.1"));
  URL v6 = URL::parse(std::string_view("http://[2001:db8::1]/"));
  EXPECT_EQ(v6.hostname(), std::string("[2001:db8::1]"));
  EXPECT_EQ(percentEncode(std::string_view("a b/c"), EncodeSet::Path), std::string("a%20b/c"));
  EXPECT_EQ(percentDecode("%41%20"), std::string("A "));
  auto tuples = parseFormUrlEncoded("a=1&b=x+y&c");
  ASSERT_EQ(tuples.size(), 3u);
  EXPECT_EQ(tuples[1].second, String("x y"));
  EXPECT_EQ(serializeFormUrlEncoded({{String("k"), String("v w")}}), std::string("k=v+w"));
}
