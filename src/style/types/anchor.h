// Computed anchor-positioning values (CSS Anchor Positioning 1 §2-§5) and container properties (CSS Conditional 5 §4).
// Owned by props-layout; consumed by layout-positioned and the container-query evaluator.
#pragma once

#include <cstdint>
#include <vector>

#include "base/atomic_string.h"
#include "generated/css/keyword_ids.h"
#include "style/style_types.h"

namespace web::style {

// anchor-scope (Anchor 1 §2.3): none | all | <dashed-ident>#.
struct AnchorScope {
  enum class Mode : uint8_t { None, All, Names };
  Mode mode = Mode::None;
  std::vector<AtomicString> names;
  bool operator==(const AnchorScope&) const = default;
};

// position-anchor (Anchor 1 §3.1): auto | none | <anchor-name>; Chrome 156 also accepts `normal` (the initial value,
// which behaves like `auto`).
struct PositionAnchor {
  enum class Kind : uint8_t { Normal, Auto, None, Named };
  Kind kind = Kind::Normal;
  AtomicString name;
  bool operator==(const PositionAnchor&) const = default;
};

// position-area (Anchor 1 §3.2): one or two keywords selecting cells of the 3x3 grid around the default anchor.
// `first` and `second` are in the canonical order the grammar defines: (horizontal, vertical) for Physical,
// (block, inline) for Logical and for SelfLogical (self-start ...), as written for Neutral (`start center`).
struct PositionArea {
  enum class Flavor : uint8_t { None, Physical, Logical, Neutral };
  Flavor flavor = Flavor::None;
  css::Keyword first = css::Keyword::SpanAll, second = css::Keyword::SpanAll;
  bool isNone() const { return flavor == Flavor::None; }
  bool operator==(const PositionArea&) const = default;

  // From the canonical keyword list the parser produces (one or two keywords in grammar order).
  static PositionArea fromKeywords(const std::vector<css::Keyword>&);
  // The keywords Chrome serializes: the specified form keeps block / inline keywords, the computed form turns a
  // complete (block, inline) pair into the neutral start / end keywords.
  std::vector<css::Keyword> keywords(bool computed) const;

  // §3.2: the tracks of the 3x3 grid (0 = start side, 1 = center, 2 = end side) one physical axis occupies.
  struct AxisRange { int begin = 0, end = 2; };   // inclusive
  // Resolves the area for an element whose containing block has writing mode `containing` and whose own writing mode
  // is `self`: `x` is the horizontal axis range, `y` the vertical one.
  void resolve(const WritingDirectionMode& containing, const WritingDirectionMode& self, AxisRange* x,
               AxisRange* y) const;
};

// One position-try-fallbacks item (Anchor 1 §5.1): `[ <dashed-ident> || <try-tactic> ] | <position-area>`. The ident
// names an @position-try rule (Chrome serializes it first), the tactics are kept in written order, and a bare
// <position-area> item has neither.
struct PositionTryFallback {
  AtomicString ruleName;               // null when absent
  std::vector<css::Keyword> tactics;   // flip-block | flip-inline | flip-start | flip-x | flip-y
  PositionArea area;                   // none unless the item is a <position-area>
  TryTactics tacticsSet() const;       // the tactics as flags (flip-x / flip-y are the physical flips layout applies)
  bool operator==(const PositionTryFallback&) const = default;
};

// position-try-order (Anchor 1 §5.3).
enum class PositionTryOrder : uint8_t { Normal, MostWidth, MostHeight, MostBlockSize, MostInlineSize };

// position-visibility (Anchor 1 §6): `always` or any of the two flags.
enum PositionVisibilityFlags : uint8_t { kPositionVisibilityAnchorsVisible = 1, kPositionVisibilityNoOverflow = 2 };

// container-type (Conditional 5 §4.1 / Chrome 156): normal | [size | inline-size] || scroll-state.
enum ContainerTypeFlags : uint8_t { kContainerTypeSize = 1, kContainerTypeInlineSize = 2, kContainerTypeScrollState = 4 };

}  // namespace web::style
