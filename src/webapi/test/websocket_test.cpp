// webapi_unit: WebSocket (WebSockets Standard, RFC 6455). The protocol layer (UTF-8, handshake, framing, reassembly,
// hostile streams) runs on bytes alone; the connection cases run against src/webapi/test/ws_server.py over both
// transports (libcurl CONNECT_ONLY and BSD sockets). Message contents are read through WebSocket::setMessageTap
// because MessageEvent::data() is a JS value and this binary has no realm; tests/bindings has no websocket suite yet.
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>
#include <thread>

#include "base/event_loop.h"
#include "base/time.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "framework/test.h"
#include "loader/cookie_jar.h"
#include "webapi/file/blob.h"
#include "webapi/websocket/websocket.h"

using namespace web;
using namespace web::webapi;
using web::webapi::ws::Opcode;

namespace {

Bytes bytesOf(std::string_view s) { return Bytes(s.begin(), s.end()); }
std::string strOf(ByteSpan b) { return std::string(b.begin(), b.end()); }

// A server frame (unmasked unless asked), for feeding the parser.
Bytes srvFrame(unsigned op, std::string_view payload, bool fin = true, unsigned rsv = 0, bool masked = false) {
  Bytes out{static_cast<uint8_t>((fin ? 0x80 : 0) | (rsv << 4) | op)};
  size_t n = payload.size();
  uint8_t m = masked ? 0x80 : 0;
  if (n < 126) out.push_back(static_cast<uint8_t>(m | n));
  else if (n < 65536) out.insert(out.end(), {static_cast<uint8_t>(m | 126), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(n)});
  else {
    out.push_back(m | 127);
    for (int s = 56; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(n) >> s));
  }
  if (masked) out.insert(out.end(), 4, 0);
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}
Bytes cat(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
  return out;
}

using Items = std::vector<ws::Incoming>;
Items parse(const Bytes& data, size_t chunk = 0) {
  ws::MessageParser parser;
  Items out;
  if (!chunk) chunk = data.size() ? data.size() : 1;
  for (size_t i = 0; i < data.size(); i += chunk) parser.feed(ByteSpan(data).subspan(i, std::min(chunk, data.size() - i)), out);
  return out;
}
using Kind = ws::Incoming::Kind;

uint32_t lcg(uint32_t& s) { return s = s * 1664525u + 1013904223u; }

// Reference UTF-8 decoder (RFC 3629 definition by code point range), for the validator's cross-check.
bool refValid(const Bytes& b) {
  for (size_t i = 0; i < b.size();) {
    uint8_t c = b[i];
    size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (!n || i + n > b.size()) return false;
    uint32_t cp = n == 1 ? c : c & (0xFF >> (n + 1));
    for (size_t k = 1; k < n; ++k) {
      if ((b[i + k] & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (b[i + k] & 0x3F);
    }
    static const uint32_t kMin[] = {0, 0, 0x80, 0x800, 0x10000};
    if (n > 1 && cp < kMin[n]) return false;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += n;
  }
  return true;
}

// --- a document with a loop and fetcher, and the Python server ------------------------------------------------------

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
    std::string script = std::string(CPP_HTML_SOURCE_DIR) + "/src/webapi/test/ws_server.py";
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
};
Server& server() {
  static Server s;
  return s;
}

// Records what a WebSocket dispatches: "open", "error", "close:<code>:<clean 0|1>:<reason>", and messages ("T:" / "B:").
struct Rec {
  explicit Rec(WebSocket& s) : ws(&s) {
    for (const char* t : {"open", "error", "close"})
      s.addEventListener(AtomicString(t), adoptRef(new dom::NativeEventListener([this, t](dom::Event& e) {
        if (std::string(t) == "close") {
          auto& c = static_cast<dom::CloseEvent&>(e);
          events.push_back("close:" + std::to_string(c.code()) + ":" + (c.wasClean() ? "1" : "0") + ":" + c.reason().toUtf8());
        } else {
          events.push_back(t);
        }
      })), false);
    s.addEventListener(AtomicString("message"), adoptRef(new dom::NativeEventListener([this](dom::Event&) { events.push_back("message"); })), false);
    s.setMessageTap([this](bool text, ByteSpan data) { (text ? texts : bins).push_back(text ? strOf(data) : strOf(data)); order.push_back(text); });
  }
  std::string joined() const {
    std::string out;
    for (const std::string& e : events) out += (out.empty() ? "" : ",") + e;
    return out;
  }
  bool closed() const { return ws->state() == WebSocket::State::Closed && !events.empty() && events.back().rfind("close", 0) == 0; }
  WebSocket* ws;
  std::vector<std::string> events, texts, bins;
  std::vector<bool> order;
};

struct Fixture {
  explicit Fixture(bool sockets = false, const std::string& page = "http://example.com/page") : env(page) {
    ws::testHooks().forceSockets = sockets;
  }
  ~Fixture() {
    ws::testHooks().forceSockets = false;
    ws::testHooks().closeTimeoutSeconds = 2.0;
    ws::testHooks().openPumpSeconds = 1.0;
    ws::testHooks().maxUnconsumed = 1u << 20;
  }
  RefPtr<WebSocket> open(const std::string& path, const WebSocketProtocols& protocols = String()) {
    ExceptionState es;
    auto s = WebSocket::create(env.ctx(), String::fromUtf8("ws://127.0.0.1:" + std::to_string(server().port) + path), protocols, es);
    EXPECT_FALSE(es.hadException()) << es.message().toUtf8();
    return s;
  }
  Env env;
};

// Runs a body over both transports.
template <class F>
void bothTransports(F body) {
  for (bool sockets : {false, true}) {
    Fixture f(sockets);
    body(f);
  }
}
#endif

Bytes pattern(size_t n) {
  Bytes b(n);
  for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(i * 7 + (i >> 8));
  return b;
}

}  // namespace

// --- UTF-8, base64, handshake pieces -----------------------------------------------------------------------------------

