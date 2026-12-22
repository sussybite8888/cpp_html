// The connection thread of ws_connection.h: connect, RFC 6455 §4 opening handshake, then the frame loop (§5), ping/pong
// (§5.5.2-3), the closing handshake (§7.1) and the failure rules of §7.1.7 "Fail the WebSocket Connection".
#include "webapi/websocket/ws_connection.h"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <random>
#include <thread>

namespace web::webapi::ws {

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kConnectTimeoutMs = 30000, kHandshakeTimeoutMs = 30000;
constexpr size_t kReadChunk = 16384;          // also bounds what one read can queue past the flood-control limit
constexpr size_t kCompactAt = 65536;          // sent bytes at the front of the output buffer worth erasing
constexpr int kMaxLiveConnections = 255;      // Chrome's per-process cap on WebSocket connections
std::atomic<int> gLive{0};

void raise(std::atomic<size_t>& peak, size_t value) {
  size_t seen = peak.load();
  while (value > seen && !peak.compare_exchange_weak(seen, value)) {}
}

uint32_t randomU32() {
  static thread_local std::random_device device;
  return device();
}
}  // namespace

TestHooks& testHooks() {
  static TestHooks hooks;
  return hooks;
}

bool Connection::available() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
  return false;
#else
  return true;
#endif
}

Connection::Connection(Options options) : options_(std::move(options)) {
  if (::pipe(wake_) == 0) {
    for (int fd : wake_) {
      ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
      ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
  }
}

Connection::~Connection() {
  for (int fd : wake_)
    if (fd >= 0) ::close(fd);
}

void Connection::wake() {
  char byte = 1;
  if (wake_[1] >= 0) (void)!::write(wake_[1], &byte, 1);
}

std::shared_ptr<Connection> Connection::start(Options options) {
  uint8_t key[16];
  for (int i = 0; i < 16; i += 4) {
    uint32_t r = randomU32();
    for (int j = 0; j < 4; ++j) key[i + j] = static_cast<uint8_t>(r >> (8 * j));
  }
  options.request.key = base64Encode(ByteSpan(key, 16));  // §4.1: a fresh random 16-byte nonce
  std::shared_ptr<Connection> connection(new Connection(std::move(options)));
  auto failNow = [&] {
    ConnectionEvent e;
    e.code = 1006;
    e.error = true;
    connection->options_.sink(std::move(e));
  };
  if (!available() || connection->wake_[0] < 0 || gLive.load() >= kMaxLiveConnections) {
    failNow();
    return connection;
  }
  gLive.fetch_add(1);
  try {
    std::thread([connection] {
      connection->run();
      gLive.fetch_sub(1);
    }).detach();
  } catch (...) {
    gLive.fetch_sub(1);
    failNow();
  }
  return connection;
}

void Connection::send(Opcode opcode, Bytes payload) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back({opcode, std::move(payload)});
  }
  wake();
}

void Connection::close(uint16_t code, std::string reason) {
  send(Opcode::Close, closeBody(code, reason));
}

void Connection::abort() {
  aborted_ = true;
  wake();
}

void Connection::consumed(size_t bytes) {
  size_t cost = bytes + kMessageOverhead, limit = testHooks().maxUnconsumed.load();
  size_t before = unconsumed_.fetch_sub(cost);
  if (before >= limit && before - cost < limit) wake();
}

// The thread's state: one run() call.
struct Runner {
  Connection& c;
  std::unique_ptr<Transport> t;

  void emit(ConnectionEvent&& e) {
    if (!c.aborted_.load()) c.options_.sink(std::move(e));
  }
  void closed(bool clean, uint16_t code, std::string reason, bool error) {
    t->close();
    ConnectionEvent e;
    e.code = code;
    e.text = std::move(reason);
    e.clean = clean;
    e.error = error;
    emit(std::move(e));
  }
  void failed() { closed(false, 1006, "", true); }

