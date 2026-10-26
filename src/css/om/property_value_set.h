// CSSPropertyValue and CSSPropertyValueSet: the declarations of a style rule,
// an inline style or an at-rule's descriptors (CSSOM §6.6 "CSS declaration
// block"), with CSSOM serialization.
#pragma once

#include <cstdint>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/values/css_value.h"
#include "generated/css/property_ids.h"

namespace web::css {

struct CSSPropertyValue {
  PropertyId id = PropertyId::Invalid;
  AtomicString customName;          // --name for PropertyId::Variable
  RefPtr<const CSSValue> value;
  bool important = false;
  bool implicit = false;            // set by shorthand expansion for omitted longhands
};

// The property name CSSOM serializes and enumerates (propertyName() except where Chrome keeps the old spelling).
std::string_view cssomPropertyName(PropertyId);

class CSSPropertyValueSet final : public RefCounted<CSSPropertyValueSet> {
 public:
  static RefPtr<CSSPropertyValueSet> create(ParserMode);
  // CSSOM "parse a CSS declaration block" (style attributes, cssText setters).
  static RefPtr<CSSPropertyValueSet> parseDeclarations(StringView text, const ParserContext&);

  ParserMode mode() const { return mode_; }
  size_t size() const { return values_.size(); }
  const CSSPropertyValue& at(size_t i) const { return values_[i]; }
  const CSSPropertyValue* find(PropertyId) const;
  const CSSPropertyValue* findCustom(const AtomicString&) const;

  // Parses `value` for the property (custom when id is Variable) and stores the result (every longhand
  // of a shorthand). Returns false and leaves the set unchanged if invalid.
  bool setFromString(PropertyId, const AtomicString& customName, StringView value, bool important,
                     const ParserContext&);
  // Replaces an existing entry for the same property, else appends (CSSOM "set a CSS declaration").
  void setValue(CSSPropertyValue);
  // Adds parsed declarations in source order: a later declaration replaces an earlier one unless the earlier
  // is !important and the later is not (CSS Cascade 5 §6.4 within one block).
  void addParsed(std::vector<CSSPropertyValue>&& values);
  bool remove(PropertyId);          // a shorthand removes its longhands
  bool removeCustom(const AtomicString&);
  void clear();

  String getPropertyValue(PropertyId) const;   // shorthands serialize from their longhands
  String getCustomPropertyValue(const AtomicString&) const;
  bool isImportant(PropertyId) const;          // a shorthand is important iff all its longhands are
  String cssText() const;                      // CSSOM "serialize a CSS declaration block"
  uint64_t version() const { return version_; }

 private:
  explicit CSSPropertyValueSet(ParserMode m) : mode_(m) {}
  void bump() { ++version_; }

  ParserMode mode_;
  std::vector<CSSPropertyValue> values_;
  uint64_t version_ = 0;
};

}  // namespace web::css
