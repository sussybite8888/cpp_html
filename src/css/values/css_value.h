// The CSSValue hierarchy (specified values, CSSOM §6.7.2 serialization).
// Colors are in values/color_value.h, images and gradients in
// values/image_value.h, math functions (CSSCalcValue) in values/calc.h.
// Owned later by css-values.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "base/assert.h"
#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/token_range.h"
#include "css/values/functions.h"
#include "css/values/units.h"
#include "generated/css/keyword_ids.h"
#include "generated/css/property_ids.h"
#include "url/url.h"

namespace web::css {

class TokenizedText;

class CSSValue : public RefCounted<CSSValue> {
 public:
  enum class Kind : uint8_t { CSSWide, Keyword, Numeric, Calc, Color, String, CustomIdent, URL, Image, Gradient,
    ImageSet, CrossFade, List, Function, Pair, Ratio, Unparsed, PendingSubstitution, GridTemplateAreas,
    GridLineNames, GridRepeat, UnicodeRange, Other };
  ~CSSValue() override = default;
  Kind kind() const { return kind_; }
  virtual String cssText() const = 0;                 // specified-value serialization (CSSOM §6.7.2)
  virtual bool equals(const CSSValue& other) const = 0;
  bool isKeyword(Keyword k) const;
  template <class T> const T& to() const {            // DCHECKed downcast by kind
    DCHECK(kind_ == T::kKind);
    return static_cast<const T&>(*this);
  }
  template <class T> bool is() const { return kind_ == T::kKind; }

 protected:
  explicit CSSValue(Kind k) : kind_(k) {}

 private:
  Kind kind_;
};

// Value-wise comparison of two possibly-null values.
bool valuesEqual(const CSSValue* a, const CSSValue* b);

// RevertRule: Chrome 156 ships `revert-rule` (CSS Cascade 6) as a CSS-wide keyword.
enum class CSSWideKeyword : uint8_t { Initial, Inherit, Unset, Revert, RevertLayer, RevertRule };
std::optional<CSSWideKeyword> cssWideKeywordFromName(StringView);   // ASCII case-insensitive

class CSSWideKeywordValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::CSSWide;
  static const CSSWideKeywordValue& get(CSSWideKeyword);
  CSSWideKeyword keyword() const { return keyword_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSWideKeywordValue>() && o.to<CSSWideKeywordValue>().keyword_ == keyword_; }
  explicit CSSWideKeywordValue(CSSWideKeyword k) : CSSValue(kKind), keyword_(k) {}

 private:
  CSSWideKeyword keyword_;
};

class CSSKeywordValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Keyword;
  static RefPtr<const CSSKeywordValue> get(Keyword);   // interned
  Keyword keyword() const { return keyword_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSKeywordValue>() && o.to<CSSKeywordValue>().keyword_ == keyword_; }
  explicit CSSKeywordValue(Keyword k) : CSSValue(kKind), keyword_(k) {}

 private:
  Keyword keyword_;
};

class CSSNumericValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Numeric;
  static RefPtr<const CSSNumericValue> create(double, Unit);
  double value() const { return value_; }
  Unit unit() const { return unit_; }
  bool isInteger() const { return unit_ == Unit::Integer; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSNumericValue(double v, Unit u) : CSSValue(kKind), value_(v), unit_(u) {}

 private:
  double value_;
  Unit unit_;
};

class CSSCalcValue;          // values/calc.h

class CSSStringValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::String;
  static RefPtr<const CSSStringValue> create(const String& s) { return makeRef<CSSStringValue>(s); }
  const String& value() const { return value_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSStringValue>() && o.to<CSSStringValue>().value_ == value_; }
  explicit CSSStringValue(const String& s) : CSSValue(kKind), value_(s) {}

 private:
  String value_;
};

class CSSCustomIdentValue final : public CSSValue {   // also <dashed-ident>
 public:
  static constexpr Kind kKind = Kind::CustomIdent;
  static RefPtr<const CSSCustomIdentValue> create(const AtomicString& s) { return makeRef<CSSCustomIdentValue>(s); }
  const AtomicString& value() const { return value_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSCustomIdentValue>() && o.to<CSSCustomIdentValue>().value_ == value_; }
  explicit CSSCustomIdentValue(const AtomicString& s) : CSSValue(kKind), value_(s) {}

 private:
  AtomicString value_;
};

class CSSURLValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::URL;
  static RefPtr<const CSSURLValue> create(const String& specified, const url::URL& base);
  const String& specified() const { return specified_; }
  const url::URL& resolved() const { return resolved_; }
  bool isFragmentOnly() const { return !specified_.isEmpty() && specified_[0] == '#'; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override { return o.is<CSSURLValue>() && o.to<CSSURLValue>().specified_ == specified_; }
  CSSURLValue(const String& s, url::URL r) : CSSValue(kKind), specified_(s), resolved_(std::move(r)) {}

 private:
  String specified_;
  url::URL resolved_;
};

using CSSValueVector = std::vector<RefPtr<const CSSValue>>;

class CSSValueList final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::List;
  enum class Separator : uint8_t { Space, Comma, Slash };
  static RefPtr<const CSSValueList> create(Separator s, CSSValueVector items) { return makeRef<CSSValueList>(s, std::move(items)); }
  Separator separator() const { return separator_; }
  const CSSValueVector& items() const { return items_; }
  size_t size() const { return items_.size(); }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSValueList(Separator s, CSSValueVector items) : CSSValue(kKind), separator_(s), items_(std::move(items)) {}

 private:
  Separator separator_;
  CSSValueVector items_;
};

// transform, filter, basic shapes, easing, counter(s), attr(), env() (only when
// unresolved in UA), image(), symbols(), -internal-auto-base(a, b), ...
class CSSFunctionValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Function;
  static RefPtr<const CSSFunctionValue> create(FunctionName n, CSSValueVector items,
                                               CSSValueList::Separator sep = CSSValueList::Separator::Comma) {
    return makeRef<CSSFunctionValue>(n, std::move(items), sep);
  }
  // A function FunctionName cannot name (name() is Unknown; customName() is the lowercase name as written).
  static RefPtr<const CSSFunctionValue> createNamed(const String& name, CSSValueVector items,
                                                    CSSValueList::Separator sep = CSSValueList::Separator::Comma) {
    auto v = makeRef<CSSFunctionValue>(FunctionName::Unknown, std::move(items), sep);
    const_cast<CSSFunctionValue*>(v.get())->customName_ = name;
    return v;
  }
  FunctionName name() const { return name_; }
  const String& customName() const { return customName_; }
  const CSSValueVector& items() const { return items_; }
  CSSValueList::Separator separator() const { return separator_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSFunctionValue(FunctionName n, CSSValueVector items, CSSValueList::Separator sep)
      : CSSValue(kKind), name_(n), items_(std::move(items)), separator_(sep) {}

 private:
  FunctionName name_;
  String customName_;
  CSSValueVector items_;
  CSSValueList::Separator separator_;
};

// Two values (border-radius corners, background-size, positions). With
// `coalesce`, identical halves serialize once.
class CSSPairValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Pair;
  static RefPtr<const CSSPairValue> create(RefPtr<const CSSValue> a, RefPtr<const CSSValue> b, bool coalesce = true) {
    return makeRef<CSSPairValue>(std::move(a), std::move(b), coalesce);
  }
  const CSSValue& first() const { return *first_; }
  const CSSValue& second() const { return *second_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSPairValue(RefPtr<const CSSValue> a, RefPtr<const CSSValue> b, bool c)
      : CSSValue(kKind), first_(std::move(a)), second_(std::move(b)), coalesce_(c) {}

 private:
  RefPtr<const CSSValue> first_, second_;
  bool coalesce_;
};

class CSSRatioValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Ratio;
  // `mathN` / `mathD`: the operand was a math function; Chrome 156 keeps it in the specified value, serialized as the
  // simplified `calc(<number>)` (`calc(1 + 1) / 2` -> `calc(2) / 2`).
  static RefPtr<const CSSRatioValue> create(double n, double d, bool mathN = false, bool mathD = false) {
    return makeRef<CSSRatioValue>(n, d, mathN, mathD);
  }
  double numerator() const { return numerator_; }
  double denominator() const { return denominator_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSRatioValue(double n, double d, bool mathN = false, bool mathD = false)
      : CSSValue(kKind), numerator_(n), denominator_(d), mathN_(mathN), mathD_(mathD) {}

 private:
  double numerator_, denominator_;
  bool mathN_, mathD_;
};

