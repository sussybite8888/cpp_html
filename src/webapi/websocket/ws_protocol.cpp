// RFC 6455 handshake, framing and UTF-8 validation (ws_protocol.h). Everything here treats the peer's bytes as hostile:
// lengths are checked before any allocation, and a malformed stream becomes one Failure item, never a crash.
#include "webapi/websocket/ws_protocol.h"

#include <algorithm>

#include "webapi/crypto/sha.h"

namespace web::webapi::ws {

namespace {

std::string lower(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return out;
}
std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}
std::string clean(std::string_view s) {  // header values never carry CR or LF
  std::string out(s);
  out.erase(std::remove_if(out.begin(), out.end(), [](char c) { return c == '\r' || c == '\n'; }), out.end());
  return out;
}
bool hasToken(std::string_view list, std::string_view token) {  // comma-separated, ASCII case-insensitive
  while (!list.empty()) {
    size_t comma = list.find(',');
    std::string_view item = trim(list.substr(0, comma));
    if (lower(item) == token) return true;
    if (comma == std::string_view::npos) break;
    list.remove_prefix(comma + 1);
  }
  return false;
}

}  // namespace

std::string base64Encode(ByteSpan in) {
  static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    uint32_t n = static_cast<uint32_t>(in[i]) << 16;
    if (i + 1 < in.size()) n |= static_cast<uint32_t>(in[i + 1]) << 8;
    if (i + 2 < in.size()) n |= in[i + 2];
    out.push_back(kAlphabet[(n >> 18) & 63]);
    out.push_back(kAlphabet[(n >> 12) & 63]);
    out.push_back(i + 1 < in.size() ? kAlphabet[(n >> 6) & 63] : '=');
    out.push_back(i + 2 < in.size() ? kAlphabet[n & 63] : '=');
  }
  return out;
}

std::string computeAccept(const std::string& key) {
  std::string joined = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  Bytes digest = shaDigest(ShaAlgorithm::Sha1, asBytes(joined));
  return base64Encode(digest);
}

bool isToken(std::string_view s) {
  if (s.empty()) return false;
  for (unsigned char c : s) {
    if (c <= 32 || c >= 127 || std::string_view("()<>@,;:\\\"/[]?={}").find(static_cast<char>(c)) != std::string_view::npos)
      return false;
  }
  return true;
}

bool isValidWireCloseCode(unsigned code) {
  if (code >= 3000 && code <= 4999) return true;
  return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014);
}

// RFC 3629 §4 syntax: the first byte decides how many continuation bytes follow and which range the first of them may
// take (E0 A0..BF, ED 80..9F, F0 90..BF, F4 80..8F exclude overlong forms, surrogates and values above U+10FFFF).
bool Utf8Validator::feed(ByteSpan data) {
  for (uint8_t b : data) {
    if (!ok_) return false;
    if (need_ > 0) {
      if (b < lo_ || b > hi_) { ok_ = false; return false; }
      --need_;
      lo_ = 0x80;
      hi_ = 0xBF;
    } else if (b < 0x80) {
    } else if (b >= 0xC2 && b <= 0xDF) {
      need_ = 1;
    } else if (b >= 0xE0 && b <= 0xEF) {
      need_ = 2;
      if (b == 0xE0) lo_ = 0xA0;
      if (b == 0xED) hi_ = 0x9F;
    } else if (b >= 0xF0 && b <= 0xF4) {
      need_ = 3;
      if (b == 0xF0) lo_ = 0x90;
      if (b == 0xF4) hi_ = 0x8F;
    } else {
      ok_ = false;
      return false;
    }
  }
  return ok_;
}

bool isValidUtf8(ByteSpan data) {
  Utf8Validator v;
  return v.feed(data) && v.complete();
}

// --- opening handshake ----------------------------------------------------------------------------------------------

std::string buildHandshakeRequest(const HandshakeRequest& r) {
  std::string out = "GET " + clean(r.target) + " HTTP/1.1\r\nHost: " + clean(r.host) +
                    "\r\nConnection: Upgrade\r\nPragma: no-cache\r\nCache-Control: no-cache\r\n";
  if (!r.userAgent.empty()) out += "User-Agent: " + clean(r.userAgent) + "\r\n";
  out += "Upgrade: websocket\r\n";
  if (!r.origin.empty()) out += "Origin: " + clean(r.origin) + "\r\n";
  out += "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + r.key + "\r\n";
  if (!r.cookie.empty()) out += "Cookie: " + clean(r.cookie) + "\r\n";
  if (!r.protocols.empty()) {
    out += "Sec-WebSocket-Protocol: ";
    for (size_t i = 0; i < r.protocols.size(); ++i) out += (i ? ", " : "") + r.protocols[i];
    out += "\r\n";
  }
  return out + "\r\n";
}