TEST(WsProto, Utf8Validation) {
  for (const char* ok : {"", "abc", "\xC2\xA3", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xF4\x8F\xBF\xBF", "\xC2\x80", "\xDF\xBF"})
    EXPECT_TRUE(ws::isValidUtf8(asBytes(ok))) << ok;
  for (const char* bad : {"\x80", "\xC0\x80", "\xC1\xBF", "\xE0\x80\x80", "\xE0\x9F\xBF", "\xED\xA0\x80", "\xED\xBF\xBF", "\xF0\x80\x80\x80",
                          "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xFF", "\xC2", "\xE2\x82", "\xF0\x9F\x98", "\xC2\x41", "\xE2\x82\x41"})
    EXPECT_FALSE(ws::isValidUtf8(asBytes(std::string_view(bad)))) << "bad sequence";
  // Streamed in two pieces anywhere inside a sequence.
  Bytes euro = bytesOf("\xE2\x82\xAC");
  for (size_t cut = 0; cut <= 3; ++cut) {
    ws::Utf8Validator v;
    EXPECT_TRUE(v.feed(ByteSpan(euro).subspan(0, cut)) && v.feed(ByteSpan(euro).subspan(cut)) && v.complete());
  }
  uint32_t seed = 12345;
  for (int i = 0; i < 30000; ++i) {  // random short sequences against the reference decoder, biased toward high bytes
    Bytes b(lcg(seed) % 6);
    for (uint8_t& c : b) c = (lcg(seed) >> 16) % 3 ? 0x80 + (lcg(seed) >> 16) % 0x80 : (lcg(seed) >> 16) & 0xFF;
    EXPECT_EQ(ws::isValidUtf8(b), refValid(b));
  }
}

TEST(WsProto, AcceptKeyAndTokens) {
  EXPECT_EQ(ws::computeAccept("dGhlIHNhbXBsZSBub25jZQ=="), std::string("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));  // RFC 6455 §1.3
  EXPECT_EQ(ws::base64Encode(asBytes(std::string_view("Ma"))), std::string("TWE="));
  EXPECT_EQ(ws::base64Encode(asBytes(std::string_view("M"))), std::string("TQ=="));
  EXPECT_EQ(ws::base64Encode(Bytes()), std::string(""));
  EXPECT_TRUE(ws::isToken("chat") && ws::isToken("a.b-c_d+e") && ws::isToken("x!#$%&'*^`|~"));
  for (const char* t : {"", "a b", "a,b", "a/b", "a\"b", "a(b", "a;b", "a=b", "a?b", "é", "a\tb"}) EXPECT_FALSE(ws::isToken(t)) << t;
  for (unsigned c : {1000u, 1001u, 1002u, 1003u, 1007u, 1008u, 1009u, 1010u, 1011u, 1012u, 1013u, 1014u, 3000u, 4999u}) EXPECT_TRUE(ws::isValidWireCloseCode(c)) << c;
  for (unsigned c : {0u, 999u, 1004u, 1005u, 1006u, 1015u, 1016u, 2999u, 5000u, 65535u}) EXPECT_FALSE(ws::isValidWireCloseCode(c)) << c;
}

TEST(WsProto, ClientFramesAreMasked) {
  Bytes out;
  ws::appendClientFrame(out, Opcode::Text, asBytes(std::string_view("Hello")), true, 0x37fa213d);  // RFC 6455 §5.7 example
  EXPECT_EQ(out, (Bytes{0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58}));
  out.clear();
  ws::appendClientFrame(out, Opcode::Binary, Bytes(), false, 0);
  EXPECT_EQ(out, (Bytes{0x02, 0x80, 0, 0, 0, 0}));
  for (size_t n : {125u, 126u, 65535u, 65536u, 100000u}) {  // the three length forms
    Bytes payload = pattern(n), frame;
    ws::appendClientFrame(frame, Opcode::Binary, payload, true, 0xA1B2C3D4);
    size_t header = n < 126 ? 2 : n < 65536 ? 4 : 10;
    EXPECT_EQ(frame.size(), header + 4 + n);
    EXPECT_EQ(frame[1] & 0x80, 0x80);
    EXPECT_EQ(frame[1] & 0x7F, n < 126 ? static_cast<int>(n) : n < 65536 ? 126 : 127);
    uint8_t key[4] = {0xA1, 0xB2, 0xC3, 0xD4};
    bool same = true;
    for (size_t i = 0; i < n; ++i) same &= (frame[header + 4 + i] ^ key[i & 3]) == payload[i];
    EXPECT_TRUE(same);
  }
  EXPECT_EQ(ws::closeBody(1000, "bye"), (Bytes{0x03, 0xE8, 'b', 'y', 'e'}));
  EXPECT_TRUE(ws::closeBody(0, "ignored").empty());
}

TEST(WsProto, HandshakeRequestAndResponse) {
  ws::HandshakeRequest r;
  r.target = "/chat?x=1";
  r.host = "example.com:81";
  r.origin = "http://page.test";
  r.key = "dGhlIHNhbXBsZSBub25jZQ==";
  r.protocols = {"chat", "superchat"};
  r.userAgent = "UA\r\nInjected: 1";
  r.cookie = "a=b";
  std::string req = ws::buildHandshakeRequest(r);
  for (const char* want : {"GET /chat?x=1 HTTP/1.1\r\n", "Host: example.com:81\r\n", "Upgrade: websocket\r\n", "Connection: Upgrade\r\n",
                           "Origin: http://page.test\r\n", "Sec-WebSocket-Version: 13\r\n", "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n",
                           "Sec-WebSocket-Protocol: chat, superchat\r\n", "Cookie: a=b\r\n", "User-Agent: UAInjected: 1\r\n"})
    EXPECT_TRUE(req.find(want) != std::string::npos) << want;
  EXPECT_TRUE(req.find("Sec-WebSocket-Extensions") == std::string::npos);
  EXPECT_TRUE(req.size() > 4 && req.compare(req.size() - 4, 4, "\r\n\r\n") == 0);

  const std::string good = "HTTP/1.1 101 Switching Protocols\r\nupgrade: WebSocket\r\nCONNECTION: keep-alive, Upgrade\r\n"
                           "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\nSec-WebSocket-Protocol: chat\r\nSet-Cookie: k=v\r\n\r\nFRAMES";
  ws::HandshakeResponse resp;
  EXPECT_FALSE(ws::parseHandshakeResponse(asBytes(std::string_view(good).substr(0, 40)), r, resp));  // needs more bytes
  EXPECT_TRUE(ws::parseHandshakeResponse(asBytes(good), r, resp));
  EXPECT_TRUE(resp.ok) << resp.error;
  EXPECT_EQ(resp.protocol, std::string("chat"));
  EXPECT_EQ(resp.setCookies, (std::vector<std::string>{"k=v"}));
  EXPECT_EQ(good.substr(resp.consumed), std::string("FRAMES"));

  auto bad = [&](std::string from, std::string to) {
    std::string text = good;
    size_t at = text.find(from);
    text.replace(at, from.size(), to);
    ws::HandshakeResponse x;
    EXPECT_TRUE(ws::parseHandshakeResponse(asBytes(text), r, x));
    return x.ok;
  };
  EXPECT_FALSE(bad("101 Switching", "200 OK"));
  EXPECT_FALSE(bad("101", "301"));
  EXPECT_FALSE(bad("HTTP/1.1", "ICY"));
  EXPECT_FALSE(bad("upgrade: WebSocket", "upgrade: h2c"));
  EXPECT_FALSE(bad("upgrade: WebSocket", "x-upgrade: websocket"));
  EXPECT_FALSE(bad("CONNECTION: keep-alive, Upgrade", "Connection: keep-alive"));
  EXPECT_FALSE(bad("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", "s3pPLMBiTxaQ9kYGzzhZRbK+xOo"));
  EXPECT_FALSE(bad("Sec-WebSocket-Protocol: chat", "Sec-WebSocket-Protocol: other"));
  EXPECT_FALSE(bad("Sec-WebSocket-Protocol: chat", "Sec-WebSocket-Protocol: chat\r\nSec-WebSocket-Protocol: chat"));
  EXPECT_FALSE(bad("Set-Cookie: k=v", "Sec-WebSocket-Extensions: permessage-deflate"));
  EXPECT_FALSE(bad("Set-Cookie: k=v", "no colon here"));
  EXPECT_TRUE(bad("Sec-WebSocket-Protocol: chat\r\n", ""));  // a server may pick no subprotocol
  ws::HandshakeResponse huge;
  Bytes flood(ws::kMaxHandshakeBytes + 10, 'a');
  EXPECT_TRUE(ws::parseHandshakeResponse(flood, r, huge));  // no blank line within the cap: an error, not more buffering
  EXPECT_FALSE(huge.ok);
}

// --- reassembly and hostile streams ----------------------------------------------------------------------------------

TEST(WsProto, MessagesAndFragmentation) {
  Items a = parse(cat({srvFrame(1, "Hello"), srvFrame(2, std::string("\0\xFF", 2)), srvFrame(9, "p"), srvFrame(10, "q")}));
  ASSERT_EQ(a.size(), 4u);
  EXPECT_TRUE(a[0].kind == Kind::Text);
  EXPECT_EQ(strOf(a[0].data), std::string("Hello"));
  EXPECT_TRUE(a[1].kind == Kind::Binary);
  EXPECT_EQ(a[1].data.size(), 2u);
  EXPECT_TRUE(a[2].kind == Kind::Ping && a[3].kind == Kind::Pong);
  // Fragments with a control frame between them, fed whole and a byte at a time.
  Bytes frag = cat({srvFrame(1, "Hel", false), srvFrame(9, "mid"), srvFrame(0, "lo ", false), srvFrame(0, "W\xC3\xB6rld")});
  for (size_t chunk : {size_t(0), size_t(1), size_t(3)}) {
    Items b = parse(frag, chunk);
    ASSERT_EQ(b.size(), 2u);
    EXPECT_TRUE(b[0].kind == Kind::Ping);
    EXPECT_EQ(strOf(b[1].data), std::string("Hello W\xC3\xB6rld"));
  }
  // A multibyte character split across fragments, and a 100000-byte message in one frame.
  Items c = parse(cat({srvFrame(1, "a\xE2\x82", false), srvFrame(0, "\xAC")}));
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(strOf(c[0].data), std::string("a\xE2\x82\xAC"));
  Items d = parse(srvFrame(2, std::string(100000, 'x')), 4096);
  ASSERT_EQ(d.size(), 1u);
  EXPECT_EQ(d[0].data.size(), 100000u);
  // Empty messages and empty fragments.
  Items e = parse(cat({srvFrame(1, ""), srvFrame(2, "", false), srvFrame(0, "", false), srvFrame(0, "z")}));
  ASSERT_EQ(e.size(), 2u);
  EXPECT_TRUE(e[0].data.empty() && e[1].data.size() == 1);
}

TEST(WsProto, CloseFrames) {
  Items a = parse(srvFrame(8, std::string("\x03\xE8", 2) + "bye"));
  ASSERT_EQ(a.size(), 1u);
  EXPECT_TRUE(a[0].kind == Kind::Close);
  EXPECT_EQ(a[0].code, 1000);
  EXPECT_EQ(a[0].reason, std::string("bye"));
  Items b = parse(srvFrame(8, ""));
  EXPECT_EQ(b[0].code, 1005);  // no status code received
  Items c = parse(srvFrame(8, std::string("\x0F\xA0", 2)));  // 4000
  EXPECT_EQ(c[0].code, 4000);
}

TEST(WsProto, MalformedStreamsFailWithTheRightCode) {
  struct Case { const char* name; Bytes data; unsigned code; };
  std::string tooBig(1, char(0x82));
  tooBig += char(127);
  for (int i = 0; i < 8; ++i) tooBig += char(i == 3 ? 1 : 0);  // 2^32 bytes, above the 64 MiB cap
  std::string top = std::string(1, char(0x82)) + char(127) + std::string(1, char(0x80)) + std::string(7, '\0');
  std::string nonMin16 = std::string("\x82\x7E\x00\x05", 4), nonMin64 = std::string("\x82\x7F\0\0\0\0\0\0\0\x05", 10);
  std::vector<Case> cases = {
      {"masked", srvFrame(1, "hi", true, 0, true), 1002}, {"rsv1", srvFrame(1, "hi", true, 4), 1002}, {"rsv3", srvFrame(2, "hi", true, 1), 1002},
      {"opcode3", srvFrame(3, "hi"), 1002}, {"opcode7", srvFrame(7, ""), 1002}, {"opcode11", srvFrame(11, ""), 1002},
      {"fragmented ping", srvFrame(9, "x", false), 1002}, {"long ping", srvFrame(9, std::string(126, 'x')), 1002},
      {"long close", srvFrame(8, std::string(126, 'x')), 1002}, {"continuation first", srvFrame(0, "x"), 1002},
      {"new data inside fragments", cat({srvFrame(1, "a", false), srvFrame(2, "b")}), 1002}, {"close of one byte", srvFrame(8, "x"), 1002},
      {"close 1004", srvFrame(8, std::string("\x03\xEC", 2)), 1002}, {"close 1005", srvFrame(8, std::string("\x03\xED", 2)), 1002},
      {"close 1006", srvFrame(8, std::string("\x03\xEE", 2)), 1002}, {"close 5000", srvFrame(8, std::string("\x13\x88", 2)), 1002},
      {"close 0", srvFrame(8, std::string("\0\0", 2)), 1002}, {"top bit", bytesOf(top), 1002}, {"non-minimal 16", bytesOf(nonMin16 + "hello"), 1002},
      {"non-minimal 64", bytesOf(nonMin64 + "hello"), 1002}, {"bad utf8 text", srvFrame(1, "\xFF"), 1007}, {"overlong text", srvFrame(1, "\xC0\x80"), 1007},
      {"surrogate text", srvFrame(1, "\xED\xA0\x80"), 1007}, {"text ends inside a sequence", srvFrame(1, "a\xE2\x82"), 1007},
      {"fragment breaks a sequence", cat({srvFrame(1, "\xE2\x82", false), srvFrame(0, "x")}), 1007},
      {"close reason utf8", srvFrame(8, std::string("\x03\xE8", 2) + "\xC0\x80"), 1007}, {"too big", bytesOf(tooBig), 1009}};
  for (const Case& c : cases) {
    for (size_t chunk : {size_t(0), size_t(1)}) {
      Items items = parse(cat({srvFrame(1, "ok"), c.data, srvFrame(1, "after")}), chunk);
      ASSERT_GE(items.size(), 2u) << c.name;
      EXPECT_TRUE(items[0].kind == Kind::Text) << c.name;
      EXPECT_TRUE(items.back().kind == Kind::Failure) << c.name;
      EXPECT_EQ(items.back().code, c.code) << c.name;
      EXPECT_EQ(items.size(), 2u) << c.name;  // nothing is parsed after the failure
    }
  }
}

TEST(WsProto, TruncationAndCorruptionSweeps) {
  Bytes stream = cat({srvFrame(1, "hello"), srvFrame(2, pattern(300).empty() ? "" : strOf(pattern(300))), srvFrame(9, "p"), srvFrame(1, "a", false),
                      srvFrame(0, "b"), srvFrame(8, std::string("\x03\xE8", 2) + "x")});
  Items whole = parse(stream);
  ASSERT_EQ(whole.size(), 5u);
  for (size_t cut = 0; cut <= stream.size(); ++cut) {  // every prefix parses to a prefix of the messages, never a failure
    Items part = parse(Bytes(stream.begin(), stream.begin() + static_cast<std::ptrdiff_t>(cut)), 7);
    EXPECT_LE(part.size(), whole.size());
    for (size_t i = 0; i < part.size(); ++i) EXPECT_TRUE(part[i].kind == whole[i].kind && part[i].data == whole[i].data);
  }
  uint32_t seed = 99;
  size_t failures = 0;
  for (int round = 0; round < 3000; ++round) {  // random corruption in random chunks: no crash, nothing after a failure
    Bytes mutated = stream;
    for (int k = 0, flips = 1 + lcg(seed) % 4; k < flips; ++k) mutated[(lcg(seed) >> 8) % mutated.size()] = static_cast<uint8_t>(lcg(seed) >> 16);
    Items items = parse(mutated, 1 + (lcg(seed) >> 12) % 40);
    for (size_t i = 0; i + 1 < items.size(); ++i) EXPECT_FALSE(items[i].kind == Kind::Failure);
    failures += !items.empty() && items.back().kind == Kind::Failure;
  }
  EXPECT_GT(failures, 100u);
  for (int round = 0; round < 500; ++round) {  // pure noise
    Bytes noise(1 + lcg(seed) % 200);
    for (uint8_t& b : noise) b = static_cast<uint8_t>(lcg(seed) >> 16);
    parse(noise, 1 + (lcg(seed) >> 12) % 17);
  }
}

// --- the constructor and the argument checks (no connection is needed) ------------------------------------------------

TEST(Ws, ConstructorValidation) {
  Env env;
  ExceptionState es;
  auto code = [&] { auto c = es.code(); es.clear(); return c; };
  EXPECT_TRUE(WebSocket::create(env.ctx(), "http://", String(), es) == nullptr);
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  WebSocket::create(env.ctx(), "ftp://example.com/", String(), es);
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  WebSocket::create(env.ctx(), "ws://example.com/#frag", String(), es);
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  WebSocket::create(env.ctx(), "ws://127.0.0.1:1/", String("bad proto"), es);
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  WebSocket::create(env.ctx(), "ws://127.0.0.1:1/", String(""), es);  // an explicit empty protocol is not a token
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  WebSocket::create(env.ctx(), "ws://127.0.0.1:1/", std::vector<String>{"a", "b", "a"}, es);
  EXPECT_TRUE(code() == DOMExceptionCode::SyntaxError);
  // http and https map to ws and wss; relative URLs resolve against the document.
  auto s = WebSocket::create(env.ctx(), "http://127.0.0.1:1/x?y", std::vector<String>{"a", "b"}, es);
  ASSERT_TRUE(s != nullptr);
  EXPECT_EQ(s->url(), String("ws://127.0.0.1:1/x?y"));
  EXPECT_EQ(s->readyState(), 0);
  EXPECT_EQ(s->extensions(), String(""));
  EXPECT_EQ(s->protocol(), String(""));
  EXPECT_TRUE(s->binaryType() == BinaryType::Blob);
  auto t = WebSocket::create(env.ctx(), "/relative", String(), es);
  ASSERT_TRUE(t != nullptr);
  EXPECT_EQ(t->url(), String("ws://example.com/relative"));
  EXPECT_EQ(WebSocket::create(env.ctx(), "HTTPS://Example.COM:443/", String(), es)->url(), String("wss://example.com/"));
  // Mixed content: an insecure ws: URL from an https page is blocked unless it is loopback.
  Env secure("https://example.com/page");
  WebSocket::create(secure.ctx(), "ws://example.com/", String(), es);
  EXPECT_TRUE(code() == DOMExceptionCode::SecurityError);
  EXPECT_TRUE(WebSocket::create(secure.ctx(), "ws://localhost:1/", String(), es) != nullptr);
  EXPECT_TRUE(WebSocket::create(secure.ctx(), "wss://example.com/", String(), es) != nullptr);
  EXPECT_FALSE(es.hadException());
}

TEST(Ws, CloseAndSendArgumentChecks) {
  Env env;
  ExceptionState es;
  auto s = WebSocket::create(env.ctx(), "ws://127.0.0.1:1/", String(), es);
  s->send(WebSocketSendData(String("x")), es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);  // still CONNECTING
  es.clear();
  s->send(WebSocketSendData(Bytes{1}), es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  es.clear();
  for (unsigned c : {0u, 999u, 1001u, 1005u, 2999u, 5000u}) {
    s->close(static_cast<unsigned short>(c), std::nullopt, es);
    EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidAccessError) << c;
    es.clear();
  }
  s->close(1000, String(std::string(124, 'a').c_str()), es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  std::string snow;  // 31 four-byte characters = 124 bytes; 30 = 120
  for (int i = 0; i < 31; ++i) snow += "\xF0\x9F\x98\x80";
  s->close(1000, String::fromUtf8(snow), es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  EXPECT_EQ(s->readyState(), 0);  // none of the invalid calls changed the state
  s->close(4999, String(std::string(123, 'a').c_str()), es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(s->readyState(), 2);  // closing while connecting
  s->close(std::nullopt, std::nullopt, es);  // already CLOSING: ignored
  EXPECT_FALSE(es.hadException());
}

#ifdef CPP_HTML_ENABLE_CURL

// --- connections against ws_server.py ---------------------------------------------------------------------------------

TEST(Ws, EchoTextAndBinaryOverBothTransports) {
  ASSERT_GT(server().port, 0);
  bothTransports([](Fixture& f) {
    auto s = f.open("/echo");
    Rec rec(*s);
    s->setBinaryType(BinaryType::ArrayBuffer);
    EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open; }));
    ExceptionState es;
    const std::string text = "h\xC3\xA9llo w\xC3\xB6rld \xE2\x9C\x93 \xF0\x9F\x98\x80";
    s->send(WebSocketSendData(String::fromUtf8(text)), es);
    s->send(WebSocketSendData(String("")), es);
    s->send(WebSocketSendData(Bytes{0, 1, 2, 0xFF}), es);
    RefPtr<Blob> blob = Blob::create(SharedBuffer::create(std::string_view("blob bytes")), String("text/plain"));
    s->send(WebSocketSendData(blob), es);
    EXPECT_FALSE(es.hadException());
    EXPECT_EQ(s->bufferedAmount(), text.size() + 4 + 10u);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.order.size() == 4; }));
    EXPECT_EQ(rec.joined(), std::string("open,message,message,message,message"));
    EXPECT_EQ(rec.texts, (std::vector<std::string>{text, ""}));
    EXPECT_EQ(rec.bins, (std::vector<std::string>{std::string("\0\1\2\xFF", 4), "blob bytes"}));
    EXPECT_EQ(rec.order, (std::vector<bool>{true, true, false, false}));
    EXPECT_EQ(s->bufferedAmount(), 0u);  // everything was written
    s->close(1000, String("done"), es);
    EXPECT_EQ(s->readyState(), 2);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
    EXPECT_EQ(rec.events.back(), std::string("close:1000:1:done"));
    EXPECT_EQ(s->readyState(), 3);
  });
}

TEST(Ws, LargeMessagesUseThe16And64BitLengths) {
  Fixture f;
  auto s = f.open("/echo");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open; }));
  ExceptionState es;
  std::vector<size_t> sizes = {125, 126, 65535, 65536, 300000};
  for (size_t n : sizes) s->send(WebSocketSendData(pattern(n)), es);
  s->send(WebSocketSendData(String::fromUtf8(std::string(70000, 'z'))), es);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.order.size() == sizes.size() + 1; }));
  ASSERT_EQ(rec.bins.size(), sizes.size());
  for (size_t i = 0; i < sizes.size(); ++i) EXPECT_EQ(rec.bins[i], strOf(pattern(sizes[i])));
  EXPECT_EQ(rec.texts.at(0).size(), 70000u);
  EXPECT_EQ(s->bufferedAmount(), 0u);
}