// Custom property values and values containing var()/env()/attr(): the token
// span is kept (with its TokenizedText) and substituted at computed-value time.
class CSSUnparsedValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Unparsed;
  static RefPtr<const CSSUnparsedValue> create(RefPtr<const TokenizedText> text, TokenRange tokens,
                                               bool hasReferences, const url::URL& baseURL);
  const TokenizedText& text() const { return *text_; }
  TokenRange tokens() const { return tokens_; }
  bool hasReferences() const { return hasReferences_; }
  const url::URL& baseURL() const { return baseURL_; }
  // The original text of the span (custom properties serialize as written).
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSUnparsedValue(RefPtr<const TokenizedText> t, TokenRange r, bool refs, url::URL base);
  ~CSSUnparsedValue() override;

 private:
  RefPtr<const TokenizedText> text_;
  TokenRange tokens_;
  bool hasReferences_;
  url::URL baseURL_;
};

// A longhand of a shorthand whose value contains var(): resolved during the
// cascade by re-parsing the substituted shorthand.
class CSSPendingSubstitutionValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::PendingSubstitution;
  static RefPtr<const CSSPendingSubstitutionValue> create(PropertyId shorthand, RefPtr<const CSSUnparsedValue> v) {
    return makeRef<CSSPendingSubstitutionValue>(shorthand, std::move(v));
  }
  PropertyId shorthand() const { return shorthand_; }
  const CSSUnparsedValue& shorthandValue() const { return *value_; }
  String cssText() const override { return String::emptyString(); }   // serialized through the shorthand
  bool equals(const CSSValue& o) const override;
  CSSPendingSubstitutionValue(PropertyId s, RefPtr<const CSSUnparsedValue> v)
      : CSSValue(kKind), shorthand_(s), value_(std::move(v)) {}

 private:
  PropertyId shorthand_;
  RefPtr<const CSSUnparsedValue> value_;
};

// grid-template-areas: rows x columns names + named area rectangles.
class CSSGridTemplateAreasValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::GridTemplateAreas;
  struct Area { AtomicString name; uint32_t rowStart, rowEnd, columnStart, columnEnd; };
  static RefPtr<const CSSGridTemplateAreasValue> create(std::vector<std::vector<AtomicString>> rows, std::vector<Area> areas) {
    return makeRef<CSSGridTemplateAreasValue>(std::move(rows), std::move(areas));
  }
  const std::vector<std::vector<AtomicString>>& rows() const { return rows_; }   // null atom = '.'
  const std::vector<Area>& areas() const { return areas_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSGridTemplateAreasValue(std::vector<std::vector<AtomicString>> r, std::vector<Area> a)
      : CSSValue(kKind), rows_(std::move(r)), areas_(std::move(a)) {}

 private:
  std::vector<std::vector<AtomicString>> rows_;
  std::vector<Area> areas_;
};

class CSSGridLineNamesValue final : public CSSValue {   // [a b]
 public:
  static constexpr Kind kKind = Kind::GridLineNames;
  static RefPtr<const CSSGridLineNamesValue> create(std::vector<AtomicString> n) { return makeRef<CSSGridLineNamesValue>(std::move(n)); }
  const std::vector<AtomicString>& names() const { return names_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  explicit CSSGridLineNamesValue(std::vector<AtomicString> n) : CSSValue(kKind), names_(std::move(n)) {}

 private:
  std::vector<AtomicString> names_;
};

class CSSGridRepeatValue final : public CSSValue {   // repeat(<n> | auto-fill | auto-fit, ...)
 public:
  static constexpr Kind kKind = Kind::GridRepeat;
  enum class Mode : uint8_t { Count, AutoFill, AutoFit };
  static RefPtr<const CSSGridRepeatValue> create(Mode m, int count, RefPtr<const CSSValueList> tracks) {
    return makeRef<CSSGridRepeatValue>(m, count, std::move(tracks));
  }
  Mode mode() const { return mode_; }
  int count() const { return count_; }
  const CSSValueList& tracks() const { return *tracks_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSGridRepeatValue(Mode m, int c, RefPtr<const CSSValueList> t) : CSSValue(kKind), mode_(m), count_(c), tracks_(std::move(t)) {}

 private:
  Mode mode_;
  int count_;
  RefPtr<const CSSValueList> tracks_;
};

class CSSUnicodeRangeValue final : public CSSValue {   // U+xxxx-yyyy (font descriptors)
 public:
  static constexpr Kind kKind = Kind::UnicodeRange;
  static RefPtr<const CSSUnicodeRangeValue> create(uint32_t from, uint32_t to) { return makeRef<CSSUnicodeRangeValue>(from, to); }
  uint32_t start() const { return from_; }
  uint32_t end() const { return to_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSUnicodeRangeValue(uint32_t f, uint32_t t) : CSSValue(kKind), from_(f), to_(t) {}

 private:
  uint32_t from_, to_;
};

}  // namespace web::css
