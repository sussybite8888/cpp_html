// The cascade (CSS Cascade 5 §6, Cascade 6 §2.4): CascadeOrigin, CascadePriority, StyleCascade and registered custom
// properties (docs/design/style.md §4, §13). Created by w0-style; later owned by style-cascade.
#pragma once

#include <cstdint>
#include <functional>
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
};

// One animated property value entering the cascade as the Animation or Transition origin.
struct ActiveInterpolation {
  css::PropertyId id = css::PropertyId::Invalid;
  AtomicString customName;
  RefPtr<const css::CSSValue> underlying;
  std::function<RefPtr<const css::CSSValue>(StyleResolverState&)> sample;
};
using ActiveInterpolations = std::vector<ActiveInterpolation>;

// @property / CSS.registerProperty (CSS Properties and Values API 1 §2-§3).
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
  void addMatchResult(const MatchResult&);
  void addInterpolations(const ActiveInterpolations&, CascadeOrigin origin);  // Animation / Transition
  void apply();

 private:
  struct Candidate {
    css::PropertyId id;
    AtomicString customName;  // non-null for --* declarations
    const css::CSSValue* value;
    CascadePriority priority;
    uint32_t sequence;  // declaration order: the later of two equal priorities wins
  };
  void applyCustomProperties();
  void applyGroup(std::vector<Candidate>::iterator first, std::vector<Candidate>::iterator last);
  StyleResolverState& state_;
  std::vector<Candidate> candidates_;
  std::vector<RefPtr<const css::CSSValue>> sampled_;  // keeps interpolation samples alive during apply()
};

}  // namespace web::style
