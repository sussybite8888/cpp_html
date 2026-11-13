// loader-http tests: header parsing, Cache-Control, content decoding, HTTP cache (RFC 9111), CORS (Fetch §3-§4),
// Referer policy, and end-to-end loads against tools/http_test_server.py (started by the test).
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>

#include "base/event_loop.h"
#include "base/time.h"
#include "codec/inflate.h"
#include "framework/test.h"
#include "loader/cookie_jar.h"
#include "loader/http/content_decoder.h"
#include "loader/http/cors.h"
#include "loader/http/http_cache.h"
#include "loader/http/http_loader.h"
#include "loader/http/http_util.h"
#include "loader/resource_loader.h"

#ifdef CPP_HTML_ENABLE_CURL
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace web;
using namespace web::loader;

namespace {

url::URL U(const std::string& s) { return url::URL::parse(std::string_view(s)); }
HttpHeaders H(std::initializer_list<std::pair<const char*, const char*>> l) {
  HttpHeaders h;
  for (auto& [n, v] : l) h.append(n, v);
  return h;
}
bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
const std::string kText = [] {
  std::string t;
  for (int i = 0; i < 200; ++i) t += "The quick brown fox jumps over the lazy dog. ";
  return t;
}();

// Uncompressed-meta-block brotli stream (RFC 7932 §9.2), the same construction as tools/http_test_server.py.
Bytes brotliStored(std::string_view data) {
  Bytes out;
  bool first = true;
  for (size_t i = 0; i < data.size(); i += 65536) {
    size_t n = std::min<size_t>(65536, data.size() - i);
    uint32_t v = first ? (static_cast<uint32_t>(n - 1) << 4 | 1u << 20) : (static_cast<uint32_t>(n - 1) << 3 | 1u << 19);
    out.push_back(v & 255), out.push_back((v >> 8) & 255), out.push_back((v >> 16) & 255);
    out.insert(out.end(), data.begin() + static_cast<long>(i), data.begin() + static_cast<long>(i + n));
    first = false;
  }
  out.push_back(first ? 0x06 : 0x03);
  return out;
}

std::string decodeAll(const std::string& encoding, ByteSpan body, size_t step, bool* ok = nullptr) {
  ContentDecoder d(encoding);
  Bytes out;
  bool good = true;
  for (size_t i = 0; i < body.size() && good; i += step) good = d.feed(body.subspan(i, std::min(step, body.size() - i)), out);
  good = good && d.finish(out);
  if (ok) *ok = good;
  return std::string(out.begin(), out.end());
}

}  // namespace

// --- pure logic ------------------------------------------------------------------------------------------------

TEST(HttpUtil, ResponseHeaderBlock) {
  int status = 0;
  std::string text;
  HttpHeaders h;
  ASSERT_TRUE(parseResponseHeaderBlock("HTTP/1.1 404 Not Found\r\nContent-Type:  text/html \r\nSet-Cookie: a=1\r\nset-cookie: b=2\r\nX-Folded: one\r\n  two\r\nbad line\r\n:novalue\r\nEmpty:\r\n\r\n", status, text, h));
  EXPECT_EQ(status, 404);
  EXPECT_EQ(text, std::string("Not Found"));
  EXPECT_EQ(*h.get("content-type"), std::string("text/html"));
  EXPECT_EQ(h.getAll("set-cookie").size(), 2u);
  EXPECT_EQ(*h.get("x-folded"), std::string("one two"));
  EXPECT_EQ(*h.get("empty"), std::string(""));
  EXPECT_FALSE(h.has("bad line"));
  ASSERT_TRUE(parseResponseHeaderBlock("HTTP/2 200 \nA: b\n\n", status, text, h));  // HTTP/2 has no reason phrase; bare LF
  EXPECT_EQ(status, 200);
  EXPECT_EQ(*h.get("a"), std::string("b"));
  EXPECT_FALSE(parseResponseHeaderBlock("garbage\r\n\r\n", status, text, h));
  EXPECT_FALSE(parseResponseHeaderBlock("HTTP/1.1 20 OK\r\n\r\n", status, text, h));
  EXPECT_FALSE(parseResponseHeaderBlock("", status, text, h));
  for (size_t n = 0; n < 60; ++n) parseResponseHeaderBlock(std::string("HTTP/1.1 200 OK\r\nA: b\r\n\r\n").substr(0, n), status, text, h);  // truncation sweep
}

TEST(HttpUtil, CacheControlParsing) {
  CacheControl cc = parseCacheControl("Max-Age=60, no-cache, Private, must-revalidate, immutable, s-maxage=\"10\"");
  EXPECT_EQ(*cc.maxAge, 60.0);
  EXPECT_EQ(*cc.sMaxAge, 10.0);
  EXPECT_TRUE(cc.noCache && cc.isPrivate && cc.mustRevalidate && cc.immutable);
  EXPECT_FALSE(cc.noStore || cc.isPublic);
  EXPECT_FALSE(parseCacheControl("max-age=abc").maxAge.has_value());
  EXPECT_FALSE(parseCacheControl("max-age=-5").maxAge.has_value());
  EXPECT_EQ(*parseCacheControl("max-age=99999999999999").maxAge, 2147483647.0);
  EXPECT_EQ(*parseCacheControl("max-age=1, max-age=2").maxAge, 1.0);  // first wins
  EXPECT_TRUE(parseCacheControl("no-store").noStore);
  EXPECT_EQ(splitCommaList("a, \"b,c\" ,, d").size(), 3u);
}

TEST(HttpUtil, RefererPolicy) {
  url::URL page = U("https://page.test/dir/p.html?q=1#frag"), sameOrigin = U("https://page.test/x"), crossOrigin = U("https://other.test/x"),
           downgrade = U("http://other.test/x");
  using P = ReferrerPolicy;
  EXPECT_EQ(computeReferer(page, sameOrigin, P::Default), std::string("https://page.test/dir/p.html?q=1"));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::Default), std::string("https://page.test/"));
  EXPECT_EQ(computeReferer(page, downgrade, P::Default), std::string(""));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::NoReferrer), std::string(""));
  EXPECT_EQ(computeReferer(page, downgrade, P::NoReferrerWhenDowngrade), std::string(""));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::NoReferrerWhenDowngrade), std::string("https://page.test/dir/p.html?q=1"));
  EXPECT_EQ(computeReferer(page, downgrade, P::Origin), std::string("https://page.test/"));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::OriginWhenCrossOrigin), std::string("https://page.test/"));
  EXPECT_EQ(computeReferer(page, sameOrigin, P::OriginWhenCrossOrigin), std::string("https://page.test/dir/p.html?q=1"));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::SameOrigin), std::string(""));
  EXPECT_EQ(computeReferer(page, sameOrigin, P::SameOrigin), std::string("https://page.test/dir/p.html?q=1"));
  EXPECT_EQ(computeReferer(page, downgrade, P::StrictOrigin), std::string(""));
  EXPECT_EQ(computeReferer(page, crossOrigin, P::StrictOrigin), std::string("https://page.test/"));
  EXPECT_EQ(computeReferer(page, downgrade, P::UnsafeUrl), std::string("https://page.test/dir/p.html?q=1"));
  EXPECT_EQ(computeReferer(U("https://u:p@page.test/a"), sameOrigin, P::UnsafeUrl), std::string("https://page.test/a"));  // no credentials
  EXPECT_EQ(computeReferer(U("file:///tmp/a.html"), crossOrigin, P::UnsafeUrl), std::string(""));
  EXPECT_EQ(computeReferer(U("data:text/html,x"), crossOrigin, P::UnsafeUrl), std::string(""));
  EXPECT_EQ(computeReferer(url::URL(), crossOrigin, P::UnsafeUrl), std::string(""));
  EXPECT_EQ(computeReferer(U("https://page.test/" + std::string(5000, 'a')), crossOrigin, P::UnsafeUrl), std::string("https://page.test/"));  // >4096: origin only
  EXPECT_EQ(static_cast<int>(parseReferrerPolicy("bogus, origin, nonsense")), static_cast<int>(P::Origin));  // last valid token wins
  EXPECT_EQ(static_cast<int>(parseReferrerPolicy("unsafe-url, no-referrer")), static_cast<int>(P::NoReferrer));
  EXPECT_EQ(static_cast<int>(parseReferrerPolicy("bogus")), static_cast<int>(P::Default));
}

TEST(HttpUtil, DefaultsPerDestination) {
  EXPECT_TRUE(contains(defaultAccept(ResourceType::MainDocument), "text/html,application/xhtml+xml"));
  EXPECT_EQ(std::string(defaultAccept(ResourceType::Stylesheet)), std::string("text/css,*/*;q=0.1"));
  EXPECT_TRUE(contains(defaultAccept(ResourceType::Image), "image/webp,image/apng"));
  // AVIF is not decodable, so it must not be advertised: a negotiating CDN would answer a .jpg URL with AVIF.
  EXPECT_FALSE(contains(defaultAccept(ResourceType::Image), "image/avif"));
  EXPECT_FALSE(contains(defaultAccept(ResourceType::Favicon), "image/avif"));
  EXPECT_FALSE(contains(defaultAccept(ResourceType::MainDocument), "image/avif"));
  EXPECT_EQ(std::string(defaultAccept(ResourceType::Script)), std::string("*/*"));
  EXPECT_EQ(std::string(secFetchDest(ResourceType::Frame)), std::string("iframe"));
  EXPECT_EQ(std::string(secFetchDest(ResourceType::XHR)), std::string("empty"));
  EXPECT_TRUE(defaultPriority(ResourceType::Stylesheet) > defaultPriority(ResourceType::Image));
  EXPECT_TRUE(defaultPriority(ResourceType::MainDocument) > defaultPriority(ResourceType::Script));
}

TEST(ContentDecoder, Codings) {
  ByteSpan text = asBytes(kText);
  Bytes gz = codec::deflateGzip(text), zl = codec::deflateZlib(text), raw = codec::deflateRaw(text);
  Bytes br = brotliStored(kText), gzbr = brotliStored(std::string(gz.begin(), gz.end()));
  for (size_t step : {size_t(1), size_t(7), size_t(1000), size_t(1) << 20}) {
    EXPECT_EQ(decodeAll("gzip", gz, step), kText);
    EXPECT_EQ(decodeAll("x-gzip", gz, step), kText);
    EXPECT_EQ(decodeAll("deflate", zl, step), kText);
    EXPECT_EQ(decodeAll("deflate", raw, step), kText);  // Chrome accepts raw deflate under "deflate"
    EXPECT_EQ(decodeAll("br", br, step), kText);
    EXPECT_EQ(decodeAll("gzip, br", gzbr, step), kText);  // gzip applied first, so br is undone first
    EXPECT_EQ(decodeAll("GZIP", gz, step), kText);
    EXPECT_EQ(decodeAll("identity", text, step), kText);
  }
  EXPECT_FALSE(ContentDecoder("identity").active());
  EXPECT_FALSE(ContentDecoder("zstd").active());          // unknown coding: body is delivered as received
  EXPECT_FALSE(ContentDecoder("gzip, zstd").active());
  EXPECT_FALSE(ContentDecoder("").active());
  EXPECT_TRUE(ContentDecoder("gzip").active());
  {
    ContentDecoder many("gzip, gzip, gzip, gzip, gzip, gzip");  // beyond the cap: decoding error, not a 6-deep stack
    Bytes o;
    EXPECT_TRUE(many.active());
    EXPECT_FALSE(many.feed(ByteSpan(), o));
  }
  bool ok = true;
  decodeAll("gzip", asBytes(std::string("\x1f\x8b\x08\x00", 4) + std::string(40, '\xff')), 100, &ok);  // reserved block type
  EXPECT_FALSE(ok);
  decodeAll("br", asBytes(std::string("\xff\xff\xff\xff\xff\xff\xff\xff")), 100, &ok);
  EXPECT_FALSE(ok);
  decodeAll("gzip", ByteSpan(gz).subspan(0, gz.size() / 2), 64, &ok);  // truncated but not corrupt: decoded prefix, no error
  EXPECT_TRUE(ok);
  for (size_t n = 0; n < gz.size(); n += 13) {  // corruption sweep: never crashes
    Bytes bad = gz;
    bad[n] ^= 0x5a;
    decodeAll("gzip", bad, 50, &ok);
    Bytes bbad = br;
    bbad[n % bbad.size()] ^= 0x5a;
    decodeAll("br", bbad, 50, &ok);
  }
}

