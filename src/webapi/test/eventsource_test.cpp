// webapi_unit: EventSource (HTML §9.2). The stream parser runs on bytes alone (including every chunk split, BOM, CR/LF
// forms, invalid UTF-8 and hostile sizes); the connection cases run against tools/http_test_server.py with the routes of
// tests/http_routes/webapi-websocket-eventsource.py: events, reconnection with retry and Last-Event-ID, failures that must
// not reconnect, CORS and stream rotation. Message contents are read through EventSource::setMessageTap (this binary has
// no JS realm to read MessageEvent::data()).
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "framework/test.h"
#include "webapi/eventsource/event_source.h"

using namespace web;
using namespace web::webapi;

namespace {

using Events = std::vector<EventStreamParser::Event>;

// Feeds `input` split into chunks of `chunk` bytes (0: whole).
Events parseAll(std::string_view input, size_t chunk = 0, EventStreamParser* into = nullptr) {
  EventStreamParser local;
  EventStreamParser& p = into ? *into : local;
  Events out;
  if (!chunk) chunk = input.size() ? input.size() : 1;
  for (size_t i = 0; i < input.size(); i += chunk)
    for (auto& e : p.feed(input.substr(i, chunk))) out.push_back(std::move(e));
  return out;
}
std::string describe(const Events& events) {
  std::string out;
  for (const auto& e : events) out += "[" + e.type.toUtf8() + "|" + e.data.toUtf8() + "|" + e.lastEventId.toUtf8() + "]";
  return out;
}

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

struct Env {
  explicit Env(const std::string& url = "http://example.com/page") {
    doc = dom::Document::createHTML(url::URL::parse(std::string_view(url)));
    doc->setHost(&host);
  }
  ~Env() { doc->setHost(nullptr); }
  dom::ExecutionContext& ctx() { return *doc; }
  template <class F>
  bool runUntil(F done, double seconds = 10) {
    double deadline = host.eventLoop().now() + seconds;
    while (!done() && host.eventLoop().now() < deadline)
      if (host.eventLoop().runReadyTasks() == 0) host.eventLoop().waitForWork(0.02);
    return done();
  }
  void runFor(double seconds) {
    double end = host.eventLoop().now() + seconds;
    while (host.eventLoop().now() < end)
      if (host.eventLoop().runReadyTasks() == 0) host.eventLoop().waitForWork(0.02);
  }
  Host host;
  RefPtr<dom::Document> doc;
};

#ifdef CPP_HTML_ENABLE_CURL
struct Server {
  pid_t pid = -1;
  int stdinFd = -1, port = 0;
  Server() {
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
  ~Server() {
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
  std::string origin() const { return "http://127.0.0.1:" + std::to_string(port); }
};
Server& server() {
  static Server s;
  return s;
}

// Records "open", "error" and "message:<type>:<data>:<lastEventId>" in order.
struct Rec {
  explicit Rec(EventSource& s) : es(&s) {
    for (const char* t : {"open", "error"})
      s.addEventListener(AtomicString(t), adoptRef(new dom::NativeEventListener([this, t](dom::Event&) { events.push_back(t); })), false);
    s.setMessageTap([this](const EventStreamParser::Event& e, const std::string& origin) {
      events.push_back("message:" + e.type.toUtf8() + ":" + e.data.toUtf8() + ":" + e.lastEventId.toUtf8());
      origins.push_back(origin);
    });
  }
  size_t count(const std::string& prefix) const {
    size_t n = 0;
    for (const std::string& e : events) n += e.rfind(prefix, 0) == 0;
    return n;
  }
  std::string joined() const {
    std::string out;
    for (const std::string& e : events) out += (out.empty() ? "" : ",") + e;
    return out;
  }
  EventSource* es;
  std::vector<std::string> events, origins;
};

// A route key no other run (or --repeat iteration) of the same server has used: the reconnect routes count hits per key.
std::string freshKey(const char* name) {
  static int n = 0;
  return std::string(name) + std::to_string(++n);
}

struct Fixture {
  Fixture() : env(server().origin() + "/es/page.html") {}
  RefPtr<EventSource> open(const std::string& path, bool credentials = false) {
    ExceptionState es;
    EventSourceInit init;
    init.withCredentials = credentials;
    auto s = EventSource::create(env.ctx(), String::fromUtf8(server().origin() + path), init, es);
    EXPECT_FALSE(es.hadException());
    return s;
  }
  Env env;
};
#endif

}  // namespace

// --- the parser -----------------------------------------------------------------------------------------------------------

TEST(SseParser, FieldsAndDispatchRules) {
  EXPECT_EQ(describe(parseAll("data: a\n\n")), std::string("[message|a|]"));
  EXPECT_EQ(describe(parseAll("data:a\n\n")), std::string("[message|a|]"));               // one leading space is dropped, not zero
  EXPECT_EQ(describe(parseAll("data:  a\n\n")), std::string("[message| a|]"));           // only one
  EXPECT_EQ(describe(parseAll("data: a\ndata: b\ndata\ndata: c\n\n")), std::string("[message|a\nb\n\nc|]"));  // a bare field is empty data
  EXPECT_EQ(describe(parseAll("data\n\n")), std::string("[message||]"));                 // empty data still dispatches
  EXPECT_EQ(describe(parseAll("event: x\n\n")), std::string(""));                        // no data: no event, and the type resets
  EXPECT_EQ(describe(parseAll("event: x\n\ndata: y\n\n")), std::string("[message|y|]"));
  EXPECT_EQ(describe(parseAll("event: custom\ndata: y\n\n")), std::string("[custom|y|]"));
  EXPECT_EQ(describe(parseAll(": comment\ndata: a\n:another\n\n")), std::string("[message|a|]"));
  EXPECT_EQ(describe(parseAll("data: a\n")), std::string(""));                           // incomplete at the end of the stream: dropped
  EXPECT_EQ(describe(parseAll("unknown: 1\nretry\ndata: a\n\n")), std::string("[message|a|]"));
  EXPECT_EQ(describe(parseAll("data: a\n\n\n\ndata: b\n\n")), std::string("[message|a|][message|b|]"));
  EXPECT_EQ(describe(parseAll("data: a:b: c\n\n")), std::string("[message|a:b: c|]"));  // only the first colon splits
}

TEST(SseParser, IdsPersistAndRetry) {
  EXPECT_EQ(describe(parseAll("id: 1\ndata: a\n\ndata: b\n\nid: 2\ndata: c\n\n")), std::string("[message|a|1][message|b|1][message|c|2]"));
  EXPECT_EQ(describe(parseAll("id\ndata: a\n\n")), std::string("[message|a|]"));  // an empty id resets it
  std::string withNul = "id: a";
  withNul += '\0';
  withNul += "b\ndata: x\n\n";
  EXPECT_EQ(describe(parseAll(withNul)), std::string("[message|x|]"));  // a NUL makes the id field ignored
  EventStreamParser p;
  parseAll("id: 9\n\n", 0, &p);  // an id without data still commits at the blank line
  EXPECT_EQ(p.lastEventId(), String("9"));
  EXPECT_EQ(describe(parseAll("data: z\n\n", 0, &p)), std::string("[message|z|9]"));
  EventStreamParser seeded{String("77")};  // a later connection starts from the last id
  EXPECT_EQ(describe(parseAll("data: q\n\n", 0, &seeded)), std::string("[message|q|77]"));
  EventStreamParser r;
  parseAll("retry: 1500\n", 0, &r);
  EXPECT_EQ(*r.retryMs(), 1500u);
  parseAll("retry: 12x\n", 0, &r);
  EXPECT_EQ(*r.retryMs(), 1500u);  // not all digits: ignored
  parseAll("retry:\n", 0, &r);
  EXPECT_EQ(*r.retryMs(), 1500u);
  parseAll("retry: 99999999999999999999999\n", 0, &r);
  EXPECT_GT(*r.retryMs(), 1000000u);  // saturates instead of wrapping
}

TEST(SseParser, LineEndingsBomAndChunkSplits) {
  const std::string stream = "\xEF\xBB\xBF" "data: one\r\ndata: two\r\rdata: three\n\r\ndata: four\r\n\r\nevent: e\ndata: \xE2\x82\xAC\n\n";
  std::string expect = describe(parseAll(stream));
  EXPECT_EQ(expect, std::string("[message|one\ntwo|][message|three|][message|four|][e|\xE2\x82\xAC|]"));
  for (size_t chunk = 1; chunk < stream.size(); ++chunk) EXPECT_EQ(describe(parseAll(stream, chunk)), expect) << chunk;  // every split point
  EXPECT_EQ(describe(parseAll("\xEF\xBB" "data: x\n\n")), std::string(""));  // a partial BOM is data of an unknown field, not a BOM
  EXPECT_EQ(describe(parseAll("data: x\n\n\xEF\xBB\xBF" "data: y\n\n")), std::string("[message|x|]"));  // a BOM after the start is part of a line
}

TEST(SseParser, InvalidUtf8BecomesReplacement) {
  Events e = parseAll("data: a\xFF" "b\xC3\n\n");
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(e[0].data, String::fromUtf8("a\xEF\xBF\xBD" "b\xEF\xBF\xBD"));
  EXPECT_EQ(e[0].data.length(), 4u);
}

TEST(SseParser, HostileStreamsAreBounded) {
  EventStreamParser longLine;
  std::string chunk(1 << 20, 'x');
  for (int i = 0; i < 10 && !longLine.overflowed(); ++i) longLine.feed(chunk);  // one endless line
  EXPECT_TRUE(longLine.overflowed());
  EventStreamParser bigEvent;
  std::string line = "data: " + std::string(1 << 20, 'y') + "\n";
  for (int i = 0; i < 40 && !bigEvent.overflowed(); ++i) bigEvent.feed(line);  // an event that never ends
  EXPECT_TRUE(bigEvent.overflowed());
  EXPECT_TRUE(bigEvent.feed("data: z\n\n").empty());  // and nothing more is produced
  uint32_t seed = 7;  // noise
  EventStreamParser noise;
  for (int i = 0; i < 2000; ++i) {
    std::string junk(1 + (seed = seed * 1664525u + 1013904223u) % 60, 'a');
    for (char& c : junk) c = "\r\n:\0id data event retry"[(seed = seed * 1664525u + 1013904223u) >> 16 & 15];
    noise.feed(junk);
  }
  EXPECT_FALSE(noise.overflowed());
}

// --- the constructor ------------------------------------------------------------------------------------------------------

TEST(Sse, ConstructorAndShape) {
  Env env;
  ExceptionState es;
  EXPECT_TRUE(EventSource::create(env.ctx(), "http://", EventSourceInit(), es) == nullptr);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  auto s = EventSource::create(env.ctx(), "/stream", EventSourceInit{true}, es);
  ASSERT_TRUE(s != nullptr);
  EXPECT_EQ(s->url(), String("http://example.com/stream"));
  EXPECT_TRUE(s->withCredentials());
  EXPECT_EQ(s->readyState(), 0);
  EXPECT_FALSE(s->hasPendingActivity());  // no listeners
  s->addEventListener(AtomicString("message"), adoptRef(new dom::NativeEventListener([](dom::Event&) {})), false);
  EXPECT_TRUE(s->hasPendingActivity());
  s->close();
  EXPECT_EQ(s->readyState(), 2);
  EXPECT_FALSE(s->hasPendingActivity());
  s->close();  // idempotent
  EXPECT_EQ(s->readyState(), 2);
}

#ifdef CPP_HTML_ENABLE_CURL

// --- connections ---------------------------------------------------------------------------------------------------------

TEST(Sse, MessagesArriveInOrderWithTypesAndIds) {
  ASSERT_GT(server().port, 0);
  Fixture f;
  auto s = f.open("/es/basic");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("message") >= 3; }));
  EXPECT_EQ(rec.joined().substr(0, rec.joined().find(",error")),
            std::string("open,message:message:one:,message:custom:two:7,message:message:a\nb:7"));
  EXPECT_EQ(rec.origins.at(0), server().origin());
  EXPECT_EQ(s->lastEventId(), String("7"));
  s->close();
}

