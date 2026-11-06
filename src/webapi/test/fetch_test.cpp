// webapi_unit: Headers, Body, Request, Response, fetch() and sendBeacon (Fetch Standard §5, Beacon §3), the HTTP cases
// against tools/http_test_server.py (routes: tests/http_routes/webapi-fetch-xhr.py). The JS-visible behaviour is in
// tests/bindings/fetch/*.js; these tests cover the C++ API, hostile input and the paths script cannot reach.
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/fetch/fetch.h"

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

std::string str(const Bytes& b) { return std::string(b.begin(), b.end()); }
Bytes bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }
RefPtr<Response> responseOf(Promise& p) {
  const auto* ref = std::get_if<WrappableRef>(&p.value());
  return ref ? RefPtr<Response>(static_cast<Response*>(ref->object)) : nullptr;
}
std::string textOf(Env& env, Response& r) {
  RefPtr<Promise> p = env.settle(r.text());
  const auto* s = std::get_if<String>(&p->value());
  return s ? s->toUtf8() : std::string("<rejected>");
}

#ifdef CPP_HTML_ENABLE_CURL
// Global so every test shares one server process (started on first use).
ServerProcess& server() {
  static ServerProcess s;
  return s;
}
#endif

bool rejectedWith(Promise& p, ExceptionState::Kind kind) { return p.state() == Promise::State::Rejected && p.rejection().kind == kind; }

}  // namespace

// --- Headers -----------------------------------------------------------------------------------------------------

