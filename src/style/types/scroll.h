// Scroll-related computed values: scroll snapping (CSS Scroll Snap 1), scrollbars (CSS Scrollbars 1), scroll-driven
// animation timeline definitions (Scroll-driven Animations 1 §4.4, §5.3). Owned by props-effects-animation.
#pragma once

#include <vector>

#include "style/animation/scroll_timeline_source.h"
#include "style/style_types.h"

namespace web::style {

struct ScrollSnapType {   // scroll-snap-type: none | [ x | y | block | inline | both ] [ mandatory | proximity ]?
  enum class Axis : uint8_t { None, X, Y, Block, Inline, Both };
  enum class Strictness : uint8_t { Proximity, Mandatory };
  Axis axis = Axis::None;
  Strictness strictness = Strictness::Proximity;
  bool operator==(const ScrollSnapType&) const = default;
};

struct ScrollSnapAlign {   // scroll-snap-align: [ none | start | end | center ]{1,2} (block, then inline)
  enum class Value : uint8_t { None, Start, End, Center };
  Value block = Value::None, inlineAxis = Value::None;
  bool operator==(const ScrollSnapAlign&) const = default;
};

struct ScrollbarColor {    // scrollbar-color: auto | <color>{2}
  bool isAuto = true;
  StyleColor thumb, track;
  bool operator==(const ScrollbarColor&) const = default;
};

struct ScrollbarGutter {   // scrollbar-gutter: auto | stable && both-edges?
  bool stable = false, bothEdges = false;
  bool operator==(const ScrollbarGutter&) const = default;
};

struct TimelineInset {      // view-timeline-inset item: [ auto | <length-percentage> ]{1,2}
  Length start = Length::autoLength(), end = Length::autoLength();
  bool operator==(const TimelineInset&) const = default;
};

struct ScrollMarkerGroup {  // scroll-marker-group: none | [ before | after ] [ links | tabs ]?
  bool none = true, after = false, tabs = false;
  bool operator==(const ScrollMarkerGroup&) const = default;
};

struct TimelineScope {     // timeline-scope: none | all | <dashed-ident>#
  enum class Kind : uint8_t { None, All, Names } kind = Kind::None;
  std::vector<AtomicString> names;
  bool operator==(const TimelineScope&) const = default;
};

}  // namespace web::style
