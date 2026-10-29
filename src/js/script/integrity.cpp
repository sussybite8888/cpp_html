// SHA-2 (FIPS 180-4) and Subresource Integrity metadata matching (W3C SRI
// §3.3). Pure C++.
#include "js/script/integrity.h"

#include <cstring>
#include <optional>
#include <vector>

#include "base/base64.h"

namespace web::js {

namespace {

constexpr uint32_t kK256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
    0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
    0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
    0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

constexpr uint64_t kK512[80] = {
    0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc, 0x3956c25bf348b538,
    0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118, 0xd807aa98a3030242, 0x12835b0145706fbe,
    0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2, 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235,
    0xc19bf174cf692694, 0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
    0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5, 0x983e5152ee66dfab,
    0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725,
    0x06ca6351e003826f, 0x142929670a0e6e70, 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed,
    0x53380d139d95b3df, 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
    0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218,
    0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8, 0x19a4c116b8d2d0c8, 0x1e376c085141ab53,
    0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373,
    0x682e6ff3d6b2b8a3, 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
    0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b, 0xca273eceea26619c,
    0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba, 0x0a637dc5a2c898a6,
    0x113f9804bef90dae, 0x1b710b35131c471b, 0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc,
    0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817};

template <class W>
W rotr(W x, int n) {
  return (x >> n) | (x << (sizeof(W) * 8 - n));
}

// FIPS 180-4 §5.1 padding: the message, 0x80, zeros, then the bit length
// big-endian in the last 8 (SHA-256) or 16 (SHA-512) bytes of a block.
std::vector<uint8_t> pad(ByteSpan data, size_t block, size_t lengthBytes) {
  std::vector<uint8_t> m(data.begin(), data.end());
  m.push_back(0x80);
  while ((m.size() + lengthBytes) % block) m.push_back(0);
  uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
  for (size_t i = 0; i < lengthBytes; ++i)
    m.push_back(i < lengthBytes - 8 ? 0 : static_cast<uint8_t>(bits >> (8 * (lengthBytes - 1 - i))));
  return m;
}

// §6.2.2 SHA-256 hash computation.
std::string sha256(ByteSpan data) {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::vector<uint8_t> m = pad(data, 64, 8);
  for (size_t off = 0; off < m.size(); off += 64) {
    uint32_t w[64];
    for (int t = 0; t < 16; ++t)
      w[t] = uint32_t(m[off + 4 * t]) << 24 | uint32_t(m[off + 4 * t + 1]) << 16 | uint32_t(m[off + 4 * t + 2]) << 8 |
             m[off + 4 * t + 3];
    for (int t = 16; t < 64; ++t) {
      uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
      uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int t = 0; t < 64; ++t) {
      uint32_t t1 = k + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK256[t] + w[t];
      uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      k = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += k;
  }
  std::string out;
  for (uint32_t v : h)
    for (int i = 3; i >= 0; --i) out.push_back(static_cast<char>(v >> (8 * i)));
  return out;
}

// §6.4.2 SHA-512 hash computation; SHA-384 (§6.5) uses other initial values
// and truncates to 48 bytes.
std::string sha512(ByteSpan data, bool is384) {
  uint64_t h384[8] = {0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
                      0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4};
  uint64_t h512[8] = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
                      0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
  uint64_t* h = is384 ? h384 : h512;
  std::vector<uint8_t> m = pad(data, 128, 16);
  for (size_t off = 0; off < m.size(); off += 128) {
    uint64_t w[80];
    for (int t = 0; t < 16; ++t) {
      w[t] = 0;
      for (int i = 0; i < 8; ++i) w[t] = w[t] << 8 | m[off + 8 * t + i];
    }
    for (int t = 16; t < 80; ++t) {
      uint64_t s0 = rotr(w[t - 15], 1) ^ rotr(w[t - 15], 8) ^ (w[t - 15] >> 7);
      uint64_t s1 = rotr(w[t - 2], 19) ^ rotr(w[t - 2], 61) ^ (w[t - 2] >> 6);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int t = 0; t < 80; ++t) {
      uint64_t t1 = k + (rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41)) + ((e & f) ^ (~e & g)) + kK512[t] + w[t];
      uint64_t t2 = (rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
      k = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += k;
  }
  std::string out;
  for (int j = 0; j < (is384 ? 6 : 8); ++j)
    for (int i = 7; i >= 0; --i) out.push_back(static_cast<char>(h[j] >> (8 * i)));
  return out;
}

bool isASCIIWhitespace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

bool startsWithIgnoringCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != prefix[i]) return false;
  }
  return true;
}

// The base64 or base64url value of a hash token, decoded (Chrome accepts
// either alphabet, with or without padding).
std::optional<std::string> decodeDigest(std::string_view value) {
  std::string text(value);
  for (char& c : text) {
    if (c == '-') c = '+';
    if (c == '_') c = '/';
  }
  std::optional<Bytes> bytes = forgivingBase64Decode(text);
  if (!bytes) return std::nullopt;
  return std::string(bytes->begin(), bytes->end());
}

}  // namespace

std::string sha2Digest(DigestAlgorithm algorithm, ByteSpan data) {
  switch (algorithm) {
    case DigestAlgorithm::Sha256:
      return sha256(data);
    case DigestAlgorithm::Sha384:
      return sha512(data, true);
    case DigestAlgorithm::Sha512:
      return sha512(data, false);
  }
  return std::string();
}

bool integrityMatches(std::string_view metadata, ByteSpan body) {
  struct Token {
    DigestAlgorithm algorithm;
    std::string digest;
  };
  // §3.3.3 "parse metadata": whitespace-separated hash-with-options tokens;
  // unknown algorithms and malformed values are skipped.
  std::vector<Token> tokens;
  size_t i = 0;
  while (i < metadata.size()) {
    while (i < metadata.size() && isASCIIWhitespace(metadata[i])) ++i;
    size_t start = i;
    while (i < metadata.size() && !isASCIIWhitespace(metadata[i])) ++i;
    std::string_view token = metadata.substr(start, i - start);
    if (token.empty()) continue;
    token = token.substr(0, token.find('?'));  // options are reserved and ignored
    static const struct {
      const char* prefix;
      DigestAlgorithm algorithm;
    } kPrefixes[] = {{"sha256-", DigestAlgorithm::Sha256},   {"sha-256-", DigestAlgorithm::Sha256},
                     {"sha384-", DigestAlgorithm::Sha384},   {"sha-384-", DigestAlgorithm::Sha384},
                     {"sha512-", DigestAlgorithm::Sha512},   {"sha-512-", DigestAlgorithm::Sha512}};
    for (const auto& p : kPrefixes) {
      if (!startsWithIgnoringCase(token, p.prefix)) continue;
      if (std::optional<std::string> digest = decodeDigest(token.substr(std::strlen(p.prefix))))
        tokens.push_back(Token{p.algorithm, std::move(*digest)});
      break;
    }
  }
  if (tokens.empty()) return true;  // §3.3.5 step 2: no valid metadata
  // §3.3.4 "get the strongest metadata from set" (SHA-512 > SHA-384 > SHA-256).
  DigestAlgorithm strongest = DigestAlgorithm::Sha256;
  for (const Token& t : tokens)
    if (t.algorithm > strongest) strongest = t.algorithm;
  std::string actual = sha2Digest(strongest, body);
  for (const Token& t : tokens)
    if (t.algorithm == strongest && t.digest == actual) return true;
  return false;
}

}  // namespace web::js
