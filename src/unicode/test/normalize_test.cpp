// UAX #15 hand cases; the full NormalizationTest.txt runs in tests/conformance/unicode_bidi_norm.
#include <string>

#include "framework/test.h"
#include "unicode/normalize.h"

using namespace web;
using namespace web::unicode;

namespace {
String S(const std::u16string& s) { return String(s); }
std::u16string N(const std::u16string& s, NormalizationForm f) { return std::u16string(normalize(S(s), f).view()); }
}  // namespace

TEST(Normalize, CanonicalCompositionAndDecomposition) {
  EXPECT_TRUE(N(u"e\u0301", NormalizationForm::NFC) == u"\u00E9");
  EXPECT_TRUE(N(u"\u00E9", NormalizationForm::NFD) == u"e\u0301");
  EXPECT_TRUE(N(u"\u00E9", NormalizationForm::NFC) == u"\u00E9");
  // Singleton decompositions: ANGSTROM SIGN -> A WITH RING ABOVE; OHM SIGN -> OMEGA.
  EXPECT_TRUE(N(u"\u212B", NormalizationForm::NFC) == u"\u00C5");
  EXPECT_TRUE(N(u"\u2126", NormalizationForm::NFC) == u"\u03A9");
  // Composition exclusions are not recomposed (U+0958 DEVANAGARI QA).
  EXPECT_TRUE(N(u"\u0958", NormalizationForm::NFC) == u"\u0915\u093C");
}

TEST(Normalize, CanonicalOrdering) {
  // a + dot below (220) + dot above (230) is already ordered; the reverse is reordered.
  EXPECT_TRUE(N(u"a\u0307\u0323", NormalizationForm::NFD) == u"a\u0323\u0307");
  EXPECT_TRUE(N(u"a\u0307\u0323", NormalizationForm::NFC) == u"\u1EA1\u0307");
  // Blocked composition: same combining class does not compose past the first mark.
  EXPECT_TRUE(N(u"a\u0301\u0301", NormalizationForm::NFC) == u"\u00E1\u0301");
}

TEST(Normalize, Hangul) {
  EXPECT_TRUE(N(u"\uAC01", NormalizationForm::NFD) == u"\u1100\u1161\u11A8");
  EXPECT_TRUE(N(u"\u1100\u1161\u11A8", NormalizationForm::NFC) == u"\uAC01");
  EXPECT_TRUE(N(u"\u1100\u1161", NormalizationForm::NFC) == u"\uAC00");
  EXPECT_TRUE(N(u"\uAC00\u11A8", NormalizationForm::NFC) == u"\uAC01");
  EXPECT_TRUE(N(u"\uAC01\u11A8", NormalizationForm::NFC) == u"\uAC01\u11A8");  // LVT does not take another T
}

TEST(Normalize, Compatibility) {
  EXPECT_TRUE(N(u"\uFB01", NormalizationForm::NFKC) == u"fi");
  EXPECT_TRUE(N(u"\uFB01", NormalizationForm::NFC) == u"\uFB01");
  EXPECT_TRUE(N(u"\u2460", NormalizationForm::NFKD) == u"1");
  EXPECT_TRUE(N(u"\u1E9B\u0323", NormalizationForm::NFKC) == u"\u1E69");
  EXPECT_TRUE(N(u"\u00BD", NormalizationForm::NFKD) == u"1\u20442");
  EXPECT_TRUE(N(u"\uFF21", NormalizationForm::NFKC) == u"A");
}

TEST(Normalize, AstralAndUnpaired) {
  // U+1D15E MUSICAL SYMBOL HALF NOTE is a composition exclusion decomposing to U+1D157 U+1D165.
  EXPECT_TRUE(N(u"\xD834\xDD5E", NormalizationForm::NFC) == u"\xD834\xDD57\xD834\xDD65");
  // Lone surrogates pass through unchanged and never crash.
  EXPECT_TRUE(N(u"\xD800" u"e\u0301", NormalizationForm::NFC) == u"\xD800\u00E9");
  EXPECT_TRUE(N(u"x\xDC00", NormalizationForm::NFD) == u"x\xDC00");
}

