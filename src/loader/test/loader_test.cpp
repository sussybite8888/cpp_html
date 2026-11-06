#include <unistd.h>

#include <algorithm>
#include <filesystem>

#include "base/event_loop.h"
#include "base/file.h"
#include "framework/test.h"
#include "loader/blob_registry.h"
#include "loader/memory_cache.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::loader;

namespace {
struct Capture : ResourceClient {
  bool finished = false, failed = false;
  LoadError error = LoadError::None;
  std::string body;
  void dataReceived(Resource&, ByteSpan chunk) override { body.append(chunk.begin(), chunk.end()); }
  void loadFinished(Resource&) override { finished = true; }
  void loadFailed(Resource&, LoadError e) override {
    failed = true;
    error = e;
  }
};
}  // namespace

TEST(Loader, FetchesDataAndFileUrls) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  Capture c1;
  ResourceRequest req;
  req.url = url::URL::parse(std::string_view("data:text/html;charset=utf-8,<p>hi</p>"));
  RefPtr<Resource> r1 = fetcher.fetch(req, &c1);
  EXPECT_EQ(fetcher.inflightCount(), 1u);
  loop.runUntilIdle(1);
  EXPECT_TRUE(c1.finished);
  EXPECT_EQ(c1.body, std::string("<p>hi</p>"));
  EXPECT_EQ(r1->response().mimeType, std::string("text/html"));
  EXPECT_EQ(r1->response().charset, std::string("utf-8"));

  std::string path = std::string(CPP_HTML_SOURCE_DIR) + "/tests/pages/basic/blank.html";
  Capture c2;
  ResourceRequest req2;
  req2.url = url::URL::fromFilePath(path);
  fetcher.fetch(req2, &c2);
  loop.runUntilIdle(1);
  EXPECT_TRUE(c2.finished) << path;
  EXPECT_FALSE(c2.body.empty());

  Capture c3;
  ResourceRequest req3;
  req3.url = url::URL::parse(std::string_view("file:///nonexistent/zzz.html"));
  fetcher.fetch(req3, &c3);
  loop.runUntilIdle(1);
  EXPECT_TRUE(c3.failed);
  EXPECT_EQ(static_cast<int>(c3.error), static_cast<int>(LoadError::NotFound));
}

TEST(Loader, ContentTypeParsing) {
  std::string essence, charset;
  parseContentType("Text/HTML; Charset=\"ISO-8859-1\"", essence, charset);
  EXPECT_EQ(essence, std::string("text/html"));
  EXPECT_EQ(charset, std::string("iso-8859-1"));
  HttpHeaders h;
  h.append("Content-Type", "a");
  h.append("content-type", "b");
  EXPECT_EQ(*h.get("CONTENT-TYPE"), std::string("a, b"));
  h.set("content-type", "c");
  EXPECT_EQ(h.getAll("content-type").size(), 1u);
}

namespace {
struct Order : ResourceClient {
  std::vector<std::string>* log;
  std::string name;
  Order(std::vector<std::string>* l, std::string n) : log(l), name(std::move(n)) {}
  void responseReceived(Resource&, const ResourceResponse&) override { log->push_back(name + ":response"); }
  void dataReceived(Resource&, ByteSpan) override { log->push_back(name + ":data"); }
  void loadFinished(Resource&) override { log->push_back(name + ":finished"); }
  void loadFailed(Resource&, LoadError e) override { log->push_back(name + ":failed" + std::to_string(static_cast<int>(e))); }
};

ResourceRequest req(std::string_view url) {
  ResourceRequest r;
  r.url = url::URL::parse(url);
  return r;
}

std::string tempDir() {
  std::string dir = std::filesystem::temp_directory_path().string() + "/loader_core_test_" + std::to_string(::getpid());
  std::filesystem::create_directories(dir);
  return dir;
}
}  // namespace

