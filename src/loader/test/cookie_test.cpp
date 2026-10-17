// CookieJar tests: RFC 6265bis parsing / storage / retrieval, SameSite, prefixes, eviction, robustness.
#include <random>

#include "framework/test.h"
#include "loader/cookie_jar.h"

using namespace web;
using namespace web::loader;

namespace {
url::URL U(const char* s) { return url::URL::parse(std::string_view(s)); }
struct Fixture {
  CookieJar jar;
  double t = 1700000000000.0;  // 2023-11-14
  Fixture() { jar.setClock([this] { return t; }); }
  std::string get(const char* url, SiteContext c = SiteContext::SameSite) { return jar.cookieHeader(U(url), c, true); }
  bool set(const char* url, const std::string& header, SiteContext c = SiteContext::SameSite) { return jar.setCookieFromHeader(U(url), header, true, c); }
};
}  // namespace

TEST(Cookie, HttpDateFormats) {  // RFC 6265bis §5.1.1 tolerates every RFC 9110 date format
  const double want = 784111777000.0;  // Sun, 06 Nov 1994 08:49:37 GMT
  EXPECT_EQ(*parseHttpDate("Sun, 06 Nov 1994 08:49:37 GMT"), want);
  EXPECT_EQ(*parseHttpDate("Sunday, 06-Nov-94 08:49:37 GMT"), want);
  EXPECT_EQ(*parseHttpDate("Sun Nov  6 08:49:37 1994"), want);
  EXPECT_EQ(*parseHttpDate("6 nov 94 8:49:37"), want);
  EXPECT_EQ(*parseHttpDate("Wed, 09 Jun 2021 10:18:14 GMT"), 1623233894000.0);
  EXPECT_EQ(*parseHttpDate("01 Jan 70 00:00:00"), 0.0 + 0);
  EXPECT_EQ(*parseHttpDate("01 Jan 69 00:00:00"), 3124224000000.0);  // two-digit years 0-69 are 20xx
  EXPECT_FALSE(parseHttpDate("").has_value());
  EXPECT_FALSE(parseHttpDate("32 Jan 2020 00:00:00").has_value());
  EXPECT_FALSE(parseHttpDate("01 Jan 1600 00:00:00").has_value());
  EXPECT_FALSE(parseHttpDate("01 Jan 2020 24:00:00").has_value());
  EXPECT_FALSE(parseHttpDate("31 Feb 2020 00:00:00").has_value());
  EXPECT_FALSE(parseHttpDate("garbage").has_value());
  EXPECT_EQ(formatHttpDate(want), std::string("Sun, 06 Nov 1994 08:49:37 GMT"));
  EXPECT_EQ(formatHttpDate(0), std::string("Thu, 01 Jan 1970 00:00:00 GMT"));
}

TEST(Cookie, DomainAndPathMatching) {
  EXPECT_TRUE(domainMatches("www.example.com", "example.com"));
  EXPECT_TRUE(domainMatches("example.com", "example.com"));
  EXPECT_FALSE(domainMatches("badexample.com", "example.com"));
  EXPECT_FALSE(domainMatches("example.com", "www.example.com"));
  EXPECT_FALSE(domainMatches("1.2.3.4", "3.4"));  // no suffix matching for IP addresses
  EXPECT_TRUE(pathMatches("/a/b", "/a"));
  EXPECT_TRUE(pathMatches("/a/b", "/a/"));
  EXPECT_TRUE(pathMatches("/a", "/a"));
  EXPECT_FALSE(pathMatches("/ab", "/a"));
  EXPECT_FALSE(pathMatches("/", "/a"));
  EXPECT_EQ(defaultCookiePath("/a/b/c"), std::string("/a/b"));
  EXPECT_EQ(defaultCookiePath("/a"), std::string("/"));
  EXPECT_EQ(defaultCookiePath(""), std::string("/"));
  EXPECT_EQ(defaultCookiePath("a/b"), std::string("/"));
}

