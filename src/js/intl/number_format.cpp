// Intl.NumberFormat (ECMA-402 §15) for en-US: exact decimal values,
// SetNumberFormatDigitOptions (§15.1.3), FormatNumericToString with
// ToRawPrecision / ToRawFixed and every rounding mode (§15.5.3, §15.5.8,
// §15.5.9, §15.5.10), ComputeExponent (§15.5.6), PartitionNumberPattern
// (§15.5.4) with the CLDR en patterns, and formatRange with ICU's collapse
// and spacing rules (Chrome parity over §15.5.21's prose). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include "js/intl/number_format.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "base/string_utils.h"

namespace web::js::intl {

namespace {

// --- digit-string arithmetic (most significant digit first) ------------------------------

uint32_t divSmall(std::string& s, uint32_t k) {
  uint64_t rem = 0;
  std::string q;
  q.reserve(s.size());
  for (char c : s) {
    rem = rem * 10 + static_cast<uint32_t>(c - '0');
    q.push_back(static_cast<char>('0' + rem / k));
    rem %= k;
  }
  size_t nz = q.find_first_not_of('0');
  s = nz == std::string::npos ? std::string() : q.substr(nz);
  return static_cast<uint32_t>(rem);
}

void mulAddSmall(std::string& s, uint32_t k, uint32_t add) {
  uint64_t carry = add;
  for (size_t i = s.size(); i-- > 0;) {
    uint64_t v = static_cast<uint64_t>(s[i] - '0') * k + carry;
    s[i] = static_cast<char>('0' + v % 10);
    carry = v / 10;
  }
  while (carry) {
    s.insert(s.begin(), static_cast<char>('0' + carry % 10));
    carry /= 10;
  }
  size_t nz = s.find_first_not_of('0');
  s = nz == std::string::npos ? std::string() : s.substr(nz);
}

// The magnitude beyond which a string value formats as ∞ (or 0): ICU's
// decimal quantity gives up there (Chrome: format("1e999999") is "∞").
constexpr int kMaxMagnitude = 1000;

// JS WhiteSpace and LineTerminator code points (ECMA-262 §12.2, §12.3).
bool isJsSpace(uint32_t c) {
  return c == 9 || c == 10 || c == 11 || c == 12 || c == 13 || c == 32 || c == 0xA0 || c == 0x1680 ||
         (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 ||
         c == 0xFEFF;
}

uint32_t decodeAt(std::string_view s, size_t i, size_t& len) {
  unsigned char c = static_cast<unsigned char>(s[i]);
  len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
  if (i + len > s.size()) {
    len = 1;
    return c;
  }
  uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
  for (size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
  return cp;
}

std::string_view trimJsSpace(std::string_view s) {
  size_t start = 0;
  while (start < s.size()) {
    size_t len;
    if (!isJsSpace(decodeAt(s, start, len))) break;
    start += len;
  }
  size_t end = s.size();
  while (end > start) {
    size_t back = end - 1;
    while (back > start && (static_cast<unsigned char>(s[back]) & 0xC0) == 0x80) --back;
    size_t len;
    if (!isJsSpace(decodeAt(s, back, len))) break;
    end = back;
  }
  return s.substr(start, end - start);
}

Decimal nanValue() {
  Decimal d;
  d.kind = Decimal::Kind::NaN;
  return d;
}

// ToPrimitive(value, number) (ECMA-262 §7.1.1); QuickJS does not export it.
JSValue toPrimitiveNumber(JSContext* ctx, JSValueConst value) {
  JSAtom tp = wellKnownSymbol(ctx, "toPrimitive");
  JSValue exotic = JS_GetProperty(ctx, value, tp);
  JS_FreeAtom(ctx, tp);
  if (JS_IsException(exotic)) return exotic;
  if (!JS_IsUndefined(exotic) && !JS_IsNull(exotic)) {
    if (!JS_IsFunction(ctx, exotic)) {
      JS_FreeValue(ctx, exotic);
      return JS_ThrowTypeError(ctx, "Symbol.toPrimitive is not a function");
    }
    JSValue hint = JS_NewString(ctx, "number");
    JSValue r = JS_Call(ctx, exotic, value, 1, &hint);
    JS_FreeValue(ctx, hint);
    JS_FreeValue(ctx, exotic);
    if (JS_IsObject(r)) {
      JS_FreeValue(ctx, r);
      return JS_ThrowTypeError(ctx, "Cannot convert object to primitive value");
    }
    return r;
  }
  for (const char* name : {"valueOf", "toString"}) {
    JSValue m = JS_GetPropertyStr(ctx, value, name);
    if (JS_IsException(m)) return m;
    if (JS_IsFunction(ctx, m)) {
      JSValue r = JS_Call(ctx, m, value, 0, nullptr);
      JS_FreeValue(ctx, m);
      if (JS_IsException(r) || !JS_IsObject(r)) return r;
      JS_FreeValue(ctx, r);
    } else {
      JS_FreeValue(ctx, m);
    }
  }
  return JS_ThrowTypeError(ctx, "Cannot convert object to primitive value");
}

}  // namespace

// --- Decimal ------------------------------------------------------------------------------

void Decimal::normalize() {
  if (kind != Kind::Finite) {
    digits.clear();
    exponent = 0;
    return;
  }
  size_t lead = digits.find_first_not_of('0');
  if (lead == std::string::npos) {
    digits.clear();
    exponent = 0;
    return;
  }
  exponent -= static_cast<int>(lead);
  digits.erase(0, lead);
  digits.erase(digits.find_last_not_of('0') + 1);
  if (exponent - 1 > kMaxMagnitude) {
    kind = Kind::Infinity;
    digits.clear();
    exponent = 0;
  } else if (exponent - 1 < -kMaxMagnitude) {
    digits.clear();
    exponent = 0;
  }
}

Decimal Decimal::fromDouble(double value) {
  Decimal d;
  if (std::isnan(value)) return nanValue();
  d.negative = std::signbit(value);
  if (std::isinf(value)) {
    d.kind = Kind::Infinity;
    return d;
  }
  if (value == 0) return d;
  // The shortest round-trip digits (ECMA-262 Number::toString), as ICU's
  // DecimalQuantity::setToDouble uses: (1.005).toFixed-style binary
  // expansions are not what Chrome formats.
  Decimal r = fromString(ecmaScriptNumberToString(std::fabs(value)));
  r.negative = d.negative;
  return r;
}

Decimal Decimal::fromIntegerString(std::string_view s) {
  Decimal d;
  if (!s.empty() && s[0] == '-') {
    d.negative = true;
    s.remove_prefix(1);
  }
  d.digits = std::string(s);
  d.exponent = static_cast<int>(std::min<size_t>(s.size(), 1u << 20));
  d.normalize();
  return d;
}

Decimal Decimal::fromString(std::string_view input) {
  std::string_view s = trimJsSpace(input);
  Decimal d;
  if (s.empty()) return d;
  size_t i = 0;
  bool hasSign = s[0] == '+' || s[0] == '-';
  if (hasSign) {
    d.negative = s[0] == '-';
    ++i;
  }
  std::string_view rest = s.substr(i);
  if (rest == "Infinity") {
    d.kind = Kind::Infinity;
    return d;
  }
  if (!hasSign && rest.size() > 2 && rest[0] == '0') {
    int radix = (rest[1] | 32) == 'x' ? 16 : (rest[1] | 32) == 'o' ? 8 : (rest[1] | 32) == 'b' ? 2 : 0;
    if (radix) {
      std::string value;
      for (char c : rest.substr(2)) {
        int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 99;
        if (v >= radix) return nanValue();
        if (value.size() > 4096) return nanValue();
        mulAddSmall(value, static_cast<uint32_t>(radix), static_cast<uint32_t>(v));
      }
      d.digits = value;
      d.exponent = static_cast<int>(value.size());
      d.normalize();
      return d;
    }
  }
  std::string intPart, fracPart;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9') intPart.push_back(s[i++]);
  if (i < s.size() && s[i] == '.') {
    ++i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') fracPart.push_back(s[i++]);
  }
  if (intPart.empty() && fracPart.empty()) return nanValue();
  long long exp = 0;
  if (i < s.size() && (s[i] | 32) == 'e') {
    ++i;
    bool expNeg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) expNeg = s[i++] == '-';
    size_t start = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      exp = std::min<long long>(exp * 10 + (s[i] - '0'), 1000000000LL);
      ++i;
    }
    if (i == start) return nanValue();
    if (expNeg) exp = -exp;
  }
  if (i != s.size()) return nanValue();
  if (intPart.size() + fracPart.size() > (1u << 20)) return nanValue();
  d.digits = intPart + fracPart;
  long long e = static_cast<long long>(intPart.size()) + exp;
  d.exponent = static_cast<int>(std::clamp<long long>(e, -2000000000LL, 2000000000LL));
  d.normalize();
  return d;
}

std::string Decimal::toPlainString() const {
  if (kind == Kind::NaN) return "NaN";
  std::string out = negative ? "-" : "";
  if (kind == Kind::Infinity) return out + "Infinity";
  if (digits.empty()) return out + "0";
  if (exponent <= 0) return out + "0." + std::string(-exponent, '0') + digits;
  if (static_cast<size_t>(exponent) >= digits.size()) return out + digits + std::string(exponent - digits.size(), '0');
  return out + digits.substr(0, exponent) + "." + digits.substr(exponent);
}

bool toIntlMathematicalValue(JSContext* ctx, JSValueConst value, Decimal& out) {
  JSValue prim = JS_IsObject(value) ? toPrimitiveNumber(ctx, value) : JS_DupValue(ctx, value);
  if (JS_IsException(prim)) return false;
  bool ok = true;
  if (JS_IsBigInt(prim)) {
    std::string s;
    ok = toUtf8Checked(ctx, prim, s);
    if (ok) out = Decimal::fromIntegerString(s);
  } else if (JS_IsString(prim)) {
    std::string s;
    ok = toUtf8Checked(ctx, prim, s);
    if (ok) out = Decimal::fromString(s);
  } else {
    double d;
    ok = JS_ToFloat64(ctx, &d, prim) == 0;
    if (ok) out = Decimal::fromDouble(d);
  }
  JS_FreeValue(ctx, prim);
  return ok;
}

// --- rounding (§15.5.8-§15.5.10) ----------------------------------------------------------

namespace {

// Rounds x to a multiple of increment × 10^position with the given mode
// (ApplyUnsignedRoundingMode over GetUnsignedRoundingMode's table, §15.5.10).
Decimal roundAt(const Decimal& x, int position, int increment, RoundingMode mode) {
  if (!x.isFinite() || x.isZero()) return x;
  long long kept = static_cast<long long>(x.exponent) - position;
  long long len = static_cast<long long>(x.digits.size());
  std::string integer, rest;
  if (kept <= 0) {
    if (-kept > 4096) return Decimal{Decimal::Kind::Finite, x.negative, "", 0};  // far below: the zero side
    rest = std::string(static_cast<size_t>(-kept), '0') + x.digits;
  } else if (kept >= len) {
    if (kept - len > 4096) return x;
    integer = x.digits + std::string(static_cast<size_t>(kept - len), '0');
  } else {
    integer = x.digits.substr(0, static_cast<size_t>(kept));
    rest = x.digits.substr(static_cast<size_t>(kept));
  }
  if (kept <= 0 && -kept > 4096) rest.clear();
  std::string q = integer;
  uint32_t k = static_cast<uint32_t>(increment);
  uint32_t rem = divSmall(q, k);
  if (rem == 0 && rest.empty()) return x;
  // Compare the discarded part (rem + 0.rest) / k with 1/2.
  int half;
  uint32_t twice = 2 * rem;
  if (rest.empty()) {
    half = twice < k ? -1 : twice > k ? 1 : 0;
  } else if (twice + 2 <= k) {
    half = -1;
  } else if (twice >= k) {
    half = 1;
  } else {
    half = rest[0] < '5' ? -1 : rest[0] > '5' || rest.size() > 1 ? 1 : 0;
  }
  bool neg = x.negative;
  bool up = false;
  switch (mode) {
    case RoundingMode::Ceil: up = !neg; break;
    case RoundingMode::Floor: up = neg; break;
    case RoundingMode::Expand: up = true; break;
    case RoundingMode::Trunc: up = false; break;
    case RoundingMode::HalfCeil: up = half > 0 || (half == 0 && !neg); break;
    case RoundingMode::HalfFloor: up = half > 0 || (half == 0 && neg); break;
    case RoundingMode::HalfExpand: up = half >= 0; break;
    case RoundingMode::HalfTrunc: up = half > 0; break;
    case RoundingMode::HalfEven: up = half > 0 || (half == 0 && !q.empty() && ((q.back() - '0') & 1)); break;
  }
  if (up) mulAddSmall(q, 1, 1);
  mulAddSmall(q, k, 0);
  Decimal r;
  r.negative = neg;
  r.digits = q;
  r.exponent = static_cast<int>(q.size()) + position;
  r.normalize();
  return r;
}

struct Raw {
  Decimal rounded;
  int roundingMagnitude;
  int minFraction;
};

// ToRawPrecision (§15.5.8).
Raw toRawPrecision(const Decimal& x, int minP, int maxP, RoundingMode mode) {
  if (x.isZero()) return {x, 1 - maxP, std::max(0, minP - 1)};
  Decimal r = roundAt(x, x.magnitude() - maxP + 1, 1, mode);
  int e = r.isZero() ? 0 : r.magnitude();
  return {r, e - maxP + 1, std::max(0, minP - 1 - e)};
}

// ToRawFixed (§15.5.9).
Raw toRawFixed(const Decimal& x, int minF, int maxF, int increment, RoundingMode mode) {
  return {roundAt(x, -maxF, increment, mode), -maxF, minF};
}

}  // namespace

RawNumber formatNumericToString(const DigitOptions& d, const Decimal& x) {
  Raw raw;
  switch (d.roundingType) {
    case RoundingType::SignificantDigits:
      raw = toRawPrecision(x, d.minimumSignificantDigits, d.maximumSignificantDigits, d.roundingMode);
      break;
    case RoundingType::FractionDigits:
      raw = toRawFixed(x, d.minimumFractionDigits, d.maximumFractionDigits, d.roundingIncrement, d.roundingMode);
      break;
    default: {
      Raw s = toRawPrecision(x, d.minimumSignificantDigits, d.maximumSignificantDigits, d.roundingMode);
      Raw f = toRawFixed(x, d.minimumFractionDigits, d.maximumFractionDigits, d.roundingIncrement, d.roundingMode);
      bool fixedIsMorePrecise = d.roundingType == RoundingType::MorePrecision
                                    ? !(s.roundingMagnitude <= f.roundingMagnitude)
                                    : s.roundingMagnitude <= f.roundingMagnitude;
      raw = fixedIsMorePrecise ? f : s;
      break;
    }
  }
  const Decimal& r = raw.rounded;
  int minFraction = raw.minFraction;
  if (d.stripIfInteger && r.isInteger()) minFraction = 0;
  RawNumber out;
  out.rounded = r;
  int e = r.exponent;
  if (r.digits.empty() || e <= 0) {
    out.integer = "0";
  } else if (static_cast<size_t>(e) >= r.digits.size()) {
    out.integer = r.digits + std::string(e - r.digits.size(), '0');
  } else {
    out.integer = r.digits.substr(0, e);
  }
  if (!r.digits.empty()) {
    if (e <= 0) {
      out.fraction = std::string(-e, '0') + r.digits;
    } else if (static_cast<size_t>(e) < r.digits.size()) {
      out.fraction = r.digits.substr(e);
    }
  }
  if (out.fraction.size() < static_cast<size_t>(minFraction)) out.fraction.append(minFraction - out.fraction.size(), '0');
  if (out.integer.size() < static_cast<size_t>(d.minimumIntegerDigits))
    out.integer.insert(0, d.minimumIntegerDigits - out.integer.size(), '0');
  return out;
}

// --- options ------------------------------------------------------------------------------

const char* roundingModeName(RoundingMode mode) {
  static const char* const kNames[] = {"ceil",     "floor",     "expand",     "trunc",   "halfCeil",
                                       "halfFloor", "halfExpand", "halfTrunc", "halfEven"};
  return kNames[static_cast<int>(mode)];
}

bool setDigitOptions(JSContext* ctx, JSValueConst options, int mnfdDefault, int mxfdDefault, bool compact,
                     DigitOptions& out) {
  int mnid;
  if (!getNumberOption(ctx, options, "minimumIntegerDigits", 1, 21, 1, mnid)) return false;
  JSValue mnfd = JS_GetPropertyStr(ctx, options, "minimumFractionDigits");
  JSValue mxfd = JS_GetPropertyStr(ctx, options, "maximumFractionDigits");
  JSValue mnsd = JS_GetPropertyStr(ctx, options, "minimumSignificantDigits");
  JSValue mxsd = JS_GetPropertyStr(ctx, options, "maximumSignificantDigits");
  auto cleanup = [&] {
    JS_FreeValue(ctx, mnfd);
    JS_FreeValue(ctx, mxfd);
    JS_FreeValue(ctx, mnsd);
    JS_FreeValue(ctx, mxsd);
  };
  if (JS_IsException(mnfd) || JS_IsException(mxfd) || JS_IsException(mnsd) || JS_IsException(mxsd)) {
    cleanup();
    return false;
  }
  out.minimumIntegerDigits = mnid;
  int increment;
  std::string mode, priority, trailing;
  bool ok = getNumberOption(ctx, options, "roundingIncrement", 1, 5000, 1, increment) &&
            getStringOption(ctx, options, "roundingMode",
                            {"ceil", "floor", "expand", "trunc", "halfCeil", "halfFloor", "halfExpand", "halfTrunc",
                             "halfEven"},
                            "halfExpand", mode) &&
            getStringOption(ctx, options, "roundingPriority", {"auto", "morePrecision", "lessPrecision"}, "auto",
                            priority) &&
            getStringOption(ctx, options, "trailingZeroDisplay", {"auto", "stripIfInteger"}, "auto", trailing);
  if (ok) {
    static const int kIncrements[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};
    if (std::find(std::begin(kIncrements), std::end(kIncrements), increment) == std::end(kIncrements))
      ok = thrown(JS_ThrowRangeError(ctx, "roundingIncrement value is out of range."));
  }
  if (!ok) {
    cleanup();
    return false;
  }
  if (increment != 1) mxfdDefault = mnfdDefault;
  out.roundingIncrement = increment;
  for (int m = 0; m <= static_cast<int>(RoundingMode::HalfEven); ++m)
    if (mode == roundingModeName(static_cast<RoundingMode>(m))) out.roundingMode = static_cast<RoundingMode>(m);
  out.stripIfInteger = trailing == "stripIfInteger";
  bool hasSd = !JS_IsUndefined(mnsd) || !JS_IsUndefined(mxsd);
  bool hasFd = !JS_IsUndefined(mnfd) || !JS_IsUndefined(mxfd);
  bool needSd = true, needFd = true;
  if (priority == "auto") {
    needSd = hasSd;
    if (needSd || (!hasFd && compact)) needFd = false;
  }
  if (needSd) {
    if (hasSd) {
      ok = defaultNumberOption(ctx, mnsd, 1, 21, 1, out.minimumSignificantDigits) &&
           defaultNumberOption(ctx, mxsd, out.minimumSignificantDigits, 21, 21, out.maximumSignificantDigits);
    } else {
      out.minimumSignificantDigits = 1;
      out.maximumSignificantDigits = 21;
    }
  }
  if (ok && needFd) {
    if (hasFd) {
      int mn = -1, mx = -1;
      ok = defaultNumberOption(ctx, mnfd, 0, 100, -1, mn) && defaultNumberOption(ctx, mxfd, 0, 100, -1, mx);
      if (ok) {
        if (mn < 0) {
          mn = std::min(mnfdDefault, mx);
        } else if (mx < 0) {
          mx = std::max(mxfdDefault, mn);
        } else if (mn > mx) {
          ok = thrown(JS_ThrowRangeError(ctx, "maximumFractionDigits value is out of range."));
        }
        out.minimumFractionDigits = mn;
        out.maximumFractionDigits = mx;
      }
    } else {
      out.minimumFractionDigits = mnfdDefault;
      out.maximumFractionDigits = mxfdDefault;
    }
  }
  cleanup();
  if (!ok) return false;
  if (!needSd && !needFd) {
    out.minimumFractionDigits = 0;
    out.maximumFractionDigits = 0;
    out.minimumSignificantDigits = 1;
    out.maximumSignificantDigits = 2;
    out.roundingType = RoundingType::MorePrecision;
    out.roundingPriority = "morePrecision";
  } else if (priority == "auto") {
    out.roundingType = needSd ? RoundingType::SignificantDigits : RoundingType::FractionDigits;
    out.roundingPriority = "auto";
  } else {
    out.roundingType = priority == "morePrecision" ? RoundingType::MorePrecision : RoundingType::LessPrecision;
    out.roundingPriority = priority;
  }
  if (increment != 1) {
    if (out.roundingType != RoundingType::FractionDigits) {
      JS_ThrowTypeError(ctx, "roundingIncrement is only allowed with fraction digit rounding");
      return false;
    }
    if (out.maximumFractionDigits != out.minimumFractionDigits) {
      JS_ThrowRangeError(ctx, "maximumFractionDigits value is out of range.");
      return false;
    }
  }
  return true;
}

void appendDigitOptions(JSContext* ctx, const DigitOptions& d, std::vector<std::pair<const char*, JSValue>>& props,
                        bool withIncrement) {
  props.push_back({"minimumIntegerDigits", JS_NewInt32(ctx, d.minimumIntegerDigits)});
  if (d.roundingType != RoundingType::SignificantDigits) {
    props.push_back({"minimumFractionDigits", JS_NewInt32(ctx, d.minimumFractionDigits)});
    props.push_back({"maximumFractionDigits", JS_NewInt32(ctx, d.maximumFractionDigits)});
  }
  if (d.roundingType != RoundingType::FractionDigits) {
    props.push_back({"minimumSignificantDigits", JS_NewInt32(ctx, d.minimumSignificantDigits)});
    props.push_back({"maximumSignificantDigits", JS_NewInt32(ctx, d.maximumSignificantDigits)});
  }
  (void)withIncrement;
}

// --- patterns (§15.5.4, CLDR en number and unit patterns) ---------------------------------

Parts FormattedNumber::all() const {
  Parts out = prefix;
  out.insert(out.end(), number.begin(), number.end());
  out.insert(out.end(), inner.begin(), inner.end());
  out.insert(out.end(), suffix.begin(), suffix.end());
  out.insert(out.end(), outer.begin(), outer.end());
  return out;
}

namespace {

int exponentForMagnitude(const NumberFormatConfig& c, int magnitude) {
  if (c.notation == "scientific") return magnitude;
  if (c.notation == "engineering") return (magnitude >= 0 ? magnitude / 3 : -((-magnitude + 2) / 3)) * 3;
  // compact (CLDR en decimalFormats-numberSystem-latn short/long): 10^3 K
  // thousand, 10^6 M million, 10^9 B billion, 10^12 T trillion.
  if (magnitude < 3) return 0;
  return std::min(magnitude / 3 * 3, 12);
}

// ComputeExponent (§15.5.6).
int computeExponent(const NumberFormatConfig& c, const Decimal& x) {
  if (x.isZero()) return 0;
  int magnitude = x.magnitude();
  int exponent = exponentForMagnitude(c, magnitude);
  Decimal scaled = x;
  scaled.scale(-exponent);
  RawNumber raw = formatNumericToString(c.digits, scaled);
  if (raw.rounded.isZero()) return exponent;
  if (raw.rounded.magnitude() == magnitude - exponent) return exponent;
  return exponentForMagnitude(c, magnitude + 1);
}

// ICU currency spacing (CLDR currencySpacing): a symbol whose character next
// to the number is not a symbol (\p{S}) is separated by U+00A0.
bool needsCurrencySpacing(const std::string& symbol) {
  if (symbol.empty()) return false;
  size_t i = symbol.size() - 1;
  while (i > 0 && (static_cast<unsigned char>(symbol[i]) & 0xC0) == 0x80) --i;
  unsigned char c = static_cast<unsigned char>(symbol[i]);
  if (c < 0x80) return isAsciiAlnum(std::string_view(symbol).substr(i, 1));
  // Non-ASCII endings: currency signs (U+20A0-U+20CF, ¥ £ ¢ ¤ ₹ …) are
  // symbols; letters (Kč, zł, ...) need the space.
  size_t len;
  uint32_t cp = decodeAt(symbol, i, len);
  bool isSymbol = (cp >= 0x20A0 && cp <= 0x20CF) || cp == 0xA2 || cp == 0xA3 || cp == 0xA4 || cp == 0xA5 ||
                  cp == 0x58F || cp == 0x60B || cp == 0x9F3 || cp == 0xE3F || cp == 0x17DB;
  return !isSymbol;
}

void appendGrouped(Parts& out, const std::string& integer, const std::string& grouping) {
  size_t n = integer.size();
  bool group = grouping == "always" || grouping == "auto" ? n > 3 : grouping == "min2" ? n >= 5 : false;
  if (!group) {
    out.push_back({"integer", integer, "", ""});
    return;
  }
  size_t first = n % 3 == 0 ? 3 : n % 3;
  out.push_back({"integer", integer.substr(0, first), "", ""});
  for (size_t i = first; i < n; i += 3) {
    out.push_back({"group", ",", "", ""});
    out.push_back({"integer", integer.substr(i, 3), "", ""});
  }
}

// Splits an en unit pattern ("{0} km", "{0}°C") into literal and unit parts
// around the number.
void appendPatternAffix(Parts& out, std::string_view text, const char* type) {
  size_t start = 0;
  while (start < text.size() && text[start] == ' ') ++start;
  size_t end = text.size();
  while (end > start && text[end - 1] == ' ') --end;
  if (start > 0) out.push_back({"literal", std::string(text.substr(0, start)), "", ""});
  if (end > start) out.push_back({type, std::string(text.substr(start, end - start)), "", ""});
  if (end < text.size()) out.push_back({"literal", std::string(text.substr(end)), "", ""});
}

}  // namespace

FormattedNumber formatNumber(const NumberFormatConfig& c, const Decimal& input, const char* rangePlural) {
  FormattedNumber f;
  Decimal x = input;
  if (c.style == "percent") x.scale(2);
  int exponent = 0;
  RawNumber raw;
  bool zero = true;
  if (x.isFinite()) {
    if (c.notation != "standard") {
      exponent = computeExponent(c, x);
      x.scale(-exponent);
    }
    raw = formatNumericToString(c.digits, x);
    zero = raw.rounded.isZero();
  }
  bool negative = x.kind != Decimal::Kind::NaN && x.negative;
  bool isNaN = x.kind == Decimal::Kind::NaN;
  // The sign of GetNumberFormatPattern (§15.5.5) over the rounded value.
  int sign = 0;  // -1 minus, +1 plus
  const std::string& sd = c.signDisplay;
  if (sd == "auto") {
    sign = negative ? -1 : 0;
  } else if (sd == "always") {
    sign = negative ? -1 : 1;
  } else if (sd == "exceptZero") {
    sign = (zero && !isNaN && x.isFinite()) || isNaN ? 0 : negative ? -1 : 1;
  } else if (sd == "negative") {
    sign = negative && !(zero && x.isFinite()) ? -1 : 0;
  }
  bool currencyStyle = c.style == "currency";
  bool symbolCurrency = currencyStyle && c.currencyDisplay != "name";
  bool accounting = symbolCurrency && c.currencySign == "accounting" && sign < 0;
  if (sign != 0 && !accounting) f.prefix.push_back({sign < 0 ? "minusSign" : "plusSign", sign < 0 ? "-" : "+", "", ""});
  if (accounting) f.prefix.push_back({"literal", "(", "", ""});
  if (symbolCurrency) {
    std::string symbol = c.currencyDisplay == "code" ? c.currency : currencySymbol(c.currency, c.currencyDisplay == "narrowSymbol");
    f.prefix.push_back({"currency", symbol, "", ""});
    if (needsCurrencySpacing(symbol)) f.prefix.push_back({"literal", "\xC2\xA0", "", ""});
  }
  // The number.
  if (isNaN) {
    f.number.push_back({"nan", "NaN", "", ""});
  } else if (!x.isFinite()) {
    f.number.push_back({"infinity", "\xE2\x88\x9E", "", ""});
  } else {
    appendGrouped(f.number, raw.integer, c.useGrouping);
    if (!raw.fraction.empty()) {
      f.number.push_back({"decimal", ".", "", ""});
      f.number.push_back({"fraction", raw.fraction, "", ""});
    }
    f.pluralSource = raw.integer + (raw.fraction.empty() ? "" : "." + raw.fraction);
  }
  if (x.isFinite() && (c.notation == "scientific" || c.notation == "engineering")) {
    f.inner.push_back({"exponentSeparator", "E", "", ""});
    if (exponent < 0) f.inner.push_back({"exponentMinusSign", "-", "", ""});
    f.inner.push_back({"exponentInteger", std::to_string(std::abs(exponent)), "", ""});
  }
  if (x.isFinite() && c.notation == "compact" && exponent > 0) {
    static const char* const kShort[] = {"K", "M", "B", "T"};
    static const char* const kLong[] = {"thousand", "million", "billion", "trillion"};
    int index = exponent / 3 - 1;
    if (c.compactDisplay == "long") {
      f.suffix.push_back({"literal", " ", "", ""});
      f.suffix.push_back({"compact", kLong[index], "", ""});
    } else {
      f.suffix.push_back({"compact", kShort[index], "", ""});
    }
  }
  if (c.style == "percent") f.suffix.push_back({"percentSign", "%", "", ""});
  if (accounting) f.suffix.push_back({"literal", ")", "", ""});
  // Long names: plural category of the displayed number (compact values
  // have the CLDR "c" operand, which en treats as "other").
  bool plural = rangePlural ? std::strcmp(rangePlural, "one") != 0
                            : !(x.isFinite() && exponent == 0 && std::strcmp(pluralCategory(f.pluralSource, false), "one") == 0);
  if (currencyStyle && c.currencyDisplay == "name") {
    f.outer.push_back({"literal", " ", "", ""});
    f.outer.push_back({"currency", currencyLongName(c.currency, plural), "", ""});
    f.outerKey = c.currency;
  } else if (c.style == "unit") {
    std::string pattern = unitPattern(c.unit, c.unitDisplay, plural);
    size_t at = pattern.find("{0}");
    std::string after = at == std::string::npos ? pattern : pattern.substr(at + 3);
    if (c.unit == "percent" && c.unitDisplay != "long") {
      appendPatternAffix(f.suffix, after, "unit");  // ICU formats it with the percent pattern
    } else {
      appendPatternAffix(f.outer, after, "unit");
      f.outerKey = c.unit;
    }
  }
  return f;
}

Parts formatNumberToParts(const NumberFormatConfig& config, const Decimal& x) { return formatNumber(config, x).all(); }

// PartitionNumberRangePattern (§15.5.21) and FormatApproximately
// (§15.5.22), with the collapse and spacing of ICU's NumberRangeFormatter
// (Chrome): the outer long name collapses when both sides use the same unit;
// the affixes collapse when equal and longer than one code point; " – "
// replaces "–" whenever a repeated affix remains on the first number.
Parts formatNumberRangeToParts(const NumberFormatConfig& c, const Decimal& x, const Decimal& y) {
  FormattedNumber a = formatNumber(c, x);
  FormattedNumber b = formatNumber(c, y);
  auto tag = [](Parts parts, const char* source) {
    for (Part& p : parts) p.source = source;
    return parts;
  };
  auto append = [](Parts& out, const Parts& more) { out.insert(out.end(), more.begin(), more.end()); };
  Parts out;
  if (joinParts(a.all()) == joinParts(b.all())) {
    out.push_back({"approximatelySign", "~", "shared", ""});
    append(out, tag(a.all(), "shared"));
    return out;
  }
  // The range plural of en: CLDR pluralRanges map every pair to "other".
  const char* rangePlural = "other";
  bool collapseOuter = a.outerKey == b.outerKey;
  bool collapseMiddle = false;
  if (collapseOuter) {
    std::string affixA = joinParts(a.prefix) + "\x01" + joinParts(a.suffix);
    std::string affixB = joinParts(b.prefix) + "\x01" + joinParts(b.suffix);
    collapseMiddle = affixA == affixB && codePointCount(affixA) - 1 > 1;
  }
  bool repeat = !a.inner.empty() || (!collapseMiddle && (!a.prefix.empty() || !a.suffix.empty())) ||
                (!collapseOuter && !a.outer.empty());
  Part separator{"literal", repeat ? " \xE2\x80\x93 " : "\xE2\x80\x93", "shared", ""};
  if (collapseOuter && !a.outer.empty()) {
    a.outer = formatNumber(c, x, rangePlural).outer;
  }
  if (collapseMiddle) append(out, tag(a.prefix, "shared"));
  else append(out, tag(a.prefix, "startRange"));
  append(out, tag(a.number, "startRange"));
  append(out, tag(a.inner, "startRange"));
  if (!collapseMiddle) append(out, tag(a.suffix, "startRange"));
  if (!collapseOuter) append(out, tag(a.outer, "startRange"));
  out.push_back(separator);
  if (!collapseMiddle) append(out, tag(b.prefix, "endRange"));
  append(out, tag(b.number, "endRange"));
  append(out, tag(b.inner, "endRange"));
  append(out, tag(b.suffix, collapseMiddle ? "shared" : "endRange"));
  append(out, tag(collapseOuter ? a.outer : b.outer, collapseOuter ? "shared" : "endRange"));
  return out;
}

// --- Intl.NumberFormat --------------------------------------------------------------------

namespace {

struct NumberFormatData final : Object {
  NumberFormatConfig config;
};

// InitializeNumberFormat (§15.1.2).
bool initializeNumberFormat(JSContext* ctx, NumberFormatConfig& c, JSValueConst locales, JSValueConst optionsArg) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, locales, requested)) return false;
  JSValue options = coerceOptionsToObject(ctx, optionsArg);
  if (JS_IsException(options)) return false;
  bool ok = true;
  auto fail = [&] {
    JS_FreeValue(ctx, options);
    return false;
  };
  std::string matcher;
  std::optional<std::string> nu;
  ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
       getAnyStringOption(ctx, options, "numberingSystem", nu);
  if (!ok) return fail();
  if (nu && !isUnicodeType(*nu)) {
    JS_ThrowRangeError(ctx, "Invalid numberingSystem : %s", nu->c_str());
    return fail();
  }
  ResolvedLocale r = resolveLocale(requested, {{"nu", nu.value_or(""), {"latn"}}});
  c.locale = r.locale;
  c.numberingSystem = r.values["nu"];
  // SetNumberFormatStyle (§15.1.4 steps).
  std::optional<std::string> currency, unit;
  ok = getStringOption(ctx, options, "style", {"decimal", "percent", "currency", "unit"}, "decimal", c.style) &&
       getAnyStringOption(ctx, options, "currency", currency);
  if (ok && currency && !isWellFormedCurrencyCode(*currency)) {
    JS_ThrowRangeError(ctx, "Invalid currency code : %s", currency->c_str());
    ok = false;
  }
  ok = ok &&
       getStringOption(ctx, options, "currencyDisplay", {"code", "symbol", "narrowSymbol", "name"}, "symbol",
                       c.currencyDisplay) &&
       getStringOption(ctx, options, "currencySign", {"standard", "accounting"}, "standard", c.currencySign) &&
       getAnyStringOption(ctx, options, "unit", unit);
  if (ok && unit && !isWellFormedUnitIdentifier(*unit)) {
    JS_ThrowRangeError(ctx, "Invalid unit argument for Intl.NumberFormat() '%s'", unit->c_str());
    ok = false;
  }
  ok = ok && getStringOption(ctx, options, "unitDisplay", {"short", "narrow", "long"}, "short", c.unitDisplay);
  if (!ok) return fail();
  if (c.style == "currency") {
    if (!currency) {
      JS_ThrowTypeError(ctx, "Currency code is required with currency style.");
      return fail();
    }
    c.currency = asciiUpper(*currency);
  }
  if (c.style == "unit") {
    if (!unit) {
      JS_ThrowTypeError(ctx, "Unit is required with unit style.");
      return fail();
    }
    c.unit = *unit;
  }
  if (!getStringOption(ctx, options, "notation", {"standard", "scientific", "engineering", "compact"}, "standard",
                       c.notation))
    return fail();
  int mnfdDefault = 0, mxfdDefault = 3;
  if (c.style == "currency" && c.notation == "standard") {
    mnfdDefault = mxfdDefault = currencyDigits(c.currency);
  } else if (c.style == "percent") {
    mxfdDefault = 0;
  }
  if (!setDigitOptions(ctx, options, mnfdDefault, mxfdDefault, c.notation == "compact", c.digits)) return fail();
  if (!getStringOption(ctx, options, "compactDisplay", {"short", "long"}, "short", c.compactDisplay)) return fail();
  // GetBooleanOrStringNumberFormatOption (§15.5.? useGrouping).
  std::string defaultGrouping = c.notation == "compact" ? "min2" : "auto";
  JSValue grouping = JS_GetPropertyStr(ctx, options, "useGrouping");
  if (JS_IsException(grouping)) return fail();
  if (JS_IsUndefined(grouping)) {
    c.useGrouping = defaultGrouping;
  } else if (JS_IsBool(grouping) && JS_ToBool(ctx, grouping)) {
    c.useGrouping = "always";
  } else if (!JS_ToBool(ctx, grouping)) {
    c.useGrouping = "false";
  } else {
    std::string g;
    ok = toUtf8Checked(ctx, grouping, g);
    if (ok && (g == "true" || g == "false")) {
      c.useGrouping = defaultGrouping;
    } else if (ok && (g == "min2" || g == "auto" || g == "always")) {
      c.useGrouping = g;
    } else if (ok) {
      JS_ThrowRangeError(ctx, "Value %s out of range for Intl.NumberFormat options property useGrouping", g.c_str());
      ok = false;
    }
  }
  JS_FreeValue(ctx, grouping);
  if (!ok) return fail();
  if (!getStringOption(ctx, options, "signDisplay", {"auto", "never", "always", "exceptZero", "negative"}, "auto",
                       c.signDisplay))
    return fail();
  JS_FreeValue(ctx, options);
  return true;
}

