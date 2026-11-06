// Grid item placement (CSS Grid 2 §7.1 explicit grid, §8.3-§8.4 line resolution, §8.5 auto-placement), after Blink's
// GridLineResolver and GridPlacement. Lines and tracks are counted from 0; "untranslated" lines count from the first
// explicit line (implicit lines before it are negative), translated ones from the first line of the implicit grid.
// Owned by layout-grid.
#pragma once

#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "style/computed_style.h"
#include "style/types/grid.h"

namespace web::layout {

enum class GridAxis : uint8_t { Columns = 0, Rows = 1 };  // in the grid's own logical axes: columns run along its inline axis
inline constexpr GridAxis otherAxis(GridAxis a) { return a == GridAxis::Columns ? GridAxis::Rows : GridAxis::Columns; }
inline constexpr size_t axisIndex(GridAxis a) { return static_cast<size_t>(a); }

// Tracks [start, end) of one axis.
struct GridSpan {
  int start = 0, end = 0;
  constexpr int size() const { return end - start; }
  constexpr bool operator==(const GridSpan&) const = default;
};

struct GridArea {
  GridSpan columns, rows;
  GridSpan& span(GridAxis a) { return a == GridAxis::Columns ? columns : rows; }
  const GridSpan& span(GridAxis a) const { return a == GridAxis::Columns ? columns : rows; }
};

// A resolved pair of <grid-line>s (CSS Grid 2 §8.3): definite untranslated lines, or a span still to be placed.
struct GridResolvedLines {
  bool definite = false;
  int start = 0, end = 0;  // definite
  int spanSize = 1;        // otherwise
};

// Line names of one axis: <line-names> of the track list, the implicit names of grid-template-areas (§7.3.2) and what a
// subgrid gets from its parent (§9.2).
class GridLineNames {
 public:
  void add(const AtomicString& name, int line) { lines_[name].push_back(line); }
  const std::vector<int>* find(const AtomicString& name) const {
    const auto it = lines_.find(name);
    return it == lines_.end() ? nullptr : &it->second;
  }
  void finish();  // sorts the lines of each name
  bool empty() const { return lines_.empty(); }
  template <class F>
  void forEach(F&& f) const {
    for (const auto& [name, lines] : lines_) f(name, lines);
  }

 private:
  std::unordered_map<AtomicString, std::vector<int>> lines_;
};

// The explicit grid in one axis (§7.1). Its tracks are the track list's with the auto-repeat expanded; areas can name
// more of them than the list has, and those are sized like implicit tracks.
struct GridAxisDefinition {
  style::GridTrackSizes templateTracks;
  const style::GridTrackSizes* autoTracks = nullptr;  // grid-auto-columns / grid-auto-rows
  int explicitTracks = 0;
  int autoRepeatStart = 0, autoRepeatCount = 0;       // tracks (not repetitions) of the auto-repeat, §7.2.3.2
  bool autoFit = false;
  bool subgridded = false;                            // the explicit grid is the span in the parent (§9); no implicit tracks
  GridLineNames names;
  // The sizing function of a track by its untranslated index (§7.5: implicit tracks repeat grid-auto-*, cycling outward).
  const style::GridTrackSize& trackDefinition(int untranslatedIndex) const;
  bool isAutoFitTrack(int untranslatedIndex) const {
    return autoFit && untranslatedIndex >= autoRepeatStart && untranslatedIndex < autoRepeatStart + autoRepeatCount;
  }
};

// §8.3: the two <grid-line> values of an item in one axis, with Chrome's handling of the error cases.
GridResolvedLines resolveGridLines(const style::ComputedStyle& item, GridAxis, const GridAxisDefinition&);

struct GridPlacementResult {
  std::vector<GridArea> areas;   // per item, translated
  int startOffset[2] = {0, 0};   // implicit tracks before the explicit grid
  int trackCount[2] = {0, 0};
};

// §8.5 grid item placement algorithm over the styles of the items in order-modified document order.
GridPlacementResult placeGridItems(const std::vector<const style::ComputedStyle*>& items, style::GridAutoFlow,
                                   const GridAxisDefinition& columns, const GridAxisDefinition& rows);

}  // namespace web::layout
