#include "base/base64.h"

#include "base/string_utils.h"

namespace web {

namespace {
const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const char kUrlAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

int value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+' || c == '-') return 62;
  if (c == '/' || c == '_') return 63;
  return -1;
}

std::string encodeWith(ByteSpan data, const char* alphabet, bool pad) {
  std::string out;
  out.reserve((data.size() + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 3 <= data.size(); i += 3) {
    uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    out.push_back(alphabet[(v >> 18) & 63]);
    out.push_back(alphabet[(v >> 12) & 63]);
    out.push_back(alphabet[(v >> 6) & 63]);
    out.push_back(alphabet[v & 63]);
  }
  if (i + 1 == data.size()) {
    uint32_t v = data[i] << 16;
    out.push_back(alphabet[(v >> 18) & 63]);
    out.push_back(alphabet[(v >> 12) & 63]);
    if (pad) out += "==";
  } else if (i + 2 == data.size()) {
    uint32_t v = (data[i] << 16) | (data[i + 1] << 8);
    out.push_back(alphabet[(v >> 18) & 63]);
    out.push_back(alphabet[(v >> 12) & 63]);
    out.push_back(alphabet[(v >> 6) & 63]);
    if (pad) out.push_back('=');
  }
  return out;
}

std::optional<Bytes> decodeCore(std::string_view s) {
  // s has no whitespace; padding already validated by the caller.
  Bytes out;
  out.reserve(s.size() / 4 * 3);
  uint32_t acc = 0;
  int bits = 0;
  for (char c : s) {
    int v = value(c);
    if (v < 0) return std::nullopt;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
    }
  }
  return out;
}
}  // namespace

std::string base64Encode(ByteSpan data) { return encodeWith(data, kAlphabet, true); }
std::string base64UrlEncode(ByteSpan data, bool pad) { return encodeWith(data, kUrlAlphabet, pad); }

std::optional<Bytes> base64Decode(std::string_view text) {
  if (text.size() % 4 != 0) return std::nullopt;
  size_t pad = 0;
  while (pad < 2 && !text.empty() && text.back() == '=') {
    text.remove_suffix(1);
    ++pad;
  }
  for (char c : text)
    if (c == '-' || c == '_') return std::nullopt;
  return decodeCore(text);
}

std::optional<Bytes> forgivingBase64Decode(std::string_view text) {
  std::string s;
  s.reserve(text.size());
  for (char c : text)
    if (!isASCIIWhitespace(static_cast<unsigned char>(c))) s.push_back(c);
  if (s.size() % 4 == 0) {
    if (!s.empty() && s.back() == '=') s.pop_back();
    if (!s.empty() && s.back() == '=') s.pop_back();
  }
  if (s.size() % 4 == 1) return std::nullopt;
  for (char c : s)
    if (!(isASCIIAlphanumeric(static_cast<unsigned char>(c)) || c == '+' || c == '/')) return std::nullopt;
  return decodeCore(s);
}

}  // namespace web