TEST(Cookie, PublicSuffixApproximation) {
  EXPECT_EQ(registrableDomain("www.example.com"), std::string("example.com"));
  EXPECT_EQ(registrableDomain("a.b.example.co.uk"), std::string("example.co.uk"));
  EXPECT_EQ(registrableDomain("co.uk"), std::string(""));
  EXPECT_EQ(registrableDomain("com"), std::string(""));
  EXPECT_EQ(registrableDomain("localhost"), std::string(""));
  EXPECT_EQ(registrableDomain("1.2.3.4"), std::string(""));
  EXPECT_EQ(registrableDomain("foo.github.io"), std::string("foo.github.io"));
  EXPECT_TRUE(isPublicSuffix("com.au"));
  EXPECT_FALSE(isPublicSuffix("example.com.au"));
  EXPECT_TRUE(isSameSite(U("https://a.example.com/"), U("https://b.example.com:8443/x")));
  EXPECT_FALSE(isSameSite(U("https://example.com/"), U("http://example.com/")));  // schemeful
  EXPECT_FALSE(isSameSite(U("https://a.github.io/"), U("https://b.github.io/")));
  EXPECT_TRUE(isSameSite(U("http://localhost:1/"), U("http://localhost:2/")));
  EXPECT_FALSE(isSameSite(U("https://example.com/"), U("https://example.org/")));
}

TEST(Cookie, SetAndGetBasics) {
  Fixture f;
  EXPECT_TRUE(f.set("https://www.example.com/a/b", "id=42"));
  EXPECT_EQ(f.get("https://www.example.com/a/b"), std::string("id=42"));
  EXPECT_EQ(f.get("https://www.example.com/a/b/c"), std::string("id=42"));  // default-path /a
  EXPECT_EQ(f.get("https://www.example.com/a"), std::string("id=42"));
  EXPECT_EQ(f.get("https://www.example.com/"), std::string(""));
  EXPECT_EQ(f.get("https://sub.www.example.com/a"), std::string(""));  // host-only
  EXPECT_TRUE(f.set("https://www.example.com/", "wide=1; Domain=example.com; Path=/"));
  EXPECT_EQ(f.get("https://sub.example.com/"), std::string("wide=1"));
  EXPECT_EQ(f.get("https://example.com/"), std::string("wide=1"));
  EXPECT_EQ(f.get("https://other.com/"), std::string(""));
  EXPECT_TRUE(f.set("https://www.example.com/", "x=1; domain=.EXAMPLE.com"));  // leading dot, case
  EXPECT_FALSE(f.set("https://www.example.com/", "bad=1; Domain=other.com"));
  EXPECT_FALSE(f.set("https://www.example.com/", "bad=1; Domain=www.example.com.evil.com"));
  EXPECT_FALSE(f.set("https://www.example.com/", "bad=1; Domain=sub.www.example.com"));
  EXPECT_EQ(f.get("ftp://www.example.com/"), std::string(""));
}

TEST(Cookie, NameValueParsing) {
  Fixture f;
  EXPECT_TRUE(f.set("http://h.test/", "  a b = c d  ; Path=/"));
  EXPECT_EQ(f.get("http://h.test/"), std::string("a b=c d"));
  EXPECT_TRUE(f.set("http://h.test/", "novalue"));  // 6265bis: no "=" means an empty name
  EXPECT_EQ(f.get("http://h.test/"), std::string("a b=c d; novalue"));
  EXPECT_TRUE(f.set("http://h.test/", "eq=a=b=c"));
  EXPECT_NE(f.get("http://h.test/").find("eq=a=b=c"), std::string::npos);
  EXPECT_FALSE(f.set("http://h.test/", ""));
  EXPECT_FALSE(f.set("http://h.test/", "="));
  EXPECT_FALSE(f.set("http://h.test/", ";Path=/"));
  EXPECT_FALSE(f.set("http://h.test/", "a=b\r\nSet-Cookie: c=d"));  // CTL characters invalidate the header
  EXPECT_FALSE(f.set("http://h.test/", std::string("a=b\0c", 5)));
  EXPECT_TRUE(f.set("http://h.test/", "tab=a\tb"));  // HTAB is allowed
  EXPECT_FALSE(f.set("http://h.test/", std::string("n=") + std::string(4100, 'x')));  // name+value > 4096
  EXPECT_TRUE(f.set("http://h.test/", "big=1; Path=/" + std::string(1100, 'p')));  // oversized attribute value ignored -> default path
  EXPECT_FALSE(f.set("http://h.test/", "__Host-x"));  // empty name cannot dodge prefix rules
  EXPECT_FALSE(f.set("http://h.test/", "__secure-x"));
}