TEST(Ws, FragmentedMessagesAndAutomaticPong) {
  bothTransports([](Fixture& f) {
    auto s = f.open("/fragments");
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.order.size() == 2; }));
    EXPECT_EQ(rec.texts, (std::vector<std::string>{"Hello W\xC3\xB6rld"}));
    EXPECT_EQ(rec.bins, (std::vector<std::string>{std::string("\1\2\3\4", 4)}));
    ExceptionState es;
    s->close(std::nullopt, std::nullopt, es);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
    EXPECT_EQ(rec.events.back(), std::string("close:1005:1:"));  // the server echoed an empty Close
  });
  Fixture f;  // a ping is answered with a pong carrying the same body (the server reports it back)
  auto s = f.open("/ping");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return !rec.texts.empty(); }));
  EXPECT_EQ(rec.texts.at(0), std::string("pong:hi"));
}

TEST(Ws, ServerInitiatedClose) {
  bothTransports([](Fixture& f) {
    auto s = f.open("/server-close?code=4001&reason=bye");
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
    EXPECT_EQ(rec.joined(), std::string("open,close:4001:1:bye"));  // clean: no error event
    EXPECT_EQ(s->readyState(), 3);
    ExceptionState es;
    s->send(WebSocketSendData(String("late")), es);  // after CLOSED: no throw, it only counts
    EXPECT_FALSE(es.hadException());
    EXPECT_EQ(s->bufferedAmount(), 4u);
    f.env.runFor(0.1);
    EXPECT_EQ(s->bufferedAmount(), 4u);  // and never drains
    EXPECT_EQ(rec.events.size(), 2u);
  });
  Fixture f;  // the server closes in answer to a message
  auto s = f.open("/close-on-text");
  Rec rec(*s);
  f.env.runUntil([&] { return s->state() == WebSocket::State::Open; });
  ExceptionState es;
  s->send(WebSocketSendData(String("close:1001:going away")), es);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
  EXPECT_EQ(rec.events.back(), std::string("close:1001:1:going away"));
}