JSValue numberFormatConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  auto* data = new NumberFormatData();
  if (!initializeNumberFormat(ctx, data->config, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED)) {
    delete data;
    return JS_EXCEPTION;
  }
  return newInstance(ctx, newTarget, Kind::NumberFormat, data);
}

NumberFormatData* thisNumberFormat(JSContext* ctx, JSValueConst v, const char* method) {
  return unwrap<NumberFormatData>(ctx, v, Kind::NumberFormat, method);
}

JSValue boundFormat(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValueConst* data) {
  NumberFormatData* nf = thisNumberFormat(ctx, data[0], "format");
  if (!nf) return JS_EXCEPTION;
  Decimal x;
  if (!toIntlMathematicalValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, x)) return JS_EXCEPTION;
  std::string s = joinParts(formatNumberToParts(nf->config, x));
  return JS_NewStringLen(ctx, s.data(), s.size());
}

// get Intl.NumberFormat.prototype.format (§15.3.3): a bound function, cached.
JSValue numberFormatFormatGetter(JSContext* ctx, JSValueConst thisVal) {
  NumberFormatData* nf = thisNumberFormat(ctx, thisVal, "format");
  if (!nf) return JS_EXCEPTION;
  if (JS_IsUndefined(nf->cached)) nf->cached = JS_NewCFunctionData(ctx, boundFormat, 1, 0, 1, &thisVal);
  return JS_DupValue(ctx, nf->cached);
}