TEST(FetchHeaders, ListOperationsAndCombining) {
  Env env;
  ExceptionState es;
  auto h = Headers::create(env.ctx(), std::nullopt, es);
  h->append("X-A", "1", es);
  h->append("x-a", "2", es);
  h->append("B", " v \t", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(*h->get("X-a", es), std::string("1, 2"));
  EXPECT_EQ(*h->get("b", es), std::string("v"));
  EXPECT_TRUE(h->has("B", es));
  h->set("x-a", "only", es);
  EXPECT_EQ(*h->get("X-A", es), std::string("only"));
  h->remove("b", es);
  EXPECT_FALSE(h->has("b", es));
  h->remove("never-there", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_FALSE(h->get("missing", es).has_value());
}

TEST(FetchHeaders, ValidationRejectsWithTypeError) {
  Env env;
  for (const std::string& bad : {std::string(""), std::string("a b"), std::string("a:b"), std::string("a(b"), std::string("\xC3\xA9"),
                                 std::string("a\n"), std::string("a\0b", 3)}) {
    ExceptionState es;
    auto h = Headers::create(env.ctx(), std::nullopt, es);
    h->append(bad, "v", es);
    EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError) << bad;
  }
  for (std::string badValue : {std::string("a\nb"), std::string("a\rb"), std::string("a\0b", 3)}) {
    ExceptionState es;
    auto h = Headers::create(env.ctx(), std::nullopt, es);
    h->append("name", badValue, es);
    EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  }
  ExceptionState es;
  auto h = Headers::create(env.ctx(), std::nullopt, es);
  h->get("bad name", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  h->has("", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  h->remove("a b", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
}

TEST(FetchHeaders, InitSequenceAndRecord) {
  Env env;
  ExceptionState es;
  auto fromSequence = Headers::create(env.ctx(), HeadersInit(std::vector<std::vector<std::string>>{{"a", "1"}, {"b", "2"}}), es);
  EXPECT_EQ(*fromSequence->get("b", es), std::string("2"));
  auto fromRecord = Headers::create(env.ctx(), HeadersInit(std::vector<std::pair<String, std::string>>{{"X", "y"}}), es);
  EXPECT_EQ(*fromRecord->get("x", es), std::string("y"));
  EXPECT_FALSE(es.hadException());
  auto badPair = Headers::create(env.ctx(), HeadersInit(std::vector<std::vector<std::string>>{{"only-name"}}), es);
  EXPECT_TRUE(badPair == nullptr);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  auto three = Headers::create(env.ctx(), HeadersInit(std::vector<std::vector<std::string>>{{"a", "b", "c"}}), es);
  EXPECT_TRUE(three == nullptr);
}

TEST(FetchHeaders, SortedCombinedIterationIsLive) {
  Env env;
  ExceptionState es;
  auto h = Headers::create(env.ctx(), std::nullopt, es);
  h->append("b", "2", es);
  h->append("A", "1", es);
  h->append("b", "3", es);
  h->append("Set-Cookie", "x=1", es);
  h->append("set-cookie", "y=2", es);
  ASSERT_EQ(h->pairCount(), 4u);
  EXPECT_EQ(h->pairAt(0).first, std::string("a"));
  EXPECT_EQ(h->pairAt(1).second, std::string("2, 3"));
  EXPECT_EQ(h->pairAt(2).first, std::string("set-cookie"));
  EXPECT_EQ(h->pairAt(3).second, std::string("y=2"));
  EXPECT_EQ(h->getSetCookie().size(), 2u);
  h->append("aa", "x", es);  // the cache must notice the mutation
  EXPECT_EQ(h->pairCount(), 5u);
  EXPECT_EQ(h->pairAt(1).first, std::string("aa"));
  EXPECT_EQ(h->pairAt(99).first, std::string(""));
}

TEST(FetchHeaders, GuardsFilterAndRefuse) {
  auto request = Headers::create(Headers::Guard::Request, {});
  ExceptionState es;
  for (const char* forbidden : {"Host", "cookie", "Content-Length", "Sec-Fetch-Mode", "Proxy-Authorization", "Origin", "Referer", "Date", "TE", "Upgrade", "Via"})
    request->append(forbidden, "v", es);
  EXPECT_EQ(request->pairCount(), 0u);
  request->append("X-Http-Method-Override", "TRACK", es);
  request->append("X-Http-Method-Override", "get , delete", es);
  EXPECT_EQ(request->pairCount(), 1u);
  EXPECT_FALSE(es.hadException());

  auto response = Headers::create(Headers::Guard::Response, {});
  response->append("Set-Cookie", "a=b", es);
  response->append("set-cookie2", "a=b", es);
  response->append("x", "y", es);
  EXPECT_EQ(response->pairCount(), 1u);

  auto noCors = Headers::create(Headers::Guard::RequestNoCors, {});
  noCors->append("Accept", "text/html", es);
  noCors->append("X-Custom", "v", es);
  noCors->append("Content-Type", "application/json", es);
  noCors->append("Content-Type", "text/plain", es);
  EXPECT_EQ(noCors->pairCount(), 2u);
  noCors->append("Accept", std::string(200, 'a'), es);  // combined value too long for the safelist
  EXPECT_EQ(*noCors->get("accept", es), std::string("text/html"));
  noCors->remove("X-Custom", es);
  EXPECT_FALSE(es.hadException());

  auto immutable = Headers::create(Headers::Guard::Immutable, {});
  immutable->append("a", "b", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  immutable->set("a", "b", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  immutable->remove("a", es);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
}

TEST(FetchHeaders, HostileNamesAndValuesNeverCrash) {
  Env env;
  ExceptionState es;
  auto h = Headers::create(env.ctx(), std::nullopt, es);
  std::string name = "x-";
  for (int i = 0; i < 256; ++i) {
    std::string n = name + static_cast<char>(i), v(1, static_cast<char>(i));
    ExceptionState inner;
    h->append(n, v, inner);
    h->set(n, v + v, inner);
    h->get(n, inner);
    h->has(n, inner);
    h->remove(n, inner);
  }
  std::string big(100000, 'v');
  h->append("big", big, es);
  EXPECT_EQ(h->get("big", es)->size(), 100000u);
}

// --- Body: extraction and consumption -------------------------------------------------------------------------------

TEST(FetchBody, ExtractTypes) {
  String type;
  BodyBuffer text = extractBody(BodyInit(String::fromUtf8("héllo")), &type);
  EXPECT_EQ(str(text.bytes()), std::string("h\xC3\xA9llo"));
  EXPECT_EQ(type, String("text/plain;charset=UTF-8"));
  BodyBuffer lone = extractBody(BodyInit(String(StringView(u"\xD800"))), &type);
  EXPECT_EQ(lone.bytes().size(), 3u);  // U+FFFD
  BodyBuffer buffer = extractBody(BodyInit(Bytes{1, 2, 3}), &type);
  EXPECT_TRUE(type.isNull() || type.isEmpty());
  EXPECT_EQ(buffer.length(), 3u);
  BodyBuffer blob = extractBody(BodyInit(Blob::create({String("b")}, {String("X/Y")})), &type);
  EXPECT_EQ(type, String("x/y"));
  EXPECT_EQ(blob.length(), 1u);
  Env paramsEnv;
  ExceptionState paramsError;
  auto params = URLSearchParams::create(paramsEnv.ctx(), String::fromUtf8("a=b c&d=é"), paramsError);
  BodyBuffer form = extractBody(BodyInit(params), &type);
  EXPECT_EQ(str(form.bytes()), std::string("a=b+c&d=%C3%A9"));
  EXPECT_EQ(type, String("application/x-www-form-urlencoded;charset=UTF-8"));
  auto data = FormData::create();
  data->append("k", "v");
  BodyBuffer multipart = extractBody(BodyInit(data), &type);
  EXPECT_TRUE(type.toUtf8().rfind("multipart/form-data; boundary=", 0) == 0);
  EXPECT_TRUE(str(multipart.bytes()).find("name=\"k\"") != std::string::npos);
  EXPECT_TRUE(extractBody(BodyInit(std::monostate()), &type).isNull());
}

TEST(FetchBody, ConsumeOnceAndTypes) {
  Env env;
  BodyBuffer body;
  body.source = bytes("{\"a\":[1,2,{\"b\":null}],\"c\":\"\xC3\xA9\"}");
  RefPtr<Promise> text = body.consume(env.ctx(), BodyConsumeType::Text);
  EXPECT_TRUE(body.used);
  EXPECT_EQ(std::get<String>(text->value()).toUtf8(), std::string("{\"a\":[1,2,{\"b\":null}],\"c\":\"\xC3\xA9\"}"));
  RefPtr<Promise> again = body.consume(env.ctx(), BodyConsumeType::Text);
  EXPECT_TRUE(rejectedWith(*again, ExceptionState::Kind::TypeError));

  BodyBuffer json;
  json.source = bytes("{\"a\":[1,2,{\"b\":null}]}");
  RefPtr<Promise> parsed = env.settle(json.consume(env.ctx(), BodyConsumeType::Json));
  ASSERT_TRUE(parsed->state() == Promise::State::Fulfilled);
  ASSERT_TRUE(std::holds_alternative<JsonValue>(parsed->value()));
  EXPECT_EQ(std::get<JsonValue>(parsed->value())["a"][2]["b"].isNull(), true);

  for (const char* bad : {"{bad", "", "[1,", "\"unterminated", "nul", "{\"a\":}"}) {
    BodyBuffer b;
    b.source = bytes(bad);
    RefPtr<Promise> p = env.settle(b.consume(env.ctx(), BodyConsumeType::Json));
    EXPECT_TRUE(rejectedWith(*p, ExceptionState::Kind::SyntaxError)) << bad;
  }

  BodyBuffer withBom;
  withBom.source = Bytes{0xEF, 0xBB, 0xBF, 'a', 0xFF};
  EXPECT_EQ(std::get<String>(withBom.consume(env.ctx(), BodyConsumeType::Text)->value()), String(StringView(u"a�")));

  BodyBuffer none;
  EXPECT_EQ(std::get<String>(none.consume(env.ctx(), BodyConsumeType::Text)->value()), String(""));

  BodyBuffer typed;
  typed.source = bytes("blob");
  typed.contentType = "Text/HTML; Charset=UTF-8";
  RefPtr<Promise> blob = typed.consume(env.ctx(), BodyConsumeType::Blob);
  auto* ref = std::get_if<WrappableRef>(&blob->value());
  ASSERT_TRUE(ref != nullptr);
  EXPECT_EQ(static_cast<Blob*>(ref->object)->type(), String("text/html;charset=UTF-8"));
}

TEST(FetchBody, FormDataParsing) {
  auto fd = FormData::create();
  fd->append("text", "line1\r\nline2");
  fd->append("quote\"name", "v");
  fd->append("file", *File::create(SharedBuffer::create(Bytes{0, 1, 255, '\r', '\n'}), "a b\".bin", "application/octet-stream", 0), std::nullopt);
  std::string contentType;
  Bytes body = encodeMultipart(fd->entries(), contentType, "XyZ");
  RefPtr<FormData> parsed = parseFormDataBody(body, contentType);
  ASSERT_TRUE(parsed != nullptr);
  ASSERT_EQ(parsed->entries().size(), 3u);
  EXPECT_EQ(std::get<String>(parsed->entries()[0].value), String("line1\r\nline2"));
  EXPECT_EQ(parsed->entries()[1].name, String("quote\"name"));
  auto file = std::get<RefPtr<File>>(parsed->entries()[2].value);
  EXPECT_EQ(file->name(), String("a b\".bin"));
  EXPECT_EQ(file->type(), String("application/octet-stream"));
  EXPECT_EQ(file->data()->bytes(), (Bytes{0, 1, 255, '\r', '\n'}));

  RefPtr<FormData> urlencoded = parseFormDataBody(bytes("a=1&b=%C3%A9&a=3"), "application/x-www-form-urlencoded");
  ASSERT_TRUE(urlencoded != nullptr);
  EXPECT_EQ(urlencoded->entries().size(), 3u);
  EXPECT_EQ(std::get<String>(urlencoded->entries()[1].value), String::fromUtf8("é"));

  EXPECT_TRUE(parseFormDataBody(bytes("x"), "text/plain") == nullptr);
  EXPECT_TRUE(parseFormDataBody(bytes("x"), "multipart/form-data") == nullptr);  // no boundary
  EXPECT_TRUE(parseFormDataBody(bytes("no delimiter here"), "multipart/form-data; boundary=B") == nullptr);
  EXPECT_TRUE(parseFormDataBody(bytes("x"), "garbage") == nullptr);
}

TEST(FetchBody, FormDataParserSurvivesTruncationAndCorruption) {
  auto fd = FormData::create();
  fd->append("a", "1");
  fd->append("f", *File::create(SharedBuffer::create(Bytes{1, 2, 3}), "n.txt", "text/plain", 0), std::nullopt);
  std::string contentType;
  Bytes body = encodeMultipart(fd->entries(), contentType, "BND");
  for (size_t n = 0; n <= body.size(); ++n) parseFormDataBody(ByteSpan(body.data(), n), contentType);
  uint32_t seed = 12345;
  for (int round = 0; round < 400; ++round) {
    Bytes mutated = body;
    for (int k = 0; k < 4; ++k) {
      seed = seed * 1664525u + 1013904223u;
      mutated[seed % mutated.size()] = static_cast<uint8_t>(seed >> 24);
    }
    parseFormDataBody(mutated, contentType);
  }
  // hostile boundaries and degenerate bodies
  parseFormDataBody(bytes("--\r\n--\r\n"), "multipart/form-data; boundary=");
  parseFormDataBody(bytes("----\r\n\r\n------"), "multipart/form-data; boundary=--");
  parseFormDataBody(Bytes(), "multipart/form-data; boundary=x");
  std::string many;
  for (int i = 0; i < 300; ++i) many += "--B\r\nContent-Disposition: form-data; name=\"" + std::to_string(i) + "\"\r\n\r\nv\r\n";
  many += "--B--";
  RefPtr<FormData> big = parseFormDataBody(bytes(many), "multipart/form-data; boundary=B");
  ASSERT_TRUE(big != nullptr);
  EXPECT_EQ(big->entries().size(), 300u);
}

// --- Request -------------------------------------------------------------------------------------------------------

TEST(FetchRequest, DefaultsAndInit) {
  Env env;
  ExceptionState es;
  auto r = Request::create(env.ctx(), RequestInfo(String("/rel?q#f")), {}, es);
  ASSERT_TRUE(r != nullptr);
  EXPECT_EQ(r->url(), String("https://example.com/rel?q#f"));
  EXPECT_EQ(r->method(), String("GET"));
  EXPECT_TRUE(r->mode() == loader::RequestMode::Cors);
  EXPECT_TRUE(r->credentials() == loader::CredentialsMode::SameOrigin);
  EXPECT_EQ(r->referrer(), String("about:client"));
  EXPECT_TRUE(r->signal() != nullptr && !r->signal()->aborted());
  EXPECT_TRUE(r->body() == nullptr);

  RequestInit init;
  init.method = "patch";
  init.body = BodyInit(String("p"));
  init.mode = loader::RequestMode::SameOrigin;
  init.credentials = loader::CredentialsMode::Include;
  init.referrer = String("");
  init.integrity = String("sha256-x");
  auto p = Request::create(env.ctx(), RequestInfo(String("https://example.com/x")), init, es);
  ASSERT_TRUE(p != nullptr);
  EXPECT_EQ(p->method(), String("patch"));
  EXPECT_EQ(p->referrer(), String(""));
  EXPECT_EQ(*p->headers().get("content-type", es), std::string("text/plain;charset=UTF-8"));
  EXPECT_EQ(p->integrity(), String("sha256-x"));
  EXPECT_TRUE(p->resourceRequest().referrer.isValid() == false);
  EXPECT_TRUE(p->resourceRequest().body != nullptr);
}

TEST(FetchRequest, ConstructorErrors) {
  Env env;
  auto fails = [&](RequestInfo input, RequestInit init) {
    ExceptionState es;
    auto r = Request::create(env.ctx(), input, init, es);
    return r == nullptr && es.kind() == ExceptionState::Kind::TypeError;
  };
  RequestInit i;
  EXPECT_TRUE(fails(RequestInfo(String("http://")), i));
  EXPECT_TRUE(fails(RequestInfo(String("http://u:p@example.com/")), i));
  i = {}; i.method = "TRACE";
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.method = "a b";
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.mode = loader::RequestMode::Navigate;
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.body = BodyInit(String("x"));
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.cache = loader::CacheMode::OnlyIfCached;
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.mode = loader::RequestMode::NoCors; i.method = "PUT";
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.windowNonNull = true;
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.referrer = String("http://");
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));
  i = {}; i.method = "POST"; i.body = BodyInit(ReadableStream::create(env.ctx(), RefPtr<UnderlyingSource>(), 1));
  EXPECT_TRUE(fails(RequestInfo(String("http://x.test/")), i));  // a stream body needs duplex "half"
  i.duplex = RequestDuplex::Half;
  ExceptionState es;
  EXPECT_TRUE(Request::create(env.ctx(), RequestInfo(String("http://x.test/")), i, es) != nullptr);
}

TEST(FetchRequest, BodyTransferAndClone) {
  Env env;
  ExceptionState es;
  RequestInit init;
  init.method = "POST";
  init.body = BodyInit(String("payload"));
  auto first = Request::create(env.ctx(), RequestInfo(String("http://x.test/")), init, es);
  auto second = Request::create(env.ctx(), RequestInfo(first), {}, es);
  ASSERT_TRUE(second != nullptr);
  EXPECT_TRUE(first->bodyUsed());
  EXPECT_FALSE(second->bodyUsed());
  auto third = Request::create(env.ctx(), RequestInfo(first), {}, es);
  EXPECT_TRUE(third == nullptr);  // the first request's body is used
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  auto copy = second->clone(es);
  ASSERT_TRUE(copy != nullptr);
  EXPECT_EQ(std::get<String>(env.settle(copy->text())->value()), String("payload"));
  EXPECT_EQ(std::get<String>(env.settle(second->text())->value()), String("payload"));
  EXPECT_TRUE(second->clone(es) == nullptr);  // used
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
}

TEST(FetchRequest, SignalFollowsInitAndInput) {
  Env env;
  ExceptionState es;
  RefPtr<dom::AbortController> controller = dom::AbortController::create(env.ctx());
  RequestInit init;
  init.signal = RefPtr<dom::AbortSignal>(&controller->signal());
  auto r = Request::create(env.ctx(), RequestInfo(String("http://x.test/")), init, es);
  auto c = r->clone(es);
  auto derived = Request::create(env.ctx(), RequestInfo(r), {}, es);
  EXPECT_FALSE(r->signal()->aborted());
  controller->abort(JSValueSlot());
  EXPECT_TRUE(r->signal()->aborted());
  EXPECT_TRUE(c->signal()->aborted());
  EXPECT_TRUE(derived->signal()->aborted());
}

// --- Response ------------------------------------------------------------------------------------------------------

TEST(FetchResponse, ConstructorValidation) {
  Env env;
  auto make = [&](std::optional<BodyInit> body, unsigned short status, std::string text, ExceptionState& es) {
    ResponseInit init;
    init.status = status;
    init.statusText = text;
    return Response::create(env.ctx(), body, init, es);
  };
  ExceptionState es;
  auto ok = make(BodyInit(String("x")), 201, "Created", es);
  ASSERT_TRUE(ok != nullptr);
  EXPECT_EQ(ok->status(), 201);
  EXPECT_TRUE(ok->ok());
  EXPECT_EQ(ok->statusText(), String("Created"));
  EXPECT_EQ(*ok->headers().get("content-type", es), std::string("text/plain;charset=UTF-8"));
  for (unsigned short bad : {0, 199, 600, 1000}) {
    ExceptionState e;
    EXPECT_TRUE(make(std::nullopt, bad, "", e) == nullptr);
    EXPECT_TRUE(e.kind() == ExceptionState::Kind::RangeError) << bad;
  }
  for (unsigned short nullBody : {204, 205, 304}) {
    ExceptionState e;
    EXPECT_TRUE(make(BodyInit(String("body")), nullBody, "", e) == nullptr);
    EXPECT_TRUE(e.kind() == ExceptionState::Kind::TypeError) << nullBody;
    ExceptionState e2;
    EXPECT_TRUE(make(std::nullopt, nullBody, "", e2) != nullptr);
  }
  ExceptionState e;
  EXPECT_TRUE(make(std::nullopt, 200, "bad\nstatus", e) == nullptr);
  EXPECT_TRUE(e.kind() == ExceptionState::Kind::TypeError);
}

TEST(FetchResponse, StaticFactories) {
  Env env;
  ExceptionState es;
  auto error = Response::error(env.ctx());
  EXPECT_TRUE(error->type() == ResponseType::Error);
  EXPECT_EQ(error->status(), 0);
  auto redirect = Response::redirect(env.ctx(), String("/to"), 301, es);
  ASSERT_TRUE(redirect != nullptr);
  EXPECT_EQ(*redirect->headers().get("location", es), std::string("https://example.com/to"));
  EXPECT_TRUE(Response::redirect(env.ctx(), String("/to"), 200, es) == nullptr);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::RangeError);
  es.clear();
  EXPECT_TRUE(Response::redirect(env.ctx(), String("http://"), 301, es) == nullptr);
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  auto json = Response::json(env.ctx(), String("{\"a\":1}"), {}, es);
  ASSERT_TRUE(json != nullptr);
  EXPECT_EQ(*json->headers().get("content-type", es), std::string("application/json"));
  EXPECT_EQ(textOf(env, *json), std::string("{\"a\":1}"));
  EXPECT_TRUE(Response::json(env.ctx(), String(), {}, es) == nullptr);  // JSON.stringify gave undefined
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
}

TEST(FetchResponse, FromResourceFilters) {
  Env env;
  loader::ResourceResponse r;
  r.url = url::URL::parse(std::string_view("http://x.test/final#frag"));
  r.redirectChain.push_back(url::URL::parse(std::string_view("http://x.test/start")));
  r.wasRedirected = true;
  r.status = 200;
  r.statusText = "OK";
  r.headers.append("content-type", "text/plain");
  auto basic = Response::fromResource(env.ctx(), r, bytes("body"), ResponseType::Basic);
  EXPECT_EQ(basic->url(), String("http://x.test/final"));
  EXPECT_TRUE(basic->redirected());
  EXPECT_EQ(textOf(env, *basic), std::string("body"));
  auto opaque = Response::fromResource(env.ctx(), r, bytes("body"), ResponseType::Opaque);
  EXPECT_EQ(opaque->status(), 0);
  EXPECT_EQ(opaque->url(), String(""));
  EXPECT_EQ(opaque->headers().pairCount(), 0u);
  EXPECT_EQ(textOf(env, *opaque), std::string(""));
  auto opaqueRedirect = Response::fromResource(env.ctx(), r, Bytes(), ResponseType::OpaqueRedirect);
  EXPECT_EQ(opaqueRedirect->status(), 0);
  EXPECT_FALSE(opaqueRedirect->redirected());
  EXPECT_EQ(opaqueRedirect->url(), String("http://x.test/final"));
  loader::ResourceResponse local;
  local.url = url::URL::parse(std::string_view("data:text/plain,x"));
  auto fromData = Response::fromResource(env.ctx(), local, bytes("x"), ResponseType::Basic);
  EXPECT_EQ(fromData->status(), 200);
  EXPECT_EQ(fromData->statusText(), String("OK"));
}

TEST(FetchResponse, CloneAndUsed) {
  Env env;
  ExceptionState es;
  auto r = Response::create(env.ctx(), BodyInit(String("cl")), {}, es);
  auto c = r->clone(es);
  ASSERT_TRUE(c != nullptr);
  EXPECT_EQ(textOf(env, *r), std::string("cl"));
  EXPECT_EQ(textOf(env, *c), std::string("cl"));
  EXPECT_TRUE(r->bodyUsed());
  EXPECT_TRUE(r->clone(es) == nullptr);
  RefPtr<Promise> second = r->text();
  EXPECT_TRUE(rejectedWith(*second, ExceptionState::Kind::TypeError));
}

TEST(FetchResponse, BodyIsAReadableStream) {
  TEST_SKIP_UNTIL("webapi-streams");  // until then kBodyStreamsAvailable is false and body() is null
  Env env;
  ExceptionState es;
  EXPECT_TRUE(Response::create(env.ctx(), BodyInit(String("x")), {}, es)->body() != nullptr);
}

// --- fetch() without a network ----------------------------------------------------------------------------------------

TEST(Fetch, DataUrlsAndSchemes) {
  Env env;
  ExceptionState es;
  RefPtr<Promise> ok = env.settle(fetch(env.ctx(), RequestInfo(String("data:text/plain,hi%20there")), {}, es));
  ASSERT_TRUE(ok->state() == Promise::State::Fulfilled);
  auto response = responseOf(*ok);
  EXPECT_TRUE(response->type() == ResponseType::Basic);
  EXPECT_EQ(textOf(env, *response), std::string("hi there"));
  for (const char* url : {"file:///etc/hosts", "about:blank", "ftp://x.test/", "javascript:1", "blob:https://example.com/none"}) {
    RefPtr<Promise> p = env.settle(fetch(env.ctx(), RequestInfo(String(url)), {}, es));
    EXPECT_TRUE(rejectedWith(*p, ExceptionState::Kind::TypeError)) << url;
  }
  EXPECT_FALSE(es.hadException());
}

TEST(Fetch, RequestErrorsAreRejections) {
  Env env;
  ExceptionState es;
  RequestInit bad;
  bad.method = "CONNECT";
  RefPtr<Promise> p = fetch(env.ctx(), RequestInfo(String("data:,")), bad, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(rejectedWith(*p, ExceptionState::Kind::TypeError));
  RequestInit stream;
  stream.method = "POST";
  stream.duplex = RequestDuplex::Half;
  stream.body = BodyInit(ReadableStream::create(env.ctx(), RefPtr<UnderlyingSource>(), 1));
  // streams seam: a ReadableStream request body rejects until webapi-streams provides upload streaming
  EXPECT_TRUE(rejectedWith(*fetch(env.ctx(), RequestInfo(String("data:,")), stream, es), ExceptionState::Kind::TypeError));
}

TEST(Fetch, AbortedSignalRejectsBeforeAndDuringTheLoad) {
  Env env;
  ExceptionState es;
  RefPtr<dom::AbortController> controller = dom::AbortController::create(env.ctx());
  controller->abort(JSValueSlot());
  RequestInit init;
  init.signal = RefPtr<dom::AbortSignal>(&controller->signal());
  RefPtr<Promise> pre = fetch(env.ctx(), RequestInfo(String("data:,x")), init, es);
  ASSERT_TRUE(pre->state() == Promise::State::Rejected);
  EXPECT_TRUE(pre->rejection().kind == ExceptionState::Kind::DOMException);
  EXPECT_TRUE(pre->rejection().code == DOMExceptionCode::AbortError);

  RefPtr<dom::AbortController> second = dom::AbortController::create(env.ctx());
  RequestInit during;
  during.signal = RefPtr<dom::AbortSignal>(&second->signal());
  RefPtr<Promise> p = fetch(env.ctx(), RequestInfo(String("data:,x")), during, es);
  EXPECT_TRUE(p->isPending());
  second->abort(JSValueSlot());
  ASSERT_TRUE(p->state() == Promise::State::Rejected);
  EXPECT_TRUE(p->rejection().code == DOMExceptionCode::AbortError);
  env.host.eventLoop().runReadyTasks();  // the cancelled load's delivery does nothing
  EXPECT_TRUE(p->state() == Promise::State::Rejected);
}

TEST(Fetch, ContextDestroyedDropsThePendingFetch) {
  Env env;
  ExceptionState es;
  RefPtr<Promise> p = fetch(env.ctx(), RequestInfo(String("data:,x")), {}, es);
  EXPECT_TRUE(p->isPending());
  env.doc->notifyContextDestroyed();
  env.host.eventLoop().runReadyTasks();
  EXPECT_TRUE(p->isPending());  // never settles; no crash, no leak of a callback into the dead context
}

TEST(Fetch, IntegrityMetadata) {
  Env env;
  ExceptionState es;
  RequestInit good;
  good.integrity = String("sha256-LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=");
  RefPtr<Promise> ok = env.settle(fetch(env.ctx(), RequestInfo(String("data:text/plain,hello")), good, es));
  EXPECT_TRUE(ok->state() == Promise::State::Fulfilled);
  RequestInit bad;
  bad.integrity = String("sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");
  RefPtr<Promise> mismatch = env.settle(fetch(env.ctx(), RequestInfo(String("data:text/plain,hello")), bad, es));
  EXPECT_TRUE(rejectedWith(*mismatch, ExceptionState::Kind::TypeError));
}

// --- fetch() over http -------------------------------------------------------------------------------------------------

#ifdef CPP_HTML_ENABLE_CURL

TEST(FetchHttp, GetPostAndHeaders) {
  ASSERT_TRUE(server().port > 0) << "python3 tools/http_test_server.py did not start";
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  RefPtr<Promise> p = env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/hello")), {}, es));
  ASSERT_TRUE(p->state() == Promise::State::Fulfilled);
  auto r = responseOf(*p);
  EXPECT_EQ(r->status(), 200);
  EXPECT_TRUE(r->type() == ResponseType::Basic);
  EXPECT_EQ(r->url(), String::fromUtf8(server().origin() + "/hello"));
  EXPECT_EQ(textOf(env, *r), std::string("hello"));

  RequestInit init;
  init.method = "POST";
  init.body = BodyInit(String("x=1"));
  init.headers = HeadersInit(std::vector<std::vector<std::string>>{{"X-Custom", "v"}, {"Cookie", "dropped=1"}});
  RefPtr<Promise> post = env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/fx/upload")), init, es));
  ASSERT_TRUE(post->state() == Promise::State::Fulfilled);
  auto reply = responseOf(*post);
  RefPtr<Promise> json = env.settle(reply->json());
  ASSERT_TRUE(json->state() == Promise::State::Fulfilled);
  const JsonValue& d = std::get<JsonValue>(json->value());
  EXPECT_EQ(d["method"].asString(), std::string("POST"));
  EXPECT_EQ(d["body"].asString(), std::string("x=1"));
  EXPECT_EQ(d["type"].asString(), std::string("text/plain;charset=UTF-8"));
}

TEST(FetchHttp, RedirectModes) {
  ASSERT_TRUE(server().port > 0);
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  const std::string url = server().origin() + "/redirect?to=/hello&code=301";
  RefPtr<Promise> follow = env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(url)), {}, es));
  auto r = responseOf(*follow);
  ASSERT_TRUE(r != nullptr);
  EXPECT_TRUE(r->redirected());
  EXPECT_EQ(r->url(), String::fromUtf8(server().origin() + "/hello"));
  RequestInit manual;
  manual.redirect = loader::RedirectMode::Manual;
  auto m = responseOf(*env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(url)), manual, es)));
  ASSERT_TRUE(m != nullptr);
  EXPECT_TRUE(m->type() == ResponseType::OpaqueRedirect);
  EXPECT_EQ(m->status(), 0);
  EXPECT_EQ(m->url(), String::fromUtf8(url));
  RequestInit error;
  error.redirect = loader::RedirectMode::Error;
  EXPECT_TRUE(rejectedWith(*env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(url)), error, es)), ExceptionState::Kind::TypeError));
  EXPECT_TRUE(rejectedWith(*env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/redirect-loop")), {}, es)), ExceptionState::Kind::TypeError));
}

TEST(FetchHttp, CorsFilteringOpaqueAndFailures) {
  ASSERT_TRUE(server().port > 0);
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  const std::string other = server().origin("localhost");
  auto fetchTo = [&](const std::string& url, RequestInit init = {}) { return env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(url)), init, es)); };
  auto cors = responseOf(*fetchTo(other + "/cors"));
  ASSERT_TRUE(cors != nullptr);
  EXPECT_TRUE(cors->type() == ResponseType::Cors);
  EXPECT_FALSE(cors->headers().has("x-secret", es));
  EXPECT_TRUE(cors->headers().has("content-type", es));
  auto exposed = responseOf(*fetchTo(other + "/cors?expose=X-Secret"));
  EXPECT_TRUE(exposed->headers().has("x-secret", es));
  EXPECT_TRUE(rejectedWith(*fetchTo(other + "/cors?acao="), ExceptionState::Kind::TypeError));
  RequestInit noCors;
  noCors.mode = loader::RequestMode::NoCors;
  auto opaque = responseOf(*fetchTo(other + "/cors?acao=", noCors));
  ASSERT_TRUE(opaque != nullptr);
  EXPECT_TRUE(opaque->type() == ResponseType::Opaque);
  EXPECT_EQ(opaque->status(), 0);
  EXPECT_EQ(textOf(env, *opaque), std::string(""));
  RequestInit sameOrigin;
  sameOrigin.mode = loader::RequestMode::SameOrigin;
  EXPECT_TRUE(rejectedWith(*fetchTo(other + "/hello", sameOrigin), ExceptionState::Kind::TypeError));
}