bool parseHandshakeResponse(ByteSpan data, const HandshakeRequest& request, HandshakeResponse& out) {
  std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  size_t end = text.find("\r\n\r\n");
  if (end == std::string_view::npos) {
    if (text.size() > kMaxHandshakeBytes) { out.ok = false; out.error = "the response header block is too large"; return true; }
    return false;
  }
  out = HandshakeResponse();
  out.consumed = end + 4;
  auto fail = [&](const char* why) { out.ok = false; out.error = why; return true; };
  std::string_view head = text.substr(0, end);
  size_t eol = head.find("\r\n");
  std::string_view status = head.substr(0, eol);
  // Status line: "HTTP/1.x 101 reason".
  if (status.substr(0, 7) != "HTTP/1." || status.size() < 12 || status[8] != ' ') return fail("malformed status line");
  if (status.substr(9, 3) != "101") return fail("unexpected response code (the server did not switch protocols)");
  std::string upgrade, connection, accept, extensions;
  int protocolHeaders = 0;
  std::string protocolValue;
  bool haveExtensions = false;
  while (eol != std::string_view::npos) {
    head.remove_prefix(eol + 2);
    eol = head.find("\r\n");
    std::string_view line = head.substr(0, eol);
    size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) return fail("malformed header line");
    std::string name = lower(line.substr(0, colon));
    std::string value(trim(line.substr(colon + 1)));
    if (name == "upgrade") upgrade += (upgrade.empty() ? "" : ", ") + value;
    else if (name == "connection") connection += (connection.empty() ? "" : ", ") + value;
    else if (name == "sec-websocket-accept") { if (!accept.empty()) return fail("duplicate Sec-WebSocket-Accept"); accept = value; }
    else if (name == "sec-websocket-extensions") haveExtensions = true;
    else if (name == "sec-websocket-protocol") { ++protocolHeaders; protocolValue = value; }
    else if (name == "set-cookie") out.setCookies.push_back(value);
  }
  if (!hasToken(upgrade, "websocket")) return fail("'Upgrade' header is missing or is not 'websocket'");
  if (!hasToken(connection, "upgrade")) return fail("'Connection' header is missing or is not 'Upgrade'");
  if (accept != computeAccept(request.key)) return fail("'Sec-WebSocket-Accept' header is missing or does not match the key");
  if (haveExtensions) return fail("Sec-WebSocket-Extensions header was not offered");
  if (protocolHeaders > 1) return fail("'Sec-WebSocket-Protocol' header is repeated");
  if (protocolHeaders == 1) {
    if (std::find(request.protocols.begin(), request.protocols.end(), protocolValue) == request.protocols.end())
      return fail("'Sec-WebSocket-Protocol' header names a subprotocol that was not requested");
    out.protocol = protocolValue;
  }
  out.ok = true;
  return true;
}

// --- frames ---------------------------------------------------------------------------------------------------------------

void appendClientFrame(Bytes& out, Opcode opcode, ByteSpan payload, bool fin, uint32_t maskKey) {
  out.push_back(static_cast<uint8_t>((fin ? 0x80 : 0) | static_cast<uint8_t>(opcode)));
  size_t n = payload.size();
  if (n < 126) {
    out.push_back(static_cast<uint8_t>(0x80 | n));
  } else if (n <= 0xFFFF) {
    out.push_back(0x80 | 126);
    out.push_back(static_cast<uint8_t>(n >> 8));
    out.push_back(static_cast<uint8_t>(n));
  } else {
    out.push_back(0x80 | 127);
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(n) >> shift));
  }
  uint8_t key[4] = {static_cast<uint8_t>(maskKey >> 24), static_cast<uint8_t>(maskKey >> 16), static_cast<uint8_t>(maskKey >> 8),
                    static_cast<uint8_t>(maskKey)};
  out.insert(out.end(), key, key + 4);
  size_t at = out.size();
  out.insert(out.end(), payload.begin(), payload.end());
  for (size_t i = 0; i < n; ++i) out[at + i] ^= key[i & 3];  // §5.3 masking
}

Bytes closeBody(uint32_t code, std::string_view reason) {
  Bytes body;
  if (code == 0) return body;
  body.push_back(static_cast<uint8_t>(code >> 8));
  body.push_back(static_cast<uint8_t>(code));
  body.insert(body.end(), reason.begin(), reason.end());
  return body;
}