TEST(Loader, DeliveryIsAsyncAndOrdered) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  std::vector<std::string> log;
  Order c(&log, "a");
  fetcher.fetch(req("data:text/plain,hi"), &c);
  EXPECT_TRUE(log.empty());  // never synchronous, even for local schemes
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  loop.runUntilIdle(1);
  EXPECT_EQ(log.size(), 3u);
  EXPECT_EQ(log[0], std::string("a:response"));
  EXPECT_EQ(log[1], std::string("a:data"));
  EXPECT_EQ(log[2], std::string("a:finished"));
  EXPECT_TRUE(fetcher.isIdle());
  // Invalid URLs fail asynchronously too.
  ResourceRequest bad;
  fetcher.fetch(bad, &c);
  EXPECT_EQ(log.size(), 3u);
  loop.runUntilIdle(1);
  EXPECT_EQ(log.back(), std::string("a:failed") + std::to_string(static_cast<int>(LoadError::InvalidURL)));
}

TEST(Loader, SameUrlSharesOneResource) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  std::vector<std::string> log;
  Order a(&log, "a"), b(&log, "b"), late(&log, "late");
  auto r1 = fetcher.fetch(req("data:text/plain,shared"), &a);
  auto r2 = fetcher.fetch(req("data:text/plain,shared#frag"), &b);
  EXPECT_TRUE(r1.get() == r2.get());  // joined while in flight; the fragment is not part of the key
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  loop.runUntilIdle(1);
  EXPECT_EQ(std::count(log.begin(), log.end(), std::string("a:finished")), 1);
  EXPECT_EQ(std::count(log.begin(), log.end(), std::string("b:finished")), 1);
  // A later request is served from the memory cache, still asynchronously, and counts as in flight meanwhile.
  log.clear();
  auto r3 = fetcher.fetch(req("data:text/plain,shared"), &late);
  EXPECT_TRUE(r3.get() == r1.get());
  EXPECT_TRUE(log.empty());
  EXPECT_EQ(fetcher.inFlightCount(), 1u);
  loop.runUntilIdle(1);
  EXPECT_EQ(log.size(), 3u);
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  // Reload bypasses the cache and the sharing.
  ResourceRequest reload = req("data:text/plain,shared");
  reload.cache = CacheMode::Reload;
  auto r4 = fetcher.fetch(reload, nullptr);
  EXPECT_FALSE(r4.get() == r1.get());
  loop.runUntilIdle(1);
  // A removed client hears nothing.
  log.clear();
  auto r5 = fetcher.fetch(req("data:text/plain,other"), &a);
  r5->removeClient(&a);
  loop.runUntilIdle(1);
  EXPECT_TRUE(log.empty());
  EXPECT_TRUE(r5->isLoaded());
}

TEST(Loader, CancelSemantics) {
  EventLoop loop;
  std::vector<std::string> log;
  {
    ResourceFetcher fetcher(loop);
    Order a(&log, "a"), b(&log, "b");
    auto r = fetcher.fetch(req("data:text/plain,x"), &a);
    fetcher.fetch(req("data:text/plain,x"), &b);
    r->cancel();
    EXPECT_EQ(fetcher.inFlightCount(), 0u);
    EXPECT_EQ(log.size(), 2u);  // both sharers hear loadFailed(Cancelled)
    EXPECT_EQ(static_cast<int>(r->error()), static_cast<int>(LoadError::Cancelled));
    loop.runUntilIdle(1);
    EXPECT_EQ(log.size(), 2u);
    // Cancelled resources are not reused by later fetches.
    Order c(&log, "c");
    auto r2 = fetcher.fetch(req("data:text/plain,x"), &c);
    EXPECT_FALSE(r.get() == r2.get());
    fetcher.cancelAll();
    EXPECT_EQ(fetcher.inFlightCount(), 0u);
    EXPECT_EQ(log.back(), std::string("c:failed") + std::to_string(static_cast<int>(LoadError::Cancelled)));
    loop.runUntilIdle(1);
  }
  // Destroying a fetcher with loads pending is silent and leaves no task touching it.
  size_t before = log.size();
  {
    ResourceFetcher fetcher(loop);
    Order d(&log, "d");
    fetcher.fetch(req("data:text/plain,y"), &d);
  }
  loop.runUntilIdle(1);
  EXPECT_EQ(log.size(), before);
}