JSValue numberFormatToParts(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  NumberFormatData* nf = thisNumberFormat(ctx, thisVal, "formatToParts");
  if (!nf) return JS_EXCEPTION;
  Decimal x;
  if (!toIntlMathematicalValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, x)) return JS_EXCEPTION;
  return partsToArray(ctx, formatNumberToParts(nf->config, x));
}

JSValue numberFormatRange(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int toParts) {
  NumberFormatData* nf = thisNumberFormat(ctx, thisVal, toParts ? "formatRangeToParts" : "formatRange");
  if (!nf) return JS_EXCEPTION;
  JSValueConst start = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst end = argc > 1 ? argv[1] : JS_UNDEFINED;
  if (JS_IsUndefined(start) || JS_IsUndefined(end)) return JS_ThrowTypeError(ctx, "start or end is undefined");
  Decimal x, y;
  if (!toIntlMathematicalValue(ctx, start, x) || !toIntlMathematicalValue(ctx, end, y)) return JS_EXCEPTION;
  if (x.kind == Decimal::Kind::NaN || y.kind == Decimal::Kind::NaN) return JS_ThrowRangeError(ctx, "Invalid number value");
  Parts parts = formatNumberRangeToParts(nf->config, x, y);
  if (toParts) return partsToArray(ctx, parts);
  std::string s = joinParts(parts);
  return JS_NewStringLen(ctx, s.data(), s.size());
}