TEST(StreamInflate, MatchesTheReferenceDecoderAtEveryChunking) {
  std::mt19937 rng(7);
  std::string data;
  for (int i = 0; i < 300; ++i) {
    if (rng() % 3 == 0) for (int k = 0; k < 200; ++k) data += static_cast<char>(rng());  // incompressible
    else data += std::string(rng() % 400 + 1, static_cast<char>('a' + rng() % 5)) + kText.substr(rng() % 100, 60);
  }
  for (int level : {0, 1, 2, 6, 9}) {  // stored, fixed Huffman, dynamic Huffman
    Bytes gz = codec::deflateGzip(asBytes(data), level), zl = codec::deflateZlib(asBytes(data), level), raw = codec::deflateRaw(asBytes(data), level);
    for (size_t step : {size_t(1), size_t(5), size_t(333), size_t(8192), size_t(1) << 22}) {
      EXPECT_TRUE(decodeAll("gzip", gz, step) == data) << "gzip level " << level << " step " << step;
      EXPECT_TRUE(decodeAll("deflate", zl, step) == data) << "zlib level " << level << " step " << step;
      EXPECT_TRUE(decodeAll("deflate", raw, step) == data) << "raw level " << level << " step " << step;
    }
  }
  // Trailers are verified (RFC 1952 CRC-32 and ISIZE, RFC 1950 Adler-32); bytes after the stream are ignored.
  Bytes gz = codec::deflateGzip(asBytes(kText)), zl = codec::deflateZlib(asBytes(kText));
  bool ok = true;
  Bytes badCrc = gz;
  badCrc[badCrc.size() - 8] ^= 1;
  decodeAll("gzip", badCrc, 100, &ok);
  EXPECT_FALSE(ok);
  Bytes badSize = gz;
  badSize[badSize.size() - 1] ^= 1;
  decodeAll("gzip", badSize, 100, &ok);
  EXPECT_FALSE(ok);
  Bytes badAdler = zl;
  badAdler.back() ^= 1;
  decodeAll("deflate", badAdler, 100, &ok);
  EXPECT_FALSE(ok);
  Bytes trailing = gz;
  trailing.insert(trailing.end(), {1, 2, 3, 4, 5});
  EXPECT_EQ(decodeAll("gzip", trailing, 100, &ok), kText);
  EXPECT_TRUE(ok);
  // gzip header extras: FEXTRA / FNAME / FCOMMENT / FHCRC.
  Bytes hdr = {0x1f, 0x8b, 8, 4 | 8 | 16 | 2, 0, 0, 0, 0, 0, 3, 2, 0, 'x', 'y', 'n', 'a', 'm', 'e', 0, 'c', 0, 0, 0};
  Bytes body = codec::deflateRaw(asBytes(kText));
  hdr.insert(hdr.end(), body.begin(), body.end());
  Bytes tail = codec::deflateGzip(asBytes(kText));
  hdr.insert(hdr.end(), tail.end() - 8, tail.end());
  EXPECT_EQ(decodeAll("gzip", hdr, 7, &ok), kText);
  EXPECT_TRUE(ok);
  // Corruption sweeps: every single-byte flip and every truncation is handled without crashing or hanging.
  for (size_t n = 0; n < gz.size(); ++n) {
    Bytes bad = gz;
    bad[n] ^= 0xff;
    decodeAll("gzip", bad, 31, &ok);
    decodeAll("gzip", ByteSpan(gz).subspan(0, n), 31, &ok);
    Bytes badZ = zl;
    badZ[n % badZ.size()] ^= 0x81;
    decodeAll("deflate", badZ, 17, &ok);
  }
  std::string noise;
  for (int i = 0; i < 4000; ++i) noise += static_cast<char>(rng());
  decodeAll("gzip", asBytes("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03" + noise), 64, &ok);
  decodeAll("deflate", asBytes(noise), 64, &ok);
  // Streaming: output appears as input arrives rather than at the end of the stream.
  ContentDecoder d("gzip");
  Bytes out;
  size_t half = gz.size() / 2;
  ASSERT_TRUE(d.feed(ByteSpan(gz).subspan(0, half), out));
  EXPECT_TRUE(out.size() > 0 && out.size() < kText.size());
}

TEST(HttpCache, FreshnessAndAge) {
  HttpCache cache;
  double now = 1700000000000.0;
  cache.setClock([&] { return now; });
  url::URL u = U("http://c.test/a");
  HttpHeaders req;
  std::string date = formatHttpDate(now);
  auto store = [&](const char* path, HttpHeaders h, int status = 200) {
    h.append("date", date);
    return cache.store(U(std::string("http://c.test") + path), "GET", req, status, "OK", h, SharedBuffer::create(std::string_view("body")), 4, now, now);
  };
  EXPECT_TRUE(store("/a", H({{"cache-control", "max-age=60"}})));
  const StoredResponse* r = cache.find(u, req);
  ASSERT_TRUE(r != nullptr);
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*r), 60000.0);
  EXPECT_TRUE(cache.isFresh(*r));
  now += 59000;
  EXPECT_TRUE(cache.isFresh(*cache.find(u, req)));
  now += 2000;
  EXPECT_FALSE(cache.isFresh(*cache.find(u, req)));
  // Age header counts against freshness (RFC 9111 §4.2.3).
  now = 1700000000000.0;
  date = formatHttpDate(now);
  EXPECT_TRUE(store("/age", H({{"cache-control", "max-age=60"}, {"age", "50"}})));
  now += 5000;
  EXPECT_TRUE(cache.isFresh(*cache.find(U("http://c.test/age"), req)));
  now += 6000;
  EXPECT_FALSE(cache.isFresh(*cache.find(U("http://c.test/age"), req)));
  // Expires, an invalid Expires (already stale), heuristic 10% of Last-Modified age.
  now = 1700000000000.0;
  date = formatHttpDate(now);
  EXPECT_TRUE(store("/exp", H({{"expires", formatHttpDate(now + 30000).c_str()}})));
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/exp"), req)), 30000.0);
  EXPECT_TRUE(store("/badexp", H({{"expires", "0"}})));
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/badexp"), req)), 0.0);
  EXPECT_TRUE(store("/lm", H({{"last-modified", formatHttpDate(now - 100000000.0).c_str()}})));
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/lm"), req)), 10000000.0);
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/lm"), req)), 10000000.0);
  EXPECT_TRUE(store("/nothing", H({})));
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/nothing"), req)), 0.0);
  // max-age beats Expires; no-cache is never "fresh"; no-store is not stored; uncacheable statuses need explicit freshness.
  EXPECT_TRUE(store("/both", H({{"cache-control", "max-age=5"}, {"expires", formatHttpDate(now + 900000).c_str()}})));
  EXPECT_EQ(HttpCache::freshnessLifetimeMs(*cache.find(U("http://c.test/both"), req)), 5000.0);
  EXPECT_TRUE(store("/nc", H({{"cache-control", "max-age=100, no-cache"}})));
  EXPECT_FALSE(cache.isFresh(*cache.find(U("http://c.test/nc"), req)));
  EXPECT_TRUE(HttpCache::requiresRevalidation(*cache.find(U("http://c.test/nc"), req)));
  EXPECT_FALSE(store("/ns", H({{"cache-control", "no-store"}})));
  EXPECT_FALSE(store("/500", H({}), 500));
  EXPECT_TRUE(store("/500x", H({{"cache-control", "max-age=10"}}), 500));
  EXPECT_FALSE(store("/206", H({{"cache-control", "max-age=10"}}), 206));
  EXPECT_FALSE(store("/vary-star", H({{"cache-control", "max-age=10"}, {"vary", "*"}})));
  EXPECT_FALSE(cache.store(u, "POST", req, 200, "OK", H({{"cache-control", "max-age=10"}}), SharedBuffer::create(std::string_view("x")), 1, now, now));
  cache.invalidate(U("http://c.test/exp"));
  EXPECT_TRUE(cache.find(U("http://c.test/exp"), req) == nullptr);
}

TEST(HttpCache, VaryValidatorsAndRefresh) {
  HttpCache cache;
  double now = 1700000000000.0;
  cache.setClock([&] { return now; });
  url::URL u = U("http://c.test/v");
  HttpHeaders de = H({{"accept-language", "de"}}), fr = H({{"accept-language", "fr"}}), none;
  HttpHeaders resp = H({{"cache-control", "max-age=60"}, {"vary", "Accept-Language"}, {"etag", "\"abc\""}, {"last-modified", "Wed, 21 Oct 2015 07:28:00 GMT"}, {"x-keep", "1"}});
  EXPECT_TRUE(cache.store(u, "GET", de, 200, "OK", resp, SharedBuffer::create(std::string_view("german")), 6, now, now));
  EXPECT_TRUE(cache.find(u, fr) == nullptr);
  EXPECT_TRUE(cache.find(u, none) == nullptr);
  EXPECT_TRUE(cache.store(u, "GET", fr, 200, "OK", resp, SharedBuffer::create(std::string_view("french")), 6, now, now));
  EXPECT_EQ(cache.size(), 2u);
  ASSERT_TRUE(cache.find(u, de) != nullptr);
  EXPECT_EQ(std::string(asStringView(cache.find(u, de)->body->span())), std::string("german"));
  EXPECT_EQ(std::string(asStringView(cache.find(u, fr)->body->span())), std::string("french"));
  EXPECT_TRUE(cache.store(u, "GET", de, 200, "OK", resp, SharedBuffer::create(std::string_view("german2")), 7, now, now));  // replaces the de variant
  EXPECT_EQ(cache.size(), 2u);
  auto v = HttpCache::validators(*cache.find(u, de));
  ASSERT_EQ(v.size(), 2u);
  EXPECT_EQ(v[0].first, std::string("if-none-match"));
  EXPECT_EQ(v[0].second, std::string("\"abc\""));
  EXPECT_EQ(v[1].first, std::string("if-modified-since"));
  // 304 merge (RFC 9111 §3.2): new fields replace, Content-Length / Content-Encoding stay.
  now += 100000;
  HttpHeaders r304 = H({{"cache-control", "max-age=600"}, {"etag", "\"abc\""}, {"content-length", "0"}, {"x-new", "n"}});
  const StoredResponse* merged = cache.refresh(u, de, r304, now, now);
  ASSERT_TRUE(merged != nullptr);
  EXPECT_EQ(*merged->headers.get("cache-control"), std::string("max-age=600"));
  EXPECT_EQ(*merged->headers.get("x-keep"), std::string("1"));
  EXPECT_EQ(*merged->headers.get("x-new"), std::string("n"));
  EXPECT_FALSE(merged->headers.has("content-length"));
  EXPECT_TRUE(cache.isFresh(*merged));
  // Eviction by capacity keeps the most recently used entries.
  HttpCache small;
  small.setClock([&] { return now; });
  small.setCapacityBytes(100);
  for (int i = 0; i < 10; ++i) {
    now += 1;
    small.store(U("http://c.test/e" + std::to_string(i)), "GET", none, 200, "OK", H({{"cache-control", "max-age=60"}}), SharedBuffer::create(std::string(20, 'x')), 20, now, now);
  }
  EXPECT_TRUE(small.bytes() <= 100);
  EXPECT_TRUE(small.find(U("http://c.test/e9"), none) != nullptr);
  EXPECT_TRUE(small.find(U("http://c.test/e0"), none) == nullptr);
  EXPECT_FALSE(small.store(U("http://c.test/huge"), "GET", none, 200, "OK", H({{"cache-control", "max-age=60"}}), SharedBuffer::create(std::string(60, 'x')), 60, now, now));  // > capacity/4
}

