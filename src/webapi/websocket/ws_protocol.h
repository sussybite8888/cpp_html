// RFC 6455 as pure functions and incremental parsers, with no I/O: the opening handshake (§4: request, Sec-WebSocket-Key /
// Accept, response validation, subprotocols, extensions refused), the base framing protocol (§5: masking, fragmentation,
// control frames, close codes of §7.4), and strict UTF-8 validation (§8.1, RFC 3629). The transport and the connection
// thread are in ws_connection.h; the DOM object is in websocket.h.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "base/bytes.h"

namespace web::webapi::ws {

inline constexpr size_t kMaxMessageBytes = 64u << 20;  // a larger message fails the connection with 1009 (§7.4.1)
inline constexpr size_t kMaxHandshakeBytes = 32u << 10;  // response header block cap

enum class Opcode : uint8_t { Continuation = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

// RFC 4648 §4 base64 (the handshake's key and accept values).
std::string base64Encode(ByteSpan data);
// RFC 6455 §4.2.2 step 5.4: base64(SHA-1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")).
std::string computeAccept(const std::string& key);
// RFC 2616 §2.2 token (a subprotocol name).
bool isToken(std::string_view s);
// RFC 6455 §7.4: the status codes that may appear in a Close frame on the wire (§7.4.1 defined codes and 3000-4999;
// 1004, 1005, 1006, 1015 and the unassigned ranges are reserved).
bool isValidWireCloseCode(unsigned code);

// RFC 3629 incremental validation: no overlong forms, no surrogates, nothing above U+10FFFF.
class Utf8Validator {
 public:
  bool feed(ByteSpan data);          // false once an invalid sequence was seen
  bool complete() const { return ok_ && need_ == 0; }
  void reset() { *this = Utf8Validator(); }

 private:
  bool ok_ = true;
  int need_ = 0;
  uint8_t lo_ = 0x80, hi_ = 0xBF;
};
bool isValidUtf8(ByteSpan data);

// --- opening handshake (§4.1) --------------------------------------------------------------------------------------------

struct HandshakeRequest {
  std::string target;  // request-target: path and query
  std::string host;    // Host header value
  std::string origin;  // Origin header value ("" omits it)
  std::string key;     // base64 of 16 random bytes
  std::vector<std::string> protocols;
  std::string userAgent, cookie;
};
std::string buildHandshakeRequest(const HandshakeRequest& request);

struct HandshakeResponse {
  bool ok = false;
  std::string error;         // when !ok
  std::string protocol;      // the negotiated subprotocol ("" when none)
  std::vector<std::string> setCookies;
  size_t consumed = 0;       // bytes of the header block (the frames start there)
};
// Parses the server's response once `data` holds a full header block (returns false while it does not: need more bytes).
// §4.1 client requirements: status 101, Upgrade: websocket, Connection: Upgrade, the right Sec-WebSocket-Accept, no
// Sec-WebSocket-Extensions (none was offered), at most one Sec-WebSocket-Protocol and then one that was offered.
bool parseHandshakeResponse(ByteSpan data, const HandshakeRequest& request, HandshakeResponse& out);

// --- frames (§5) ---------------------------------------------------------------------------------------------------------

// Appends one client frame (§5.2, §5.3: always masked with `maskKey`).
void appendClientFrame(Bytes& out, Opcode opcode, ByteSpan payload, bool fin, uint32_t maskKey);
// A Close frame body: the status code and a UTF-8 reason (§5.5.1); no code gives an empty body.
Bytes closeBody(uint32_t code, std::string_view reason);

struct Incoming {
  enum class Kind : uint8_t { Text, Binary, Ping, Pong, Close, Failure } kind = Kind::Failure;
  Bytes data;          // Text (validated UTF-8), Binary, Ping and Pong payloads
  uint16_t code = 0;   // Close: the status code (1005 when the frame had none); Failure: the code to close with
  std::string reason;  // Close: the reason; Failure: what was wrong
};

// §5.4, §5.5, §5.6, §8.1: reassembles messages from the server's bytes. After a Failure nothing more is parsed.
class MessageParser {
 public:
  void feed(ByteSpan data, std::vector<Incoming>& out);
  bool failed() const { return failed_; }

 private:
  bool parseOne(std::vector<Incoming>& out);
  bool fail(std::vector<Incoming>& out, uint16_t code, const char* why);
  Bytes buffer_;
  size_t pos_ = 0;
  bool failed_ = false, inMessage_ = false;
  Opcode messageOpcode_ = Opcode::Text;
  Bytes message_;
  Utf8Validator utf8_;
};

}  // namespace web::webapi::ws