bool MessageParser::fail(std::vector<Incoming>& out, uint16_t code, const char* why) {
  failed_ = true;
  Incoming item;
  item.kind = Incoming::Kind::Failure;
  item.code = code;
  item.reason = why;
  out.push_back(std::move(item));
  buffer_.clear();
  pos_ = 0;
  message_.clear();
  return false;
}

void MessageParser::feed(ByteSpan data, std::vector<Incoming>& out) {
  if (failed_) return;
  buffer_.insert(buffer_.end(), data.begin(), data.end());
  while (parseOne(out)) {}
  if (pos_ > 0) {
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(pos_));
    pos_ = 0;
  }
}

// §5.2 base framing: one frame per call; false when more bytes are needed or the stream failed.
bool MessageParser::parseOne(std::vector<Incoming>& out) {
  const uint8_t* p = buffer_.data() + pos_;
  size_t avail = buffer_.size() - pos_;
  if (avail < 2) return false;
  bool fin = p[0] & 0x80;
  auto op = static_cast<unsigned>(p[0] & 0x0F);
  if (p[0] & 0x70) return fail(out, 1002, "a reserved bit is set (no extension was negotiated)");
  if (p[1] & 0x80) return fail(out, 1002, "a server frame is masked");
  uint64_t len = p[1] & 0x7F;
  size_t header = 2;
  if (len == 126) {
    if (avail < 4) return false;
    len = (static_cast<uint64_t>(p[2]) << 8) | p[3];
    header = 4;
    if (len < 126) return fail(out, 1002, "a payload length is not minimally encoded");
  } else if (len == 127) {
    if (avail < 10) return false;
    len = 0;
    for (int i = 0; i < 8; ++i) len = (len << 8) | p[2 + i];
    header = 10;
    if (len >> 63) return fail(out, 1002, "a payload length has its top bit set");
    if (len <= 0xFFFF) return fail(out, 1002, "a payload length is not minimally encoded");
  }
  bool control = op >= 8;
  if ((op >= 3 && op <= 7) || op > 10) return fail(out, 1002, "a reserved opcode was used");
  if (control && (!fin || len > 125)) return fail(out, 1002, "a control frame is fragmented or longer than 125 bytes");
  if (len > kMaxMessageBytes || (!control && message_.size() + len > kMaxMessageBytes)) return fail(out, 1009, "the message is too big");
  if (!control) {
    if (op == 0 && !inMessage_) return fail(out, 1002, "a continuation frame has nothing to continue");
    if (op != 0 && inMessage_) return fail(out, 1002, "a new data frame arrived inside a fragmented message");
  }
  if (avail < header + len) return false;
  ByteSpan payload(p + header, static_cast<size_t>(len));
  pos_ += header + static_cast<size_t>(len);

  if (!control) {  // §5.4 fragmentation, §8.1 text must be valid UTF-8 (checked as it arrives)
    if (op != 0) {
      inMessage_ = true;
      messageOpcode_ = static_cast<Opcode>(op);
      utf8_.reset();
    }
    if (messageOpcode_ == Opcode::Text && !utf8_.feed(payload)) return fail(out, 1007, "a text message is not valid UTF-8");
    message_.insert(message_.end(), payload.begin(), payload.end());
    if (!fin) return true;
    if (messageOpcode_ == Opcode::Text && !utf8_.complete()) return fail(out, 1007, "a text message ends inside a UTF-8 sequence");
    Incoming item;
    item.kind = messageOpcode_ == Opcode::Text ? Incoming::Kind::Text : Incoming::Kind::Binary;
    item.data = std::move(message_);
    message_.clear();
    inMessage_ = false;
    out.push_back(std::move(item));
    return true;
  }
  Incoming item;
  if (op == 9 || op == 10) {  // §5.5.2, §5.5.3
    item.kind = op == 9 ? Incoming::Kind::Ping : Incoming::Kind::Pong;
    item.data.assign(payload.begin(), payload.end());
  } else {  // §5.5.1: nothing, or a two-byte code and a UTF-8 reason
    item.kind = Incoming::Kind::Close;
    item.code = 1005;
    if (len == 1) return fail(out, 1002, "a Close frame body is one byte");
    if (len >= 2) {
      item.code = static_cast<uint16_t>((payload[0] << 8) | payload[1]);
      if (!isValidWireCloseCode(item.code)) return fail(out, 1002, "a Close frame has an invalid status code");
      ByteSpan reason = payload.subspan(2);
      if (!isValidUtf8(reason)) return fail(out, 1007, "a Close frame reason is not valid UTF-8");
      item.reason.assign(reinterpret_cast<const char*>(reason.data()), reason.size());
    }
  }
  out.push_back(std::move(item));
  return true;
}

}  // namespace web::webapi::ws
