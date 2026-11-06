// URL / URLSearchParams objects (docs/design/webapi.md §1 "url"): urltestdata.json through DOMURL (>= 99%), the
// update steps between URL and URLSearchParams, the setters' query handling and the blob URL store.
#include <cstdio>

#include "base/file.h"
#include "base/json.h"
#include "dom/document.h"
#include "framework/test.h"
#include "loader/blob_registry.h"
#include "webapi/file/blob.h"
#include "webapi/url/dom_url.h"

using namespace web;
using namespace web::webapi;

namespace {
RefPtr<dom::Document> makeDocument() { return dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/dir/page.html"))); }

// base/json.h keeps lone surrogates WTF-8 style; decode to UTF-16 so inputs reach the parser unchanged.
std::u16string wtf8ToUtf16(std::string_view s) {
  std::u16string out;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp;
    int extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else if (c >= 0xF8) { cp = c & 0x1F; extra = 2; }
    else { cp = 0xFFFD; extra = 0; }
    ++i;
    for (int k = 0; k < extra && i < s.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
  }
  return out;
}
String wtf8(const std::string& s) { return String(StringView(wtf8ToUtf16(s))); }
}  // namespace

// The WPT url/url-constructor.any.js driver over the JS-visible object: new URL(input, base) and every getter.
TEST(DOMURL, UrlTestDataThroughTheURLObject) {
  auto text = readTextFile(joinPath(CPP_HTML_SOURCE_DIR, "third_party/whatwg/urltestdata.json"));
  ASSERT_TRUE(text.has_value());
  auto json = JsonValue::parse(*text);
  ASSERT_TRUE(json.has_value());
  auto doc = makeDocument();
  int pass = 0, total = 0;
  for (const JsonValue& t : json->asArray()) {
    if (!t.isObject()) continue;
    ++total;
    String input = wtf8(t.get("input").asString());
    std::optional<String> base;
    if (t.get("base").isString()) base = wtf8(t.get("base").asString());
    ExceptionState es;
    RefPtr<DOMURL> u = DOMURL::create(*doc, input, base, es);
    bool ok;
    if (t.get("failure").asBool()) {
      ok = !u && es.hadException() && es.kind() == ExceptionState::Kind::TypeError && !DOMURL::canParse(*doc, input, base);
    } else {
      ok = u && !es.hadException() && u->href() == wtf8(t.get("href").asString()) &&
           u->protocol() == wtf8(t.get("protocol").asString()) && u->username() == wtf8(t.get("username").asString()) &&
           u->password() == wtf8(t.get("password").asString()) && u->host() == wtf8(t.get("host").asString()) &&
           u->hostname() == wtf8(t.get("hostname").asString()) && u->port() == wtf8(t.get("port").asString()) &&
           u->pathname() == wtf8(t.get("pathname").asString()) && u->search() == wtf8(t.get("search").asString()) &&
           u->hash() == wtf8(t.get("hash").asString()) && DOMURL::canParse(*doc, input, base);
      // origin: the engine serializes file: origins as "file://" (Chrome), everything else per the file.
      if (ok && t.get("origin").isString() && !u->url().isFileURL()) ok = u->origin() == wtf8(t.get("origin").asString());
      if (ok) ok = u->toJSON() == u->href();
    }
    if (ok) ++pass;
  }
  std::printf("urltestdata through DOMURL: %d/%d\n", pass, total);
  EXPECT_GT(total, 800);
  EXPECT_GE(pass * 100, total * 99);
}

TEST(DOMURL, FileOriginAndInvalidBase) {
  auto doc = makeDocument();
  ExceptionState es;
  EXPECT_EQ(DOMURL::create(*doc, "file:///tmp/a.html", std::nullopt, es)->origin(), String("file://"));
  EXPECT_EQ(DOMURL::create(*doc, "blob:null/uuid", std::nullopt, es)->origin(), String("null"));
  ExceptionState bad;
  EXPECT_TRUE(DOMURL::create(*doc, "/x", String("not a url"), bad) == nullptr);
  EXPECT_TRUE(bad.hadException());
  EXPECT_TRUE(DOMURL::parse(*doc, "x", std::nullopt) == nullptr);
  EXPECT_EQ(DOMURL::parse(*doc, "/p?q", String("http://h/a/b"))->href(), String("http://h/p?q"));
}

TEST(DOMURL, SearchParamsFollowTheURLAndWriteBack) {
  auto doc = makeDocument();
  ExceptionState es;
  RefPtr<DOMURL> u = DOMURL::create(*doc, "http://h/?a=1&b=2&a=3", std::nullopt, es);
  URLSearchParams& p = u->searchParams();
  EXPECT_EQ(&p, &u->searchParams());
  EXPECT_EQ(p.size(), 3u);
  p.remove("a", std::nullopt);
  EXPECT_EQ(u->search(), String("?b=2"));
  p.set("c", "x y&z");
  EXPECT_EQ(u->href(), String("http://h/?b=2&c=x+y%26z"));
  u->setSearch("?k=v");
  EXPECT_EQ(p.get("k"), String("v"));
  EXPECT_TRUE(p.get("b").isNull());
  u->setHref("http://h/?z=9", es);
  EXPECT_EQ(p.toString(), String("z=9"));
  p.remove("z", std::nullopt);
  EXPECT_EQ(u->href(), String("http://h/"));
  u->setHref("not a url", es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(u->href(), String("http://h/"));
  // The back edge is cleared with the URL: the params outlive it without writing anywhere.
  RefPtr<URLSearchParams> kept(&p);
  u = nullptr;
  kept->append("x", "y");
  EXPECT_EQ(kept->toString(), String("x=y"));
}

TEST(URLSearchParams, ConstructorUnionAndListOperations) {
  auto doc = makeDocument();
  ExceptionState es;
  EXPECT_EQ(URLSearchParams::create(*doc, String("?a=b&a=c&%41=1"), es)->toString(), String("a=b&a=c&A=1"));
  URLSearchParams::Init seq = std::vector<std::vector<String>>{{"x", "1"}, {"y", "2"}};
  EXPECT_EQ(URLSearchParams::create(*doc, seq, es)->toString(), String("x=1&y=2"));
  URLSearchParams::Init bad = std::vector<std::vector<String>>{{"x"}};
  ExceptionState badState;
  EXPECT_TRUE(URLSearchParams::create(*doc, bad, badState) == nullptr);
  EXPECT_TRUE(badState.kind() == ExceptionState::Kind::TypeError);
  URLSearchParams::Init rec = URLSearchParams::Pairs{{"k", "v"}};
  EXPECT_EQ(URLSearchParams::create(*doc, rec, es)->toString(), String("k=v"));

  auto p = URLSearchParams::create(*doc, String("b=2&a=1&b=0&a=3"), es);
  EXPECT_TRUE(p->has("a", std::nullopt));
  EXPECT_TRUE(p->has("a", String("3")));
  EXPECT_FALSE(p->has("a", String("2")));
  p->remove("b", String("0"));
  EXPECT_EQ(p->toString(), String("b=2&a=1&a=3"));
  p->sort();
  EXPECT_EQ(p->toString(), String("a=1&a=3&b=2"));
  p->set("a", "9");
  EXPECT_EQ(p->toString(), String("a=9&b=2"));
  EXPECT_EQ(p->getAll("a").size(), 1u);
  EXPECT_EQ(p->pairCount(), 2u);
  EXPECT_EQ(p->pairAt(1).first, String("b"));
  // sort() compares UTF-16 code units: U+10000 (D800 DC00) sorts before U+FF5E.
  auto q = URLSearchParams::create(*doc, String(), es);
  q->append(String(StringView(u"～")), "1");
  q->append(String(StringView(u"\U00010000")), "2");
  q->sort();
  EXPECT_EQ(q->pairAt(0).second, String("2"));
}

TEST(DOMURL, ObjectURLsUseTheBlobRegistry) {
  auto doc = makeDocument();
  auto blob = Blob::create({String("hello")}, {String("Text/Plain")});
  String url = DOMURL::createObjectURL(*doc, *blob);
  EXPECT_TRUE(url.startsWith(StringView(u"blob:https://example.com/")));
  auto entry = loader::BlobRegistry::instance().lookup(url.toUtf8());
  ASSERT_TRUE(entry.has_value());
  EXPECT_EQ(entry->mimeType, std::string("text/plain"));
  EXPECT_EQ(entry->bytes->size(), 5u);
  DOMURL::revokeObjectURL(*doc, url);
  EXPECT_FALSE(loader::BlobRegistry::instance().lookup(url.toUtf8()).has_value());
  DOMURL::revokeObjectURL(*doc, "garbage");
}
