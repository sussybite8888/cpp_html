#include "base/event_loop.h"
#include "base/file.h"
#include "framework/test.h"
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
