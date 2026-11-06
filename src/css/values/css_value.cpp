// CSSValue hierarchy: construction, equality and CSSOM §6.7.2 specified-value
// serialization. Owned later by css-values.
#include "css/values/css_value.h"

#include <cmath>

#include <array>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"

namespace web::css {

bool CSSValue::isKeyword(Keyword k) const { return kind_ == Kind::Keyword && to<CSSKeywordValue>().keyword() == k; }

bool valuesEqual(const CSSValue* a, const CSSValue* b) {
  if (a == b) return true;
  if (!a || !b) return false;
  return a->equals(*b);
}

namespace {
bool vectorsEqual(const CSSValueVector& a, const CSSValueVector& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (!valuesEqual(a[i].get(), b[i].get())) return false;
  return true;
}

void appendItems(const CSSValueVector& items, CSSValueList::Separator sep, StringBuilder& b) {
  for (size_t i = 0; i < items.size(); ++i) {
    if (i) b.append(sep == CSSValueList::Separator::Space ? " " : sep == CSSValueList::Separator::Comma ? ", " : " / ");
    if (items[i]) b.append(items[i]->cssText());
  }
}

constexpr std::array<const char*, 6> kWideNames = {"initial", "inherit", "unset", "revert", "revert-layer", "revert-rule"};
}  // namespace

std::optional<CSSWideKeyword> cssWideKeywordFromName(StringView name) {
  for (size_t i = 0; i < kWideNames.size(); ++i)
    if (identEquals(name, kWideNames[i])) return static_cast<CSSWideKeyword>(i);
  return std::nullopt;
}

const CSSWideKeywordValue& CSSWideKeywordValue::get(CSSWideKeyword k) {
  static CSSWideKeywordValue* values[6] = {};
  auto& slot = values[static_cast<size_t>(k)];
  if (!slot) {
    slot = new CSSWideKeywordValue(k);
    slot->ref();  // immortal
  }
  return *slot;
}

String CSSWideKeywordValue::cssText() const { return String(kWideNames[static_cast<size_t>(keyword_)]); }

RefPtr<const CSSKeywordValue> CSSKeywordValue::get(Keyword k) {
  static std::array<CSSKeywordValue*, kKeywordCount> table{};
  size_t i = static_cast<size_t>(k);
  if (i >= kKeywordCount) i = 0;
  if (!table[i]) {
    table[i] = new CSSKeywordValue(static_cast<Keyword>(i));
    table[i]->ref();  // immortal
  }
  return RefPtr<const CSSKeywordValue>(table[i]);
}

String CSSKeywordValue::cssText() const { return String::fromLatin1(keywordName(keyword_)); }

RefPtr<const CSSNumericValue> CSSNumericValue::create(double v, Unit u) { return makeRef<CSSNumericValue>(v, u); }

String CSSNumericValue::cssText() const {
  StringBuilder b;
  // CSSOM §6.7.1 / Chrome: an <integer> prints in full (z-index: 1000000, order: 2147483647), where <number> keeps six
  // significant digits (css.md §7).
  if (unit_ == Unit::Integer && std::isfinite(value_) && std::fabs(value_) < 9007199254740992.0 && value_ == std::floor(value_)) {
    b.append(String::number(static_cast<int64_t>(value_)));
    return b.releaseString();
  }
  b.append(serializeNumber(value_));
  b.appendLatin1(unitName(unit_));
  return b.releaseString();
}

bool CSSNumericValue::equals(const CSSValue& o) const {
  if (!o.is<CSSNumericValue>()) return false;
  const auto& n = o.to<CSSNumericValue>();
  return n.value_ == value_ && n.unit_ == unit_;
}

String CSSStringValue::cssText() const { return serializeString(value_); }
String CSSCustomIdentValue::cssText() const { return serializeIdentifier(value_.view()); }

RefPtr<const CSSURLValue> CSSURLValue::create(const String& specified, const url::URL& base) {
  url::URL resolved = url::URL::parse(specified.view(), base.isValid() ? &base : nullptr);
  return makeRef<CSSURLValue>(specified, std::move(resolved));
}

String CSSURLValue::cssText() const { return serializeURL(specified_); }

String CSSValueList::cssText() const {
  StringBuilder b;
  appendItems(items_, separator_, b);
  return b.releaseString();
}

bool CSSValueList::equals(const CSSValue& o) const {
  return o.is<CSSValueList>() && o.to<CSSValueList>().separator_ == separator_ &&
         vectorsEqual(o.to<CSSValueList>().items_, items_);
}

String CSSFunctionValue::cssText() const {
  StringBuilder b;
  if (name_ == FunctionName::Unknown) b.append(customName_);
  else b.appendLatin1(functionNameString(name_));
  b.append(u'(');
  appendItems(items_, separator_, b);
  b.append(u')');
  return b.releaseString();
}

bool CSSFunctionValue::equals(const CSSValue& o) const {
  return o.is<CSSFunctionValue>() && o.to<CSSFunctionValue>().name_ == name_ &&
         o.to<CSSFunctionValue>().customName_ == customName_ && vectorsEqual(o.to<CSSFunctionValue>().items_, items_);
}

String CSSPairValue::cssText() const {
  String a = first_ ? first_->cssText() : String();
  if (coalesce_ && valuesEqual(first_.get(), second_.get())) return a;
  return a + " " + (second_ ? second_->cssText() : String());
}

bool CSSPairValue::equals(const CSSValue& o) const {
  return o.is<CSSPairValue>() && valuesEqual(o.to<CSSPairValue>().first_.get(), first_.get()) &&
         valuesEqual(o.to<CSSPairValue>().second_.get(), second_.get());
}

String CSSRatioValue::cssText() const {
  auto part = [](double v, bool math) { return math ? "calc(" + serializeNumber(v) + ")" : serializeNumber(v); };
  return part(numerator_, mathN_) + " / " + part(denominator_, mathD_);
}

bool CSSRatioValue::equals(const CSSValue& o) const {
  return o.is<CSSRatioValue>() && o.to<CSSRatioValue>().numerator_ == numerator_ &&
         o.to<CSSRatioValue>().denominator_ == denominator_;
}

RefPtr<const CSSUnparsedValue> CSSUnparsedValue::create(RefPtr<const TokenizedText> text, TokenRange tokens,
                                                         bool hasReferences, const url::URL& baseURL) {
  return makeRef<CSSUnparsedValue>(std::move(text), tokens, hasReferences, baseURL);
}

CSSUnparsedValue::CSSUnparsedValue(RefPtr<const TokenizedText> t, TokenRange r, bool refs, url::URL base)
    : CSSValue(kKind), text_(std::move(t)), tokens_(r), hasReferences_(refs), baseURL_(std::move(base)) {}
CSSUnparsedValue::~CSSUnparsedValue() = default;

String CSSUnparsedValue::cssText() const {
  if (tokens_.atEnd() || !text_) return String::emptyString();
  return String(text_->sourceText(*tokens_.begin(), *(tokens_.end() - 1)));
}

bool CSSUnparsedValue::equals(const CSSValue& o) const {
  return o.is<CSSUnparsedValue>() && o.to<CSSUnparsedValue>().cssText() == cssText();
}

bool CSSPendingSubstitutionValue::equals(const CSSValue& o) const {
  return o.is<CSSPendingSubstitutionValue>() && o.to<CSSPendingSubstitutionValue>().shorthand_ == shorthand_ &&
         o.to<CSSPendingSubstitutionValue>().value_->equals(*value_);
}

String CSSGridTemplateAreasValue::cssText() const {
  StringBuilder b;
  for (size_t r = 0; r < rows_.size(); ++r) {
    if (r) b.append(u' ');
    StringBuilder row;
    for (size_t c = 0; c < rows_[r].size(); ++c) {
      if (c) row.append(u' ');
      row.append(rows_[r][c].isNull() ? String(".") : rows_[r][c].string());
    }
    serializeString(row.view(), b);
  }
  return b.releaseString();
}

bool CSSGridTemplateAreasValue::equals(const CSSValue& o) const {
  return o.is<CSSGridTemplateAreasValue>() && o.to<CSSGridTemplateAreasValue>().rows_ == rows_;
}

String CSSGridLineNamesValue::cssText() const {
  StringBuilder b;
  b.append(u'[');
  for (size_t i = 0; i < names_.size(); ++i) {
    if (i) b.append(u' ');
    serializeIdentifier(names_[i].view(), b);
  }
  b.append(u']');
  return b.releaseString();
}

bool CSSGridLineNamesValue::equals(const CSSValue& o) const {
  return o.is<CSSGridLineNamesValue>() && o.to<CSSGridLineNamesValue>().names_ == names_;
}

String CSSGridRepeatValue::cssText() const {
  StringBuilder b;
  b.append("repeat(");
  if (mode_ == Mode::AutoFill) {
    b.append("auto-fill");
  } else if (mode_ == Mode::AutoFit) {
    b.append("auto-fit");
  } else {
    b.appendNumber(count_);
  }
  b.append(", ");
  if (tracks_) b.append(tracks_->cssText());
  b.append(u')');
  return b.releaseString();
}

bool CSSGridRepeatValue::equals(const CSSValue& o) const {
  return o.is<CSSGridRepeatValue>() && o.to<CSSGridRepeatValue>().mode_ == mode_ &&
         o.to<CSSGridRepeatValue>().count_ == count_ &&
         valuesEqual(o.to<CSSGridRepeatValue>().tracks_.get(), tracks_.get());
}

String CSSUnicodeRangeValue::cssText() const {
  StringBuilder b;
  b.append("U+");
  b.appendLatin1(toHex(from_, 1, true));
  if (to_ != from_) {
    b.append(u'-');
    b.appendLatin1(toHex(to_, 1, true));
  }
  return b.releaseString();
}

bool CSSUnicodeRangeValue::equals(const CSSValue& o) const {
  return o.is<CSSUnicodeRangeValue>() && o.to<CSSUnicodeRangeValue>().from_ == from_ &&
         o.to<CSSUnicodeRangeValue>().to_ == to_;
}

std::optional<FunctionName> functionNameFromString(StringView s) {
  static const char* const kNames[] = {
#define WEB_CSS_FUNCTION_STR(id, name) name,
      WEB_CSS_FUNCTION_NAMES(WEB_CSS_FUNCTION_STR)
#undef WEB_CSS_FUNCTION_STR
  };
  for (size_t i = 0; i < std::size(kNames); ++i)
    if (identEquals(s, toASCIILowerString(kNames[i]))) return static_cast<FunctionName>(i);
  return std::nullopt;
}

std::string_view functionNameString(FunctionName n) {
  static const char* const kNames[] = {
#define WEB_CSS_FUNCTION_STR(id, name) name,
      WEB_CSS_FUNCTION_NAMES(WEB_CSS_FUNCTION_STR)
#undef WEB_CSS_FUNCTION_STR
      ""};
  size_t i = static_cast<size_t>(n);
  return i < std::size(kNames) ? kNames[i] : "";
}

}  // namespace web::css
