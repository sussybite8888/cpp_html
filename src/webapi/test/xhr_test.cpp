// webapi_unit: XMLHttpRequest (XHR Standard): the state machine and its events, request bodies and upload events,
// response types, synchronous mode, abort/timeout/error handling, CORS and credentials, re-entrancy and hostile input.
// The HTTP cases run against tools/http_test_server.py (routes: tests/http_routes/webapi-fetch-xhr.py); the
// JS-visible behaviour is in tests/bindings/fetch/xhr_*.js and http_xhr.js.
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/xhr/xml_http_request.h"

using namespace web;
using namespace web::webapi;

namespace {

class Host final : public dom::DocumentHost {
 public:
  Host() : fetcher_(loop_) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return nullptr; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return String("test"); }

 private:
  EventLoop loop_;
  loader::ResourceFetcher fetcher_;
};

#ifdef CPP_HTML_ENABLE_CURL
// tools/http_test_server.py as a child process; its stdin pipe keeps it alive.
struct ServerProcess {
  pid_t pid = -1;
  int stdinFd = -1;
  int port = 0;
  ServerProcess() {
    signal(SIGPIPE, SIG_IGN);
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return;
    std::string script = std::string(CPP_HTML_SOURCE_DIR) + "/tools/http_test_server.py";
    const char* py = std::getenv("CPP_HTML_PYTHON");
    std::vector<std::string> args = {py ? py : "python3", "-I", script, "--port", "0"};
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
  std::string origin(const char* host = "127.0.0.1") const { return "http://" + std::string(host) + ":" + std::to_string(port); }
};
#endif

// A document whose URL is `url` over a Host with a loop and a fetcher.
struct Env {
  explicit Env(const std::string& url = "https://example.com/page") {
    doc = dom::Document::createHTML(url::URL::parse(std::string_view(url)));
    doc->setHost(&host);
  }
  ~Env() { doc->setHost(nullptr); }
  dom::ExecutionContext& ctx() { return *doc; }
  // Runs the loop until `done()` or ten seconds pass.
  template <class F>
  bool runUntil(F done, double seconds = 10) {
    double deadline = host.eventLoop().now() + seconds;
    while (!done() && host.eventLoop().now() < deadline) {
      if (host.eventLoop().runReadyTasks() == 0) host.eventLoop().waitForWork(0.02);
    }
    return done();
  }
  RefPtr<Promise> settle(RefPtr<Promise> p) {
    runUntil([&] { return !p->isPending(); });
    return p;
  }
  Host host;
  RefPtr<dom::Document> doc;
};


using State = XMLHttpRequest::State;

// Records the events an XHR (and its upload object) dispatches, in order, as "type" / "upload.type" / "rsN".
struct Recorder {
  explicit Recorder(XMLHttpRequest& xhr) : x(&xhr) {
    for (const char* t : {"loadstart", "progress", "abort", "error", "load", "timeout", "loadend"}) {
      xhr.addEventListener(AtomicString(t), adoptRef(new dom::NativeEventListener([this, t](dom::Event&) { events.push_back(t); })), false);
      xhr.upload().addEventListener(AtomicString(t), adoptRef(new dom::NativeEventListener([this, t](dom::Event&) { events.push_back(std::string("upload.") + t); })), false);
    }
    xhr.addEventListener(AtomicString("readystatechange"), adoptRef(new dom::NativeEventListener([this](dom::Event&) { events.push_back("rs" + std::to_string(x->readyState())); })), false);
  }
  std::string joined() const {
    std::string out;
    for (const std::string& e : events) out += (out.empty() ? "" : ",") + e;
    return out;
  }
  XMLHttpRequest* x;
  std::vector<std::string> events;
};

#ifdef CPP_HTML_ENABLE_CURL
ServerProcess& server() {
  static ServerProcess s;
  return s;
}

struct Fixture {
  Fixture() : env(server().origin() + "/fx/page.html") {}
  std::string url(const std::string& path) { return server().origin() + path; }
  // Opens, sends and runs to loadend; returns the recorder's event string.
  std::string run(XMLHttpRequest& x, Recorder& rec, const std::string& method, const std::string& path, const std::optional<XMLHttpRequestBodyVariant>& body = std::nullopt) {
    ExceptionState es;
    x.open(method, String::fromUtf8(url(path)), es);
    EXPECT_FALSE(es.hadException());
    rec.events.clear();
    x.send(body, es);
    EXPECT_FALSE(es.hadException());
    env.runUntil([&] { return x.readyState() == 4 || x.readyState() == 0; });
    env.host.eventLoop().runReadyTasks();
    return rec.joined();
  }
  Env env;
};
#endif

}  // namespace

