// Computed grid values (CSS Grid 2 §7-§8): track lists with line names and repeat(), implicit track sizes, item
// placement (<grid-line>), grid-auto-flow and grid-template-areas. Owned by props-layout; consumed by layout-grid.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/atomic_string.h"
#include "css/values/css_value.h"
#include "style/style_types.h"

namespace web::style {

// Grid 2 §7.2.3 / Blink kGridMaxTracks: the number of tracks (and the largest repeat count / line number) the engine
// honours; larger values are clamped when computed.
constexpr int kGridMaxTracks = 10000;
// Chrome clamps grid lines and spans to this when computing (GridPosition::kMaxPosition); it is why
// getComputedStyle reports `grid-row-start: 2147483647` as "1e+07".
constexpr int kGridMaxPosition = 10000000;

// <track-breadth> (Grid 2 §7.2.3): <length-percentage> | <flex> | min-content | max-content | auto.
struct GridTrackBreadth {
  enum class Kind : uint8_t { Auto, Length, Flex, MinContent, MaxContent };
  Kind kind = Kind::Auto;
  Length length;      // Kind::Length
  float flex = 0;     // Kind::Flex, in fr
  static GridTrackBreadth fromLength(Length l) { return {Kind::Length, std::move(l), 0}; }
  static GridTrackBreadth fromFlex(float fr) { return {Kind::Flex, Length(), fr}; }
  static GridTrackBreadth keyword(Kind k) { return {k, Length(), 0}; }
  bool isFlex() const { return kind == Kind::Flex; }
  bool isIntrinsic() const { return kind == Kind::Auto || kind == Kind::MinContent || kind == Kind::MaxContent; }
  bool operator==(const GridTrackBreadth&) const = default;
};

// <track-size> (Grid 2 §7.2.3): a breadth, minmax(min, max) or fit-content(<length-percentage>). A lone <flex>
// is stored as minmax(auto, <flex>) (§7.2.3.1), a lone other breadth as minmax(b, b); `kind` keeps how it was
// written so serialization round-trips (Chrome prints `minmax(1px, 1px)` as written and `minmax(auto, 1fr)` as `1fr`).
struct GridTrackSize {
  enum class Kind : uint8_t { Breadth, MinMax, FitContent };
  Kind kind = Kind::Breadth;
  GridTrackBreadth min, max;   // Auto / Auto initially
  Length fitContentLimit;      // Kind::FitContent
  static GridTrackSize breadth(const GridTrackBreadth& b);
  static GridTrackSize minmax(const GridTrackBreadth& min, const GridTrackBreadth& max);
  static GridTrackSize fitContent(Length limit);
  bool isFitContent() const { return kind == Kind::FitContent; }
  // Fixed sizing function (Grid 2 §7.2.3.2): a length-percentage min or max.
  bool hasFixedMin() const { return min.kind == GridTrackBreadth::Kind::Length; }
  bool hasFixedMax() const { return max.kind == GridTrackBreadth::Kind::Length; }
  bool isFixed() const { return kind != Kind::FitContent && (hasFixedMin() || hasFixedMax()) && !min.isFlex(); }
  bool operator==(const GridTrackSize&) const = default;
};
using GridTrackSizes = std::vector<GridTrackSize>;   // grid-auto-rows / grid-auto-columns

struct GridRepeat;

// One item of a track list: a track size, a <line-names> group or a repeat().
struct GridTrackEntry {
  enum class Kind : uint8_t { Track, Names, Repeat };
  Kind kind = Kind::Track;
  GridTrackSize size;                  // Track
  std::vector<AtomicString> names;     // Names
  std::shared_ptr<const GridRepeat> repeat;   // Repeat
  bool operator==(const GridTrackEntry& o) const;
};

// repeat(<count> | auto-fill | auto-fit, ...) (Grid 2 §7.2.3.2). In a subgrid name list `entries` holds only Names.
struct GridRepeat {
  enum class Mode : uint8_t { Count, AutoFill, AutoFit };
  Mode mode = Mode::Count;
  int count = 1;
  std::vector<GridTrackEntry> entries;
  bool isAuto() const { return mode != Mode::Count; }
  bool operator==(const GridRepeat&) const = default;
};

// grid-template-rows / grid-template-columns (Grid 2 §7.2, subgrid §9).
struct GridTrackList {
  bool subgrid = false;
  std::vector<GridTrackEntry> entries;   // empty and !subgrid: `none`
  bool isNone() const { return !subgrid && entries.empty(); }
  bool hasAutoRepeat() const;
  // Number of tracks before auto-repeat expansion (a repeat counts its tracks times its count; the auto repeat once).
  size_t explicitTrackCount() const;
  // Flattens repeats (Grid 2 §7.2.3.2): the auto-repeat is expanded `autoRepeatCount` times (>= 0); adjacent line
  // name groups merge. `tracks` gets one size per track, `lineNames[i]` the names of line i (tracks.size() + 1 lines;
  // for a subgrid the lines come from the name list only and `tracks` stays empty). Capped at kGridMaxTracks tracks.
  void expand(size_t autoRepeatCount, GridTrackSizes* tracks, std::vector<std::vector<AtomicString>>* lineNames) const;
  bool operator==(const GridTrackList&) const = default;
};

// <grid-line> (Grid 2 §8.3): auto | <custom-ident> | [<integer> && <custom-ident>?] | [span && [<integer> || <custom-ident>]].
struct GridPosition {
  enum class Type : uint8_t { Auto, Explicit, Span, NamedGridArea };
  Type type = Type::Auto;
  int integer = 0;        // Explicit: the line number (never 0); Span: the span (>= 1)
  AtomicString name;      // optional line name; NamedGridArea: the ident
  static GridPosition autoPosition() { return {}; }
  static GridPosition line(int n, AtomicString name = AtomicString()) { return {Type::Explicit, n, std::move(name)}; }
  static GridPosition span(int n, AtomicString name = AtomicString()) { return {Type::Span, n, std::move(name)}; }
  static GridPosition area(AtomicString name) { return {Type::NamedGridArea, 0, std::move(name)}; }
  bool isAuto() const { return type == Type::Auto; }
  bool isSpan() const { return type == Type::Span; }
  bool operator==(const GridPosition&) const = default;
};

// grid-auto-flow (Grid 2 §7.7).
enum class GridAutoFlow : uint8_t { Row, Column, RowDense, ColumnDense };
inline bool isDense(GridAutoFlow f) { return f == GridAutoFlow::RowDense || f == GridAutoFlow::ColumnDense; }
inline bool isColumn(GridAutoFlow f) { return f == GridAutoFlow::Column || f == GridAutoFlow::ColumnDense; }

// grid-template-areas (Grid 2 §7.3): the parsed specified value (rows x columns of names, plus the named area
// rectangles with 1-based line numbers); an empty value is `none`.
struct GridTemplateAreas {
  RefPtr<const css::CSSGridTemplateAreasValue> value;
  bool isNone() const { return !value; }
  size_t rowCount() const { return value ? value->rows().size() : 0; }
  size_t columnCount() const { return value && !value->rows().empty() ? value->rows()[0].size() : 0; }
  const std::vector<css::CSSGridTemplateAreasValue::Area>* areas() const { return value ? &value->areas() : nullptr; }
  bool operator==(const GridTemplateAreas& o) const { return css::valuesEqual(value.get(), o.value.get()); }
};

}  // namespace web::style