TEST(Sse, EventNamesAreNotLatin1OrCutAtNul) {
  Fixture f;
  auto s = f.open("/es/event-names");
  Rec rec(*s);
  std::vector<std::string> heard;
  const std::pair<std::string, const char*> names[] = {{"caf\xC3\xA9", "cafe-acute"}, {"caf\xC3\x83\xC2\xA9", "mojibake"},
                                                       {std::string("a\0b", 3), "a-nul-b"}, {"a", "a"}, {"message", "message"}};
  for (const auto& [type, label] : names)
    s->addEventListener(AtomicString::fromUtf8(type),
                        adoptRef(new dom::NativeEventListener([&heard, label = label](dom::Event&) { heard.push_back(label); })), false);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("message") >= 3; }));
  EXPECT_EQ(heard, (std::vector<std::string>{"cafe-acute", "a-nul-b", "message"}));
  s->close();
}

// The loader preflights a cross-origin request carrying Last-Event-ID, as it would an author header; Fetch preflights
// only with the unsafe-request flag, which EventSource does not set. Needs a change in src/loader.
TEST(Sse, CrossOriginReconnectSendsNoPreflight) {
  TEST_SKIP_UNTIL("loader");
  Env other("http://example.com/page");
  ExceptionState es;
  auto s = EventSource::create(other.ctx(), String::fromUtf8(server().origin() + "/es/cors-reconnect?k=" + freshKey("cors")),
                               EventSourceInit(), es);
  Rec rec(*s);
  EXPECT_TRUE(other.runUntil([&] { return rec.count("message") >= 2 || s->readyState() == 2; }));
  EXPECT_EQ(rec.joined(), std::string("open,message:message:first:a1,error,open,message:message:lastid=a1:a1"));
  s->close();
}

