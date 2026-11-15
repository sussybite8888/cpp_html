// cpp_html's additions to Emscripten's websocket_to_posix_proxy: see cpp_html_proxy_guard.h.
#include "cpp_html_proxy_guard.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_ORIGINS 8

static char g_token[256];
static const char* g_origins[MAX_ORIGINS];
static int g_originCount = 0;

static int tokenCharsOk(const char* s) {
  for (; *s; ++s)
    if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
  return 1;
}

void cpp_html_guard_init(int argc, char** argv) {
  const char* token = getenv("CPP_HTML_PROXY_TOKEN");
  if (!token || strlen(token) < 16 || strlen(token) >= sizeof(g_token) || !tokenCharsOk(token)) {
    fprintf(stderr, "websocket_to_posix_proxy (cpp_html): set CPP_HTML_PROXY_TOKEN to a random token of 16 or more [A-Za-z0-9_-]\n");
    exit(2);
  }
  strcpy(g_token, token);
  unsetenv("CPP_HTML_PROXY_TOKEN");
  for (int i = 2; i + 1 < argc; i += 2) {
    if (strcmp(argv[i], "--origin") != 0 || g_originCount == MAX_ORIGINS) {
      fprintf(stderr, "websocket_to_posix_proxy (cpp_html): usage: %s <port> --origin <page origin> [--origin ...]\n", argv[0]);
      exit(2);
    }
    g_origins[g_originCount++] = argv[i + 1];
  }
  if (g_originCount == 0) {
    fprintf(stderr, "websocket_to_posix_proxy (cpp_html): at least one --origin is required\n");
    exit(2);
  }
}

// The value of header `name` (case-insensitive) in `request`, copied to `out`; 0 when absent.
static int headerValue(const char* request, const char* name, char* out, size_t cap) {
  const size_t nameLen = strlen(name);
  const char* line = strstr(request, "\r\n");
  while (line && line[2] != '\r' && line[2] != '\0') {
    line += 2;
    const char* end = strstr(line, "\r\n");
    if (!end) return 0;
    if ((size_t)(end - line) > nameLen && strncasecmp(line, name, nameLen) == 0 && line[nameLen] == ':') {
      const char* v = line + nameLen + 1;
      while (v < end && (*v == ' ' || *v == '\t')) ++v;
      const char* e = end;
      while (e > v && (e[-1] == ' ' || e[-1] == '\t')) --e;
      size_t n = (size_t)(e - v);
      if (n >= cap) return 0;
      memcpy(out, v, n);
      out[n] = '\0';
      return 1;
    }
    line = end;
  }
  return 0;
}

static int sameToken(const char* got, size_t gotLen) {
  const size_t want = strlen(g_token);
  unsigned diff = (unsigned)(gotLen ^ want);
  for (size_t i = 0; i < want; ++i) diff |= (unsigned char)g_token[i] ^ (unsigned char)(i < gotLen ? got[i] : 0);
  return diff == 0;
}

static int refuse(int fd, const char* why) {
  static const char response[] = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  (void)send(fd, response, sizeof(response) - 1, 0);
  fprintf(stderr, "websocket_to_posix_proxy (cpp_html): refused a connection: %s\n", why);
  return -1;
}