// Fetch main fetch + SRI §3.3.5: ResourceRequest::integrity is checked against the body; the SHA-2 digests are FIPS 180-4's.
TEST(Loader, VerifiesIntegrityMetadata) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  const std::string hello = "sha256-LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=";  // sha256("hello")
  auto with = [&](const std::string& integrity) {
    ResourceRequest r = req("data:text/plain,hello");
    r.integrity = integrity;
    return fetcher.fetchSync(r);
  };
  EXPECT_TRUE(with(hello)->isLoaded());
  EXPECT_TRUE(with("SHA-256-" + hello.substr(7))->isLoaded()) << "algorithm names are case-insensitive, sha-256- is accepted";
  EXPECT_TRUE(with("")->isLoaded());
  EXPECT_TRUE(with("md5-xxxx unknown")->isLoaded()) << "no valid token: no check";
  auto bad = with("sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");
  EXPECT_FALSE(bad->isLoaded());
  EXPECT_EQ(static_cast<int>(bad->error()), static_cast<int>(LoadError::IntegrityMismatch));
  // The strongest algorithm decides (SRI §3.3.4): a matching sha256 does not rescue a wrong sha512.
  EXPECT_FALSE(with(hello + " sha512-" + std::string(86, 'A') + "==")->isLoaded());
  // Asynchronously, the client sees loadFailed.
  Capture c;
  ResourceRequest r = req("data:text/plain,hello");
  r.integrity = "sha384-" + std::string(64, 'B');
  fetcher.fetch(r, &c);
  loop.runUntilIdle(1);
  EXPECT_TRUE(c.failed);
  EXPECT_EQ(static_cast<int>(c.error), static_cast<int>(LoadError::IntegrityMismatch));
  EXPECT_TRUE(c.body.empty());
}

TEST(Loader, FetchSyncAndPolicy) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  auto r = fetcher.fetchSync(req("data:text/html;charset=utf-8,%3Cb%3E"));
  EXPECT_TRUE(r->isLoaded());
  EXPECT_EQ(r->decodedText(), String::fromLatin1("<b>"));
  EXPECT_EQ(fetcher.inFlightCount(), 0u);
  EXPECT_TRUE(fetcher.fetchSync(req("file:///nonexistent/q"))->status() == Resource::Status::Failed);

  struct Deny : FetchPolicy {
    bool allowRequest(const ResourceRequest&) override { return false; }
  };
  fetcher.setPolicy(std::make_unique<Deny>());
  std::vector<std::string> log;
  Order c(&log, "c");
  fetcher.fetch(req("data:text/plain,z"), &c);
  loop.runUntilIdle(1);
  EXPECT_EQ(log.back(), std::string("c:failed") + std::to_string(static_cast<int>(LoadError::Blocked)));
  EXPECT_EQ(static_cast<int>(fetcher.fetchSync(req("data:text/plain,z"))->error()), static_cast<int>(LoadError::Blocked));
}