// --- API shape and state errors ---------------------------------------------------------------------------------------

TEST(Xhr, InitialStateAndAccessors) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  EXPECT_EQ(x->readyState(), 0);
  EXPECT_EQ(x->status(), 0);
  EXPECT_EQ(x->statusText(), std::string(""));
  EXPECT_EQ(x->timeout(), 0u);
  EXPECT_FALSE(x->withCredentials());
  EXPECT_TRUE(x->responseType() == XMLHttpRequestResponseType::Empty);
  EXPECT_EQ(x->responseText(es), String(""));
  EXPECT_TRUE(x->responseXML(es) == nullptr);
  EXPECT_EQ(x->responseURL(), String(""));
  EXPECT_EQ(x->getAllResponseHeaders(), std::string(""));
  EXPECT_FALSE(x->getResponseHeader("a").has_value());
  EXPECT_TRUE(&x->upload() == &x->upload());
  EXPECT_FALSE(x->hasPendingActivity());
  EXPECT_FALSE(es.hadException());
}

TEST(Xhr, OpenValidation) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  x->open("a b", "data:,", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  x->open("GET", "http://", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  for (const char* m : {"CONNECT", "trace", "TrAcK"}) {
    x->open(m, "data:,", es);
    EXPECT_TRUE(es.kind() == ExceptionState::Kind::SecurityError) << m;
    es.clear();
  }
  EXPECT_EQ(x->readyState(), 0);
  x->open("post", "data:,", es);
  EXPECT_EQ(x->readyState(), 1);
  x->setTimeout(100, es);
  x->open("GET", "data:,", false, std::nullopt, std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidAccessError);  // sync with a timeout, in a window
  es.clear();
  x->setTimeout(0, es);
  x->setResponseType(XMLHttpRequestResponseType::Json, es);
  x->open("GET", "data:,", false, std::nullopt, std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidAccessError);  // sync with a response type
}

TEST(Xhr, StateErrors) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  x->setRequestHeader("a", "b", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  x->send(std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  x->open("POST", "data:,", es);
  x->setRequestHeader("a b", "v", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  x->setRequestHeader("a", "v\nw", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  x->setRequestHeader("Host", "ignored", es);
  EXPECT_FALSE(es.hadException());
  x->send(XMLHttpRequestBodyVariant(String("b")), es);
  EXPECT_FALSE(es.hadException());
  x->send(std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  x->setWithCredentials(true, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  x->abort();
  EXPECT_EQ(x->readyState(), 0);
  x->overrideMimeType("text/plain", es);
  EXPECT_FALSE(es.hadException());
}

TEST(Xhr, DataUrlAsyncEventOrder) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  Recorder rec(*x);
  x->open("GET", "data:text/plain;charset=utf-8,hello", es);
  EXPECT_EQ(rec.joined(), std::string("rs1"));
  x->send(std::nullopt, es);
  EXPECT_TRUE(x->hasPendingActivity());
  env.runUntil([&] { return x->readyState() == 4; });
  EXPECT_EQ(rec.joined(), std::string("rs1,loadstart,rs2,rs3,progress,rs4,load,loadend"));
  EXPECT_EQ(x->status(), 200);
  EXPECT_EQ(x->responseText(es), String("hello"));
  EXPECT_FALSE(x->hasPendingActivity());
  EXPECT_EQ(x->getResponseHeader("Content-Type").value_or(""), std::string("text/plain;charset=utf-8"));
  EXPECT_EQ(x->getAllResponseHeaders(), std::string("content-length: 5\r\ncontent-type: text/plain;charset=utf-8\r\n"));
}

TEST(Xhr, ErrorsAbortAndReentrancy) {
  Env env;
  ExceptionState es;
  {  // network error: file: from a page
    auto x = XMLHttpRequest::create(env.ctx(), es);
    Recorder rec(*x);
    x->open("GET", "file:///etc/hosts", es);
    x->send(std::nullopt, es);
    env.runUntil([&] { return x->readyState() == 4; });
    EXPECT_EQ(rec.joined(), std::string("rs1,loadstart,rs4,error,loadend"));
    EXPECT_EQ(x->status(), 0);
  }
  {  // abort right after send: abort + loadend, back to UNSENT, no load
    auto x = XMLHttpRequest::create(env.ctx(), es);
    Recorder rec(*x);
    x->open("GET", "data:,x", es);
    x->send(std::nullopt, es);
    x->abort();
    env.host.eventLoop().runReadyTasks();
    EXPECT_EQ(rec.joined(), std::string("rs1,loadstart,rs4,abort,loadend"));
    EXPECT_EQ(x->readyState(), 0);
  }
  {  // abort from a readystatechange handler stops the remaining events
    auto x = XMLHttpRequest::create(env.ctx(), es);
    std::vector<std::string> log;
    x->addEventListener(AtomicString("readystatechange"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
      log.push_back("rs" + std::to_string(x->readyState()));
      if (x->readyState() == 2) x->abort();
    })), false);
    x->addEventListener(AtomicString("load"), adoptRef(new dom::NativeEventListener([&](dom::Event&) { log.push_back("load"); })), false);
    x->addEventListener(AtomicString("abort"), adoptRef(new dom::NativeEventListener([&](dom::Event&) { log.push_back("abort"); })), false);
    x->open("GET", "data:,x", es);
    x->send(std::nullopt, es);
    env.host.eventLoop().runReadyTasks();
    std::string joined;
    for (auto& e : log) joined += e + ",";
    EXPECT_EQ(joined, std::string("rs1,rs2,rs4,abort,"));
  }
  {  // abort() from the readystatechange(4) handler ends the sequence: no load, no loadend, final state UNSENT
    auto x = XMLHttpRequest::create(env.ctx(), es);
    std::vector<std::string> log;
    x->addEventListener(AtomicString("readystatechange"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
      log.push_back("rs" + std::to_string(x->readyState()));
      if (x->readyState() == 4) x->abort();
    })), false);
    for (const char* t : {"load", "loadend", "abort"})
      x->addEventListener(AtomicString(t), adoptRef(new dom::NativeEventListener([&, t](dom::Event&) { log.push_back(t); })), false);
    x->open("GET", "data:,x", es);
    x->send(std::nullopt, es);
    env.host.eventLoop().runReadyTasks();
    std::string joined;
    for (auto& e : log) joined += e + ",";
    EXPECT_EQ(joined, std::string("rs1,rs2,rs3,rs4,"));
    EXPECT_EQ(x->readyState(), 0);
  }
  {  // open() from a loadstart handler re-arms the object; the old request's events stop
    auto x = XMLHttpRequest::create(env.ctx(), es);
    int loads = 0;
    x->addEventListener(AtomicString("loadstart"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
      ExceptionState inner;
      x->open("GET", "data:,second", inner);
    })), false);
    x->addEventListener(AtomicString("load"), adoptRef(new dom::NativeEventListener([&](dom::Event&) { ++loads; })), false);
    x->open("GET", "data:,first", es);
    x->send(std::nullopt, es);
    env.host.eventLoop().runReadyTasks();
    EXPECT_EQ(loads, 0);
    EXPECT_EQ(x->readyState(), 1);
  }
  {  // the context dies while a request is pending
    Env other;
    auto x = XMLHttpRequest::create(other.ctx(), es);
    Recorder rec(*x);
    x->open("GET", "data:,x", es);
    x->send(std::nullopt, es);
    other.doc->notifyContextDestroyed();
    other.host.eventLoop().runReadyTasks();
    EXPECT_EQ(rec.joined(), std::string("rs1,loadstart"));
    EXPECT_FALSE(x->hasPendingActivity());
  }
}