TEST(Ws, DroppedConnectionIsAbnormal) {
  Fixture f;
  auto s = f.open("/server-drop");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
  EXPECT_EQ(rec.joined(), std::string("open,close:1006:0:"));
}

TEST(Ws, HandshakeFailuresFireErrorThenClose) {
  Fixture f;
  for (const char* path : {"/reject?code=403", "/reject?code=200", "/badaccept", "/noupgrade", "/ext", "/proto-bad", "/two-proto"}) {
    auto s = f.open(path, std::vector<String>{"x"});
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); })) << path;
    EXPECT_EQ(rec.joined(), std::string("error,close:1006:0:")) << path;
    EXPECT_EQ(s->readyState(), 3) << path;
  }
  ExceptionState es;  // nothing listens: connection refused, an unparsable answer, a TLS handshake against a plain server
  for (const std::string& url : {std::string("ws://127.0.0.1:1/"), std::string("wss://127.0.0.1:") + std::to_string(server().port) + "/echo"}) {
    auto s = WebSocket::create(f.env.ctx(), String::fromUtf8(url), String(), es);
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); })) << url;
    EXPECT_EQ(rec.joined(), std::string("error,close:1006:0:")) << url;
  }
}

TEST(Ws, SubprotocolsAndRequestHeaders) {
  bothTransports([](Fixture& f) {
    auto s = f.open("/proto", std::vector<String>{"chat", "superchat"});
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open; }));
    EXPECT_EQ(s->protocol(), String("chat"));
    auto t = f.open("/proto?select=superchat", std::vector<String>{"chat", "superchat"});
    EXPECT_TRUE(f.env.runUntil([&] { return t->state() == WebSocket::State::Open; }));
    EXPECT_EQ(t->protocol(), String("superchat"));
    auto u = f.open("/proto", String());  // none offered, none selected
    EXPECT_TRUE(f.env.runUntil([&] { return u->state() == WebSocket::State::Open; }));
    EXPECT_EQ(u->protocol(), String(""));
  });
  Fixture f;
  auto s = f.open("/headers", std::vector<String>{"a", "b"});
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return !rec.texts.empty(); }));
  const std::string& h = rec.texts.at(0);
  for (const std::string& want : {std::string("\"upgrade\": [\"websocket\"]"), std::string("\"connection\": [\"Upgrade\"]"), std::string("\"sec-websocket-version\": [\"13\"]"),
                                  std::string("\"origin\": [\"http://example.com\"]"), std::string("\"sec-websocket-protocol\": [\"a, b\"]"),
                                  "\"host\": [\"127.0.0.1:" + std::to_string(server().port) + "\"]", std::string("\"user-agent\": [\"Mozilla/5.0 ")})
    EXPECT_TRUE(h.find(want) != std::string::npos) << want << "\n" << h;
  EXPECT_TRUE(h.find("sec-websocket-extensions") == std::string::npos);
  size_t key = h.find("\"sec-websocket-key\": [\"");
  ASSERT_TRUE(key != std::string::npos);
  EXPECT_EQ(h.find('"', key + 23) - (key + 23), 24u);  // base64 of 16 bytes
}