TEST(Cors, SafelistsAndPreflightNeed) {
  EXPECT_TRUE(isCorsSafelistedMethod("GET") && isCorsSafelistedMethod("POST") && isCorsSafelistedMethod("HEAD"));
  EXPECT_FALSE(isCorsSafelistedMethod("PUT") || isCorsSafelistedMethod("get"));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("accept", "text/html,*/*;q=0.8"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("accept", "a{b"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("accept", std::string(129, 'a')));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("accept-language", "en-US,en;q=0.9"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("accept-language", "en_US"));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("content-type", "text/plain; charset=utf-8"));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("content-type", "multipart/form-data; boundary=x"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("content-type", "application/json"));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("range", "bytes=100-200"));
  EXPECT_TRUE(isCorsSafelistedRequestHeader("range", "bytes=100-"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("range", "bytes=-100"));
  EXPECT_FALSE(isCorsSafelistedRequestHeader("x-custom", "1"));
  EXPECT_EQ(corsUnsafeRequestHeaderNames(H({{"x-b", "1"}, {"accept", "*/*"}, {"x-a", "1"}, {"x-b", "2"}})).size(), 2u);
  EXPECT_EQ(corsUnsafeRequestHeaderNames(H({{"x-b", "1"}, {"x-a", "1"}}))[0], std::string("x-a"));
  EXPECT_FALSE(needsCorsPreflight("GET", H({{"accept", "*/*"}, {"content-type", "text/plain"}})));
  EXPECT_TRUE(needsCorsPreflight("GET", H({{"authorization", "x"}})));
  EXPECT_TRUE(needsCorsPreflight("PUT", H({})));
  EXPECT_TRUE(needsCorsPreflight("POST", H({{"content-type", "application/json"}})));
  EXPECT_TRUE(needsCorsPreflight("DELETE", H({})));
}

TEST(Cors, CheckAndPreflightEvaluation) {
  const std::string origin = "https://page.test";
  EXPECT_TRUE(corsCheck(H({{"access-control-allow-origin", "https://page.test"}}), origin, false));
  EXPECT_TRUE(corsCheck(H({{"access-control-allow-origin", "*"}}), origin, false));
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "*"}}), origin, true));  // wildcard never with credentials
  EXPECT_FALSE(corsCheck(H({}), origin, false));
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "https://other.test"}}), origin, false));
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "https://page.test/"}}), origin, false));  // exact serialization
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "https://page.test"}, {"access-control-allow-origin", "https://page.test"}}), origin, false));
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "https://page.test"}}), origin, true));
  EXPECT_TRUE(corsCheck(H({{"access-control-allow-origin", "https://page.test"}, {"access-control-allow-credentials", "true"}}), origin, true));
  EXPECT_FALSE(corsCheck(H({{"access-control-allow-origin", "https://page.test"}, {"access-control-allow-credentials", "TRUE"}}), origin, true));
  EXPECT_TRUE(corsCheck(H({{"access-control-allow-origin", "null"}}), "null", false));
  HttpHeaders ok = H({{"access-control-allow-origin", "https://page.test"}, {"access-control-allow-methods", "GET, PUT"}, {"access-control-allow-headers", "X-A, x-b"}, {"access-control-max-age", "99999"}});
  PreflightOutcome o = evaluatePreflight(204, ok, origin, false, "PUT", {"x-a", "x-b"});
  EXPECT_TRUE(o.ok);
  EXPECT_EQ(o.maxAgeSeconds, 7200.0);  // Chrome's cap
  EXPECT_FALSE(evaluatePreflight(204, ok, origin, false, "DELETE", {}).ok);
  EXPECT_FALSE(evaluatePreflight(204, ok, origin, false, "PUT", {"x-c"}).ok);
  EXPECT_FALSE(evaluatePreflight(500, ok, origin, false, "PUT", {}).ok);
  EXPECT_FALSE(evaluatePreflight(301, ok, origin, false, "PUT", {}).ok);
  EXPECT_TRUE(evaluatePreflight(200, ok, origin, false, "POST", {}).ok);  // safelisted method needs no listing
  HttpHeaders wild = H({{"access-control-allow-origin", "*"}, {"access-control-allow-methods", "*"}, {"access-control-allow-headers", "*"}});
  EXPECT_TRUE(evaluatePreflight(204, wild, origin, false, "PATCH", {"x-anything"}).ok);
  EXPECT_FALSE(evaluatePreflight(204, wild, origin, false, "PATCH", {"authorization"}).ok);  // * never covers Authorization
  HttpHeaders wildCred = H({{"access-control-allow-origin", origin.c_str()}, {"access-control-allow-credentials", "true"}, {"access-control-allow-methods", "*"}});
  EXPECT_FALSE(evaluatePreflight(204, wildCred, origin, true, "PATCH", {}).ok);  // * is literal with credentials
  EXPECT_EQ(evaluatePreflight(204, H({{"access-control-allow-origin", "https://page.test"}}), origin, false, "GET", {}).maxAgeSeconds, 5.0);
  // Preflight cache.
  PreflightCache pc;
  url::URL u = U("https://api.test/x");
  EXPECT_FALSE(pc.allows(origin, u, false, "PUT", {"x-a"}, 1000));
  pc.store(origin, u, false, o, 1000);
  EXPECT_TRUE(pc.allows(origin, u, false, "PUT", {"x-a"}, 1000));
  EXPECT_TRUE(pc.allows(origin, u, false, "PUT", {}, 1000));
  EXPECT_FALSE(pc.allows(origin, u, false, "DELETE", {}, 1000));
  EXPECT_FALSE(pc.allows(origin, u, false, "PUT", {"x-z"}, 1000));
  EXPECT_FALSE(pc.allows(origin, u, true, "PUT", {}, 1000));              // credentials flag is part of the key
  EXPECT_FALSE(pc.allows("https://x.test", u, false, "PUT", {}, 1000));  // so is the origin
  EXPECT_FALSE(pc.allows(origin, U("https://api.test/y"), false, "PUT", {}, 1000));
  EXPECT_FALSE(pc.allows(origin, u, false, "PUT", {}, 1000 + 7200 * 1000.0 + 1));  // expired
  EXPECT_EQ(pc.size(), 0u);
}

TEST(Cors, ExposedHeaders) {
  HttpHeaders r = H({{"content-type", "text/plain"}, {"x-secret", "1"}, {"x-open", "2"}, {"access-control-expose-headers", "X-Open"}, {"set-cookie", "a=b"}, {"content-length", "3"}});
  HttpHeaders f = corsFilteredHeaders(r, false);
  EXPECT_TRUE(f.has("content-type") && f.has("content-length") && f.has("x-open"));
  EXPECT_FALSE(f.has("x-secret") || f.has("set-cookie"));
  r.append("access-control-expose-headers", "*");
  HttpHeaders w = corsFilteredHeaders(r, false);
  EXPECT_TRUE(w.has("x-secret"));
  EXPECT_FALSE(w.has("set-cookie"));
  EXPECT_FALSE(corsFilteredHeaders(r, true).has("x-secret"));  // * is literal with credentials
}