TEST(Loader, FileSchemeRules) {
  std::string dir = tempDir();
  ASSERT_OR_RETURN(writeTextFile(dir + "/page.html", "<p>x"));
  ASSERT_OR_RETURN(writeTextFile(dir + "/noext", "<!DOCTYPE html><p>"));
  ASSERT_OR_RETURN(writeTextFile(dir + "/a b.css", "p{}"));
  std::filesystem::create_directories(dir + "/sub");
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  auto load = [&](const std::string& url, const char* method = "GET") {
    ResourceRequest r = req(url);
    r.method = method;
    return fetcher.fetchSync(r);
  };
  auto page = load("file://" + dir + "/page.html");
  EXPECT_TRUE(page->isLoaded());
  EXPECT_EQ(page->response().mimeType, std::string("text/html"));
  EXPECT_EQ(page->response().status, 200);
  EXPECT_EQ(*page->response().headers.get("content-length"), std::string("4"));
  EXPECT_EQ(load("file://" + dir + "/noext")->response().mimeType, std::string("text/html"));
  auto css = load(url::URL::fromFilePath(dir + "/a b.css").serialize());
  EXPECT_TRUE(css->isLoaded());
  EXPECT_EQ(css->response().mimeType, std::string("text/css"));
  EXPECT_EQ(load("file://localhost" + dir + "/page.html")->isLoaded(), true);
  EXPECT_EQ(load("file://otherhost" + dir + "/page.html")->isLoaded(), false);
  // Missing file -> NotFound; directory -> failure; query and fragment are ignored.
  EXPECT_EQ(static_cast<int>(load("file://" + dir + "/missing.html")->error()), static_cast<int>(LoadError::NotFound));
  EXPECT_EQ(load("file://" + dir + "/sub")->status() == Resource::Status::Failed, true);
  EXPECT_EQ(load("file://" + dir + "/page.html?x=1#y")->isLoaded(), true);
  // Traversal: dot segments are normalised by the URL parser; an encoded slash after ".." must not escape.
  EXPECT_EQ(load("file://" + dir + "/sub/..%2fpage.html")->isLoaded(), false);
  EXPECT_EQ(load("file://" + dir + "/sub/%2e%2e/page.html")->isLoaded(), true);  // parser treats %2e%2e as ".."
  EXPECT_EQ(load("file://" + dir + "/page.html%00")->isLoaded(), false);
  // Methods: HEAD has no body, POST is refused.
  auto head = load("file://" + dir + "/page.html", "HEAD");
  EXPECT_TRUE(head->isLoaded());
  EXPECT_TRUE(head->dataSpan().empty());
  EXPECT_EQ(load("file://" + dir + "/page.html", "POST")->isLoaded(), false);
  std::filesystem::remove_all(dir);
}

TEST(Loader, DataAboutAndUnknownSchemes) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  auto d = fetcher.fetchSync(req("data:;base64,aGk="));
  EXPECT_TRUE(d->isLoaded());
  EXPECT_EQ(d->response().mimeType, std::string("text/plain"));
  EXPECT_EQ(d->response().charset, std::string("us-ascii"));
  EXPECT_EQ(d->dataSpan().size(), 2u);
  auto blank = fetcher.fetchSync(req("about:blank"));
  EXPECT_TRUE(blank->isLoaded());
  EXPECT_EQ(blank->response().mimeType, std::string("text/html"));
  EXPECT_TRUE(blank->dataSpan().empty());
  EXPECT_TRUE(fetcher.fetchSync(req("about:srcdoc"))->isLoaded());
  EXPECT_FALSE(fetcher.fetchSync(req("about:config"))->isLoaded());
  EXPECT_FALSE(fetcher.fetchSync(req("javascript:alert(1)"))->isLoaded());
  EXPECT_FALSE(fetcher.fetchSync(req("ftp://example.com/x"))->isLoaded());
}