int cpp_html_guard_handshake(int fd, char* buf, size_t cap) {
  struct timeval timeout = {5, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  size_t n = 0;
  buf[0] = '\0';
  while (!strstr(buf, "\r\n\r\n")) {
    if (n + 1 >= cap) return refuse(fd, "request too large");
    ssize_t got = recv(fd, buf + n, cap - 1 - n, 0);
    if (got <= 0) return -1;
    n += (size_t)got;
    buf[n] = '\0';
  }
  struct timeval none = {0, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof none);
  // Request line: GET /?token=<token> HTTP/1.1 (the token may be any query parameter).
  if (strncmp(buf, "GET /", 5) != 0) return refuse(fd, "not a GET");
  const char* target = buf + 4;
  const char* targetEnd = strchr(target, ' ');
  const char* query = strchr(target, '?');
  if (!targetEnd || !query || query > targetEnd) return refuse(fd, "no token");
  int tokenOk = 0;
  for (const char* p = query + 1; p < targetEnd;) {
    const char* amp = memchr(p, '&', (size_t)(targetEnd - p));
    const char* end = amp ? amp : targetEnd;
    if (end - p > 6 && strncmp(p, "token=", 6) == 0 && sameToken(p + 6, (size_t)(end - p - 6))) tokenOk = 1;
    p = end + 1;
  }
  if (!tokenOk) return refuse(fd, "wrong or missing token");
  char value[512];
  if (!headerValue(buf, "Origin", value, sizeof value)) return refuse(fd, "no Origin");
  int originOk = 0;
  for (int i = 0; i < g_originCount; ++i) originOk |= strcmp(value, g_origins[i]) == 0;
  if (!originOk) return refuse(fd, "Origin not allowed");
  if (!headerValue(buf, "Upgrade", value, sizeof value) || strcasecmp(value, "websocket") != 0) return refuse(fd, "not a WebSocket upgrade");
  if (!headerValue(buf, "Sec-WebSocket-Key", value, sizeof value)) return refuse(fd, "no Sec-WebSocket-Key");
  return (int)n;
}

// The POSIX_SOCKET_MSG_* numbers of the stock proxy.
int cpp_html_guard_call_allowed(int function) {
  switch (function) {
    case 1:   // socket
    case 3:   // shutdown
    case 5:   // connect
    case 8:   // getsockname
    case 9:   // getpeername
    case 10:  // send
    case 11:  // recv
    case 16:  // getsockopt
    case 17:  // setsockopt
    case 18:  // getaddrinfo
      return 1;
    default:  // socketpair, bind, listen, accept, sendto, recvfrom, sendmsg, recvmsg, getnameinfo
      return 0;
  }
}

int cpp_html_guard_socket_allowed(int hostDomain, int hostType) {
  return (hostDomain == AF_INET || hostDomain == AF_INET6) && hostType == SOCK_STREAM;
}

// --- the client's ABI ---------------------------------------------------------------------------------------------

enum { kMuslInet = 2, kMuslInet6 = 10 };

int cpp_html_family_from_client(int family) {
  switch (family) {
    case 0: return AF_UNSPEC;
    case kMuslInet: return AF_INET;
    case kMuslInet6: return AF_INET6;
    default: return -1;
  }
}

int cpp_html_family_to_client(int family) {
  if (family == AF_INET) return kMuslInet;
  if (family == AF_INET6) return kMuslInet6;
  return family == AF_UNSPEC ? 0 : -1;
}

int cpp_html_sockaddr_from_client(const uint8_t* in, uint32_t inLen, struct sockaddr_storage* out, socklen_t* outLen) {
  if (inLen < 2) return -1;
  uint16_t clientFamily;
  memcpy(&clientFamily, in, 2);
  const int family = cpp_html_family_from_client(clientFamily);
  const uint32_t need = family == AF_INET ? (uint32_t)sizeof(struct sockaddr_in) : family == AF_INET6 ? (uint32_t)sizeof(struct sockaddr_in6) : 0;
  if (!need || inLen < need) return -1;
  memset(out, 0, sizeof *out);
  memcpy(out, in, need);  // port, address (and flow info, scope) sit where they sit in Linux's layout
#ifdef __APPLE__
  out->ss_len = (uint8_t)need;
#endif
  out->ss_family = (sa_family_t)family;
  *outLen = (socklen_t)need;
  return 0;
}

void cpp_html_sockaddr_to_client(const void* hostAddr, uint32_t len, uint8_t* out) {
  if (len < 2) return;
  const struct sockaddr* sa = (const struct sockaddr*)hostAddr;
  const int family = cpp_html_family_to_client(sa->sa_family);
  if (out != hostAddr) memmove(out, hostAddr, len);
  const uint16_t f = (uint16_t)(family < 0 ? 0 : family);
  memcpy(out, &f, 2);
}

int cpp_html_ai_flags_from_client(int flags) {
  int out = 0;
  if (flags & 0x01) out |= AI_PASSIVE;
  if (flags & 0x02) out |= AI_CANONNAME;
  if (flags & 0x04) out |= AI_NUMERICHOST;
  if (flags & 0x08) out |= AI_V4MAPPED;
  if (flags & 0x10) out |= AI_ALL;
  if (flags & 0x20) out |= AI_ADDRCONFIG;
  if (flags & 0x400) out |= AI_NUMERICSERV;
  return out;
}

int cpp_html_msg_flags_from_client(int flags) {
  int out = 0;
  if (flags & 0x01) out |= MSG_OOB;
  if (flags & 0x02) out |= MSG_PEEK;
  if (flags & 0x04) out |= MSG_DONTROUTE;
  if (flags & 0x40) out |= MSG_DONTWAIT;
  if (flags & 0x100) out |= MSG_WAITALL;
#ifdef MSG_NOSIGNAL
  if (flags & 0x4000) out |= MSG_NOSIGNAL;  // elsewhere SIGPIPE is ignored by the proxy
#endif
  return out;
}

int cpp_html_errno_to_client(int e) {
  switch (e) {
    case 0: return 0;
    case EPERM: return 1;
    case ENOENT: return 2;
    case EINTR: return 4;
    case EIO: return 5;
    case EBADF: return 9;
    case ENOMEM: return 12;
    case EACCES: return 13;
    case EFAULT: return 14;
    case EINVAL: return 22;
    case EMFILE: return 24;
    case EPIPE: return 32;
    case EAGAIN: return 11;
    case EINPROGRESS: return 115;
    case EALREADY: return 114;
    case ENOTSOCK: return 88;
    case EDESTADDRREQ: return 89;
    case EMSGSIZE: return 90;
    case EPROTOTYPE: return 91;
    case ENOPROTOOPT: return 92;
    case EPROTONOSUPPORT: return 93;
    case EOPNOTSUPP: return 95;
    case EAFNOSUPPORT: return 97;
    case EADDRINUSE: return 98;
    case EADDRNOTAVAIL: return 99;
    case ENETDOWN: return 100;
    case ENETUNREACH: return 101;
    case ENETRESET: return 102;
    case ECONNABORTED: return 103;
    case ECONNRESET: return 104;
    case ENOBUFS: return 105;
    case EISCONN: return 106;
    case ENOTCONN: return 107;
    case ESHUTDOWN: return 108;
    case ETIMEDOUT: return 110;
    case ECONNREFUSED: return 111;
    case EHOSTDOWN: return 112;
    case EHOSTUNREACH: return 113;
    default: return e < 0 ? e : 5;  // EIO for what the client cannot know
  }
}

int cpp_html_gai_to_client(int e) {
  switch (e) {
    case 0: return 0;
    case EAI_BADFLAGS: return -1;
    case EAI_NONAME: return -2;
    case EAI_AGAIN: return -3;
    case EAI_FAIL: return -4;
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
    case EAI_NODATA: return -5;
#endif
    case EAI_FAMILY: return -6;
    case EAI_SOCKTYPE: return -7;
    case EAI_SERVICE: return -8;
    case EAI_MEMORY: return -10;
    case EAI_SYSTEM: return -11;
    default: return -4;
  }
}

int cpp_html_connect(int fd, const struct sockaddr* addr, socklen_t len, int timeoutMs) {
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return connect(fd, addr, len);
  int r = connect(fd, addr, len);
  if (r != 0 && errno == EINPROGRESS) {
    struct pollfd p = {fd, POLLOUT, 0};
    int n;
    do {
      n = poll(&p, 1, timeoutMs);
    } while (n < 0 && errno == EINTR);
    if (n == 0) {
      errno = ETIMEDOUT;
      r = -1;
    } else if (n > 0) {
      int error = 0;
      socklen_t errorLen = sizeof error;
      getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &errorLen);
      if (error) errno = error, r = -1;
      else r = 0;
    }
  }
  const int saved = errno;
  fcntl(fd, F_SETFL, flags);
  errno = saved;
  return r;
}