TEST(HttpLoad, UnsupportedSchemesAndInvalidUrlsFailWithoutTheNetwork) {
  EventLoop loop;
  HttpContext ctx;
  const std::pair<const char*, LoadError> cases[] = {{"ftp://example.test/x", LoadError::NetworkError}, {"ws://example.test/", LoadError::NetworkError}, {"http://", LoadError::InvalidURL}};
  for (auto& [text, expected] : cases) {
    ResourceRequest r;
    r.url = U(text);
    LoadError got = LoadError::None;
    bool finished = false;
    HttpLoadEvents ev;
    ev.onFail = [&](LoadError e) { got = e; };
    ev.onFinish = [&](const ResourceResponse&) { finished = true; };
    auto load = HttpLoad::start(r, ctx, [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev);
    EXPECT_EQ(got, LoadError::None);  // failures are delivered asynchronously, never from start()
    loop.waitForWork(1);
    loop.runReadyTasks();
    EXPECT_EQ(static_cast<int>(got), static_cast<int>(expected)) << text;
    EXPECT_FALSE(finished);
  }
}

#ifdef CPP_HTML_ENABLE_CURL

namespace {

// tools/http_test_server.py as a child process (stdin pipe keeps it alive; it exits when the pipe closes).
struct ServerProcess {
  pid_t pid = -1;
  int stdinFd = -1;
  int port = 0;
  explicit ServerProcess(const std::string& routesDir = "") {
    signal(SIGPIPE, SIG_IGN);
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return;
    std::string script = std::string(CPP_HTML_SOURCE_DIR) + "/tools/http_test_server.py";
    const char* py = std::getenv("CPP_HTML_PYTHON");
    std::vector<std::string> args = {py ? py : "python3", "-I", script, "--port", "0"};
    if (!routesDir.empty()) {
      args.push_back("--routes");
      args.push_back(routesDir);
    }
    pid = fork();
    if (pid == 0) {
      dup2(in[0], 0);
      dup2(out[1], 1);
      for (int fd : {in[0], in[1], out[0], out[1]}) close(fd);
      std::vector<char*> argv;
      for (auto& a : args) argv.push_back(a.data());
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    close(in[0]);
    close(out[1]);
    stdinFd = in[1];
    std::string line;
    for (int waited = 0; waited < 15000 && line.find('\n') == std::string::npos;) {
      pollfd p{out[0], POLLIN, 0};
      if (poll(&p, 1, 100) > 0) {
        char buf[64];
        ssize_t n = read(out[0], buf, sizeof buf);
        if (n <= 0) break;
        line.append(buf, static_cast<size_t>(n));
      } else {
        waited += 100;
      }
    }
    close(out[0]);
    if (line.rfind("PORT ", 0) == 0) port = std::atoi(line.c_str() + 5);
  }
  ~ServerProcess() {
    if (stdinFd >= 0) close(stdinFd);
    if (pid > 0) {
      for (int i = 0; i < 50; ++i) {
        int status;
        if (waitpid(pid, &status, WNOHANG) == pid) return;
        usleep(20000);
      }
      kill(pid, SIGKILL);
      waitpid(pid, nullptr, 0);
    }
  }
  std::string base() const { return "http://127.0.0.1:" + std::to_string(port); }
};

ServerProcess& server() {
  static ServerProcess s;
  return s;
}

struct Stores {
  CookieJar cookies;
  HttpCache cache;
  PreflightCache preflight;
  FetchPolicy policy;
  HttpContext ctx() { return HttpContext{&cookies, &cache, &preflight, &policy}; }
};

struct Out {
  bool finished = false, failed = false, timedOut = false;
  LoadError error = LoadError::None;
  ResourceResponse response;
  std::string body;
  int dataCalls = 0, responseCalls = 0, redirectCalls = 0;
  bool dataBeforeResponse = false;
};

Out run(Stores& stores, ResourceRequest req, double timeoutSeconds = 20, Out* shared = nullptr) {
  EventLoop loop;
  Out out;
  HttpLoadEvents ev;
  ev.onResponse = [&](const ResourceResponse& r) { out.response = r, ++out.responseCalls; };
  ev.onData = [&](ByteSpan b) {
    if (!out.responseCalls) out.dataBeforeResponse = true;
    ++out.dataCalls;
    out.body.append(reinterpret_cast<const char*>(b.data()), b.size());
  };
  ev.onRedirect = [&](const url::URL& next, const ResourceResponse&) {
    ++out.redirectCalls;
    return true;
  };
  ev.onFinish = [&](const ResourceResponse& r) { out.finished = true, out.response = r; };
  ev.onFail = [&](LoadError e) { out.failed = true, out.error = e; };
  auto load = HttpLoad::start(std::move(req), stores.ctx(), [&loop](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev);
  double deadline = monotonicNow() + timeoutSeconds;
  while (!out.finished && !out.failed && monotonicNow() < deadline) {
    loop.waitForWork(0.05);
    loop.runReadyTasks();
  }
  out.timedOut = !out.finished && !out.failed;
  load->cancel();
  return out;
}

ResourceRequest req(const std::string& path, ResourceType type = ResourceType::Fetch) {
  ResourceRequest r;
  r.url = U(path.rfind("http", 0) == 0 ? path : server().base() + path);
  r.type = type;
  return r;
}
ResourceRequest corsReq(const std::string& path, const std::string& origin = "http://page.test") {
  ResourceRequest r = req(path);
  r.mode = RequestMode::Cors;
  r.origin = origin;
  return r;
}
std::string counter(Stores& s, const std::string& name) {
  Out o = run(s, req("/counter?name=" + name));
  return o.body.substr(0, o.body.find('\n'));
}
void resetCounters(Stores& s) { run(s, req("/counter?reset=1")); }
std::string echoHeader(const Out& o, const std::string& name) {
  size_t at = o.body.find("\"" + name + "\": \"");
  if (at == std::string::npos) return "<absent>";
  size_t start = at + name.size() + 5, end = o.body.find('"', start);
  return o.body.substr(start, end - start);
}

}  // namespace

TEST(HttpNet, ServerAvailable) {
  ASSERT_TRUE(server().port > 0) << "python3 tools/http_test_server.py did not start";
}

TEST(HttpNet, BasicGetHeadAndStatus) {
  Stores s;
  Out o = run(s, req("/hello"));
  ASSERT_TRUE(o.finished) << static_cast<int>(o.error);
  EXPECT_EQ(o.response.status, 200);
  EXPECT_EQ(o.response.statusText, std::string("OK"));
  EXPECT_EQ(o.body, std::string("hello"));
  EXPECT_EQ(o.response.mimeType, std::string("text/plain"));
  EXPECT_EQ(o.response.charset, std::string("utf-8"));
  EXPECT_EQ(*o.response.headers.get("content-length"), std::string("5"));
  EXPECT_EQ(o.response.encodedBodySize, 5);
  EXPECT_FALSE(o.response.fromCache || o.response.wasRedirected);
  EXPECT_TRUE(o.response.corsAllowed);
  EXPECT_EQ(o.response.url.serialize(), server().base() + "/hello");
  EXPECT_EQ(o.responseCalls, 1);
  EXPECT_FALSE(o.dataBeforeResponse);
  EXPECT_TRUE(o.response.endTime >= o.response.responseStartTime && o.response.responseStartTime >= o.response.startTime);
  ResourceRequest head = req("/hello");
  head.method = "head";
  Out h = run(s, head);
  ASSERT_TRUE(h.finished);
  EXPECT_EQ(h.response.status, 200);
  EXPECT_EQ(h.body, std::string(""));
  EXPECT_EQ(*h.response.headers.get("content-length"), std::string("5"));
  Out nf = run(s, req("/status?code=404"));
  ASSERT_TRUE(nf.finished);  // HTTP errors are responses, not load failures
  EXPECT_EQ(nf.response.status, 404);
  EXPECT_EQ(nf.body, std::string("status 404"));
  Out e204 = run(s, req("/empty-204"));
  ASSERT_TRUE(e204.finished);
  EXPECT_EQ(e204.response.status, 204);
  EXPECT_EQ(e204.dataCalls, 0);
  Out chunked = run(s, req("/chunked"));
  ASSERT_TRUE(chunked.finished);
  EXPECT_EQ(chunked.body, std::string("abcdefghi"));
}

TEST(HttpNet, MimeSniffingOnlyWithoutContentType) {
  Stores s;
  Out o = run(s, req("/no-type"));
  ASSERT_TRUE(o.finished);
  EXPECT_EQ(o.response.mimeType, std::string("image/png"));  // sniffed from the first bytes, response delivered after them
  EXPECT_EQ(o.responseCalls, 1);
  EXPECT_EQ(o.body.size(), 24u);
  Out n = run(s, req("/nosniff"));
  EXPECT_EQ(n.response.mimeType, std::string("text/plain"));
}

TEST(HttpNet, DefaultRequestHeaders) {
  Stores s;
  ResourceRequest r = req("/echo", ResourceType::Image);
  r.origin = "http://page.test";
  r.referrer = U("http://page.test/dir/page.html?q=1#frag");
  Out o = run(s, r);
  ASSERT_TRUE(o.finished);
  EXPECT_TRUE(contains(echoHeader(o, "user-agent"), "Chrome/"));
  EXPECT_TRUE(contains(echoHeader(o, "accept"), "image/webp,image/apng"));
  EXPECT_FALSE(contains(echoHeader(o, "accept"), "image/avif"));  // not decodable, so not advertised (http_util.cpp)
  EXPECT_EQ(echoHeader(o, "accept-encoding"), std::string("gzip, deflate, br"));
  EXPECT_EQ(echoHeader(o, "accept-language"), std::string("en-US,en;q=0.9"));
  EXPECT_EQ(echoHeader(o, "referer"), std::string("http://page.test/"));  // cross-origin: origin only
  EXPECT_EQ(echoHeader(o, "sec-fetch-dest"), std::string("image"));
  EXPECT_EQ(echoHeader(o, "sec-fetch-mode"), std::string("no-cors"));
  EXPECT_EQ(echoHeader(o, "sec-fetch-site"), std::string("cross-site"));
  EXPECT_EQ(echoHeader(o, "origin"), std::string("<absent>"));  // GET + no-cors: no Origin
  // Navigation: document Accept, Upgrade-Insecure-Requests, Sec-Fetch-Site none; same-origin referrer is the full URL.
  ResourceRequest nav = req("/echo", ResourceType::MainDocument);
  nav.mode = RequestMode::Navigate;
  nav.isTopLevelNavigation = true;
  Out n = run(s, nav);
  EXPECT_TRUE(contains(echoHeader(n, "accept"), "text/html,application/xhtml+xml"));
  EXPECT_EQ(echoHeader(n, "upgrade-insecure-requests"), std::string("1"));
  EXPECT_EQ(echoHeader(n, "sec-fetch-site"), std::string("none"));
  EXPECT_EQ(echoHeader(n, "sec-fetch-dest"), std::string("document"));
  EXPECT_EQ(echoHeader(n, "referer"), std::string("<absent>"));
  ResourceRequest same = req("/echo");
  same.origin = server().base();
  same.referrer = U(server().base() + "/dir/p.html?x=1#f");
  Out sm = run(s, same);
  EXPECT_EQ(echoHeader(sm, "referer"), server().base() + "/dir/p.html?x=1");
  EXPECT_EQ(echoHeader(sm, "sec-fetch-site"), std::string("same-origin"));
  same.referrerPolicy = ReferrerPolicy::NoReferrer;
  EXPECT_EQ(echoHeader(run(s, same), "referer"), std::string("<absent>"));
  ResourceRequest custom = req("/echo");
  custom.headers.set("User-Agent", "custom/1");
  custom.headers.set("X-Foo", "bar");
  Out c = run(s, custom);
  EXPECT_EQ(echoHeader(c, "user-agent"), std::string("custom/1"));
  EXPECT_EQ(echoHeader(c, "x-foo"), std::string("bar"));
}

TEST(HttpNet, PostBodyAndOriginHeader) {
  Stores s;
  ResourceRequest r = req("/echo");
  r.method = "post";
  r.body = SharedBuffer::create(std::string_view("a=b&c=d"));
  r.bodyContentType = "application/x-www-form-urlencoded";
  r.origin = "http://page.test";
  Out o = run(s, r);
  ASSERT_TRUE(o.finished);
  EXPECT_TRUE(contains(o.body, "\"method\": \"POST\""));
  EXPECT_TRUE(contains(o.body, "\"body\": \"a=b&c=d\""));
  EXPECT_EQ(echoHeader(o, "content-type"), std::string("application/x-www-form-urlencoded"));
  EXPECT_EQ(echoHeader(o, "content-length"), std::string("7"));
  EXPECT_EQ(echoHeader(o, "origin"), std::string("http://page.test"));  // POST adds Origin even without CORS
  r.referrerPolicy = ReferrerPolicy::NoReferrer;
  EXPECT_EQ(echoHeader(run(s, r), "origin"), std::string("null"));
  ResourceRequest empty = req("/echo");
  empty.method = "POST";
  Out e = run(s, empty);
  EXPECT_EQ(echoHeader(e, "content-length"), std::string("0"));
  ResourceRequest put = req("/echo");
  put.method = "PUT";
  put.body = SharedBuffer::create(std::string_view("xyz"));
  EXPECT_TRUE(contains(run(s, put).body, "\"body\": \"xyz\""));
  ResourceRequest bad = req("/echo");
  bad.method = "CONNECT";
  EXPECT_EQ(static_cast<int>(run(s, bad).error), static_cast<int>(LoadError::NetworkError));
  ResourceRequest tok = req("/echo");
  tok.method = "BAD METHOD";
  EXPECT_TRUE(run(s, tok).failed);
}

TEST(HttpNet, Redirects) {
  Stores s;
  Out chain = run(s, req("/redirect-chain?n=5"));
  ASSERT_TRUE(chain.finished);
  EXPECT_EQ(chain.body, std::string("hello"));
  EXPECT_TRUE(chain.response.wasRedirected);
  EXPECT_EQ(chain.response.redirectChain.size(), 5u);
  EXPECT_EQ(chain.redirectCalls, 5);
  EXPECT_EQ(chain.response.url.pathname(), std::string("/hello"));
  // 20 hops are fine, the 21st is not (Fetch §4.4 step 7).
  EXPECT_TRUE(run(s, req("/redirect-chain?n=20")).finished);
  Out loop = run(s, req("/redirect-loop"));
  EXPECT_EQ(static_cast<int>(loop.error), static_cast<int>(LoadError::TooManyRedirects));
  EXPECT_EQ(loop.redirectCalls, 20);
  EXPECT_FALSE(run(s, req("/redirect-chain?n=22")).finished);
  // Method / body rewriting.
  auto via = [&](const char* method, int code, const char* body) {
    ResourceRequest r = req("/redirect?code=" + std::to_string(code) + "&to=/echo");
    r.method = method;
    if (body) {
      r.body = SharedBuffer::create(std::string_view(body));
      r.bodyContentType = "text/plain";
    }
    return run(s, r);
  };
  Out p302 = via("POST", 302, "payload");
  EXPECT_TRUE(contains(p302.body, "\"method\": \"GET\"") && contains(p302.body, "\"body\": \"\""));
  EXPECT_EQ(echoHeader(p302, "content-type"), std::string("<absent>"));
  EXPECT_TRUE(contains(via("POST", 301, "payload").body, "\"method\": \"GET\""));
  EXPECT_TRUE(contains(via("PUT", 302, "payload").body, "\"method\": \"PUT\""));  // only POST changes on 301/302
  EXPECT_TRUE(contains(via("PUT", 303, "payload").body, "\"method\": \"GET\""));
  EXPECT_TRUE(contains(via("DELETE", 303, nullptr).body, "\"method\": \"GET\""));
  Out p307 = via("POST", 307, "payload");
  EXPECT_TRUE(contains(p307.body, "\"method\": \"POST\"") && contains(p307.body, "\"body\": \"payload\""));
  EXPECT_TRUE(contains(via("POST", 308, "payload").body, "\"body\": \"payload\""));
  EXPECT_TRUE(contains(via("HEAD", 302, nullptr).response.url.serialize(), "/echo"));
  // Modes.
  ResourceRequest manual = req("/redirect?to=/hello");
  manual.redirect = RedirectMode::Manual;
  Out m = run(s, manual);
  ASSERT_TRUE(m.finished);
  EXPECT_EQ(m.response.status, 302);
  EXPECT_FALSE(m.response.wasRedirected);
  EXPECT_EQ(*m.response.headers.get("location"), std::string("/hello"));
  EXPECT_EQ(m.redirectCalls, 0);
  ResourceRequest error = req("/redirect?to=/hello");
  error.redirect = RedirectMode::Error;
  EXPECT_EQ(static_cast<int>(run(s, error).error), static_cast<int>(LoadError::NetworkError));
  // Bad Location values.
  EXPECT_EQ(static_cast<int>(run(s, req("/redirect?to=ftp://x.test/f")).error), static_cast<int>(LoadError::NetworkError));
  EXPECT_EQ(static_cast<int>(run(s, req("/redirect?to=javascript:1")).error), static_cast<int>(LoadError::NetworkError));
  EXPECT_EQ(static_cast<int>(run(s, req("/redirect?to=http://[bad")).error), static_cast<int>(LoadError::NetworkError));
  // Redirect without Location is just a response.
  Out nl = run(s, req("/status?code=302"));
  ASSERT_TRUE(nl.finished);
  EXPECT_EQ(nl.response.status, 302);
  // Fragment is inherited (step 8); relative Location resolves against the current URL.
  Out frag = run(s, req("/redirect?to=/echo&code=302#keep"));
  ASSERT_TRUE(frag.finished);
  EXPECT_EQ(frag.response.url.fragment().value_or("<none>"), std::string("keep"));
  EXPECT_EQ(frag.response.url.pathname(), std::string("/echo"));
  Out frag2 = run(s, req("/redirect?to=/echo%23new#old"));
  EXPECT_EQ(frag2.response.url.fragment().value_or("<none>"), std::string("new"));
}

TEST(HttpNet, RedirectVetoAndHeaders) {
  Stores s;
  EventLoop loop;
  // The onRedirect veto (run() always accepts), through a dedicated load.
  bool failed = false;
  LoadError err = LoadError::None;
  HttpLoadEvents ev;
  ev.onRedirect = [](const url::URL&, const ResourceResponse& r) { return r.status != 302; };
  ev.onFail = [&](LoadError e) { failed = true, err = e; };
  auto load = HttpLoad::start(req("/redirect?to=/hello"), s.ctx(), [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev);
  for (int i = 0; i < 400 && !failed; ++i) { loop.waitForWork(0.02); loop.runReadyTasks(); }
  EXPECT_TRUE(failed);
  EXPECT_EQ(static_cast<int>(err), static_cast<int>(LoadError::Cancelled));
  // Authorization survives same-origin redirects, not cross-origin ones (Fetch §4.4 step 14.2).
  ResourceRequest same = req("/redirect?to=/echo");
  same.headers.set("Authorization", "Bearer t");
  EXPECT_EQ(echoHeader(run(s, same), "authorization"), std::string("Bearer t"));
  ResourceRequest cross = req("/redirect?to=http://localhost:" + std::to_string(server().port) + "/echo");
  cross.headers.set("Authorization", "Bearer t");
  Out c = run(s, cross);
  ASSERT_TRUE(c.finished) << static_cast<int>(c.error);
  EXPECT_EQ(echoHeader(c, "authorization"), std::string("<absent>"));
  // A Referrer-Policy on the redirect response applies to the next hop.
  ResourceRequest pol = req("/refresh-policy");
  pol.origin = server().base();
  pol.referrer = U(server().base() + "/page.html");
  EXPECT_EQ(echoHeader(run(s, pol), "referer"), std::string("<absent>"));
  // URL credentials become Basic authorization (not sent in the URL).
  Out cred = run(s, req("http://user:p%40ss@127.0.0.1:" + std::to_string(server().port) + "/echo"));
  EXPECT_EQ(echoHeader(cred, "authorization"), std::string("Basic dXNlcjpwQHNz"));
}

TEST(HttpNet, ContentDecoding) {
  Stores s;
  for (const char* path : {"/gzip", "/deflate", "/raw-deflate", "/br", "/gzip-br", "/gzip?chunked=1", "/br?chunked=1", "/gzip-br?chunked=1"}) {
    Out o = run(s, req(path));
    ASSERT_TRUE(o.finished) << path << " " << static_cast<int>(o.error);
    EXPECT_EQ(o.body, kText) << path;
    EXPECT_TRUE(o.response.encodedBodySize > 0 && o.response.encodedBodySize != static_cast<int64_t>(kText.size())) << path;
    EXPECT_EQ(o.response.mimeType, std::string("text/plain"));
  }
  Out bad = run(s, req("/bad-gzip"));
  EXPECT_TRUE(bad.failed);
  EXPECT_EQ(static_cast<int>(bad.error), static_cast<int>(LoadError::DecodingError));
  Out unknown = run(s, req("/unknown-coding"));  // unknown coding: delivered undecoded
  ASSERT_TRUE(unknown.finished);
  EXPECT_EQ(unknown.body, kText);
  Out stream = run(s, req("/gzip?chunked=1"));
  EXPECT_TRUE(stream.dataCalls > 1);  // decoded incrementally as chunks arrive
}

TEST(HttpNet, StreamingAndTruncation) {
  Stores s;
  Out o = run(s, req("/slow-body?ms=60"));
  ASSERT_TRUE(o.finished);
  EXPECT_EQ(o.body, std::string("one two three"));
  EXPECT_EQ(o.dataCalls, 3);
  EXPECT_FALSE(o.dataBeforeResponse);
  Out t = run(s, req("/truncated"));  // Content-Length promised more than was sent
  EXPECT_TRUE(t.failed);
  EXPECT_EQ(static_cast<int>(t.error), static_cast<int>(LoadError::NetworkError));
}

TEST(HttpNet, TimeoutsRefusalsAndCancel) {
  Stores s;
  ResourceRequest slow = req("/slow?ms=1500");
  slow.timeoutSeconds = 0.3;
  double t0 = monotonicNow();
  Out o = run(s, slow);
  EXPECT_EQ(static_cast<int>(o.error), static_cast<int>(LoadError::Timeout));
  EXPECT_TRUE(monotonicNow() - t0 < 1.4);
  ResourceRequest ok = req("/slow?ms=50");
  ok.timeoutSeconds = 5;
  EXPECT_TRUE(run(s, ok).finished);
  ResourceRequest refused = req("http://127.0.0.1:1/x");
  EXPECT_EQ(static_cast<int>(run(s, refused).error), static_cast<int>(LoadError::NetworkError));
  EXPECT_EQ(static_cast<int>(run(s, req("http://nonexistent.invalid/x")).error), static_cast<int>(LoadError::NetworkError));
  ResourceRequest invalid;
  EXPECT_EQ(static_cast<int>(run(s, invalid).error), static_cast<int>(LoadError::InvalidURL));
  // Cancel: no event arrives afterwards and the loop stays usable.
  EventLoop loop;
  int events = 0;
  HttpLoadEvents ev;
  ev.onResponse = [&](const ResourceResponse&) { ++events; };
  ev.onFinish = [&](const ResourceResponse&) { ++events; };
  ev.onFail = [&](LoadError) { ++events; };
  auto load = HttpLoad::start(req("/slow?ms=400"), s.ctx(), [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev);
  loop.waitForWork(0.05);
  loop.runReadyTasks();
  load->cancel();
  for (int i = 0; i < 30; ++i) { loop.waitForWork(0.02); loop.runReadyTasks(); }
  EXPECT_EQ(events, 0);
  load.reset();
  EXPECT_TRUE(run(s, req("/hello")).finished);
}

TEST(HttpNet, Cookies) {
  Stores s;
  ASSERT_TRUE(run(s, req("/set-cookie?h=a%3D1&h=b%3D2%3B%20HttpOnly%3B%20Path%3D/")).finished);
  EXPECT_EQ(s.cookies.size(), 2u);
  EXPECT_EQ(run(s, req("/cookies")).body, std::string("a=1; b=2"));
  EXPECT_EQ(s.cookies.documentCookie(U(server().base() + "/")), std::string("a=1"));  // HttpOnly hidden from script
  ResourceRequest omit = req("/cookies");
  omit.credentials = CredentialsMode::Omit;
  EXPECT_EQ(run(s, omit).body, std::string(""));
  Stores fresh;
  ResourceRequest omitSet = req("/set-cookie?h=z%3D1");
  omitSet.credentials = CredentialsMode::Omit;
  ASSERT_TRUE(run(fresh, omitSet).finished);
  EXPECT_EQ(fresh.cookies.size(), 0u);  // credentials omit: Set-Cookie ignored
  // A cookie set by a redirect response is sent on the next hop.
  Out r = run(fresh, req("/redirect?to=/cookies&cookie=sid%3Dxyz"));
  ASSERT_TRUE(r.finished);
  EXPECT_EQ(r.body, std::string("sid=xyz"));
  // The jar the fetch used is the one in the context; scripts can add cookies that later requests send.
  fresh.cookies.setDocumentCookie(U(server().base() + "/"), "js=1");
  EXPECT_EQ(run(fresh, req("/cookies")).body, std::string("sid=xyz; js=1"));
  // Manually supplied cookie header is respected.
  ResourceRequest manual = req("/cookies");
  manual.headers.set("cookie", "x=y");
  EXPECT_EQ(run(fresh, manual).body, std::string("x=y"));
}

TEST(HttpNet, CookiesSameSite) {
  Stores s;
  ASSERT_TRUE(run(s, req("/set-cookie?h=lax%3D1%3B%20SameSite%3DLax&h=strict%3D1%3B%20SameSite%3DStrict&h=none%3D1%3B%20SameSite%3DNone%3B%20Secure&h=def%3D1")).finished);
  EXPECT_EQ(s.cookies.size(), 4u);
  auto cross = [&](ResourceType type, const char* method) {
    ResourceRequest r = req("/cookies", type);
    r.method = method;
    r.origin = "http://other.test";  // a different site
    r.credentials = CredentialsMode::Include;
    if (type == ResourceType::MainDocument) r.isTopLevelNavigation = true, r.mode = RequestMode::Navigate;
    return run(s, r).body;
  };
  EXPECT_EQ(cross(ResourceType::Image, "GET"), std::string("none=1"));
  EXPECT_EQ(cross(ResourceType::MainDocument, "GET"), std::string("lax=1; none=1; def=1"));  // top-level GET: Lax and default-Lax
  ResourceRequest same = req("/cookies");
  same.origin = server().base();
  EXPECT_EQ(run(s, same).body, std::string("lax=1; strict=1; none=1; def=1"));
  // Set-Cookie from a cross-site subresource response: only SameSite=None survives.
  ResourceRequest xs = req("/set-cookie?h=x1%3D1&h=x2%3D1%3B%20SameSite%3DNone%3B%20Secure", ResourceType::Image);
  xs.origin = "http://other.test";
  xs.credentials = CredentialsMode::Include;
  Stores t;
  ASSERT_TRUE(run(t, xs).finished);
  ASSERT_EQ(t.cookies.size(), 1u);
  EXPECT_EQ(t.cookies.all()[0].name, std::string("x2"));
}

TEST(HttpNet, HttpCaching) {
  Stores s;
  auto fetch = [&](const std::string& q, CacheMode mode = CacheMode::Default, const char* lang = nullptr) {
    ResourceRequest r = req("/cacheable?" + q);
    r.cache = mode;
    if (lang) r.headers.set("accept-language", lang);
    return run(s, r);
  };
  resetCounters(s);
  // Explicit freshness: the second request never reaches the server.
  Out a1 = fetch("id=a&cc=max-age%3D60"), a2 = fetch("id=a&cc=max-age%3D60");
  ASSERT_TRUE(a1.finished && a2.finished);
  EXPECT_FALSE(a1.response.fromCache);
  EXPECT_TRUE(a2.response.fromCache);
  EXPECT_EQ(a1.body, a2.body);
  EXPECT_EQ(counter(s, "hit:a"), std::string("1"));
  // ETag revalidation: stale entry + validator -> 304 -> stored body served.
  Out b1 = fetch("id=b&cc=max-age%3D0&etag=1"), b2 = fetch("id=b&cc=max-age%3D0&etag=1");
  ASSERT_TRUE(b2.finished);
  EXPECT_EQ(b2.response.status, 200);
  EXPECT_EQ(b2.body, b1.body);
  EXPECT_TRUE(b2.response.fromCache);
  EXPECT_EQ(counter(s, "hit:b"), std::string("1"));
  EXPECT_EQ(counter(s, "304:b"), std::string("1"));
  // Last-Modified revalidation and no-cache (always revalidates even when max-age says fresh).
  fetch("id=c&cc=no-cache&lm=1");
  Out c2 = fetch("id=c&cc=no-cache&lm=1");
  EXPECT_EQ(counter(s, "304:c"), std::string("1"));
  EXPECT_EQ(c2.body.substr(0, 4), std::string("c:1:"));
  // No validators and stale: full refetch. no-store: never stored.
  fetch("id=d&cc=max-age%3D0");
  fetch("id=d&cc=max-age%3D0");
  EXPECT_EQ(counter(s, "hit:d"), std::string("2"));
  fetch("id=e&cc=no-store");
  fetch("id=e&cc=no-store");
  EXPECT_EQ(counter(s, "hit:e"), std::string("2"));
  // Heuristic freshness from Last-Modified (2015): 10% of ~11 years.
  fetch("id=f&lm=1");
  Out f2 = fetch("id=f&lm=1");
  EXPECT_TRUE(f2.response.fromCache);
  EXPECT_EQ(counter(s, "hit:f"), std::string("1"));
  // Vary.
  Out de1 = fetch("id=v&cc=max-age%3D60&vary=Accept-Language", CacheMode::Default, "de");
  fetch("id=v&cc=max-age%3D60&vary=Accept-Language", CacheMode::Default, "fr");
  Out de2 = fetch("id=v&cc=max-age%3D60&vary=Accept-Language", CacheMode::Default, "de");
  EXPECT_TRUE(de2.response.fromCache);
  EXPECT_TRUE(contains(de2.body, ":de"));
  EXPECT_EQ(counter(s, "hit:v"), std::string("2"));
  // Cache modes (Fetch §2.2.? RequestCache).
  fetch("id=g&cc=max-age%3D60");
  fetch("id=g&cc=max-age%3D60", CacheMode::Reload);
  EXPECT_EQ(counter(s, "hit:g"), std::string("2"));
  fetch("id=g&cc=max-age%3D60", CacheMode::NoStore);
  EXPECT_EQ(counter(s, "hit:g"), std::string("3"));
  fetch("id=h&cc=max-age%3D0&etag=1");
  Out force = fetch("id=h&cc=max-age%3D0&etag=1", CacheMode::ForceCache);  // stale but served without asking
  EXPECT_TRUE(force.response.fromCache);
  EXPECT_EQ(counter(s, "304:h"), std::string("0"));
  Out onlyMiss = fetch("id=never", CacheMode::OnlyIfCached);
  EXPECT_TRUE(onlyMiss.failed);
  EXPECT_TRUE(fetch("id=h&cc=max-age%3D0&etag=1", CacheMode::OnlyIfCached).finished);
  fetch("id=i&cc=max-age%3D60&etag=1");
  Out nc = fetch("id=i&cc=max-age%3D60&etag=1", CacheMode::NoCache);  // forced revalidation
  EXPECT_EQ(counter(s, "304:i"), std::string("1"));
  EXPECT_TRUE(nc.finished);
  // An unsafe method invalidates the entry (RFC 9111 §4.4).
  fetch("id=j&cc=max-age%3D60");
  ResourceRequest post = req("/cacheable?id=j&cc=max-age%3D60");
  post.method = "POST";
  run(s, post);
  fetch("id=j&cc=max-age%3D60");
  EXPECT_EQ(counter(s, "hit:j"), std::string("3"));
  // Author conditional headers bypass the cache.
  fetch("id=k&cc=max-age%3D60");
  ResourceRequest cond = req("/cacheable?id=k&cc=max-age%3D60&etag=1");
  cond.headers.set("if-none-match", "\"nope\"");
  Out k2 = run(s, cond);
  EXPECT_FALSE(k2.response.fromCache);
  // Range requests are not served from or stored in the cache.
  ResourceRequest range = req("/cacheable?id=l&cc=max-age%3D60");
  range.headers.set("range", "bytes=0-");
  run(s, range);
  run(s, range);
  EXPECT_EQ(counter(s, "hit:l"), std::string("2"));
}

TEST(HttpNet, CorsSimpleRequests) {
  Stores s;
  resetCounters(s);
  Out ok = run(s, corsReq("/cors?acao=http://page.test"));
  ASSERT_TRUE(ok.finished);
  EXPECT_EQ(ok.body, std::string("cors-body"));
  EXPECT_TRUE(ok.response.corsAllowed);
  EXPECT_EQ(counter(s, "preflight"), std::string("0"));
  EXPECT_EQ(static_cast<int>(run(s, corsReq("/cors?acao=")).error), static_cast<int>(LoadError::CorsError));
  EXPECT_EQ(static_cast<int>(run(s, corsReq("/cors?acao=http://other.test")).error), static_cast<int>(LoadError::CorsError));
  EXPECT_TRUE(run(s, corsReq("/cors?acao=*")).finished);
  ResourceRequest wildCred = corsReq("/cors?acao=*");
  wildCred.credentials = CredentialsMode::Include;
  EXPECT_EQ(static_cast<int>(run(s, wildCred).error), static_cast<int>(LoadError::CorsError));
  ResourceRequest cred = corsReq("/cors?acac=true");
  cred.credentials = CredentialsMode::Include;
  EXPECT_TRUE(run(s, cred).finished);
  ResourceRequest noAcac = corsReq("/cors");
  noAcac.credentials = CredentialsMode::Include;
  EXPECT_EQ(static_cast<int>(run(s, noAcac).error), static_cast<int>(LoadError::CorsError));
  // Origin header is sent; same-origin requests are not CORS requests at all.
  Out echoed = run(s, corsReq("/echo"));  // /echo has no ACAO so the CORS check fails, but the request was sent with Origin
  EXPECT_EQ(static_cast<int>(echoed.error), static_cast<int>(LoadError::CorsError));
  ResourceRequest sameOrigin = corsReq("/echo", server().base());
  Out so = run(s, sameOrigin);
  ASSERT_TRUE(so.finished);
  EXPECT_EQ(echoHeader(so, "origin"), std::string("<absent>"));
  // Modes.
  ResourceRequest opaque = req("/cors?acao=");
  opaque.origin = "http://page.test";  // no-cors cross-origin: opaque but delivered
  Out op = run(s, opaque);
  ASSERT_TRUE(op.finished);
  EXPECT_FALSE(op.response.corsAllowed);
  ResourceRequest sameMode = req("/hello");
  sameMode.origin = "http://page.test";
  sameMode.mode = RequestMode::SameOrigin;
  EXPECT_EQ(static_cast<int>(run(s, sameMode).error), static_cast<int>(LoadError::CorsError));
  ResourceRequest noCorsPut = req("/hello");
  noCorsPut.origin = "http://page.test";
  noCorsPut.method = "PUT";
  EXPECT_EQ(static_cast<int>(run(s, noCorsPut).error), static_cast<int>(LoadError::NetworkError));
  // A cors-mode redirect to another origin sends Origin: null; the final answer must allow "null".
  std::string to = "http%3A%2F%2Flocalhost%3A" + std::to_string(server().port) + "%2Fcors%3Facao%3Dnull";
  Out redir = run(s, corsReq("/redirect?acao=1&to=" + to));
  EXPECT_TRUE(redir.finished) << static_cast<int>(redir.error);
  // Credentials in a redirect target are refused in cors mode.
  EXPECT_EQ(static_cast<int>(run(s, corsReq("/redirect?acao=1&to=http%3A%2F%2Fu%3Ap%40localhost%3A" + std::to_string(server().port) + "%2Fcors")).error),
            static_cast<int>(LoadError::NetworkError));
}

TEST(HttpNet, CorsPreflight) {
  Stores s;
  resetCounters(s);
  ResourceRequest put = corsReq("/cors?methods=PUT&maxage=600&acao=http://page.test");
  put.method = "PUT";
  put.body = SharedBuffer::create(std::string_view("data"));
  Out o = run(s, put);
  ASSERT_TRUE(o.finished) << static_cast<int>(o.error);
  EXPECT_EQ(counter(s, "preflight"), std::string("1"));
  Out last = run(s, req("/counter?name=preflight"));
  EXPECT_TRUE(contains(last.body, "\"access-control-request-method\": \"PUT\""));
  EXPECT_TRUE(contains(last.body, "\"origin\": \"http://page.test\""));
  EXPECT_FALSE(contains(last.body, "\"cookie\""));
  EXPECT_FALSE(contains(last.body, "access-control-request-headers"));
  EXPECT_EQ(s.preflight.size(), 1u);
  Out again = run(s, put);  // preflight cache hit
  ASSERT_TRUE(again.finished);
  EXPECT_EQ(counter(s, "preflight"), std::string("1"));
  EXPECT_EQ(counter(s, "cors-main"), std::string("2"));
  // Custom header triggers a preflight listing it, sorted and lowercase.
  ResourceRequest hdr = corsReq("/cors?headers=x-b,X-A&acao=http://page.test");
  hdr.headers.set("X-B", "1");
  hdr.headers.set("x-a", "2");
  Out h = run(s, hdr);
  ASSERT_TRUE(h.finished) << static_cast<int>(h.error);
  EXPECT_TRUE(contains(run(s, req("/counter?name=preflight")).body, "\"access-control-request-headers\": \"x-a,x-b\""));
  // JSON bodies are not safelisted; text/plain bodies are.
  resetCounters(s);
  ResourceRequest json = corsReq("/cors?headers=content-type&acao=http://page.test");
  json.method = "POST";
  json.body = SharedBuffer::create(std::string_view("{}"));
  json.bodyContentType = "application/json";
  ASSERT_TRUE(run(s, json).finished);
  EXPECT_EQ(counter(s, "preflight"), std::string("1"));
  ResourceRequest plain = corsReq("/cors?acao=http://page.test");
  plain.method = "POST";
  plain.body = SharedBuffer::create(std::string_view("x"));
  plain.bodyContentType = "text/plain";
  ASSERT_TRUE(run(s, plain).finished);
  EXPECT_EQ(counter(s, "preflight"), std::string("1"));
  // Failures: method not allowed, header not allowed, bad status, missing ACAO. The main request is never sent.
  resetCounters(s);
  ResourceRequest del = corsReq("/cors?methods=GET,PUT&acao=http://page.test");
  del.method = "DELETE";
  EXPECT_EQ(static_cast<int>(run(s, del).error), static_cast<int>(LoadError::CorsError));
  ResourceRequest badHdr = corsReq("/cors?headers=x-other&acao=http://page.test");
  badHdr.headers.set("x-needed", "1");
  EXPECT_EQ(static_cast<int>(run(s, badHdr).error), static_cast<int>(LoadError::CorsError));
  ResourceRequest st = corsReq("/cors?methods=PUT&status=500&acao=http://page.test");
  st.method = "PUT";
  EXPECT_EQ(static_cast<int>(run(s, st).error), static_cast<int>(LoadError::CorsError));
  ResourceRequest noAcao = corsReq("/cors?methods=PUT&acao=");
  noAcao.method = "PUT";
  EXPECT_EQ(static_cast<int>(run(s, noAcao).error), static_cast<int>(LoadError::CorsError));
  EXPECT_EQ(counter(s, "cors-main"), std::string("0"));
  // Credentialed preflight needs Access-Control-Allow-Credentials, but never carries cookies.
  s.cookies.setDocumentCookie(U(server().base() + "/"), "sid=1");
  ResourceRequest cred = corsReq("/cors?methods=PUT&acac=true");
  cred.method = "PUT";
  cred.credentials = CredentialsMode::Include;
  ASSERT_TRUE(run(s, cred).finished);
  EXPECT_FALSE(contains(run(s, req("/counter?name=preflight")).body, "\"cookie\""));
}

TEST(HttpNet, MixedContentAndPolicy) {
  Stores s;
  ResourceRequest script = req("http://example.invalid/a.js", ResourceType::Script);
  script.origin = "https://secure.test";
  Out o = run(s, script);
  EXPECT_EQ(static_cast<int>(o.error), static_cast<int>(LoadError::Blocked));
  ResourceRequest fetch = req("http://example.invalid/a", ResourceType::Fetch);
  fetch.origin = "https://secure.test";
  EXPECT_EQ(static_cast<int>(run(s, fetch).error), static_cast<int>(LoadError::Blocked));
  ResourceRequest frame = req("http://example.invalid/a", ResourceType::Frame);
  frame.origin = "https://secure.test";
  EXPECT_EQ(static_cast<int>(run(s, frame).error), static_cast<int>(LoadError::Blocked));
  ResourceRequest local = req("/hello", ResourceType::Script);  // loopback is potentially trustworthy
  local.origin = "https://secure.test";
  EXPECT_TRUE(run(s, local).finished);
  ResourceRequest fromHttp = req("http://example.invalid/a", ResourceType::Script);  // http page: not mixed content
  fromHttp.origin = "http://plain.test";
  EXPECT_EQ(static_cast<int>(run(s, fromHttp).error), static_cast<int>(LoadError::NetworkError));
  // Images are upgraded to https instead of blocked: the https attempt fails at the network, not with Blocked.
  ResourceRequest img = req("http://127.0.0.2.invalid/a.png", ResourceType::Image);
  img.origin = "https://secure.test";
  EXPECT_EQ(static_cast<int>(run(s, img).error), static_cast<int>(LoadError::NetworkError));
  // The FetchPolicy hook is asked for every hop.
  struct Block : FetchPolicy {
    int calls = 0;
    bool allowRequest(const ResourceRequest& r) override { ++calls; return r.url.pathname() != "/hello"; }
  };
  Stores p;
  auto block = std::make_unique<Block>();
  Block* bp = block.get();
  HttpContext ctx = p.ctx();
  ctx.policy = bp;
  EventLoop loop;
  LoadError err = LoadError::None;
  HttpLoadEvents ev;
  ev.onFail = [&](LoadError e) { err = e; };
  auto load = HttpLoad::start(req("/redirect?to=/hello"), ctx, [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev);
  for (int i = 0; i < 400 && err == LoadError::None; ++i) { loop.waitForWork(0.02); loop.runReadyTasks(); }
  EXPECT_EQ(static_cast<int>(err), static_cast<int>(LoadError::Blocked));
  EXPECT_EQ(bp->calls, 2);  // the first URL and the redirect target
}

TEST(HttpNet, ConnectionLimitAndParallelism) {
  Stores s;
  EventLoop loop;
  const int kCount = 12;
  int done = 0;
  std::vector<std::shared_ptr<HttpLoad>> loads;
  double t0 = monotonicNow();
  for (int i = 0; i < kCount; ++i) {
    HttpLoadEvents ev;
    ev.onFinish = [&](const ResourceResponse&) { ++done; };
    ev.onFail = [&](LoadError) { ++done; };
    loads.push_back(HttpLoad::start(req("/slow?ms=300"), s.ctx(), [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev));
  }
  while (done < kCount && monotonicNow() - t0 < 20) { loop.waitForWork(0.05); loop.runReadyTasks(); }
  double elapsed = monotonicNow() - t0;
  EXPECT_EQ(done, kCount);
  EXPECT_TRUE(elapsed < 3.3) << elapsed;   // parallel: 12 x 300 ms serially would be 3.6 s
  EXPECT_TRUE(elapsed >= 0.55) << elapsed;  // at most 6 per host: two waves
}

TEST(HttpNet, HigherPriorityRequestsOvertakeQueuedOnes) {
  Stores s;
  EventLoop loop;
  std::vector<std::string> order;
  std::vector<std::shared_ptr<HttpLoad>> loads;
  auto start = [&](const std::string& path, Priority p, const std::string& name) {
    ResourceRequest r = req(path);
    r.priority = p;
    HttpLoadEvents ev;
    ev.onFinish = [&order, name](const ResourceResponse&) { order.push_back(name); };
    loads.push_back(HttpLoad::start(r, s.ctx(), [&](std::function<void()> t) { loop.postCrossThread(std::move(t)); }, ev));
  };
  // Occupy all 6 slots with staggered durations so exactly one slot frees at a time: the queued request that starts
  // first is then the one the scheduler picked, and it finishes before the next slot frees.
  for (int i = 0; i < 6; ++i) start("/slow?ms=" + std::to_string(500 + 250 * i) + "&i=" + std::to_string(i), Priority::Low, "fill" + std::to_string(i));
  loop.waitForWork(0.15);
  loop.runReadyTasks();
  start("/slow?ms=10&q=low", Priority::VeryLow, "low");
  start("/slow?ms=10&q=high", Priority::VeryHigh, "high");
  for (double t0 = monotonicNow(); order.size() < 8 && monotonicNow() - t0 < 15;) { loop.waitForWork(0.05); loop.runReadyTasks(); }
  ASSERT_EQ(order.size(), 8u);
  EXPECT_TRUE(std::find(order.begin(), order.end(), "high") < std::find(order.begin(), order.end(), "low"));  // FIFO would put low first
}

TEST(HttpNet, ThroughResourceFetcher) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  struct Client : ResourceClient {
    bool finished = false, failed = false;
    std::string body;
    LoadError error = LoadError::None;
    void dataReceived(Resource&, ByteSpan c) override { body.append(c.begin(), c.end()); }
    void loadFinished(Resource&) override { finished = true; }
    void loadFailed(Resource&, LoadError e) override { failed = true, error = e; }
  } client;
  RefPtr<Resource> res = fetcher.fetch(req("/gzip"), &client);
  for (int i = 0; i < 400 && !client.finished && !client.failed; ++i) { loop.waitForWork(0.02); loop.runReadyTasks(); }
  ASSERT_TRUE(client.finished) << static_cast<int>(client.error);
  EXPECT_EQ(client.body, kText);
  EXPECT_EQ(res->response().status, 200);
  EXPECT_EQ(res->response().mimeType, std::string("text/plain"));
  RefPtr<Resource> sync = fetcher.fetchSync(req("/hello"));
  EXPECT_TRUE(sync->isLoaded());
  EXPECT_EQ(std::string(asStringView(sync->dataSpan())), std::string("hello"));
  RefPtr<Resource> refused = fetcher.fetchSync(req("http://127.0.0.1:1/"));
  EXPECT_EQ(static_cast<int>(refused->error()), static_cast<int>(LoadError::NetworkError));
  RefPtr<Resource> nf = fetcher.fetchSync(req("/status?code=500"));
  EXPECT_TRUE(nf->isLoaded());
  EXPECT_EQ(nf->response().status, 500);
}

namespace {

// A ResourceClient that records what a fetcher delivers, with the loop time of each event.
struct Recorder : ResourceClient {
  bool gotResponse = false, finished = false, failed = false;
  int dataCalls = 0;
  std::string body;
  LoadError error = LoadError::None;
  int status = 0;
  std::string order;  // R = response, D = data, F = finished, X = failed
  void responseReceived(Resource&, const ResourceResponse& r) override {
    gotResponse = true;
    status = r.status;
    order += 'R';
  }
  void dataReceived(Resource&, ByteSpan c) override {
    ++dataCalls;
    body.append(c.begin(), c.end());
    order += 'D';
  }
  void loadFinished(Resource&) override { finished = true, order += 'F'; }
  void loadFailed(Resource&, LoadError e) override { failed = true, error = e, order += 'X'; }
  bool done() const { return finished || failed; }
};

void pumpLoop(EventLoop& loop, const std::function<bool()>& until, double seconds = 10) {
  double deadline = monotonicNow() + seconds;
  while (!until() && monotonicNow() < deadline) {
    loop.waitForWork(0.02);
    loop.runReadyTasks();
  }
}

}  // namespace

// proto-followups item 4: an http load runs through the event loop, so timers and input keep running while it is in flight.
TEST(HttpNet, FetcherLoadsWithoutBlockingTheEventLoop) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder client;
  int ticks = 0;
  TimerId timer = loop.postRepeatingTask(TaskSource::Timer, 0.02, [&] { ++ticks; });
  double t0 = monotonicNow();
  RefPtr<Resource> res = fetcher.fetch(req("/slow?ms=500"), &client);
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  pumpLoop(loop, [&] { return client.done(); });
  loop.cancelTimer(timer);
  ASSERT_TRUE(client.finished) << static_cast<int>(client.error);
  EXPECT_TRUE(monotonicNow() - t0 > 0.4);
  EXPECT_TRUE(ticks >= 10) << ticks;  // a blocked loop would have run none of them while the response was awaited
  EXPECT_EQ(client.body, std::string("slow"));
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
}

// The response, then every body chunk as it arrives, then the end: not one delivery at the end (item 4).
TEST(HttpNet, FetcherDeliversResponseAndChunksIncrementally) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder client;
  RefPtr<Resource> res = fetcher.fetch(req("/slow-body?ms=80"), &client);
  pumpLoop(loop, [&] { return client.done(); });
  ASSERT_TRUE(client.finished);
  EXPECT_EQ(client.body, std::string("one two three"));
  EXPECT_TRUE(client.dataCalls >= 2) << client.dataCalls;
  EXPECT_EQ(client.order.front(), 'R');
  EXPECT_EQ(client.order.back(), 'F');
  EXPECT_EQ(client.order.find('R'), 0u);
  EXPECT_EQ(std::count(client.order.begin(), client.order.end(), 'R'), 1);
}

// A client that joins a shared load in flight is caught up from the buffered bytes and then follows the live ones.
TEST(HttpNet, LateClientOfASharedLoadIsCaughtUp) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder first, late;
  ResourceRequest r = req("/slow-body?ms=120", ResourceType::Image);
  RefPtr<Resource> a = fetcher.fetch(r, &first);
  pumpLoop(loop, [&] { return first.dataCalls >= 1; });
  ASSERT_TRUE(first.dataCalls >= 1);
  ASSERT_FALSE(first.done());
  RefPtr<Resource> b = fetcher.fetch(r, &late);
  EXPECT_EQ(a.get(), b.get());
  pumpLoop(loop, [&] { return first.done() && late.done(); });
  ASSERT_TRUE(first.finished && late.finished);
  EXPECT_EQ(first.body, std::string("one two three"));
  EXPECT_EQ(late.body, std::string("one two three"));
  EXPECT_EQ(late.order.front(), 'R');
  EXPECT_EQ(late.order.back(), 'F');
}

// Item 4: aborting mid-flight stops the load; the client hears Cancelled once and nothing afterwards.
TEST(HttpNet, FetcherCancelsAnInFlightLoad) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder client;
  RefPtr<Resource> res = fetcher.fetch(req("/slow?ms=600"), &client);
  pumpLoop(loop, [&] { return false; }, 0.1);
  ASSERT_FALSE(client.done());
  res->cancel();
  EXPECT_TRUE(client.failed);
  EXPECT_EQ(static_cast<int>(client.error), static_cast<int>(LoadError::Cancelled));
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  pumpLoop(loop, [&] { return false; }, 0.8);  // the late response must not arrive
  EXPECT_EQ(client.order, std::string("X"));
  // The fetcher is still usable.
  Recorder next;
  RefPtr<Resource> again = fetcher.fetch(req("/hello"), &next);
  pumpLoop(loop, [&] { return next.done(); });
  EXPECT_TRUE(next.finished);
  EXPECT_EQ(next.body, std::string("hello"));
}

// Item 4: a timeout armed after the request started (XHR timeout set after send()).
TEST(HttpNet, FetcherTimeoutSetAfterTheLoadStarted) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder client;
  RefPtr<Resource> res = fetcher.fetch(req("/slow?ms=1500"), &client);
  pumpLoop(loop, [&] { return false; }, 0.1);
  res->setTimeout(0.3);
  double t0 = monotonicNow();
  pumpLoop(loop, [&] { return client.done(); });
  EXPECT_TRUE(client.failed);
  EXPECT_EQ(static_cast<int>(client.error), static_cast<int>(LoadError::Timeout));
  EXPECT_TRUE(monotonicNow() - t0 < 1.0);
}

// Item 5: concurrent GETs of one URL share a load only when they would send the same request.
TEST(HttpNet, ConcurrentFetchesWithDifferentHeadersDoNotShareALoad) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder a, b, c, d;
  ResourceRequest ra = req("/echo", ResourceType::Fetch), rb = ra;
  ra.headers.set("x-which", "alpha");
  rb.headers.set("x-which", "beta");
  RefPtr<Resource> resA = fetcher.fetch(ra, &a);
  RefPtr<Resource> resB = fetcher.fetch(rb, &b);
  EXPECT_NE(resA.get(), resB.get());
  // fetch() and XHR never share, even with identical requests (own signal, timeout, CORS view).
  RefPtr<Resource> resA2 = fetcher.fetch(ra, &c);
  EXPECT_NE(resA.get(), resA2.get());
  pumpLoop(loop, [&] { return a.done() && b.done() && c.done(); });
  ASSERT_TRUE(a.finished && b.finished && c.finished);
  EXPECT_TRUE(contains(a.body, "alpha"));
  EXPECT_FALSE(contains(a.body, "beta"));
  EXPECT_TRUE(contains(b.body, "beta"));
  EXPECT_FALSE(contains(b.body, "alpha"));
  // Subresources keep sharing; headers, redirect mode and integrity are part of the key.
  ResourceRequest i1 = req("/slow?ms=100", ResourceType::Image), i2 = i1, i3 = i1, i4 = i1;
  i3.headers.set("range", "bytes=0-1");
  i4.redirect = RedirectMode::Manual;
  Recorder r1, r2, r3, r4;
  RefPtr<Resource> s1 = fetcher.fetch(i1, &r1), s2 = fetcher.fetch(i2, &r2), s3 = fetcher.fetch(i3, &r3), s4 = fetcher.fetch(i4, &r4);
  EXPECT_EQ(s1.get(), s2.get());
  EXPECT_NE(s1.get(), s3.get());
  EXPECT_NE(s1.get(), s4.get());
  ResourceRequest withIntegrity = i1;
  withIntegrity.integrity = "sha256-AAAA";
  Recorder r5;
  RefPtr<Resource> s5 = fetcher.fetch(withIntegrity, &r5);
  EXPECT_NE(s1.get(), s5.get());
  pumpLoop(loop, [&] { return r1.done() && r2.done() && r3.done() && r4.done() && r5.done(); });
  EXPECT_TRUE(r1.finished && r2.finished && r3.finished && r4.finished);
  EXPECT_TRUE(r5.failed);  // a body that does not match its integrity metadata never reaches the client
  EXPECT_EQ(r5.order.find('D'), std::string::npos);
  EXPECT_EQ(static_cast<int>(r5.error), static_cast<int>(LoadError::IntegrityMismatch));
}