TEST(Cookie, ExpiryAndMaxAge) {
  Fixture f;
  EXPECT_TRUE(f.set("http://h.test/", "s=1"));
  EXPECT_TRUE(f.set("http://h.test/", "m=1; Max-Age=60"));
  EXPECT_TRUE(f.set("http://h.test/", "e=1; Expires=Wed, 15 Nov 2023 00:00:00 GMT"));  // t + ~1 day
  EXPECT_EQ(f.get("http://h.test/"), std::string("s=1; m=1; e=1"));
  f.t += 61000;
  EXPECT_EQ(f.get("http://h.test/"), std::string("s=1; e=1"));
  f.t += 2 * 86400000.0;
  EXPECT_EQ(f.get("http://h.test/"), std::string("s=1"));
  // Max-Age wins over Expires; <= 0 deletes.
  EXPECT_TRUE(f.set("http://h.test/", "w=1; Max-Age=1000; Expires=Thu, 01 Jan 1970 00:00:00 GMT"));
  EXPECT_NE(f.get("http://h.test/").find("w=1"), std::string::npos);
  EXPECT_TRUE(f.set("http://h.test/", "w=1; Max-Age=0"));
  EXPECT_EQ(f.get("http://h.test/"), std::string("s=1"));
  EXPECT_TRUE(f.set("http://h.test/", "d=1; Max-Age=100"));
  EXPECT_TRUE(f.set("http://h.test/", "d=1; Expires=Thu, 01 Jan 1970 00:00:00 GMT"));  // past Expires deletes
  EXPECT_EQ(f.get("http://h.test/"), std::string("s=1"));
  EXPECT_TRUE(f.set("http://h.test/", "bad=1; Max-Age=abc; Expires=nonsense"));  // invalid attributes ignored: session cookie
  EXPECT_EQ(f.jar.all().back().expires, 0.0);
  EXPECT_TRUE(f.set("http://h.test/", "far=1; Max-Age=99999999999"));  // capped at 400 days
  EXPECT_EQ(f.jar.all().back().expires, f.t + CookieJar::kMaxLifetimeMs);
}

TEST(Cookie, SecureAndPrefixes) {
  Fixture f;
  EXPECT_FALSE(f.set("http://insecure.test/", "a=1; Secure"));
  EXPECT_TRUE(f.set("https://secure.test/", "a=1; Secure"));
  EXPECT_EQ(f.get("http://secure.test/"), std::string(""));
  EXPECT_EQ(f.get("https://secure.test/"), std::string("a=1"));
  EXPECT_TRUE(f.set("http://localhost:8080/", "l=1; Secure"));  // loopback is potentially trustworthy
  EXPECT_EQ(f.get("http://localhost:8080/"), std::string("l=1"));
  // "Leave Secure cookies alone": an insecure origin cannot overwrite or shadow one.
  EXPECT_TRUE(f.set("https://x.test/", "k=secure; Secure; Domain=x.test"));
  EXPECT_FALSE(f.set("http://x.test/", "k=evil; Domain=x.test"));
  EXPECT_EQ(f.get("https://x.test/"), std::string("k=secure"));
  // __Secure- needs Secure + a secure origin; __Host- also host-only, Path=/ and no Domain.
  EXPECT_FALSE(f.set("https://p.test/", "__Secure-a=1"));
  EXPECT_TRUE(f.set("https://p.test/", "__Secure-a=1; Secure"));
  EXPECT_FALSE(f.set("https://p.test/", "__SECURE-b=1"));
  EXPECT_FALSE(f.set("https://p.test/dir/x", "__Host-a=1; Secure"));  // default-path is /dir, not /
  EXPECT_TRUE(f.set("https://p.test/x", "__Host-a=1; Secure; Path=/"));
  EXPECT_FALSE(f.set("https://p.test/", "__Host-b=1; Secure; Path=/; Domain=p.test"));
  EXPECT_FALSE(f.set("https://p.test/", "__Host-c=1; Secure; Path=/x"));
  EXPECT_FALSE(f.set("https://p.test/", "__host-d=1; Path=/"));
}