TEST(Loader, BlobUrlsAreOriginScoped) {
  BlobRegistry& reg = BlobRegistry::instance();
  BlobData data;
  data.bytes = SharedBuffer::create(std::string_view("blobbytes"));
  data.mimeType = "text/plain;charset=utf-8";
  data.origin = "https://a.example";
  std::string u = reg.registerBlob(data);
  std::string u2 = reg.registerBlob(data);
  EXPECT_TRUE(u.rfind("blob:https://a.example/", 0) == 0);
  EXPECT_TRUE(u != u2);
  EXPECT_EQ(u.size(), std::string("blob:https://a.example/").size() + 36);
  EXPECT_EQ(u[u.size() - 22], '4');  // UUID version nibble

  EventLoop loop;
  ResourceFetcher fetcher(loop);
  ResourceRequest r = req(u + "#frag");
  r.origin = "https://a.example";
  auto ok = fetcher.fetchSync(r);
  ASSERT_OR_RETURN(ok->isLoaded());
  EXPECT_EQ(std::string(asStringView(ok->dataSpan())), std::string("blobbytes"));
  EXPECT_EQ(ok->response().mimeType, std::string("text/plain"));
  EXPECT_EQ(ok->response().charset, std::string("utf-8"));
  r.origin = "https://b.example";
  EXPECT_FALSE(fetcher.fetchSync(r)->isLoaded());  // other origins are refused
  EXPECT_TRUE(reg.lookup(u).has_value());

  reg.revoke(u + "#ignored");
  EXPECT_FALSE(reg.lookup(u).has_value());
  EXPECT_EQ(static_cast<int>(fetcher.fetchSync(req(u))->error()), static_cast<int>(LoadError::NotFound));
  BlobData opaque = data;
  opaque.origin = "";
  std::string n = reg.registerBlob(opaque);
  EXPECT_TRUE(n.rfind("blob:null/", 0) == 0);
  reg.revokeAllForOrigin("https://a.example");
  EXPECT_FALSE(reg.lookup(u2).has_value());
  EXPECT_TRUE(reg.lookup(n, "null").has_value());
  reg.revokeAllForOrigin("null");
}

TEST(MemoryCacheTest, LruEvictionAndModes) {
  MemoryCache cache;
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  auto a = fetcher.fetchSync(req("data:text/plain,aaaa"));
  auto b = fetcher.fetchSync(req("data:text/plain,bbbb"));
  auto c = fetcher.fetchSync(req("data:text/plain,cccc"));
  fetcher.cache().clear();
  cache.setCapacityBytes(8);
  cache.store(a->request().url, a, 0);
  cache.store(b->request().url, b, 0);
  bool reval = true;
  EXPECT_TRUE(cache.lookup(a->request().url, CacheMode::Default, reval).get() == a.get());  // touch a: b is now oldest
  EXPECT_FALSE(reval);
  cache.store(c->request().url, c, 0);
  EXPECT_TRUE(cache.contains(a->request().url));
  EXPECT_FALSE(cache.contains(b->request().url));
  EXPECT_EQ(cache.totalBytes(), 8u);
  cache.store(a->request().url, a, 1);  // replacing does not double count
  EXPECT_EQ(cache.totalBytes(), 8u);
  EXPECT_FALSE(cache.lookup(a->request().url, CacheMode::NoStore, reval));
  EXPECT_FALSE(cache.lookup(a->request().url, CacheMode::Reload, reval));
  EXPECT_TRUE(cache.lookup(a->request().url, CacheMode::NoCache, reval));
  EXPECT_TRUE(reval);
  cache.store(a->request().url, a, 1, 5);  // fresh until t=5
  EXPECT_TRUE(cache.lookup(a->request().url, CacheMode::Default, reval, 4));
  EXPECT_FALSE(reval);
  EXPECT_TRUE(cache.lookup(a->request().url, CacheMode::Default, reval, 6));
  EXPECT_TRUE(reval);
  EXPECT_TRUE(cache.lookup(a->request().url, CacheMode::ForceCache, reval, 6));
  EXPECT_FALSE(reval);
  cache.remove(a->request().url);
  EXPECT_EQ(cache.size(), 1u);
}

TEST(Loader, OnlyIfCachedMissIsNetworkError) {
  EventLoop loop;
  ResourceFetcher fetcher(loop);
  std::vector<std::string> log;
  Order c(&log, "c");
  ResourceRequest r = req("data:text/plain,q");
  r.cache = CacheMode::OnlyIfCached;
  fetcher.fetch(r, &c);
  loop.runUntilIdle(1);
  EXPECT_EQ(log.back(), std::string("c:failed") + std::to_string(static_cast<int>(LoadError::NetworkError)));
}