// Item 4: the loads of a page's subresources overlap (tests/http_routes/proto-followups.py: 150 + 150 + 100 ms of server
// time); a fetcher that ran them one after the other inside the loop would need their sum.
TEST(HttpNet, SlowSubresourcesLoadInParallelThroughTheFetcher) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Recorder css, js, png;
  double t0 = monotonicNow();
  RefPtr<Resource> a = fetcher.fetch(req("/pf/style.css", ResourceType::Stylesheet), &css);
  RefPtr<Resource> b = fetcher.fetch(req("/pf/app.js", ResourceType::Script), &js);
  RefPtr<Resource> c = fetcher.fetch(req("/pf/pixel.png", ResourceType::Image), &png);
  EXPECT_EQ(fetcher.inFlightCount(), 3u);
  pumpLoop(loop, [&] { return css.done() && js.done() && png.done(); });
  double elapsed = monotonicNow() - t0;
  ASSERT_TRUE(css.finished && js.finished && png.finished);
  EXPECT_TRUE(contains(css.body, "rgb(1, 2, 3)"));
  EXPECT_TRUE(contains(js.body, "DOMContentLoaded"));
  EXPECT_EQ(png.body.size(), 70u);
  EXPECT_TRUE(elapsed < 0.33) << elapsed;  // sequential loads would take at least 0.40
  EXPECT_TRUE(elapsed >= 0.14) << elapsed;
}