TEST(Sse, ReconnectsWithRetryAndLastEventId) {
  Fixture f;
  auto s = f.open("/es/reconnect?k=" + freshKey("one"));
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("message") >= 2; }));
  // The stream ended after "first": error (CONNECTING again), then the retry delay of 40 ms, then a new request.
  EXPECT_EQ(rec.joined(), std::string("open,message:message:first:a1,error,open,message:message:lastid=a1:a1"));
  EXPECT_NEAR(s->reconnectSeconds(), 0.04, 1e-9);
  EXPECT_EQ(s->readyState(), 1);
  s->close();
  EXPECT_EQ(s->readyState(), 2);
  f.env.runFor(0.2);
  EXPECT_EQ(rec.count("message"), 2u);  // closed: no further reconnection
}

TEST(Sse, DefaultReconnectTimeIsThreeSeconds) {
  Fixture f;
  auto s = f.open("/es/status?code=200");  // text/event-stream, one event, then the stream ends
  Rec rec(*s);
  EXPECT_EQ(s->reconnectSeconds(), 3.0);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("error") >= 1; }));
  EXPECT_EQ(s->readyState(), 0);  // waiting to reconnect, the retry time unchanged
  f.env.runFor(0.3);
  EXPECT_EQ(rec.count("open"), 1u);
  s->close();
  f.env.runFor(0.1);
}