TEST(Cookie, DomainEdgeCases) {
  Fixture f;
  EXPECT_FALSE(f.set("https://a.example.co.uk/", "x=1; Domain=co.uk"));  // public suffix
  EXPECT_FALSE(f.set("https://example.com/", "x=1; Domain=com"));
  EXPECT_TRUE(f.set("https://a.example.co.uk/", "x=1; Domain=example.co.uk"));
  EXPECT_FALSE(f.set("https://1.2.3.4/", "x=1; Domain=3.4"));
  EXPECT_TRUE(f.set("https://1.2.3.4/", "ip=1; Domain=1.2.3.4"));  // exact host => host-only
  EXPECT_TRUE(f.jar.all().back().hostOnly);
  EXPECT_TRUE(f.set("http://localhost:3000/", "lh=1; Domain=localhost"));  // single label: accepted only as host-only
  EXPECT_TRUE(f.jar.all().back().hostOnly);
  EXPECT_FALSE(f.set("http://intranet/", "x=1; Domain=other"));
  EXPECT_TRUE(f.set("https://github.io/", "gh=1; Domain=github.io"));  // the suffix itself: host-only
  EXPECT_FALSE(f.set("https://a.github.io/", "x=1; Domain=github.io"));
  EXPECT_FALSE(f.set("file:///tmp/x", "x=1"));
  EXPECT_FALSE(f.set("data:text/plain,x", "x=1"));
}

TEST(Cookie, SameSiteRetrieval) {
  Fixture f;
  EXPECT_TRUE(f.set("https://a.test/", "none=1; SameSite=None; Secure"));
  EXPECT_TRUE(f.set("https://a.test/", "lax=1; SameSite=Lax"));
  EXPECT_TRUE(f.set("https://a.test/", "strict=1; SameSite=Strict"));
  EXPECT_TRUE(f.set("https://a.test/", "def=1"));
  EXPECT_FALSE(f.set("https://a.test/", "badnone=1; SameSite=None"));  // None requires Secure
  EXPECT_EQ(f.get("https://a.test/", SiteContext::SameSite), std::string("none=1; lax=1; strict=1; def=1"));
  EXPECT_EQ(f.get("https://a.test/", SiteContext::CrossSite), std::string("none=1"));
  EXPECT_EQ(f.get("https://a.test/", SiteContext::CrossSiteSafeTopLevel), std::string("none=1; lax=1; def=1"));
  EXPECT_EQ(f.get("https://a.test/", SiteContext::CrossSiteUnsafeTopLevel), std::string("none=1; def=1"));  // Lax+POST: fresh unspecified cookie
  f.t += 121000;
  EXPECT_EQ(f.get("https://a.test/", SiteContext::CrossSiteUnsafeTopLevel), std::string("none=1"));  // older than 2 minutes
  EXPECT_EQ(f.jar.cookieHeader(U("https://a.test/"), true, true), f.get("https://a.test/", SiteContext::SameSite));
  EXPECT_EQ(f.jar.cookieHeader(U("https://a.test/"), false, true), std::string("none=1"));
}

TEST(Cookie, SameSiteStorage) {  // cookies from cross-site responses (6265bis §5.7 step 14)
  Fixture f;
  EXPECT_FALSE(f.set("https://a.test/", "l=1; SameSite=Lax", SiteContext::CrossSite));
  EXPECT_FALSE(f.set("https://a.test/", "d=1", SiteContext::CrossSite));  // default Lax
  EXPECT_TRUE(f.set("https://a.test/", "n=1; SameSite=None; Secure", SiteContext::CrossSite));
  EXPECT_TRUE(f.set("https://a.test/", "l=1; SameSite=Lax", SiteContext::CrossSiteSafeTopLevel));
  EXPECT_FALSE(f.set("https://a.test/", "s=1; SameSite=Strict", SiteContext::CrossSiteSafeTopLevel));
  EXPECT_TRUE(f.set("https://a.test/", "s=1; SameSite=Strict", SiteContext::SameSite));
}

TEST(Cookie, HttpOnlyAndDocumentCookie) {
  Fixture f;
  EXPECT_TRUE(f.set("https://d.test/", "h=1; HttpOnly"));
  f.t += 1;
  EXPECT_TRUE(f.jar.setDocumentCookie(U("https://d.test/"), "v=2"));
  EXPECT_EQ(f.jar.documentCookie(U("https://d.test/")), std::string("v=2"));
  EXPECT_EQ(f.get("https://d.test/"), std::string("h=1; v=2"));
  EXPECT_FALSE(f.jar.setDocumentCookie(U("https://d.test/"), "x=1; HttpOnly"));
  EXPECT_FALSE(f.jar.setDocumentCookie(U("https://d.test/"), "h=overwritten"));  // script cannot replace HttpOnly
  EXPECT_EQ(f.get("https://d.test/"), std::string("h=1; v=2"));
  f.t += 1;
  EXPECT_TRUE(f.set("https://d.test/", "h=3; HttpOnly"));  // the server can
  EXPECT_EQ(f.get("https://d.test/"), std::string("h=3; v=2"));
  EXPECT_EQ(f.jar.documentCookie(U("file:///x")), std::string(""));
  EXPECT_TRUE(f.jar.setDocumentCookie(U("https://d.test/"), "v=; Max-Age=0"));
  EXPECT_EQ(f.jar.documentCookie(U("https://d.test/")), std::string(""));
}