TEST(Xhr, ResponseTypesOverDataUrls) {
  Env env;
  ExceptionState es;
  auto load = [&](const char* url, XMLHttpRequestResponseType type) {
    auto x = XMLHttpRequest::create(env.ctx(), es);
    x->open("GET", url, es);
    x->setResponseType(type, es);
    x->send(std::nullopt, es);
    env.runUntil([&] { return x->readyState() == 4; });
    return x;
  };
  using Kind = XMLHttpRequest::ResponseValue::Kind;
  auto text = load("data:text/plain;charset=utf-8,h%C3%A9", XMLHttpRequestResponseType::Text);
  EXPECT_EQ(text->response(es).text, String::fromUtf8("hé"));
  auto buffer = load("data:application/octet-stream;base64,AAEC", XMLHttpRequestResponseType::ArrayBuffer);
  auto value = buffer->response(es);
  EXPECT_TRUE(value.kind == Kind::ArrayBuffer);
  EXPECT_EQ(value.bytes, (Bytes{0, 1, 2}));
  buffer->responseText(es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  auto blob = load("data:text/x-t,abc", XMLHttpRequestResponseType::Blob);
  auto bv = blob->response(es);
  ASSERT_TRUE(bv.kind == Kind::Blob);
  EXPECT_EQ(bv.blob->type(), String("text/x-t"));
  EXPECT_EQ(bv.blob->size(), 3u);
  auto json = load("data:application/json,{\"a\":1}", XMLHttpRequestResponseType::Json);
  EXPECT_TRUE(json->response(es).kind == Kind::Json);
  EXPECT_EQ(json->response(es).text, String("{\"a\":1}"));
  auto emptyJson = load("data:application/json,", XMLHttpRequestResponseType::Json);
  EXPECT_TRUE(emptyJson->response(es).kind == Kind::Null);
  auto html = load("data:text/html,<!doctype html><title>t</title><p id=p>x</p>", XMLHttpRequestResponseType::Document);
  ASSERT_TRUE(html->responseXML(es) != nullptr);
  EXPECT_TRUE(html->responseXML(es)->isHTMLDocument());
  auto xml = load("data:application/xml,<r><a/></r>", XMLHttpRequestResponseType::Document);
  ASSERT_TRUE(xml->responseXML(es) != nullptr);
  EXPECT_TRUE(xml->responseXML(es)->isXMLDocument());
  EXPECT_TRUE(load("data:application/xml,<r><a></r>", XMLHttpRequestResponseType::Document)->responseXML(es) == nullptr);
  EXPECT_TRUE(load("data:text/plain,x", XMLHttpRequestResponseType::Document)->responseXML(es) == nullptr);
  auto defaultXml = load("data:application/xml,<r/>", XMLHttpRequestResponseType::Empty);
  EXPECT_TRUE(defaultXml->responseXML(es) != nullptr);
  EXPECT_TRUE(load("data:text/html,<p>", XMLHttpRequestResponseType::Empty)->responseXML(es) == nullptr);
}

TEST(Xhr, OverrideMimeTypeCharsetAndType) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  x->open("GET", "data:text/plain;charset=utf-8,h%C3%A9", es);
  x->overrideMimeType("text/plain; charset=iso-8859-1", es);
  x->send(std::nullopt, es);
  env.runUntil([&] { return x->readyState() == 4; });
  EXPECT_EQ(x->responseText(es), String(StringView(u"h\u00C3\u00A9")));
  x->overrideMimeType("text/html", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);  // DONE
}