TEST(Sse, FailuresThatMustNotReconnect) {
  Fixture f;
  for (const char* path : {"/es/status?code=404", "/es/status?code=500", "/es/status?code=503", "/es/wrong-type", "/es/no-content"}) {
    auto s = f.open(path);
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return s->readyState() == 2; })) << path;
    EXPECT_EQ(rec.joined(), std::string("error")) << path;  // never opened, one error, CLOSED
    f.env.runFor(0.1);
    EXPECT_EQ(rec.events.size(), 1u) << path;
  }
  Env other("http://example.com/page");  // cross-origin without Access-Control-Allow-Origin: a CORS failure is final
  ExceptionState es;
  auto s = EventSource::create(other.ctx(), String::fromUtf8(server().origin() + "/es/hold"), EventSourceInit(), es);
  Rec rec(*s);
  EXPECT_TRUE(other.runUntil([&] { return s->readyState() == 2; }));
  EXPECT_EQ(rec.joined(), std::string("error"));
  auto ok = EventSource::create(other.ctx(), String::fromUtf8(server().origin() + "/es/cors-ok"), EventSourceInit(), es);
  Rec okRec(*ok);
  EXPECT_TRUE(other.runUntil([&] { return okRec.count("message") == 1; }));
  EXPECT_EQ(okRec.joined(), std::string("open,message:message:cors:"));
  ok->close();
}

