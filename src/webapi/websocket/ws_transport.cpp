// The two raw transports of ws_connection.h. libcurl does the DNS, connect and TLS (CURLOPT_CONNECT_ONLY: no HTTP is
// spoken; the SDK's libcurl has no ws/wss protocol) and the connection thread then moves bytes with curl_easy_send /
// curl_easy_recv on the descriptor it reports (CURLINFO_ACTIVESOCKET). Without libcurl, ws: goes over BSD sockets.
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <mutex>

#include "webapi/websocket/ws_connection.h"

#ifdef CPP_HTML_ENABLE_CURL
#include <curl/curl.h>
#endif

namespace web::webapi::ws {

namespace {

class SocketTransport final : public Transport {
 public:
  ~SocketTransport() override { close(); }

  // getaddrinfo, then each address in turn with a non-blocking connect bounded by the timeout.
  bool connect(const Target& target, int timeoutMs, std::string& error) override {
    if (target.tls) { error = "TLS needs libcurl"; return false; }
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(target.host.c_str(), std::to_string(target.port).c_str(), &hints, &list);
    if (rc != 0 || !list) { error = gai_strerror(rc); return false; }
    error = "connection failed";
    for (addrinfo* a = list; a && fd_ < 0; a = a->ai_next) {
      int fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
      if (fd < 0) continue;
      ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
      ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
      int one = 1;
      ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
      bool ok = ::connect(fd, a->ai_addr, a->ai_addrlen) == 0;
      if (!ok && errno == EINPROGRESS) {
        pollfd p{fd, POLLOUT, 0};
        int err = 0;
        socklen_t len = sizeof err;
        ok = ::poll(&p, 1, timeoutMs) == 1 && ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
      }
      if (ok) {
        int one2 = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one2, sizeof one2);
        fd_ = fd;
      } else {
        ::close(fd);
      }
    }
    freeaddrinfo(list);
    return fd_ >= 0;
  }
  Result read(uint8_t* buffer, size_t capacity, size_t& count) override {
    for (;;) {
      ssize_t n = ::recv(fd_, buffer, capacity, 0);
      if (n > 0) { count = static_cast<size_t>(n); return Result::Ok; }
      if (n == 0) return Result::Closed;
      if (errno == EINTR) continue;
      return errno == EAGAIN || errno == EWOULDBLOCK ? Result::WouldBlock : Result::Error;
    }
  }
  Result write(const uint8_t* data, size_t length, size_t& count) override {
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    for (;;) {
      ssize_t n = ::send(fd_, data, length, flags);
      if (n >= 0) { count = static_cast<size_t>(n); return Result::Ok; }
      if (errno == EINTR) continue;
      return errno == EAGAIN || errno == EWOULDBLOCK ? Result::WouldBlock : Result::Error;
    }
  }
  int pollFd() const override { return fd_; }
  void close() override {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
  }

 private:
  int fd_ = -1;
};

#ifdef CPP_HTML_ENABLE_CURL
class CurlTransport final : public Transport {
 public:
  ~CurlTransport() override { close(); }
  bool connect(const Target& target, int timeoutMs, std::string& error) override {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    easy_ = curl_easy_init();
    if (!easy_) { error = "curl_easy_init failed"; return false; }
    std::string host = target.host.find(':') != std::string::npos ? "[" + target.host + "]" : target.host;
    std::string url = std::string(target.tls ? "https://" : "http://") + host + ":" + std::to_string(target.port) + "/";
    char errors[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(easy_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy_, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutMs));
    curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy_, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));  // ALPN offers http/1.1 only
    curl_easy_setopt(easy_, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(easy_, CURLOPT_ERRORBUFFER, errors);
    CURLcode rc = curl_easy_perform(easy_);
    curl_easy_setopt(easy_, CURLOPT_ERRORBUFFER, nullptr);
    if (rc == CURLE_OK) {
      curl_socket_t s = CURL_SOCKET_BAD;
      if (curl_easy_getinfo(easy_, CURLINFO_ACTIVESOCKET, &s) == CURLE_OK && s != CURL_SOCKET_BAD) {
        sock_ = static_cast<int>(s);
        return true;
      }
      rc = CURLE_COULDNT_CONNECT;
    }
    error = errors[0] ? errors : curl_easy_strerror(rc);
    return false;
  }
  Result read(uint8_t* buffer, size_t capacity, size_t& count) override {
    size_t got = 0;
    CURLcode rc = curl_easy_recv(easy_, buffer, capacity, &got);
    if (rc == CURLE_AGAIN) return Result::WouldBlock;
    if (rc != CURLE_OK) return Result::Error;
    count = got;
    return got == 0 ? Result::Closed : Result::Ok;
  }
  Result write(const uint8_t* data, size_t length, size_t& count) override {
    size_t sent = 0;
    CURLcode rc = curl_easy_send(easy_, data, length, &sent);
    if (rc == CURLE_AGAIN) return Result::WouldBlock;
    if (rc != CURLE_OK) return Result::Error;
    count = sent;
    return Result::Ok;
  }
  int pollFd() const override { return sock_; }
  void close() override {
    if (easy_) curl_easy_cleanup(easy_);
    easy_ = nullptr;
    sock_ = -1;
  }

 private:
  CURL* easy_ = nullptr;
  int sock_ = -1;
};
#endif

}  // namespace

std::unique_ptr<Transport> makeSocketTransport() { return std::make_unique<SocketTransport>(); }

std::unique_ptr<Transport> makeCurlTransport() {
#ifdef CPP_HTML_ENABLE_CURL
  return std::make_unique<CurlTransport>();
#else
  return nullptr;
#endif
}

}  // namespace web::webapi::ws