TEST(Ws, CookiesTravelBothWays) {
  Fixture f(false, "http://127.0.0.1:" + std::to_string(server().port) + "/page");
  f.env.host.fetcher().cookieJar().setCookieFromHeader(url::URL::parse("http://127.0.0.1:" + std::to_string(server().port) + "/"), "sid=abc", true);
  auto s = f.open("/headers");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return !rec.texts.empty(); }));
  EXPECT_TRUE(rec.texts.at(0).find("\"cookie\": [\"sid=abc\"]") != std::string::npos) << rec.texts.at(0);
  EXPECT_TRUE(f.env.host.fetcher().cookieJar().cookieHeader(url::URL::parse("http://127.0.0.1:" + std::to_string(server().port) + "/"), true, true).find("wsc=1") != std::string::npos);
}

TEST(Ws, ProtocolViolationsFailTheConnection) {
  Fixture f;
  for (const char* kind : {"masked", "rsv", "opcode", "badutf8", "ctrl-frag", "big-ctrl", "close1", "closecode", "closeutf8", "nonminimal", "toobig",
                           "cont", "interleave", "partial", "fragutf8"}) {
    auto s = f.open(std::string("/bad?kind=") + kind);
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); })) << kind;
    EXPECT_EQ(rec.joined(), std::string("open,error,close:1006:0:")) << kind;
    EXPECT_TRUE(rec.texts.empty() && rec.bins.empty()) << kind;
  }
}