TEST(Sse, ConnectionRefusedReconnects) {
  Fixture f;
  ExceptionState es;
  auto s = EventSource::create(f.env.ctx(), "http://127.0.0.1:1/x", EventSourceInit(), es);
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("error") >= 1; }));
  EXPECT_EQ(s->readyState(), 0);  // a network error is not final: CONNECTING, waiting for the next attempt
  s->close();
}

TEST(Sse, RequestHeadersAndRedirects) {
  Fixture f;
  auto s = f.open("/es/headers");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("message") >= 1; }));
  const std::string& e = rec.events.back();
  EXPECT_TRUE(e.find("\"accept\": \"text/event-stream\"") != std::string::npos) << e;
  EXPECT_TRUE(e.find("last-event-id") == std::string::npos) << e;  // none on the first connection
  EXPECT_TRUE(e.find("\"cache-control\": \"no-store\"") != std::string::npos || e.find("no-cache") != std::string::npos) << e;
  s->close();
  auto r = f.open("/es/redirect");  // redirects are followed
  Rec redirected(*r);
  EXPECT_TRUE(f.env.runUntil([&] { return redirected.count("message") >= 1; }));
  EXPECT_EQ(redirected.events.at(1), std::string("message:message:held:"));
  r->close();
}

TEST(Sse, CloseFromAHandlerStopsEverything) {
  Fixture f;
  auto s = f.open("/es/basic");
  size_t seen = 0;
  s->addEventListener(AtomicString("message"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
    if (++seen == 1) s->close();
  })), false);
  f.env.runFor(0.5);
  EXPECT_EQ(seen, 1u);  // later events of the same chunk were not delivered
  EXPECT_EQ(s->readyState(), 2);
  auto t = f.open("/es/reconnect?k=" + freshKey("closeInError"));
  size_t errors = 0;
  t->addEventListener(AtomicString("error"), adoptRef(new dom::NativeEventListener([&](dom::Event&) { ++errors; t->close(); })), false);
  f.env.runFor(0.6);
  EXPECT_EQ(errors, 1u);
  EXPECT_EQ(t->readyState(), 2);
}

TEST(Sse, LongStreamsRotateWithoutAnErrorEvent) {
  size_t saved = EventSource::rotateBytes;
  EventSource::rotateBytes = 40000;  // the real cap is 32 MiB
  Fixture f;
  auto s = f.open("/es/seq?n=300&size=1000");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.count("message") >= 300; }));
  EventSource::rotateBytes = saved;
  EXPECT_EQ(rec.count("open"), 1u);
  EXPECT_EQ(rec.count("error"), 0u);
  EXPECT_GE(s->rotations(), 1u);  // how many depends on how the bytes were chunked
  for (size_t i = 0; i < 300; ++i) {
    std::string& e = rec.events.at(1 + i);
    ASSERT_EQ(e.rfind("message:message:" + std::to_string(i) + ":", 0), 0u) << i << " " << e.substr(0, 40);  // each event once, in order
  }
  s->close();
}

TEST(Sse, ContextDestroyedAndDroppedSources) {
  Fixture f;
  {
    Env gone(server().origin() + "/es/page.html");
    ExceptionState es;
    auto a = EventSource::create(gone.ctx(), String::fromUtf8(server().origin() + "/es/hold"), EventSourceInit(), es);
    auto b = EventSource::create(gone.ctx(), String::fromUtf8(server().origin() + "/es/reconnect?k=" + freshKey("ctx")), EventSourceInit(), es);
    Rec rec(*a);
    gone.runUntil([&] { return rec.count("message") >= 1; });
    gone.doc->notifyContextDestroyed();
    gone.runFor(0.3);
    EXPECT_EQ(a->readyState(), 2);
    EXPECT_EQ(b->readyState(), 2);
  }
  {
    auto dropped = f.open("/es/hold");  // the last reference goes while the load is in flight
  }
  f.env.runFor(0.2);
}

#endif  // CPP_HTML_ENABLE_CURL
