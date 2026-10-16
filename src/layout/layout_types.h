// Small types shared across layout packages and with CSSOM View callers (docs/design/layout.md §6.1). Declared in
// wave 0 by w0-layout so later packages agree; owned afterwards by layout-block-sizing.
#pragma once

#include <cstdint>
#include <optional>

#include "layout/geometry/logical.h"

namespace web::dom {
class Node;
}

namespace web::layout {

enum class LengthKind : uint8_t { Main, Min, Max };
enum class BaselineAlgorithmType : uint8_t { Default, InlineBlock };
// Fragmentation 3 §4.4 break appeal, worst to best.
enum class BreakAppeal : uint8_t { LastResort, ViolatingOrphansAndWidows, ViolatingBreakAvoid, Perfect };
enum class ScrollType : uint8_t { User, Programmatic, Clamping, Anchoring, Sequenced };

// Ascent/descent pair of a font or line box (CSS Inline 3 §2).
struct FontHeight {
  LayoutUnit ascent, descent;
  constexpr bool operator==(const FontHeight&) const = default;
  LayoutUnit lineHeight() const { return ascent + descent; }
  void unite(const FontHeight& o) {
    ascent = gfx::layoutMax(ascent, o.ascent);
    descent = gfx::layoutMax(descent, o.descent);
  }
};

struct StaticPositionEdges {
  enum class Inline : uint8_t { Start, Center, End } inlineEdge = Inline::Start;
  enum class Block : uint8_t { Start, Center, End } blockEdge = Block::Start;
  constexpr bool operator==(const StaticPositionEdges&) const = default;
};
// CSS Position 3 §4.1 static position: logical offset in the parent algorithm's space plus the physical offset
// relative to the box that will contain the out-of-flow fragment.
struct StaticPosition {
  LogicalOffset offset;
  StaticPositionEdges edges;
  PhysicalOffset physicalOffset;
};

// CSSOM View §5 dictionaries.
struct ScrollToOptions {
  std::optional<double> left, top;
  enum class Behavior : uint8_t { Auto, Instant, Smooth } behavior{};
};
struct ScrollIntoViewOptions {
  enum class Align : uint8_t { Start, Center, End, Nearest } block = Align::Start, inlineAlign = Align::Nearest;
  ScrollToOptions::Behavior behavior{};
  enum class Container : uint8_t { All, Nearest } container{};
};
struct CheckVisibilityOptions {
  bool checkOpacity = false, checkVisibilityCSS = false, contentVisibilityAuto = false, opacityProperty = false,
       visibilityProperty = false;
};
struct BoxQuadOptions {
  enum class Box : uint8_t { Margin, Border, Padding, Content } box = Box::Border;
  const dom::Node* relativeTo = nullptr;
};

}  // namespace web::layout