TEST(Ws, CloseWhileConnectingFailsTheConnection) {
  Fixture f;
  auto s = f.open("/slow?ms=400");
  Rec rec(*s);
  ExceptionState es;
  s->close(1000, std::nullopt, es);
  EXPECT_EQ(s->readyState(), 2);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
  EXPECT_EQ(rec.joined(), std::string("error,close:1006:0:"));
  f.env.runFor(0.6);  // the late handshake delivers nothing
  EXPECT_EQ(rec.events.size(), 2u);
}

TEST(Ws, CloseHandshakeTimeout) {
  ws::testHooks().closeTimeoutSeconds = 0.3;
  Fixture f;
  auto s = f.open("/ignore-close");
  Rec rec(*s);
  f.env.runUntil([&] { return s->state() == WebSocket::State::Open; });
  ExceptionState es;
  s->close(1000, std::nullopt, es);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
  EXPECT_EQ(rec.events.back(), std::string("close:1006:0:"));  // never answered: not a clean close
}

TEST(Ws, ManyMessagesKeepTheirOrder) {
  bothTransports([](Fixture& f) {
    auto s = f.open("/burst?n=400&size=3000");
    Rec rec(*s);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.texts.size() == 400; }));
    for (size_t i = 0; i < rec.texts.size(); ++i) EXPECT_EQ(rec.texts[i].substr(0, rec.texts[i].find(':')), "m" + std::to_string(i));
  });
}