TEST(FetchHttp, CredentialsAndCookies) {
  ASSERT_TRUE(server().port > 0);
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  auto get = [&](const std::string& path, RequestInit init = {}) {
    auto r = responseOf(*env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + path)), init, es)));
    return r ? textOf(env, *r) : std::string("<failed>");
  };
  get("/set-cookie?h=cppfx=1;%20Path=/");
  EXPECT_TRUE(get("/cookies").find("cppfx=1") != std::string::npos);
  RequestInit omit;
  omit.credentials = loader::CredentialsMode::Omit;
  EXPECT_EQ(get("/cookies", omit), std::string(""));
}

TEST(FetchHttp, KeepaliveQuotaAndBeacon) {
  ASSERT_TRUE(server().port > 0);
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  RequestInit big;
  big.method = "POST";
  big.keepalive = true;
  big.body = BodyInit(Bytes(70 * 1024, 'x'));
  EXPECT_TRUE(rejectedWith(*fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/fx/upload")), big, es), ExceptionState::Kind::TypeError));

  auto hits = [&] {
    auto r = responseOf(*env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/fx/hits?name=upload")), {}, es)));
    return std::atoi(textOf(env, *r).c_str());
  };
  int before = hits();
  EXPECT_TRUE(sendBeacon(env.ctx(), String::fromUtf8(server().origin() + "/fx/upload"), BodyInit(String("ping")), es));
  EXPECT_FALSE(es.hadException());
  EXPECT_FALSE(sendBeacon(env.ctx(), String::fromUtf8(server().origin() + "/fx/upload"), BodyInit(Bytes(70 * 1024, 'x')), es));
  EXPECT_FALSE(es.hadException());
  env.runUntil([&] { return hits() > before; }, 5);
  EXPECT_EQ(hits(), before + 1);
  EXPECT_TRUE(sendBeacon(env.ctx(), String::fromUtf8(server().origin() + "/fx/upload"), std::nullopt, es));
  env.runUntil([&] { return hits() > before + 1; }, 5);
  EXPECT_EQ(hits(), before + 2);
  EXPECT_FALSE(sendBeacon(env.ctx(), String("ftp://x.test/"), std::nullopt, es));
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
  es.clear();
  EXPECT_FALSE(sendBeacon(env.ctx(), String("http://"), std::nullopt, es));
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::TypeError);
}

// Fetch §4.1 fetch-group termination spares keepalive requests: a keepalive fetch outlives its destroyed context and
// reaches the server exactly once; a plain one is cancelled.
TEST(FetchHttp, KeepaliveFetchSurvivesContextDestruction) {
  ASSERT_TRUE(server().port > 0);
  Env probe(server().origin() + "/fx/page.html");
  ExceptionState es;
  auto hits = [&] {
    auto r = responseOf(*probe.settle(fetch(probe.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/fx/hits?name=upload")), {}, es)));
    return std::atoi(textOf(probe, *r).c_str());
  };
  int before = hits();
  {
    Env env(server().origin() + "/fx/page.html");
    RequestInit init;
    init.method = "POST";
    init.keepalive = true;
    init.body = BodyInit(String("bye"));
    RefPtr<Promise> p = fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/fx/upload")), init, es);
    ASSERT_TRUE(p->isPending());
    env.doc->notifyContextDestroyed();  // pagehide: the document goes away mid-load
    env.runUntil([&] { return hits() > before; }, 5);
    EXPECT_EQ(hits(), before + 1);
    env.host.eventLoop().runReadyTasks();
    EXPECT_TRUE(p->isPending());  // the promise is dropped, nothing of the dead context is touched
  }
  EXPECT_EQ(hits(), before + 1);
}

TEST(FetchHttp, NetworkErrorsReject) {
  ASSERT_TRUE(server().port > 0);
  Env env(server().origin() + "/fx/page.html");
  ExceptionState es;
  EXPECT_TRUE(rejectedWith(*env.settle(fetch(env.ctx(), RequestInfo(String("http://127.0.0.1:1/")), {}, es)), ExceptionState::Kind::TypeError));
  auto truncated = env.settle(fetch(env.ctx(), RequestInfo(String::fromUtf8(server().origin() + "/truncated")), {}, es));
  EXPECT_TRUE(rejectedWith(*truncated, ExceptionState::Kind::TypeError));
}

#endif  // CPP_HTML_ENABLE_CURL
