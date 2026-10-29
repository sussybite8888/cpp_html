// The cascade (CSS Cascade 5 §6-§7, Cascade 6 §2.4): CascadeOrigin, CascadePriority, StyleCascade with the single
// substitution pass for var()/attr()/if()/env()/custom functions (CSS Variables 1 §3, Values 5 §7-§8, CSS Mixins 1),
// registered custom properties (CSS Properties and Values API 1) and pending-substitution shorthands
// (docs/design/style.md §4, §13). Created by w0-style; owned by style-cascade.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/values/css_value.h"
#include "css/values/value_grammar.h"
#include "generated/css/property_ids.h"

namespace web::css {
class CSSPropertyValueSet;
}  // namespace web::css
namespace web::dom {
class TreeScope;
}

namespace web::style {

class StyleResolverState;
struct MatchResult;

enum class CascadeOrigin : uint8_t { UserAgent, User, PresentationalHint, Author, Animation, Transition };

// Blink's model: specificity is NOT a field. Matched rules are sorted by (specificity, source order) before the
// cascade and `position` is the index in that order (Cascade 5 §6.1 Specificity and Order of Appearance).
// `a < b` means b wins; compare `high`, then `position`. Every field is stored so that a larger value wins, and is
// inverted for important declarations where the spec reverses the order (encoding table in style.md §4).
struct CascadePriority {
  // MSB first: originImportance (4) | treeContextOrder (16) | isInlineStyle (1) | isTryStyle (1) |
  //            isTryTacticsStyle (1) | layerOrder (16) | scopeProximity (16) = 55 bits
  uint64_t high = 0;
  uint32_t position = 0;  // specificity-then-source-order rank among the element's matched declarations

  static constexpr uint16_t kUnlayered = 0xFFFE;       // layerOrder of unlayered declarations (wins when normal)
  static constexpr uint16_t kUnscoped = 0xFFFF;        // scopeDistance of declarations outside any @scope
  // treeContextOrder argument for a rule from a tree scope at `shadowDepth` (0 = document): outer context wins.
  static constexpr uint16_t treeContextOrderForDepth(uint16_t shadowDepth) { return 0xFFFF - shadowDepth; }

  // `treeContextOrder` and `layerOrder` are the normal-declaration values (larger wins); make() inverts them for
  // important declarations. `scopeDistance` is the hop count to the scoping root (kUnscoped when unscoped).
  static CascadePriority make(CascadeOrigin, bool important, uint16_t treeContextOrder, bool isInlineStyle,
                              bool isTryStyle, bool isTryTacticsStyle, uint16_t layerOrder, uint16_t scopeDistance,
                              uint32_t position);
  bool operator<(const CascadePriority& o) const { return high != o.high ? high < o.high : position < o.position; }
  bool operator==(const CascadePriority& o) const { return high == o.high && position == o.position; }
  CascadeOrigin origin() const;  // for revert (PresentationalHint reads back as Author)
  bool isImportant() const;
  uint16_t layerOrder() const;   // as stored (inverted for important declarations); for revert-layer
  uint16_t treeContextOrder() const;
  bool isInlineStyle() const;
  // The fields revert-layer compares (Cascade 5 §7.3.4): everything but scope proximity and position.
  uint64_t layerKey() const;
};

// One animated property value entering the cascade as the Animation or Transition origin.
struct ActiveInterpolation {
  css::PropertyId id = css::PropertyId::Invalid;
  AtomicString customName;
  RefPtr<const css::CSSValue> underlying;
  std::function<RefPtr<const css::CSSValue>(StyleResolverState&)> sample;
};
using ActiveInterpolations = std::vector<ActiveInterpolation>;

// @property / CSS.registerProperty (CSS Properties and Values API 1 §2-§3). `grammar` is null for the universal
// syntax "*"; `initialValue` is the computed initial value (null: the guaranteed-invalid value, only for "*").
struct PropertyRegistration {
  AtomicString name;
  String syntax;
  bool inherits = false;
  RefPtr<const css::CSSValue> initialValue;
  RefPtr<const css::ValueGrammar> grammar;
};

// Applies the winning declarations of a MatchResult (and interpolations) to the state's ComputedStyleBuilder
// (style.md §4 "StyleCascade::apply order").
class StyleCascade {
 public:
  explicit StyleCascade(StyleResolverState&);
  ~StyleCascade();
  StyleCascade(const StyleCascade&) = delete;
  StyleCascade& operator=(const StyleCascade&) = delete;

  void addMatchResult(const MatchResult&);
  void addInterpolations(const ActiveInterpolations&, CascadeOrigin origin);  // Animation / Transition
  // One declaration block at explicit priorities (position-try declarations, keyframes).
  void addDeclarations(const css::CSSPropertyValueSet&, const CascadePriority& normal,
                       const CascadePriority& important, const dom::TreeScope* scope = nullptr);
  void apply();

  // After apply(): the cascade substituted attr() (the style depends on attributes) or applied `inherit` to a
  // non-inherited property (matched-properties cache keys).
  bool usedAttr() const;

  class Impl;  // cascade.cpp

 private:
  std::unique_ptr<Impl> impl_;
};

// CSS Logical 1 §4: the physical longhand a flow-relative longhand maps to for a writing mode and direction (`id`
// itself when it is not flow-relative).
struct WritingDirectionMode;
css::PropertyId logicalToPhysical(css::PropertyId, const WritingDirectionMode&);

// Substitutes the arbitrary substitution functions of an unparsed value in `state`'s element context and parses the
// result as `property` (used outside the cascade, e.g. by keyframes); null when invalid at computed-value time.
RefPtr<const css::CSSValue> substituteAndParse(StyleResolverState&, css::PropertyId property,
                                               const css::CSSUnparsedValue&);

// Compiles a registration syntax (Properties and Values 1 §5): null grammar for "*", or nullopt when invalid.
bool compileRegistrationSyntax(const String& syntax, RefPtr<const css::ValueGrammar>& grammar);
// Computes a registered property value parsed with its grammar (Properties and Values 1 §2.4): lengths absolute,
// colors resolved, numbers evaluated. Uses `state`'s conversion data, or context-free values when null.
RefPtr<const css::CSSValue> computeRegisteredValue(StyleResolverState*, const css::CSSValue& parsed);

}  // namespace web::style
