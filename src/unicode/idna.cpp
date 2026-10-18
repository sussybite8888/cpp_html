// Owner: url-idna. UTS #46 (Unicode IDNA Compatibility Processing) and Punycode (RFC 3492).
//
// domainToASCII / domainToUnicode are the URL Standard's "domain to ASCII" / "domain to Unicode"
// (https://url.spec.whatwg.org/#concept-domain-to-ascii) over UTS #46 rev 33 ToASCII / ToUnicode:
// CheckHyphens = false, CheckBidi = true, CheckJoiners = true, Transitional_Processing = false,
// UseSTD3ASCIIRules = VerifyDnsLength = beStrict; "xn--" labels of an all-ASCII input are kept as they are, as Chrome does
// (see process()).
#include "unicode/idna.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "unicode/normalize.h"
#include "unicode/properties.h"

namespace web::unicode {

namespace {

#include "generated/unicode/idna_table.inc"

using CpString = std::u32string;

constexpr uint32_t kMaxCodePoint = 0x10FFFF;
constexpr size_t kMaxLabelLength = 63;
constexpr size_t kMaxDomainLength = 253;
// Punycode is quadratic in the label length (RFC 3492 §6.3 scans the input once per distinct code point, §6.2 inserts
// into the output); labels past this size are rejected so hostile input cannot stall the parser.
constexpr size_t kMaxPunycodeLength = 8192;

bool isAsciiLabel(const CpString& s) {
  for (char32_t c : s)
    if (c >= 0x80) return false;
  return true;
}

CpString toCodePoints(StringView s) {
  CpString out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    char16_t c = s[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
      out.push_back(0x10000 + ((static_cast<char32_t>(c) - 0xD800) << 10) + (s[i + 1] - 0xDC00));
      ++i;
    } else {
      out.push_back(c);  // lone surrogates stay as-is; the mapping table marks them disallowed
    }
  }
  return out;
}

std::u16string toUtf16(const CpString& s) {
  std::u16string out;
  out.reserve(s.size());
  for (char32_t c : s) {
    if (c >= 0x10000) {
      out.push_back(static_cast<char16_t>(0xD800 + ((c - 0x10000) >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(c));
    }
  }
  return out;
}

// --- UTS #46 mapping table lookup (IdnaMappingTable.txt, §5) ----------------------------------

const IdnaRange& lookupRange(uint32_t cp) {
  size_t lo = 0, hi = kIdnaRangeCount;  // ranges are sorted, disjoint and cover U+0000..U+10FFFF
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (kIdnaRanges[mid].start <= cp) lo = mid;
    else hi = mid;
  }
  return kIdnaRanges[lo];
}

// --- Joining_Type (ArabicShaping.txt 18.0.0), only the D / R / L entries; T is derived (DerivedJoiningType.txt:
// General_Category Mn, Me, Cf except ZWNJ / ZWJ and the explicit T entries). ---------------------------------

struct JoinRange { uint32_t start, end; char type; };
const JoinRange kJoiningTypes[] = {
    {0x620,0x620,'D'}, {0x622,0x625,'R'}, {0x626,0x626,'D'}, {0x627,0x627,'R'}, {0x628,0x628,'D'}, 
    {0x629,0x629,'R'}, {0x62A,0x62E,'D'}, {0x62F,0x632,'R'}, {0x633,0x63F,'D'}, {0x641,0x647,'D'}, 
    {0x648,0x648,'R'}, {0x649,0x64A,'D'}, {0x66E,0x66F,'D'}, {0x671,0x673,'R'}, {0x675,0x677,'R'}, 
    {0x678,0x687,'D'}, {0x688,0x699,'R'}, {0x69A,0x6BF,'D'}, {0x6C0,0x6C0,'R'}, {0x6C1,0x6C2,'D'}, 
    {0x6C3,0x6CB,'R'}, {0x6CC,0x6CC,'D'}, {0x6CD,0x6CD,'R'}, {0x6CE,0x6CE,'D'}, {0x6CF,0x6CF,'R'}, 
    {0x6D0,0x6D1,'D'}, {0x6D2,0x6D3,'R'}, {0x6D5,0x6D5,'R'}, {0x6EE,0x6EF,'R'}, {0x6FA,0x6FC,'D'}, 
    {0x6FF,0x6FF,'D'}, {0x710,0x710,'R'}, {0x712,0x714,'D'}, {0x715,0x719,'R'}, {0x71A,0x71D,'D'}, 
    {0x71E,0x71E,'R'}, {0x71F,0x727,'D'}, {0x728,0x728,'R'}, {0x729,0x729,'D'}, {0x72A,0x72A,'R'}, 
    {0x72B,0x72B,'D'}, {0x72C,0x72C,'R'}, {0x72D,0x72E,'D'}, {0x72F,0x72F,'R'}, {0x74D,0x74D,'R'}, 
    {0x74E,0x758,'D'}, {0x759,0x75B,'R'}, {0x75C,0x76A,'D'}, {0x76B,0x76C,'R'}, {0x76D,0x770,'D'}, 
    {0x771,0x771,'R'}, {0x772,0x772,'D'}, {0x773,0x774,'R'}, {0x775,0x777,'D'}, {0x778,0x779,'R'}, 
    {0x77A,0x77F,'D'}, {0x7CA,0x7EA,'D'}, {0x840,0x840,'R'}, {0x841,0x845,'D'}, {0x846,0x847,'R'}, 
    {0x848,0x848,'D'}, {0x849,0x849,'R'}, {0x84A,0x853,'D'}, {0x854,0x854,'R'}, {0x855,0x855,'D'}, 
    {0x856,0x858,'R'}, {0x860,0x860,'D'}, {0x862,0x865,'D'}, {0x867,0x867,'R'}, {0x868,0x868,'D'}, 
    {0x869,0x86A,'R'}, {0x870,0x882,'R'}, {0x886,0x886,'D'}, {0x889,0x88D,'D'}, {0x88E,0x88E,'R'}, 
    {0x88F,0x88F,'D'}, {0x8A0,0x8A9,'D'}, {0x8AA,0x8AC,'R'}, {0x8AE,0x8AE,'R'}, {0x8AF,0x8B0,'D'}, 
    {0x8B1,0x8B2,'R'}, {0x8B3,0x8B8,'D'}, {0x8B9,0x8B9,'R'}, {0x8BA,0x8C8,'D'}, {0x1807,0x1807,'D'}, 
    {0x1820,0x1878,'D'}, {0x1887,0x18A8,'D'}, {0x18AA,0x18AA,'D'}, {0xA840,0xA871,'D'}, {0xA872,0xA872,'L'}, 
    {0x10AC0,0x10AC4,'D'}, {0x10AC5,0x10AC5,'R'}, {0x10AC7,0x10AC7,'R'}, {0x10AC9,0x10ACA,'R'}, 
    {0x10ACD,0x10ACD,'L'}, {0x10ACE,0x10AD2,'R'}, {0x10AD3,0x10AD6,'D'}, {0x10AD7,0x10AD7,'L'}, 
    {0x10AD8,0x10ADC,'D'}, {0x10ADD,0x10ADD,'R'}, {0x10ADE,0x10AE0,'D'}, {0x10AE1,0x10AE1,'R'}, 
    {0x10AE4,0x10AE4,'R'}, {0x10AEB,0x10AEE,'D'}, {0x10AEF,0x10AEF,'R'}, {0x10B80,0x10B80,'D'}, 
    {0x10B81,0x10B81,'R'}, {0x10B82,0x10B82,'D'}, {0x10B83,0x10B85,'R'}, {0x10B86,0x10B88,'D'}, 
    {0x10B89,0x10B89,'R'}, {0x10B8A,0x10B8B,'D'}, {0x10B8C,0x10B8C,'R'}, {0x10B8D,0x10B8D,'D'}, 
    {0x10B8E,0x10B8F,'R'}, {0x10B90,0x10B90,'D'}, {0x10B91,0x10B91,'R'}, {0x10BA9,0x10BAC,'R'}, 
    {0x10BAD,0x10BAE,'D'}, {0x10D00,0x10D00,'L'}, {0x10D01,0x10D21,'D'}, {0x10D22,0x10D22,'R'}, 
    {0x10D23,0x10D23,'D'}, {0x10EC2,0x10EC2,'R'}, {0x10EC3,0x10EC4,'D'}, {0x10EC6,0x10EC7,'D'}, 
    {0x10ED9,0x10EEE,'L'}, {0x10F30,0x10F32,'D'}, {0x10F33,0x10F33,'R'}, {0x10F34,0x10F44,'D'}, 
    {0x10F51,0x10F53,'D'}, {0x10F54,0x10F54,'R'}, {0x10F70,0x10F73,'D'}, {0x10F74,0x10F75,'R'}, 
    {0x10F76,0x10F81,'D'}, {0x10FB0,0x10FB0,'D'}, {0x10FB2,0x10FB3,'D'}, {0x10FB4,0x10FB6,'R'}, 
    {0x10FB8,0x10FB8,'D'}, {0x10FB9,0x10FBA,'R'}, {0x10FBB,0x10FBC,'D'}, {0x10FBD,0x10FBD,'R'}, 
    {0x10FBE,0x10FBF,'D'}, {0x10FC1,0x10FC1,'D'}, {0x10FC2,0x10FC3,'R'}, {0x10FC4,0x10FC4,'D'}, 
    {0x10FC9,0x10FC9,'R'}, {0x10FCA,0x10FCA,'D'}, {0x10FCB,0x10FCB,'L'}, {0x1E900,0x1E943,'D'},
};

enum class Joining : uint8_t { None, Left, Right, Dual, Transparent };

Joining joiningType(uint32_t cp) {
  size_t lo = 0, hi = sizeof(kJoiningTypes) / sizeof(kJoiningTypes[0]);
  while (lo < hi) {  // lower_bound on end
    size_t mid = (lo + hi) / 2;
    if (kJoiningTypes[mid].end < cp) lo = mid + 1;
    else hi = mid;
  }
  if (lo < sizeof(kJoiningTypes) / sizeof(kJoiningTypes[0]) && kJoiningTypes[lo].start <= cp) {
    switch (kJoiningTypes[lo].type) {
      case 'D': return Joining::Dual;
      case 'R': return Joining::Right;
      default: return Joining::Left;
    }
  }
  if (cp == 0x200C || cp == 0x200D) return Joining::None;
  if (cp == 0x070F || cp == 0x1885 || cp == 0x1886) return Joining::Transparent;
  GeneralCategory gc = generalCategory(cp);
  if (gc == GeneralCategory::Mn || gc == GeneralCategory::Me || gc == GeneralCategory::Cf) return Joining::Transparent;
  return Joining::None;
}

// --- Punycode (RFC 3492 §6) --------------------------------------------------------------------

constexpr uint32_t kBase = 36, kTMin = 1, kTMax = 26, kSkew = 38, kDamp = 700, kInitialBias = 72, kInitialN = 128;

uint32_t adapt(uint32_t delta, uint32_t numPoints, bool firstTime) {  // §6.1
  delta = firstTime ? delta / kDamp : delta / 2;
  delta += delta / numPoints;
  uint32_t k = 0;
  while (delta > ((kBase - kTMin) * kTMax) / 2) {
    delta /= kBase - kTMin;
    k += kBase;
  }
  return k + (kBase - kTMin + 1) * delta / (delta + kSkew);
}

char encodeDigit(uint32_t d) { return static_cast<char>(d < 26 ? 'a' + d : '0' + (d - 26)); }

int decodeDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0' + 26;
  if (c >= 'a' && c <= 'z') return c - 'a';
  if (c >= 'A' && c <= 'Z') return c - 'A';
  return -1;
}

bool punycodeEncodeCps(const CpString& input, std::string& out) {  // §6.3
  out.clear();
  if (input.size() > kMaxPunycodeLength) return false;
  for (char32_t c : input)
    if (c < 0x80) out.push_back(static_cast<char>(c));
  uint32_t basicCount = static_cast<uint32_t>(out.size());
  uint32_t handled = basicCount;
  if (basicCount > 0) out.push_back('-');
  uint32_t n = kInitialN, delta = 0, bias = kInitialBias;
  while (handled < input.size()) {
    uint32_t m = UINT32_MAX;
    for (char32_t c : input)
      if (c >= n && c < m) m = c;
    if (m - n > (UINT32_MAX - delta) / (handled + 1)) return false;  // overflow
    delta += (m - n) * (handled + 1);
    n = m;
    for (char32_t c : input) {
      if (c < n && ++delta == 0) return false;
      if (c == n) {
        uint32_t q = delta;
        for (uint32_t k = kBase;; k += kBase) {
          uint32_t t = k <= bias ? kTMin : (k >= bias + kTMax ? kTMax : k - bias);
          if (q < t) break;
          out.push_back(encodeDigit(t + (q - t) % (kBase - t)));
          q = (q - t) / (kBase - t);
        }
        out.push_back(encodeDigit(q));
        bias = adapt(delta, handled + 1, handled == basicCount);
        delta = 0;
        ++handled;
      }
    }
    ++delta;
    ++n;
  }
  return true;
}

bool punycodeDecodeCps(std::string_view input, CpString& out) {  // §6.2
  out.clear();
  if (input.size() > kMaxPunycodeLength) return false;
  size_t b = input.rfind('-');
  size_t pos = 0;
  if (b != std::string_view::npos) {
    for (size_t j = 0; j < b; ++j) {
      if (static_cast<unsigned char>(input[j]) >= 0x80) return false;
      out.push_back(static_cast<unsigned char>(input[j]));
    }
    pos = b + 1;
  }
  uint32_t n = kInitialN, i = 0, bias = kInitialBias;
  while (pos < input.size()) {
    uint32_t oldi = i, w = 1;
    for (uint32_t k = kBase;; k += kBase) {
      if (pos >= input.size()) return false;
      int digit = decodeDigit(input[pos++]);
      if (digit < 0) return false;
      if (static_cast<uint32_t>(digit) > (UINT32_MAX - i) / w) return false;
      i += static_cast<uint32_t>(digit) * w;
      uint32_t t = k <= bias ? kTMin : (k >= bias + kTMax ? kTMax : k - bias);
      if (static_cast<uint32_t>(digit) < t) break;
      if (w > UINT32_MAX / (kBase - t)) return false;
      w *= kBase - t;
    }
    uint32_t len = static_cast<uint32_t>(out.size()) + 1;
    bias = adapt(i - oldi, len, oldi == 0);
    if (i / len > UINT32_MAX - n) return false;
    n += i / len;
    i %= len;
    if (n > kMaxCodePoint) return false;
    out.insert(out.begin() + i, static_cast<char32_t>(n));
    ++i;
  }
  return true;
}

// --- UTS #46 §4.1 validity criteria -------------------------------------------------------------

// RFC 5892 Appendix A.1 / A.2 (ContextJ), required by CheckJoiners.
bool contextJOk(const CpString& label) {
  for (size_t i = 0; i < label.size(); ++i) {
    char32_t c = label[i];
    if (c != 0x200C && c != 0x200D) continue;
    if (i > 0 && combiningClass(label[i - 1]) == 9) continue;  // preceded by a Virama
    if (c == 0x200D) return false;
    // ZWNJ: (Joining_Type:{L,D})(Joining_Type:T)* ZWNJ (Joining_Type:T)* (Joining_Type:{R,D})
    size_t j = i;
    bool before = false;
    while (j > 0) {
      Joining t = joiningType(label[--j]);
      if (t == Joining::Transparent) continue;
      before = (t == Joining::Left || t == Joining::Dual);
      break;
    }
    if (!before) return false;
    bool after = false;
    for (j = i + 1; j < label.size(); ++j) {
      Joining t = joiningType(label[j]);
      if (t == Joining::Transparent) continue;
      after = (t == Joining::Right || t == Joining::Dual);
      break;
    }
    if (!after) return false;
  }
  return true;
}

// Returns true when the label satisfies criteria 1-8 (no CheckHyphens); "decoded" marks labels that came out of
// Punycode (criterion 4: must not begin with "xn--").
bool labelValid(const CpString& label, bool useStd3, bool decoded) {
  if (label.empty()) return true;
  if (!isAsciiLabel(label) && !isNormalized(String(toUtf16(label)), NormalizationForm::NFC)) return false;  // 1
  if (decoded && label.size() >= 4 && label.compare(0, 4, U"xn--") == 0) return false;  // 4 (CheckHyphens = false)
  if (isMark(label[0])) return false;  // 6
  for (char32_t c : label) {
    if (c == '.') return false;  // 5
    if (c > kMaxCodePoint) return false;
    switch (static_cast<IdnaStatus>(lookupRange(c).status)) {  // 7
      case IdnaStatus::Valid:
      case IdnaStatus::Deviation:  // Transitional_Processing = false
        break;
      case IdnaStatus::DisallowedStd3Valid:  // not produced by the Unicode 15.1+ table (see below); kept for older data
        if (useStd3) return false;
        break;
      default: return false;
    }
    // UseSTD3ASCIIRules (UTS #46 rev 31+ §4.1 criterion 7): the table marks every ASCII code point valid and the rule
    // restricts ASCII to letters, digits and hyphen.
    if (useStd3 && c < 0x80 && !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return contextJOk(label);  // 8 (CheckJoiners)
}

// RFC 5893 §2 Bidi Rule (UTS #46 §4.1 criterion 9, CheckBidi).
bool bidiRuleOk(const CpString& label) {
  if (label.empty()) return true;
  BidiClass first = bidiClass(label[0]);
  bool rtl;
  if (first == BidiClass::R || first == BidiClass::AL) rtl = true;       // rule 1
  else if (first == BidiClass::L) rtl = false;
  else return false;
  bool sawEN = false, sawAN = false;
  BidiClass lastStrong = first;  // last non-NSM class
  for (char32_t c : label) {
    BidiClass k = bidiClass(c);
    if (rtl) {  // rule 2
      switch (k) {
        case BidiClass::R: case BidiClass::AL: case BidiClass::ES: case BidiClass::CS: case BidiClass::ET:
        case BidiClass::ON: case BidiClass::BN: case BidiClass::NSM: break;
        case BidiClass::EN: sawEN = true; break;
        case BidiClass::AN: sawAN = true; break;
        default: return false;
      }
    } else {  // rule 5
      switch (k) {
        case BidiClass::L: case BidiClass::ES: case BidiClass::CS: case BidiClass::ET: case BidiClass::ON:
        case BidiClass::BN: case BidiClass::NSM: case BidiClass::EN: break;
        default: return false;
      }
    }
    if (k != BidiClass::NSM) lastStrong = k;
  }
  if (rtl) {  // rules 3, 4
    if (lastStrong != BidiClass::R && lastStrong != BidiClass::AL && lastStrong != BidiClass::EN &&
        lastStrong != BidiClass::AN)
      return false;
    if (sawEN && sawAN) return false;
  } else if (lastStrong != BidiClass::L && lastStrong != BidiClass::EN) {  // rule 6
    return false;
  }
  return true;
}

bool isRtlLabel(const CpString& label) {
  for (char32_t c : label) {
    BidiClass k = bidiClass(c);
    if (k == BidiClass::R || k == BidiClass::AL || k == BidiClass::AN) return true;
  }
  return false;
}

// UTS #46 §4 Processing, steps 1-4 (Map, Normalize, Break, Convert/Validate). Returns the labels (Unicode form)
// and sets "error" for any recorded error.
std::vector<CpString> process(StringView domain, bool useStd3, bool toAscii, bool& error) {
  // ToUnicode always decodes "xn--" labels; ToASCII keeps them verbatim for an all-ASCII input (see below).
  bool asciiInput = toAscii && !useStd3;
  for (size_t i = 0; i < domain.size(); ++i)
    if (domain[i] >= 0x80) asciiInput = false;
  // 1. Map.
  CpString mapped;
  mapped.reserve(domain.size());
  for (char32_t c : toCodePoints(domain)) {
    const IdnaRange& r = lookupRange(c);
    switch (static_cast<IdnaStatus>(r.status)) {
      case IdnaStatus::Valid:
      case IdnaStatus::Deviation:  // Transitional_Processing = false: keep
        mapped.push_back(c);
        break;
      case IdnaStatus::Ignored:
        break;
      case IdnaStatus::Mapped:
        for (size_t k = 0; k < r.mappingLength; ++k) mapped.push_back(kIdnaMappingData[r.mappingOffset + k]);
        break;
      case IdnaStatus::DisallowedStd3Valid:
        if (useStd3) error = true;
        mapped.push_back(c);
        break;
      case IdnaStatus::DisallowedStd3Mapped:
        if (useStd3) {
          error = true;
          mapped.push_back(c);
        } else {
          for (size_t k = 0; k < r.mappingLength; ++k) mapped.push_back(kIdnaMappingData[r.mappingOffset + k]);
        }
        break;
      case IdnaStatus::Disallowed:
        error = true;
        mapped.push_back(c);
        break;
    }
  }
  // 2. Normalize: NFC.
  if (!isAsciiLabel(mapped)) {
    String normalized = normalize(String(toUtf16(mapped)), NormalizationForm::NFC);
    mapped = toCodePoints(normalized.view());
  }
  // 3. Break at U+002E (the mapping already folded the other full stops into it).
  std::vector<CpString> labels(1);
  for (char32_t c : mapped) {
    if (c == '.') labels.emplace_back();
    else labels.back().push_back(c);
  }
  // 4. Convert/Validate.
  for (CpString& label : labels) {
    if (label.size() >= 4 && label.compare(0, 4, U"xn--") == 0) {
      if (!isAsciiLabel(label)) {
        error = true;
        continue;
      }
      // Chrome parity (web-platform-tests toascii.json "Invalid Punycode"): Chrome canonicalizes an all-ASCII host
      // without running UTS #46 on its "xn--" labels, so such a label is kept verbatim, whether or not its Punycode
      // decodes or validates ("xn--a", "xn--a-yoc", "xn--zn7c" are accepted). Once the input has any non-ASCII code
      // point the whole name goes through ICU and every label is checked as UTS #46 §4 step 4 requires
      // (IgnoreInvalidPunycode = false): "xn--a.ß" fails.
      if (asciiInput) continue;
      CpString uni;
      if (!punycodeDecodeCps(std::string(label.begin() + 4, label.end()), uni) || uni.empty() || isAsciiLabel(uni) || !labelValid(uni, useStd3, true)) {
        error = true;
        continue;
      }
      label = std::move(uni);
      continue;
    }
    if (!labelValid(label, useStd3, false)) error = true;
  }
  // CheckBidi: applies to every label of a Bidi domain name (one with an R, AL or AN label).
  bool bidiDomain = false;
  for (const CpString& label : labels)
    if (isRtlLabel(label)) bidiDomain = true;
  if (bidiDomain)
    for (const CpString& label : labels)
      if (!bidiRuleOk(label)) error = true;
  return labels;
}

}  // namespace

// URL Standard "domain to ASCII" over UTS #46 ToASCII (§4.2).
std::optional<std::string> domainToASCII(const String& domain, bool beStrict) {
  bool error = false;
  std::vector<CpString> labels = process(domain.view(), beStrict, true, error);
  if (error) return std::nullopt;
  // 5. Convert each non-ASCII label to "xn--" + Punycode.
  std::string result;
  for (size_t i = 0; i < labels.size(); ++i) {
    if (i) result.push_back('.');
    if (isAsciiLabel(labels[i])) {
      result.append(labels[i].begin(), labels[i].end());
    } else {
      std::string encoded;
      if (!punycodeEncodeCps(labels[i], encoded)) return std::nullopt;
      result += "xn--";
      result += encoded;
    }
  }
  // VerifyDnsLength (= beStrict): label 1..63, whole name 1..253 not counting a trailing root dot.
  if (beStrict) {
    size_t total = result.size();
    size_t count = labels.size();
    bool rootDot = count > 1 && result.back() == '.';
    if (rootDot) --total, --count;
    if (total < 1 || total > kMaxDomainLength) return std::nullopt;
    size_t start = 0;
    for (size_t i = 0; i < count; ++i) {
      size_t end = result.find('.', start);
      if (end == std::string::npos) end = result.size();
      size_t len = end - start;
      if (len < 1 || len > kMaxLabelLength) return std::nullopt;
      start = end + 1;
    }
  }
  // The URL Standard's empty-host check belongs to the host parser, not to ToASCII ("" converts to "").
  return result;
}

// URL Standard "domain to Unicode": UTS #46 ToUnicode (§4.3); errors do not fail the conversion.
std::optional<String> domainToUnicode(std::string_view asciiDomain, bool beStrict) {
  bool error = false;
  std::vector<CpString> labels = process(String::fromUtf8(asciiDomain).view(), beStrict, false, error);
  CpString joined;
  for (size_t i = 0; i < labels.size(); ++i) {
    if (i) joined.push_back('.');
    joined += labels[i];
  }
  return String(toUtf16(joined));
}

// RFC 3492 encoding of "label" (no "xn--" prefix).
std::optional<std::string> punycodeEncode(StringView label) {
  std::string out;
  if (!punycodeEncodeCps(toCodePoints(label), out)) return std::nullopt;
  return out;
}

// RFC 3492 decoding of "label" (no "xn--" prefix).
std::optional<String> punycodeDecode(std::string_view label) {
  CpString cps;
  if (!punycodeDecodeCps(label, cps)) return std::nullopt;
  return String(toUtf16(cps));
}

}  // namespace web::unicode