TEST(Xhr, DetachedDocumentCannotOpenOrSend) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  x->open("GET", "data:,x", es);
  ASSERT_FALSE(es.hadException());
  env.doc->notifyContextDestroyed();
  x->send(std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  x->open("GET", "data:,y", es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
}

TEST(Xhr, SyncDataUrlAndErrors) {
  Env env;
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  Recorder rec(*x);
  x->open("GET", "data:text/plain,sync", false, std::nullopt, std::nullopt, es);
  rec.events.clear();
  x->send(std::nullopt, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(x->readyState(), 4);
  EXPECT_EQ(x->responseText(es), String("sync"));
  EXPECT_EQ(rec.joined(), std::string("rs4,load,loadend"));
  auto bad = XMLHttpRequest::create(env.ctx(), es);
  bad->open("POST", "data:,", false, std::nullopt, std::nullopt, es);
  bad->send(XMLHttpRequestBodyVariant(String("x")), es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NetworkError);
  EXPECT_EQ(bad->readyState(), 4);
  es.clear();
  auto file = XMLHttpRequest::create(env.ctx(), es);
  file->open("GET", "file:///etc/hosts", false, std::nullopt, std::nullopt, es);
  file->send(std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NetworkError);
}

TEST(Xhr, HostileInputNeverCrashes) {
  Env env;
  for (int i = 0; i < 256; ++i) {
    ExceptionState es;
    auto x = XMLHttpRequest::create(env.ctx(), es);
    std::string method = "M";
    method += static_cast<char>(i);
    x->open(method, String::fromUtf8("data:,x" + std::string(1, static_cast<char>(i))), es);
    es.clear();
    x->open("GET", "data:,", es);
    x->setRequestHeader(std::string("h") + static_cast<char>(i), std::string(1, static_cast<char>(i)), es);
    es.clear();
    x->overrideMimeType(String::fromUtf8(std::string(1, static_cast<char>(i)) + "/x;;;=="), es);
    es.clear();
    x->send(std::nullopt, es);
    x->getResponseHeader(std::string(1, static_cast<char>(i)));
    x->abort();
  }
  ExceptionState es;
  auto x = XMLHttpRequest::create(env.ctx(), es);
  x->open("POST", "data:,", es);
  x->send(XMLHttpRequestBodyVariant(Bytes(100000, 'z')), es);
  env.host.eventLoop().runReadyTasks();
  // documents as bodies
  auto doc = dom::Document::createHTML();
  auto y = XMLHttpRequest::create(env.ctx(), es);
  y->open("POST", "data:,", es);
  y->send(XMLHttpRequestBodyVariant(doc), es);
  EXPECT_FALSE(es.hadException());
}

#ifdef CPP_HTML_ENABLE_CURL

TEST(XhrHttp, GetPostAndUploadEvents) {
  ASSERT_TRUE(server().port > 0) << "python3 tools/http_test_server.py did not start";
  Fixture f;
  ExceptionState es;
  auto x = XMLHttpRequest::create(f.env.ctx(), es);
  Recorder rec(*x);
  EXPECT_EQ(f.run(*x, rec, "GET", "/hello"), std::string("rs1,loadstart,rs2,rs3,progress,rs4,load,loadend").substr(4));
  EXPECT_EQ(x->responseText(es), String("hello"));
  EXPECT_EQ(x->responseURL(), String::fromUtf8(f.url("/hello")));
  EXPECT_EQ(x->getResponseHeader("content-length").value_or(""), std::string("5"));

  auto p = XMLHttpRequest::create(f.env.ctx(), es);
  Recorder prec(*p);
  std::string events = f.run(*p, prec, "POST", "/fx/upload", XMLHttpRequestBodyVariant(String("12345678")));
  EXPECT_EQ(events, std::string("loadstart,upload.loadstart,upload.progress,upload.load,upload.loadend,rs2,rs3,progress,rs4,load,loadend"));
  const std::string reply = p->responseText(es).toUtf8();
  EXPECT_TRUE(reply.find("\"length\": 8") != std::string::npos) << reply;
}

TEST(XhrHttp, ErrorsTimeoutAbortAndRedirects) {
  ASSERT_TRUE(server().port > 0);
  Fixture f;
  ExceptionState es;
  {
    auto x = XMLHttpRequest::create(f.env.ctx(), es);
    Recorder rec(*x);
    EXPECT_EQ(f.run(*x, rec, "GET", "/fx/status?code=404"), std::string("loadstart,rs2,rs3,progress,rs4,load,loadend"));
    EXPECT_EQ(x->status(), 404);
    EXPECT_EQ(x->statusText(), std::string("Not Found"));
  }
  {
    auto x = XMLHttpRequest::create(f.env.ctx(), es);
    Recorder rec(*x);
    x->open("GET", String::fromUtf8(f.url("/slow?ms=1500")), es);
    x->setTimeout(150, es);
    rec.events.clear();
    x->send(std::nullopt, es);
    f.env.runUntil([&] { return x->readyState() == 4; });
    EXPECT_EQ(rec.joined(), std::string("loadstart,rs4,timeout,loadend"));
    EXPECT_EQ(x->status(), 0);
  }
  {
    auto x = XMLHttpRequest::create(f.env.ctx(), es);
    Recorder rec(*x);
    EXPECT_EQ(f.run(*x, rec, "GET", "/redirect?to=/hello&code=302"), std::string("loadstart,rs2,rs3,progress,rs4,load,loadend"));
    EXPECT_EQ(x->responseURL(), String::fromUtf8(f.url("/hello")));
    EXPECT_EQ(f.run(*x, rec, "GET", "/redirect-loop"), std::string("loadstart,rs4,error,loadend"));
    // The response head and the bytes that did arrive are delivered as they come (the load is incremental), then the error.
    EXPECT_EQ(f.run(*x, rec, "GET", "/truncated"), std::string("loadstart,rs2,rs3,progress,rs4,error,loadend"));
  }
  {
    auto x = XMLHttpRequest::create(f.env.ctx(), es);
    Recorder rec(*x);
    x->open("GET", String::fromUtf8(f.url("/hello")), es);
    x->send(std::nullopt, es);
    x->abort();
    f.env.host.eventLoop().runReadyTasks();
    EXPECT_EQ(x->readyState(), 0);
  }
}

TEST(XhrHttp, CorsAndCredentials) {
  ASSERT_TRUE(server().port > 0);
  Fixture f;
  ExceptionState es;
  const std::string other = server().origin("localhost");
  auto x = XMLHttpRequest::create(f.env.ctx(), es);
  Recorder rec(*x);
  auto runOther = [&](const std::string& path, bool credentials = false) {
    x = XMLHttpRequest::create(f.env.ctx(), es);
    rec.x = x.get();
    Recorder r(*x);
    x->open("GET", String::fromUtf8(other + path), es);
    if (credentials) x->setWithCredentials(true, es);
    x->send(std::nullopt, es);
    f.env.runUntil([&] { return x->readyState() == 4; });
    return r.joined();
  };
  EXPECT_TRUE(runOther("/cors").find("load") != std::string::npos);
  EXPECT_EQ(x->responseText(es), String("cors-body"));
  EXPECT_FALSE(x->getResponseHeader("x-secret").has_value());
  EXPECT_TRUE(x->getResponseHeader("content-type").has_value());
  runOther("/cors?expose=X-Secret");
  EXPECT_EQ(x->getResponseHeader("x-secret").value_or(""), std::string("1"));
  EXPECT_TRUE(runOther("/cors?acao=").find("error") != std::string::npos);
  EXPECT_EQ(x->status(), 0);
  EXPECT_TRUE(runOther("/cors?acao=*", true).find("error") != std::string::npos);
  runOther("/cors?acac=true", true);
  EXPECT_EQ(x->status(), 200);
}

TEST(XhrHttp, SyncOverHttp) {
  ASSERT_TRUE(server().port > 0);
  Fixture f;
  ExceptionState es;
  auto x = XMLHttpRequest::create(f.env.ctx(), es);
  x->open("GET", String::fromUtf8(f.url("/hello")), false, std::nullopt, std::nullopt, es);
  x->send(std::nullopt, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(x->responseText(es), String("hello"));
  auto down = XMLHttpRequest::create(f.env.ctx(), es);
  down->open("GET", "http://127.0.0.1:1/", false, std::nullopt, std::nullopt, es);
  down->send(std::nullopt, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NetworkError);
  es.clear();
  auto auth = XMLHttpRequest::create(f.env.ctx(), es);
  auth->open("GET", String::fromUtf8(f.url("/fx/auth")), false, String("user"), String("p w"), es);
  auth->send(std::nullopt, es);
  EXPECT_EQ(auth->responseText(es), String("user:p w"));
}

#endif  // CPP_HTML_ENABLE_CURL
