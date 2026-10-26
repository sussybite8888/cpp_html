// @container conditions (CSS Conditional 5 §6): parse and evaluation against
// a ContainerInfo filled by style/layout. Owned later by css-cssom-conditional.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/conditional/media_query.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "gfx/writing_mode.h"

namespace web::css {

struct ContainerInfo {        // filled by style/layout for the query container
  std::optional<double> width, height, inlineSize, blockSize; bool horizontalWritingMode = true;
  gfx::WritingMode writingMode{}; gfx::TextDirection direction{};   // maps logical scroll-state values to physical
  std::function<bool(const AtomicString& property, TokenRange value)> styleQuery;   // style(--x: y)
  enum PhysicalEdge : uint8_t { kTop = 1, kRight = 2, kBottom = 4, kLeft = 8 };
  enum SnapAxis : uint8_t { kSnapX = 1, kSnapY = 2 };
  struct ScrollState {         // CSS Conditional 5 scroll-state(): physical bitmasks, mapped from logical query values
    uint8_t stuckEdges = 0;        // stuck: top | right | bottom | left | block-start | ... | none
    uint8_t snappedAxes = 0;       // snapped: x | y | block | inline | both | none
    uint8_t scrollableEdges = 0;   // scrollable: top | ... | x | y | block | inline | none
    uint8_t scrolledDirection = 0; // scrolled: the edges toward which the last scroll moved
  } scrollState{};
  double fontSizePx = 16;      // em in size features (Conditional 5 §6.1: the container's font)
  double rootFontSizePx = 16;  // rem
  double viewportWidth = 1280, viewportHeight = 720;   // vw/vh/vmin/vmax
};

class ContainerQuery final : public RefCounted<ContainerQuery> {
 public:
  enum Axis : uint32_t { kInline = 1, kBlock = 2, kWidth = 4, kHeight = 8 };
  // <container-name>? <container-query>? (at least one). Null when invalid.
  static RefPtr<const ContainerQuery> parse(TokenRange prelude, const ParserContext&);
  const AtomicString& name() const { return name_; }            // optional container name (the first of `names()`)
  const std::vector<AtomicString>& names() const { return names_; }   // Chrome also accepts `a, b (...)`
  uint32_t requiredAxes() const { return axes_; }               // inline/block/width/height bits (selects eligible containers)
  bool needsStyle() const { return needsStyle_; }
  bool needsScrollState() const { return needsScrollState_; }
  bool evaluate(const ContainerInfo&) const;
  String serialize() const;

 private:
  ContainerQuery() = default;
  AtomicString name_;
  std::vector<AtomicString> names_;
  bool hasCondition_ = false;
  MediaQuerySet::Node condition_;
  uint32_t axes_ = 0;
  bool needsStyle_ = false, needsScrollState_ = false;
};

}  // namespace web::css