TEST(Ws, HandlersAttributesAndReentrancy) {
  Fixture f;
  auto s = f.open("/on-open?text=first");
  std::vector<std::string> log;
  auto handler = [&](const char* name) { return adoptRef(new dom::NativeEventListener([&log, name](dom::Event&) { log.push_back(name); })); };
  s->setOnopen(handler("onopen"));
  s->setOnmessage(handler("onmessage"));
  s->setOnclose(handler("onclose"));
  EXPECT_TRUE(s->onopen() != nullptr);
  s->setOnerror(handler("onerror"));
  s->setOnerror(nullptr);
  EXPECT_TRUE(s->onerror() == nullptr);
  EXPECT_TRUE(s->hasPendingActivity());  // CONNECTING with listeners
  s->addEventListener(AtomicString("message"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
    ExceptionState es;  // closing from inside a message handler
    s->close(1000, std::nullopt, es);
    EXPECT_EQ(s->readyState(), 2);
    s->send(WebSocketSendData(String("ignored")), es);
    EXPECT_FALSE(es.hadException());
  })), false);
  EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Closed; }));
  EXPECT_EQ(log, (std::vector<std::string>{"onopen", "onmessage", "onclose"}));
  EXPECT_FALSE(s->hasPendingActivity());
}

TEST(Ws, DiscardingAWebSocketOrItsContextIsSafe) {
  Fixture f;
  {
    auto s = f.open("/echo");  // dropped while connecting, and again right after opening
    auto t = f.open("/echo");
    f.env.runUntil([&] { return t->state() == WebSocket::State::Open; });
  }
  f.env.runFor(0.2);
  {
    Env gone;  // the whole document goes away with sockets in every state
    ExceptionState es;
    auto a = WebSocket::create(gone.ctx(), String::fromUtf8("ws://127.0.0.1:" + std::to_string(server().port) + "/slow?ms=200"), String(), es);
    auto b = WebSocket::create(gone.ctx(), String::fromUtf8("ws://127.0.0.1:" + std::to_string(server().port) + "/echo"), String(), es);
    gone.runUntil([&] { return b->state() == WebSocket::State::Open; });
    Rec rec(*a);
    gone.doc->notifyContextDestroyed();
    gone.runFor(0.4);
    EXPECT_TRUE(rec.events.empty());
    ExceptionState es2;
    b->send(WebSocketSendData(String("x")), es2);  // still callable
  }
  f.env.runFor(0.1);
}

// --- virtual time, floods and stuck peers ---------------------------------------------------------------------------

// Drives a virtual-time loop as the headless renderer does (one task at a time, then wait), bounded in real time.
template <class F>
bool driveVirtual(Env& env, F done, double seconds = 15) {
  EventLoop& loop = env.host.eventLoop();
  double deadline = monotonicNow() + seconds;
  while (!done() && monotonicNow() < deadline)
    if (!loop.runOneTask()) loop.waitForWork(0.02);
  return done();
}

// Opens `path` under virtual time and expects timers of 100 ms and 1 s to run although the socket stays busy.
struct VirtualRun {
  VirtualRun(Fixture& f, const std::string& path) {
    EventLoop& loop = f.env.host.eventLoop();
    loop.setVirtualTime(true);
    socket = f.open(path);
    rec = std::make_unique<Rec>(*socket);
    for (double delay : {0.1, 1.0}) loop.postDelayedTask(TaskSource::Timer, delay, [this] { ++fired; });
  }
  RefPtr<WebSocket> socket;
  std::unique_ptr<Rec> rec;
  int fired = 0;
};

TEST(Ws, VirtualTimeTimersRunWhileTheServerPushes) {
  Fixture f;  // the default budget
  VirtualRun run(f, "/push?ms=20&n=1000");
  EXPECT_TRUE(driveVirtual(f.env, [&] { return run.fired == 2; })) << run.fired;
  EXPECT_GT(run.rec->texts.size(), 1u);
  EXPECT_LT(run.rec->texts.size(), 1000u);  // while the server was still pushing
}