TEST(Cookie, OrderingAndReplacement) {
  Fixture f;
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "short=1; Path=/"));
  f.t += 1;
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "long=1; Path=/a/b"));
  f.t += 1;
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "mid=1; Path=/a"));
  f.t += 1;
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "mid2=1; Path=/a"));
  EXPECT_EQ(f.get("http://o.test/a/b/c"), std::string("long=1; mid=1; mid2=1; short=1"));  // longer path first, then older
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "mid=replaced; Path=/a"));
  EXPECT_EQ(f.get("http://o.test/a/b/c"), std::string("long=1; mid=replaced; mid2=1; short=1"));  // creation time kept
  EXPECT_EQ(f.jar.size(), 4u);
  EXPECT_TRUE(f.set("http://o.test/a/b/c", "mid=other; Path=/a/other"));  // different path: different cookie
  EXPECT_EQ(f.jar.size(), 5u);
  f.jar.clear();
  EXPECT_EQ(f.jar.size(), 0u);
}

TEST(Cookie, EvictionLimits) {
  Fixture f;
  for (int i = 0; i < 200; ++i) {
    f.t += 1;
    EXPECT_TRUE(f.set("https://big.example.com/", "k" + std::to_string(i) + "=v"));
  }
  EXPECT_EQ(f.jar.size(), CookieJar::kMaxCookiesPerDomain);
  std::string all = f.get("https://big.example.com/");
  EXPECT_EQ(all.find("k0="), std::string::npos);
  EXPECT_NE(all.find("k199="), std::string::npos);
  Fixture g;
  for (int d = 0; d < 40; ++d)
    for (int i = 0; i < 100; ++i) {
      g.t += 1;
      g.set(("https://site" + std::to_string(d) + ".test/").c_str(), "c" + std::to_string(i) + "=1");
    }
  EXPECT_EQ(g.jar.size(), CookieJar::kMaxCookies);
  // Expired cookies are purged before live ones are evicted.
  Fixture h;
  for (int i = 0; i < 100; ++i) h.set("https://e.example.com/", "x" + std::to_string(i) + "=1; Max-Age=10");
  h.t += 20000;
  for (int i = 0; i < 100; ++i) h.set("https://e.example.com/", "y" + std::to_string(i) + "=1");
  EXPECT_EQ(h.jar.size(), 100u);
}

TEST(Cookie, SurvivesGarbage) {  // untrusted headers never crash
  Fixture f;
  std::mt19937 rng(1234);
  const std::string alphabet = "abcXYZ019=;, \t-_/.\"\\:%@[]{}()<>?\xff\x80=;;==Max-AgeExpiresDomainPathSecureHttpOnlySameSite";
  for (int i = 0; i < 4000; ++i) {
    std::string h;
    size_t len = rng() % 120;
    for (size_t k = 0; k < len; ++k) h += alphabet[rng() % alphabet.size()];
    f.jar.setCookieFromHeader(U("https://fuzz.example.com/p/q"), h, rng() & 1, static_cast<SiteContext>(rng() % 4));
    f.t += rng() % 5000;
    f.jar.cookieHeader(U("https://fuzz.example.com/p/q/r"), static_cast<SiteContext>(rng() % 4), rng() & 1);
  }
  const std::string valid = "id=abc; Domain=example.com; Path=/p; Expires=Wed, 09 Jun 2031 10:18:14 GMT; Max-Age=500; Secure; HttpOnly; SameSite=Lax";
  for (size_t n = 0; n <= valid.size(); ++n) f.jar.setCookieFromHeader(U("https://x.example.com/p/q"), valid.substr(0, n), true);
  for (size_t n = 0; n <= valid.size(); ++n) parseHttpDate(valid.substr(n));
  EXPECT_TRUE(f.jar.size() < 3001);
}