TEST(Normalize, IsNormalizedQuickCheck) {
  EXPECT_TRUE(isNormalized(S(u"plain ascii"), NormalizationForm::NFD));
  EXPECT_TRUE(isNormalized(S(u"\u00E9"), NormalizationForm::NFC));
  EXPECT_FALSE(isNormalized(S(u"\u00E9"), NormalizationForm::NFD));
  EXPECT_FALSE(isNormalized(S(u"e\u0301"), NormalizationForm::NFC));  // "Maybe" resolved by the full check
  EXPECT_TRUE(isNormalized(S(u"e\u0301"), NormalizationForm::NFD));
  EXPECT_FALSE(isNormalized(S(u"a\u0307\u0323"), NormalizationForm::NFD));  // out of canonical order
  EXPECT_FALSE(isNormalized(S(u"\uFB01"), NormalizationForm::NFKC));
  EXPECT_TRUE(isNormalized(S(u"\uFB01"), NormalizationForm::NFC));
  EXPECT_TRUE(isNormalized(String(), NormalizationForm::NFC));
  EXPECT_TRUE(isNormalized(S(u"\uAC01"), NormalizationForm::NFC));
  EXPECT_FALSE(isNormalized(S(u"\uAC01"), NormalizationForm::NFD));
}

TEST(Normalize, Idempotent) {
  const NormalizationForm forms[] = {NormalizationForm::NFC, NormalizationForm::NFD, NormalizationForm::NFKC,
                                     NormalizationForm::NFKD};
  const std::u16string samples[] = {u"A\u030A\u0323", u"\u1E9B\u0323", u"\uFDFA", u"\u0344", u"\u0F73\u0F71", u"abc"};
  for (const auto& s : samples)
    for (auto f : forms) {
      std::u16string once = N(s, f);
      EXPECT_TRUE(N(once, f) == once);
      EXPECT_TRUE(isNormalized(S(once), f));
    }
}

TEST(Normalize, DecomposeAndComposePair) {
  std::u16string out;
  decompose(0xC5, false, out);
  EXPECT_TRUE(out == u"A\u030A");
  out.clear();
  decompose(0xFB01, false, out);  // compatibility mapping not applied for canonical
  EXPECT_TRUE(out == u"\uFB01");
  out.clear();
  decompose(0xFB01, true, out);
  EXPECT_TRUE(out == u"fi");
  out.clear();
  decompose(0xAC01, false, out);
  EXPECT_TRUE(out == u"\u1100\u1161\u11A8");
  EXPECT_EQ(composePair('e', 0x0301), 0xE9u);
  EXPECT_EQ(composePair('e', 'f'), 0u);
  EXPECT_EQ(composePair(0x0915, 0x093C), 0u);  // excluded
  EXPECT_EQ(composePair(0x1100, 0x1161), 0xAC00u);
}

TEST(Normalize, CorruptionSweep) {
  // Every two-unit combination of interesting units: no crash, results are stable under renormalization.
  const char16_t pool[] = {0x61, 0x301, 0x323, 0x344, 0x1100, 0x1161, 0x11A8, 0xAC00, 0xD834,
                           0xDD5E, 0xFB01, 0x0F73, 0x0000, 0xFFFF};
  for (char16_t a : pool)
    for (char16_t b : pool)
      for (char16_t c : pool) {
        std::u16string s{a, b, c};
        for (auto f : {NormalizationForm::NFC, NormalizationForm::NFD, NormalizationForm::NFKC, NormalizationForm::NFKD}) {
          std::u16string once = N(s, f);
          EXPECT_TRUE(N(once, f) == once);
        }
      }
}
