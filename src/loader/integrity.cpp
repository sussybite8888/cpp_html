// SHA-2 (FIPS 180-4) and SRI metadata matching (W3C SRI §3.3): the one implementation, used by the fetcher's main fetch
// (ResourceRequest::integrity) and by html's script elements.
#include "loader/integrity.h"

#include <array>
#include <cstring>
#include <optional>
#include <vector>

#include "base/base64.h"

namespace web::loader {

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
W rotr(W x, unsigned n) {
  return (x >> n) | (x << (sizeof(W) * 8 - n));
}

// §5.1 padding and §6.2.2 / §6.4.2 hash computation, shared by both word sizes. `Rounds`, the sigma rotations and
// the initial hash value are the only differences.
template <class W, size_t Rounds>
std::array<W, 8> compress(ByteSpan data, std::array<W, 8> h, const W* k, const unsigned (&sig)[12]) {
  constexpr size_t kBlock = sizeof(W) * 16;
  std::vector<uint8_t> msg(data.begin(), data.end());
  const uint64_t bitLength = static_cast<uint64_t>(data.size()) * 8;
  msg.push_back(0x80);
  while (msg.size() % kBlock != kBlock - sizeof(W) * 2) msg.push_back(0);
  for (size_t i = 0; i < sizeof(W) * 2 - 8; ++i) msg.push_back(0);  // high bits of the 128-bit length (SHA-512)
  for (int i = 7; i >= 0; --i) msg.push_back(static_cast<uint8_t>(bitLength >> (i * 8)));
  for (size_t off = 0; off < msg.size(); off += kBlock) {
    W w[Rounds];
    for (size_t t = 0; t < 16; ++t) {
      W v = 0;
      for (size_t b = 0; b < sizeof(W); ++b) v = (v << 8) | msg[off + t * sizeof(W) + b];
      w[t] = v;
    }
    for (size_t t = 16; t < Rounds; ++t) {
      W s0 = rotr(w[t - 15], sig[6]) ^ rotr(w[t - 15], sig[7]) ^ (w[t - 15] >> sig[8]);
      W s1 = rotr(w[t - 2], sig[9]) ^ rotr(w[t - 2], sig[10]) ^ (w[t - 2] >> sig[11]);
      w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    W a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (size_t t = 0; t < Rounds; ++t) {
      W t1 = hh + (rotr(e, sig[3]) ^ rotr(e, sig[4]) ^ rotr(e, sig[5])) + ((e & f) ^ (~e & g)) + k[t] + w[t];
      W t2 = (rotr(a, sig[0]) ^ rotr(a, sig[1]) ^ rotr(a, sig[2])) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
  }
  return h;
}

template <class W>
std::string bigEndian(const std::array<W, 8>& h, size_t bytes) {
  std::string out;
  for (W v : h)
    for (int b = sizeof(W) - 1; b >= 0 && out.size() < bytes; --b) out.push_back(static_cast<char>(v >> (b * 8)));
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

}  // namespace

std::string sha2(IntegrityAlgorithm algorithm, ByteSpan data) {
  static const unsigned kSig256[12] = {2, 13, 22, 6, 11, 25, 7, 18, 3, 17, 19, 10};
  static const unsigned kSig512[12] = {28, 34, 39, 14, 18, 41, 1, 8, 7, 19, 61, 6};
  if (algorithm == IntegrityAlgorithm::Sha256) {
    std::array<uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    return bigEndian(compress<uint32_t, 64>(data, h, kK256, kSig256), 32);
  }
  std::array<uint64_t, 8> h512 = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
                                  0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
  std::array<uint64_t, 8> h384 = {0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
                                  0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4};
  bool is384 = algorithm == IntegrityAlgorithm::Sha384;
  return bigEndian(compress<uint64_t, 80>(data, is384 ? h384 : h512, kK512, kSig512), is384 ? 48 : 64);
}

bool integrityMatches(std::string_view metadata, ByteSpan body) {
  struct Token {
    IntegrityAlgorithm algorithm;
    std::string digest;
  };
  static const struct {
    const char* prefix;
    IntegrityAlgorithm algorithm;
  } kPrefixes[] = {{"sha256-", IntegrityAlgorithm::Sha256}, {"sha-256-", IntegrityAlgorithm::Sha256},
                   {"sha384-", IntegrityAlgorithm::Sha384}, {"sha-384-", IntegrityAlgorithm::Sha384},
                   {"sha512-", IntegrityAlgorithm::Sha512}, {"sha-512-", IntegrityAlgorithm::Sha512}};
  // §3.3.3 "parse metadata": whitespace-separated hash-with-options tokens; unknown algorithms and malformed values
  // are skipped.
  std::vector<Token> tokens;
  size_t i = 0;
  while (i < metadata.size()) {
    while (i < metadata.size() && isASCIIWhitespace(metadata[i])) ++i;
    size_t start = i;
    while (i < metadata.size() && !isASCIIWhitespace(metadata[i])) ++i;
    std::string_view token = metadata.substr(start, i - start);
    if (token.empty()) continue;
    token = token.substr(0, token.find('?'));
    for (const auto& p : kPrefixes) {
      if (!startsWithIgnoringCase(token, p.prefix)) continue;
      std::string value(token.substr(std::strlen(p.prefix)));
      for (char& c : value) c = c == '-' ? '+' : c == '_' ? '/' : c;  // base64url alphabet (Chrome)
      if (std::optional<Bytes> bytes = forgivingBase64Decode(value))
        tokens.push_back(Token{p.algorithm, std::string(bytes->begin(), bytes->end())});
      break;
    }
  }
  if (tokens.empty()) return true;  // §3.3.5 step 2: no valid metadata
  // §3.3.4 "get the strongest metadata from set" (SHA-512 > SHA-384 > SHA-256).
  IntegrityAlgorithm strongest = IntegrityAlgorithm::Sha256;
  for (const Token& t : tokens)
    if (t.algorithm > strongest) strongest = t.algorithm;
  std::string actual = sha2(strongest, body);
  for (const Token& t : tokens)
    if (t.algorithm == strongest && t.digest == actual) return true;
  return false;
}

}  // namespace web::loader