TEST(HttpNet, RouteModulesAreServedWithoutEditingTheServer) {
  Stores s;
  Out repo = run(s, req("/loader-http/ping"));  // tests/http_routes/loader-http.py, picked up by default
  ASSERT_TRUE(repo.finished);
  EXPECT_EQ(repo.body, std::string("pong from tests/http_routes"));
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / ("lh_routes_" + std::to_string(getpid()));
  fs::create_directories(dir);
  {
    std::ofstream f(dir / "extra.py");
    f << "ROUTES = {'/extra/hi': lambda h: h.respond(200, [('Content-Type', 'text/plain')], 'extra ' + h.q('n', '0'))}\n";
  }
  {
    ServerProcess extra(dir.string());
    ASSERT_TRUE(extra.port > 0);
    Out o = run(s, req(extra.base() + "/extra/hi?n=7"));
    ASSERT_TRUE(o.finished);
    EXPECT_EQ(o.body, std::string("extra 7"));
    EXPECT_EQ(run(s, req(extra.base() + "/hello")).body, std::string("hello"));  // built-ins still there
  }
  fs::remove_all(dir);
}

#else  // !CPP_HTML_ENABLE_CURL

TEST(HttpNet, WithoutLibcurlHttpIsANetworkError) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest r;
  r.url = U("http://127.0.0.1:1/");
  RefPtr<Resource> res = fetcher.fetchSync(r);
  EXPECT_EQ(static_cast<int>(res->error()), static_cast<int>(LoadError::NetworkError));
}

#endif