  // Waits for the socket (read and/or write readiness) or the wake pipe.
  void wait(bool wantRead, bool wantWrite, int timeoutMs) {
    // Wanting neither, the socket is left out: a hang-up would otherwise be reported at once, over and over.
    pollfd fds[2] = {{wantRead || wantWrite ? t->pollFd() : -1, static_cast<short>((wantRead ? POLLIN : 0) | (wantWrite ? POLLOUT : 0)), 0},
                     {c.wake_[0], POLLIN, 0}};
    ::poll(fds, 2, timeoutMs);
    if (fds[1].revents & POLLIN) {
      char sink[64];
      while (::read(c.wake_[0], sink, sizeof sink) > 0) {}
    }
  }
  static int msUntil(Clock::time_point deadline) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return left < 0 ? 0 : static_cast<int>(std::min<long long>(left, 1000000));
  }

  void go() {
    const Target& target = c.options_.target;
    TestHooks& hooks = testHooks();
    if (!target.tls && !hooks.forceSockets) t = makeCurlTransport();
    if (!t && !target.tls) t = makeSocketTransport();
    if (!t && target.tls) t = makeCurlTransport();
    std::string error;
    if (!t || !t->connect(target, kConnectTimeoutMs, error)) {
      if (t) t->close();
      ConnectionEvent e;
      e.code = 1006;
      e.error = true;
      emit(std::move(e));
      return;
    }
    if (c.aborted_) return t->close();

    // §4.1 the opening handshake: write the request, read up to the blank line.
    std::string request = buildHandshakeRequest(c.options_.request);
    auto deadline = Clock::now() + std::chrono::milliseconds(kHandshakeTimeoutMs);
    size_t off = 0;
    while (off < request.size()) {
      size_t n = 0;
      Transport::Result r = t->write(reinterpret_cast<const uint8_t*>(request.data()) + off, request.size() - off, n);
      if (r == Transport::Result::Ok) off += n;
      else if (r == Transport::Result::WouldBlock && Clock::now() < deadline && !c.aborted_) wait(false, true, msUntil(deadline));
      else return failed();
    }
    Bytes head;
    HandshakeResponse response;
    std::vector<uint8_t> buffer(kReadChunk);
    for (;;) {
      if (c.aborted_) return t->close();
      size_t n = 0;
      Transport::Result r = t->read(buffer.data(), buffer.size(), n);
      if (r == Transport::Result::Ok) {
        head.insert(head.end(), buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(n));
        if (parseHandshakeResponse(head, c.options_.request, response)) break;
      } else if (r == Transport::Result::WouldBlock && Clock::now() < deadline) {
        wait(true, false, msUntil(deadline));
      } else {
        return failed();
      }
    }
    if (!response.ok) return failed();
    ConnectionEvent open;
    open.kind = ConnectionEvent::Kind::Open;
    open.text = response.protocol;
    open.setCookies = std::move(response.setCookies);
    emit(std::move(open));
    frames(Bytes(head.begin() + static_cast<std::ptrdiff_t>(response.consumed), head.end()));
  }

  // §5 / §7: everything after the 101 response.
  void frames(Bytes leftover) {
    MessageParser parser;
    std::vector<Incoming> items;
    Bytes out;
    size_t outOff = 0;
    std::deque<std::pair<size_t, uint64_t>> marks;  // end offset in `out` of a data frame, its payload bytes
    bool closeSent = false, closeRecv = false;
    Clock::time_point closeDeadline;
    uint16_t peerCode = 1005;
    std::string peerReason;
    std::vector<uint8_t> buffer(kReadChunk);
    // §5.5.3: only the most recent unanswered Ping needs a Pong. One waits here and at most one is unsent in `out`
    // (ending at pongEnd), so a server that floods pings and never reads cannot grow the buffer.
    Bytes pong;
    bool pongPending = false;
    size_t pongEnd = 0;
    auto frame = [&](Opcode op, ByteSpan payload, uint64_t counted) {
      appendClientFrame(out, op, payload, true, randomU32());
      if (counted) marks.emplace_back(out.size(), counted);
    };
    auto framePong = [&] {
      frame(Opcode::Pong, pong, 0);
      pongPending = false;
      pongEnd = out.size();
    };
    auto startClose = [&](ByteSpan body) {
      if (closeSent) return;
      if (pongPending) framePong();  // nothing may follow the Close frame
      closeSent = true;
      closeDeadline = Clock::now() + std::chrono::milliseconds(static_cast<long>(testHooks().closeTimeoutSeconds.load() * 1000));
      frame(Opcode::Close, body, 0);
    };
    // Handles what the parser produced; true when the connection is finished.
    auto process = [&]() -> bool {
      for (Incoming& item : items) {
        switch (item.kind) {
          case Incoming::Kind::Text:
          case Incoming::Kind::Binary: {
            ConnectionEvent e;
            e.kind = item.kind == Incoming::Kind::Text ? ConnectionEvent::Kind::Text : ConnectionEvent::Kind::Binary;
            size_t cost = item.data.size() + Connection::kMessageOverhead;
            raise(testHooks().peakUnconsumed, c.unconsumed_.fetch_add(cost) + cost);
            e.data = std::move(item.data);
            emit(std::move(e));
            break;
          }
          case Incoming::Kind::Ping:  // §5.5.2: answer with a Pong carrying the same body
            if (!closeSent) {
              pong = std::move(item.data);
              pongPending = true;
            }
            break;
          case Incoming::Kind::Pong:
            break;
          case Incoming::Kind::Close: {  // §5.5.1, §7.1.4: echo the code unless this is the answer to our own Close
            closeRecv = true;
            peerCode = item.code;
            peerReason = std::move(item.reason);
            if (!closeSent) {
              startClose(closeBody(peerCode == 1005 ? 0 : peerCode, ""));
              ConnectionEvent e;
              e.kind = ConnectionEvent::Kind::Closing;
              emit(std::move(e));
            }
            items.clear();
            return false;
          }
          case Incoming::Kind::Failure: {  // §7.1.7: send a Close with the code if possible, then drop the connection
            Bytes body = closeBody(item.code, "");
            Bytes bye;
            appendClientFrame(bye, Opcode::Close, body, true, randomU32());
            size_t n = 0;
            t->write(bye.data(), bye.size(), n);
            failed();
            return true;
          }
        }
      }
      items.clear();
      return false;
    };
    if (!leftover.empty()) {
      parser.feed(leftover, items);
      if (process()) return;
    }
    for (;;) {
      if (c.aborted_) {  // GC or navigation (§4 "make disappear"): going away, then give the server a moment
        Bytes bye;
        appendClientFrame(bye, Opcode::Close, closeBody(1001, ""), true, randomU32());
        size_t n = 0;
        t->write(bye.data(), bye.size(), n);
        wait(true, false, 200);
        return t->close();
      }
      {
        std::lock_guard<std::mutex> lock(c.mutex_);
        while (!c.queue_.empty()) {
          Connection::Queued q = std::move(c.queue_.front());
          c.queue_.pop_front();
          if (closeSent) continue;  // nothing may follow a Close frame
          if (q.opcode == Opcode::Close) startClose(q.payload);
          else frame(q.opcode, q.payload, q.payload.size());
        }
      }
      if (pongPending && outOff >= pongEnd) framePong();
      raise(testHooks().peakOutput, out.size());
      while (outOff < out.size()) {
        size_t n = 0;
        Transport::Result r = t->write(out.data() + outOff, out.size() - outOff, n);
        if (r == Transport::Result::Ok) outOff += n;
        else if (r == Transport::Result::WouldBlock) break;
        else return closed(false, 1006, "", false);
      }
      uint64_t sent = 0;
      while (!marks.empty() && marks.front().first <= outOff) {
        sent += marks.front().second;
        marks.pop_front();
      }
      if (sent) {
        ConnectionEvent e;
        e.kind = ConnectionEvent::Kind::Sent;
        e.sentBytes = sent;
        emit(std::move(e));
      }
      bool flushed = outOff == out.size();
      if (flushed) {
        out.clear();
        outOff = pongEnd = 0;
      } else if (outOff >= kCompactAt && outOff >= out.size() / 2) {  // a slow link: drop the prefix already sent
        out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(outOff));
        for (auto& mark : marks) mark.first -= outOff;
        pongEnd -= std::min(pongEnd, outOff);
        outOff = 0;
      }
      if (closeSent && closeRecv && flushed) return closed(true, peerCode, std::move(peerReason), false);
      // Also with the server's Close in hand: a peer that stops reading must not leave ours unsent for ever.
      if (closeSent && Clock::now() >= closeDeadline) return closed(false, 1006, "", false);

      size_t limit = testHooks().maxUnconsumed.load();
      bool throttled = c.unconsumed_.load() >= limit;
      bool more = false;  // TLS may hold decrypted bytes that poll() cannot see
      if (!throttled && !closeRecv) {
        more = true;
        for (int round = 0; round < 16; ++round) {
          size_t n = 0;
          Transport::Result r = t->read(buffer.data(), buffer.size(), n);
          if (r == Transport::Result::WouldBlock) {
            more = false;
            break;
          }
          if (r != Transport::Result::Ok) return closed(false, 1006, "", false);  // dropped without a Close frame
          parser.feed(ByteSpan(buffer.data(), n), items);
          if (process()) return;
          if (closeRecv || parser.failed() || c.unconsumed_.load() >= limit) break;
        }
      }
      if (pongPending && outOff >= pongEnd) framePong();
      bool pendingWrite = outOff != out.size();
      if (closeRecv && !pendingWrite) continue;  // the echo (or our own Close) is out: finish at the top
      int timeout = -1;
      if (closeSent) timeout = msUntil(closeDeadline);
      if (throttled) timeout = timeout < 0 ? 50 : std::min(timeout, 50);
      if (more && !closeRecv && c.unconsumed_.load() < limit) timeout = 0;
      wait(!throttled && !closeRecv, pendingWrite, timeout);
    }
  }
};

void Connection::run() {
  Runner runner{*this, nullptr};
  runner.go();
}

}  // namespace web::webapi::ws
