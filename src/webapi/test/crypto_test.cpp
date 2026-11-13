// Web Crypto subset: SHA digests against the FIPS 180-4 / NIST vectors, SubtleCrypto.digest, getRandomValues and
// randomUUID over the injectable source.
#include <string>
#include <vector>

#include "dom/document.h"
#include "framework/test.h"
#include "webapi/crypto/crypto.h"
#include "webapi/crypto/sha.h"

using namespace web;
using namespace web::webapi;

namespace {

Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }

std::string hex(const Bytes& b) {
  static const char kHex[] = "0123456789abcdef";
  std::string s;
  for (uint8_t v : b) s += kHex[v >> 4], s += kHex[v & 15];
  return s;
}

std::string digestHex(ShaAlgorithm a, const std::string& message) { return hex(shaDigest(a, bytesOf(message))); }

}  // namespace

TEST(Sha, Fips180Vectors) {
  const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha1, "abc"), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha1, ""), std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha1, two), std::string("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha256, "abc"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha256, ""), std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha256, two), std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha384, "abc"),
            std::string("cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha512, "abc"),
            std::string("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha512, ""),
            std::string("cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"));
}

// Padding spills into a second block at 56 to 63 bytes (SHA-1, SHA-256) and 112 to 127 bytes (SHA-384, SHA-512): the
// digests of 'x' repeated around every boundary (first 8 bytes, from Python's hashlib).
TEST(Sha, BlockBoundaries) {
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha256, std::string(1000, 'a')), std::string("41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"));
  EXPECT_EQ(digestHex(ShaAlgorithm::Sha1, std::string(1000, 'a')), std::string("291e9a6c66994949b57ba5e650361e98fc36b1ba"));
  struct Row { size_t n; const char *sha1, *sha256, *sha384, *sha512; };
  const Row rows[] = {
      {55u, "cef734ba81a02447", "d5e285683cd4efc0", "a66523395070ed9a", "db9981645857e598"},
      {56u, "901305367c259952", "04c26261370ee754", "ab8d350a9c9d2b1b", "a9436ec7761f9f0d"},
      {63u, "0ddc4e0cccd9a128", "75220b47218278e6", "428e02e91d6914ff", "a6662db83dd0037d"},
      {64u, "bb2fa3ee7afb9f54", "7ce100971f64e700", "06122472d006e275", "791c91ff44685987"},
      {111u, "ebcb0b3e48c9ef45", "5ba60613dba318e9", "dfec6588f894c2b0", "9a2a120825c23198"},
      {112u, "27fa638e78d8524d", "87bf6e70ecc829aa", "d8489693bc428374", "a3722b515ef40c91"},
      {127u, "e463484d274607e1", "70156a14adbabf98", "7f90015607d4c124", "1d5a8893e7b7ed83"},
      {128u, "150fa3fbdc899bd0", "24da1b81d0b16df6", "e660584956c8b1df", "e2e22f8422b54b06"},
      {129u, "2699b675922cc84a", "0ec9eb33e74510bc", "550bbedde5970254", "19015483ea99fa74"},
  };
  for (const Row& r : rows) {
    const std::string m(r.n, 'x');
    EXPECT_EQ(digestHex(ShaAlgorithm::Sha1, m).substr(0, 16), std::string(r.sha1)) << r.n;
    EXPECT_EQ(digestHex(ShaAlgorithm::Sha256, m).substr(0, 16), std::string(r.sha256)) << r.n;
    EXPECT_EQ(digestHex(ShaAlgorithm::Sha384, m).substr(0, 16), std::string(r.sha384)) << r.n;
    EXPECT_EQ(digestHex(ShaAlgorithm::Sha512, m).substr(0, 16), std::string(r.sha512)) << r.n;
  }
}

TEST(Sha, AlgorithmNamesAreCaseInsensitive) {
  EXPECT_TRUE(shaAlgorithmFromName("sha-256") == ShaAlgorithm::Sha256);
  EXPECT_TRUE(shaAlgorithmFromName("SHA-1") == ShaAlgorithm::Sha1);
  EXPECT_FALSE(shaAlgorithmFromName("SHA-3").has_value());
  EXPECT_FALSE(shaAlgorithmFromName("").has_value());
}

TEST(SubtleCrypto, DigestResolvesAnArrayBufferOrRejects) {
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/")));
  RefPtr<Crypto> crypto = Crypto::create(*doc);
  RefPtr<Promise> ok = crypto->subtle().digest(AlgorithmIdentifier(String("sha-256")), bytesOf("abc"));
  ASSERT_TRUE(ok->state() == Promise::State::Fulfilled);
  const Bytes* digest = std::get_if<Bytes>(&ok->value());
  ASSERT_TRUE(digest != nullptr);
  EXPECT_EQ(hex(*digest), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  RefPtr<Promise> bad = crypto->subtle().digest(AlgorithmIdentifier(String("MD5")), bytesOf("abc"));
  ASSERT_TRUE(bad->state() == Promise::State::Rejected);
  EXPECT_TRUE(bad->rejection().code == DOMExceptionCode::NotSupportedError);
  RefPtr<Promise> other = crypto->subtle().notSupported("encrypt");
  EXPECT_TRUE(other->state() == Promise::State::Rejected);
  EXPECT_EQ(&crypto->subtle(), &crypto->subtle());  // [SameObject]
}

TEST(Crypto, RandomValuesAndUUID) {
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/")));
  RefPtr<Crypto> crypto = Crypto::create(*doc);
  Crypto::setRandomSource(Crypto::deterministicSource(7));
  std::vector<uint8_t> a(64, 0), b(64, 0);
  ExceptionState es;
  crypto->getRandomValues(a, es);
  EXPECT_FALSE(es.hadException());
  Crypto::setRandomSource(Crypto::deterministicSource(7));
  crypto->getRandomValues(b, es);
  EXPECT_TRUE(a == b);  // injectable and deterministic
  EXPECT_NE(a, std::vector<uint8_t>(64, 0));
  std::vector<uint8_t> limit(65536), over(65537);
  ExceptionState atLimit, beyond;
  crypto->getRandomValues(limit, atLimit);
  crypto->getRandomValues(over, beyond);
  EXPECT_FALSE(atLimit.hadException());
  ASSERT_TRUE(beyond.hadException());
  EXPECT_TRUE(beyond.code() == DOMExceptionCode::QuotaExceededError);
  const String uuid = crypto->randomUUID();
  ASSERT_EQ(uuid.length(), 36u);
  EXPECT_EQ(uuid[8], u'-');
  EXPECT_EQ(uuid[14], u'4');
  EXPECT_TRUE(uuid[19] == u'8' || uuid[19] == u'9' || uuid[19] == u'a' || uuid[19] == u'b');
  Crypto::setRandomSource(nullptr);
}