// Intl.NumberFormat.prototype.resolvedOptions (§15.3.5, table 13 order).
JSValue numberFormatResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  NumberFormatData* nf = thisNumberFormat(ctx, thisVal, "resolvedOptions");
  if (!nf) return JS_EXCEPTION;
  const NumberFormatConfig& c = nf->config;
  std::vector<std::pair<const char*, JSValue>> props;
  props.push_back({"locale", JS_NewString(ctx, c.locale.c_str())});
  props.push_back({"numberingSystem", JS_NewString(ctx, c.numberingSystem.c_str())});
  props.push_back({"style", JS_NewString(ctx, c.style.c_str())});
  if (c.style == "currency") {
    props.push_back({"currency", JS_NewString(ctx, c.currency.c_str())});
    props.push_back({"currencyDisplay", JS_NewString(ctx, c.currencyDisplay.c_str())});
    props.push_back({"currencySign", JS_NewString(ctx, c.currencySign.c_str())});
  }
  if (c.style == "unit") {
    props.push_back({"unit", JS_NewString(ctx, c.unit.c_str())});
    props.push_back({"unitDisplay", JS_NewString(ctx, c.unitDisplay.c_str())});
  }
  appendDigitOptions(ctx, c.digits, props, true);
  props.push_back({"useGrouping", c.useGrouping == "false" ? JS_FALSE : JS_NewString(ctx, c.useGrouping.c_str())});
  props.push_back({"notation", JS_NewString(ctx, c.notation.c_str())});
  if (c.notation == "compact") props.push_back({"compactDisplay", JS_NewString(ctx, c.compactDisplay.c_str())});
  props.push_back({"signDisplay", JS_NewString(ctx, c.signDisplay.c_str())});
  props.push_back({"roundingIncrement", JS_NewInt32(ctx, c.digits.roundingIncrement)});
  props.push_back({"roundingMode", JS_NewString(ctx, roundingModeName(c.digits.roundingMode))});
  props.push_back({"roundingPriority", JS_NewString(ctx, c.digits.roundingPriority.c_str())});
  props.push_back({"trailingZeroDisplay", JS_NewString(ctx, c.digits.stripIfInteger ? "stripIfInteger" : "auto")});
  return makeObject(ctx, std::move(props));
}