TEST(Ws, VirtualTimeTimersRunDuringAPingPong) {
  ws::testHooks().openPumpSeconds = 0.2;
  Fixture f;
  VirtualRun run(f, "/echo");
  size_t echoes = 0;
  auto again = [&](dom::Event&) {
    ++echoes;
    ExceptionState es;
    run.socket->send(WebSocketSendData(String("ping")), es);
  };
  run.socket->addEventListener(AtomicString("open"), adoptRef(new dom::NativeEventListener(again)), false);
  run.socket->addEventListener(AtomicString("message"), adoptRef(new dom::NativeEventListener(again)), false);
  EXPECT_TRUE(driveVirtual(f.env, [&] { return run.fired == 2; })) << run.fired;
  EXPECT_GT(echoes, 2u);
}

TEST(Ws, VirtualTimeTimersRunUnderAFirehose) {
  ws::testHooks().openPumpSeconds = 0.2;
  ws::testHooks().maxUnconsumed = 256u << 10;
  Fixture f;
  VirtualRun run(f, "/push?ms=0&n=2000000");
  EXPECT_TRUE(driveVirtual(f.env, [&] { return run.fired >= 1; })) << run.fired;
  EXPECT_LT(run.rec->texts.size(), 2000000u);
}

TEST(Ws, PingFloodDoesNotGrowTheOutputBuffer) {
  Fixture f;
  ws::testHooks().peakOutput = 0;
  auto s = f.open("/ping-flood?n=60000");  // 7.6 MB of Pings, none of the Pongs read until the end
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return !rec.texts.empty(); }, 30)) << rec.joined();
  EXPECT_LT(ws::testHooks().peakOutput.load(), 4096u);
  ExceptionState es;
  s->close(1000, std::nullopt, es);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }));
  EXPECT_EQ(rec.events.back(), std::string("close:1000:1:"));
}

TEST(Ws, EmptyMessageFloodIsThrottled) {
  Fixture f;
  constexpr size_t kLimit = 256u << 10, kMessages = 50000;
  // One read of 2-byte frames may overshoot the limit.
  constexpr size_t kBound = kLimit + (16384 / 2 + 1) * (ws::Connection::kMessageOverhead + 4);
  ws::testHooks().maxUnconsumed = kLimit;
  ws::testHooks().peakUnconsumed = 0;
  auto s = f.open("/tiny?n=" + std::to_string(kMessages));
  Rec rec(*s);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));  // the page is busy: nothing is dispatched
  EXPECT_GE(ws::testHooks().peakUnconsumed.load(), kLimit);
  EXPECT_LE(ws::testHooks().peakUnconsumed.load(), kBound);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.texts.size() == kMessages + 1; }, 60)) << rec.texts.size();
  EXPECT_EQ(rec.texts.back(), std::string("end"));
  EXPECT_LE(ws::testHooks().peakUnconsumed.load(), kBound);
}

TEST(Ws, ManyLargeSendsSurvivePartialWrites) {
  bothTransports([](Fixture& f) {
    auto s = f.open("/echo");
    Rec rec(*s);
    s->setBinaryType(BinaryType::ArrayBuffer);
    EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open; }));
    ExceptionState es;
    for (size_t i = 0; i < 24; ++i) s->send(WebSocketSendData(pattern(200000 + i)), es);
    EXPECT_TRUE(f.env.runUntil([&] { return rec.bins.size() == 24; }, 30)) << rec.bins.size();
    for (size_t i = 0; i < rec.bins.size(); ++i) EXPECT_TRUE(rec.bins[i] == strOf(pattern(200000 + i))) << i;
    EXPECT_EQ(s->bufferedAmount(), 0u);
  });
}

TEST(Ws, CloseEndsWhenThePeerStopsReading) {
  ws::testHooks().closeTimeoutSeconds = 0.3;
  Fixture f;
  auto s = f.open("/close-noread");
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open; }));
  ExceptionState es;
  s->send(WebSocketSendData(Bytes(16u << 20, 7)), es);  // more than the socket buffers take
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }, 8)) << rec.joined();
  EXPECT_EQ(rec.events.back(), std::string("close:1006:0:"));
}

// TLS needs a server with a certificate the system trusts: set CPP_HTML_WSS_URL to a wss: echo endpoint to run this
// (it is a no-op otherwise, since the sandboxed machine may have no network).
TEST(Ws, SecureEchoAgainstARealServer) {
  const char* url = std::getenv("CPP_HTML_WSS_URL");
  if (!url) return;
  Fixture f;
  ExceptionState es;
  auto s = WebSocket::create(f.env.ctx(), String::fromUtf8(url), String(), es);
  Rec rec(*s);
  EXPECT_TRUE(f.env.runUntil([&] { return s->state() == WebSocket::State::Open || rec.closed(); }, 20)) << rec.joined();
  ASSERT_EQ(s->readyState(), 1) << rec.joined();
  s->send(WebSocketSendData(String("secure hello")), es);
  EXPECT_TRUE(f.env.runUntil([&] { return !rec.texts.empty() && rec.texts.back() == "secure hello"; }, 20)) << rec.joined();
  s->close(1000, std::nullopt, es);
  EXPECT_TRUE(f.env.runUntil([&] { return rec.closed(); }, 20));
}

TEST(Ws, ManyConnectionsAreCapped) {
  Fixture f;
  std::vector<RefPtr<WebSocket>> sockets;
  std::vector<std::unique_ptr<Rec>> recs;
  for (int i = 0; i < 270; ++i) {
    sockets.push_back(f.open("/slow?ms=1500"));
    recs.push_back(std::make_unique<Rec>(*sockets.back()));
  }
  size_t failed = 0;
  f.env.runFor(0.3);
  for (auto& r : recs) failed += r->closed();
  EXPECT_GE(failed, 10u);  // beyond 255 live connections the rest fail at once instead of spawning threads
  for (auto& s : sockets) {
    ExceptionState es;
    s->close(1000, std::nullopt, es);
  }
  f.env.runFor(0.1);
}

#endif  // CPP_HTML_ENABLE_CURL