const JSCFunctionListEntry kNumberFormatProto[] = {
    JS_CGETSET_DEF("format", numberFormatFormatGetter, nullptr),
    JS_CFUNC_DEF("formatToParts", 1, numberFormatToParts),
    JS_CFUNC_MAGIC_DEF("formatRange", 2, numberFormatRange, 0),
    JS_CFUNC_MAGIC_DEF("formatRangeToParts", 2, numberFormatRange, 1),
    JS_CFUNC_DEF("resolvedOptions", 0, numberFormatResolvedOptions),
};

}  // namespace

void installNumberFormat(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::NumberFormat, "NumberFormat", numberFormatConstructor, 0, kNumberFormatProto,
                      static_cast<int>(sizeof(kNumberFormatProto) / sizeof(kNumberFormatProto[0])), true});
}

// Number.prototype.toLocaleString and BigInt.prototype.toLocaleString
// (§19.2.1, §19.3.1): a new NumberFormat per call.
JSValue numberToLocaleString(JSContext* ctx, JSValueConst x, JSValueConst locales, JSValueConst options) {
  NumberFormatConfig c;
  if (!initializeNumberFormat(ctx, c, locales, options)) return JS_EXCEPTION;
  Decimal d;
  if (!toIntlMathematicalValue(ctx, x, d)) return JS_EXCEPTION;
  std::string s = joinParts(formatNumberToParts(c, d));
  return JS_NewStringLen(ctx, s.data(), s.size());
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
