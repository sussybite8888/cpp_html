// CSS Grid 2 §8 placing grid items. Owned by layout-grid.
#include "layout/grid/grid_placement.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace web::layout {

namespace {

// Chrome clamps lines to its maximum number of tracks; this engine honours style::kGridMaxTracks (grid.h). Auto-placement
// is what makes more tracks than that on real pages: long lists of items, one row each.
constexpr int kMaxLine = style::kGridMaxTracks;
constexpr int kMaxAutoPlacedTracks = 1000000;

enum class Side : uint8_t { Start, End };

const style::GridPosition& positionOf(const style::ComputedStyle& s, GridAxis axis, Side side) {
  if (axis == GridAxis::Columns) return side == Side::Start ? s.gridColumnStart() : s.gridColumnEnd();
  return side == Side::Start ? s.gridRowStart() : s.gridRowEnd();
}

// §8.3.1: the `span` search goes on into the implicit lines, every one of which counts as having the name.
int lookAhead(int start, int count, int lastLine, const std::vector<int>* lines) {
  const int from = std::max(start, 0);
  if (lines) {
    for (auto it = std::lower_bound(lines->begin(), lines->end(), from); it != lines->end() && *it <= lastLine; ++it) {
      if (--count == 0) return *it;
    }
  }
  return std::max(from, lastLine + 1) + count - 1;
}

int lookBack(int end, int count, int lastLine, const std::vector<int>* lines) {
  const int from = std::min(end, lastLine);
  if (lines) {
    for (auto it = std::upper_bound(lines->begin(), lines->end(), from); it != lines->begin();) {
      --it;
      if (*it < 0) break;
      if (--count == 0) return *it;
    }
  }
  return std::min(from, -1) - count + 1;
}

int clampLine(int line) { return std::clamp(line, -kMaxLine, kMaxLine); }

GridResolvedLines definiteLines(int start, int end) {
  GridResolvedLines r;
  r.definite = true;
  r.start = std::clamp(start, -kMaxLine, kMaxLine - 1);
  r.end = std::clamp(end, r.start + 1, kMaxLine);
  return r;
}

// §8.3: a line by name, by number, or by the name of an area.
int resolveLine(const style::GridPosition& p, Side side, const GridAxisDefinition& axis) {
  using T = style::GridPosition::Type;
  const int lastLine = axis.explicitTracks;
  if (p.type == T::Explicit) {
    if (!p.name.isNull()) {
      const std::vector<int>* lines = axis.names.find(p.name);
      const int count = std::min(std::abs(p.integer), kMaxLine + lastLine + 1);
      return p.integer >= 0 ? lookAhead(0, count, lastLine, lines) : lookBack(lastLine, count, lastLine, lines);
    }
    // §8.3: positive from the start edge of the explicit grid, negative from its end.
    return p.integer > 0 ? clampLine(p.integer - 1) : clampLine(lastLine + p.integer + 1);
  }
  // §8.3: <custom-ident> first looks for the area's implicit line of this side, then for a line of that name, and
  // otherwise means the first implicit line after the explicit grid.
  const AtomicString implicitName(p.name.string() + (side == Side::Start ? "-start" : "-end"));
  if (const std::vector<int>* lines = axis.names.find(implicitName); lines && !lines->empty()) return lines->front();
  if (const std::vector<int>* lines = axis.names.find(p.name); lines && !lines->empty()) return lines->front();
  return lastLine + 1;
}

// §8.3.1: the other side of an item given by a line and a span or auto.
GridResolvedLines resolveAgainstOpposite(int opposite, const style::GridPosition& p, Side side, const GridAxisDefinition& axis) {
  if (p.isAuto()) return side == Side::Start ? definiteLines(opposite - 1, opposite) : definiteLines(opposite, opposite + 1);
  const int count = std::clamp(p.integer, 1, kMaxLine * 2);
  if (!p.name.isNull()) {
    const std::vector<int>* lines = axis.names.find(p.name);
    if (side == Side::Start) return definiteLines(lookBack(opposite - 1, count, axis.explicitTracks, lines), opposite);
    return definiteLines(opposite, lookAhead(opposite + 1, count, axis.explicitTracks, lines));
  }
  return side == Side::Start ? definiteLines(opposite - count, opposite) : definiteLines(opposite, opposite + count);
}

// What is occupied, per line of the major axis: sorted intervals of the minor axis (§8.5). Merged, so that items next to
// each other and items spanning many lines stay cheap.
class Occupancy {
 public:
  // The end of an occupied interval that overlaps the area, or -1 when it is free.
  int collision(GridSpan major, GridSpan minor) const {
    int result = -1;
    const int end = std::min(major.end, static_cast<int>(lines_.size()));
    for (int m = major.start; m < end; ++m) {
      const auto& line = lines_[m];
      auto it = std::upper_bound(line.begin(), line.end(), minor.start, [](int v, const GridSpan& s) { return v < s.end; });
      if (it != line.end() && it->start < minor.end) result = std::max(result, it->end);
    }
    return result;
  }
  void add(GridSpan major, GridSpan minor) {
    if (major.end > static_cast<int>(lines_.size())) lines_.resize(major.end);
    for (int m = major.start; m < major.end; ++m) {
      auto& line = lines_[m];
      auto it = std::lower_bound(line.begin(), line.end(), minor.start, [](const GridSpan& s, int v) { return s.end < v; });
      GridSpan merged = minor;
      auto last = it;
      while (last != line.end() && last->start <= minor.end) {
        merged.start = std::min(merged.start, last->start);
        merged.end = std::max(merged.end, last->end);
        ++last;
      }
      if (it == last) {
        line.insert(it, merged);
      } else {
        *it = merged;
        line.erase(it + 1, last);
      }
    }
  }

 private:
  std::vector<std::vector<GridSpan>> lines_;
};

}  // namespace

void GridLineNames::finish() {
  for (auto& [name, lines] : lines_) {
    std::sort(lines.begin(), lines.end());
    lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
  }
}

const style::GridTrackSize& GridAxisDefinition::trackDefinition(int index) const {
  if (index >= 0 && index < static_cast<int>(templateTracks.size())) return templateTracks[index];
  static const style::GridTrackSize kAuto;
  if (!autoTracks || autoTracks->empty()) return kAuto;
  const int count = static_cast<int>(autoTracks->size());
  // §7.6: after the explicit grid the list runs forward from its first entry, before it backward from its last.
  int i = (index >= 0 ? index - static_cast<int>(templateTracks.size()) : index) % count;
  if (i < 0) i += count;
  return (*autoTracks)[i];
}

GridResolvedLines resolveGridLines(const style::ComputedStyle& item, GridAxis axis, const GridAxisDefinition& definition) {
  style::GridPosition start = positionOf(item, axis, Side::Start), end = positionOf(item, axis, Side::End);
  // §8.3.1 grid-placement conflict handling: of two spans the end one is ignored; a named span against auto counts as 1.
  if (start.isSpan() && end.isSpan()) end = style::GridPosition();
  if (start.isAuto() && end.isSpan() && !end.name.isNull()) end = style::GridPosition::span(1);
  if (end.isAuto() && start.isSpan() && !start.name.isNull()) start = style::GridPosition::span(1);
  const bool startOpposite = start.isAuto() || start.isSpan(), endOpposite = end.isAuto() || end.isSpan();
  if (startOpposite && endOpposite) {
    GridResolvedLines r;
    r.spanSize = start.isSpan() ? std::max(start.integer, 1) : end.isSpan() ? std::max(end.integer, 1) : 1;
    r.spanSize = std::min(r.spanSize, kMaxLine * 2);
    return r;
  }
  if (startOpposite) return resolveAgainstOpposite(resolveLine(end, Side::End, definition), start, Side::Start, definition);
  if (endOpposite) return resolveAgainstOpposite(resolveLine(start, Side::Start, definition), end, Side::End, definition);
  int startLine = resolveLine(start, Side::Start, definition), endLine = resolveLine(end, Side::End, definition);
  // §8.3.1: swapped lines are put right, equal ones lose the end line.
  if (endLine < startLine) std::swap(startLine, endLine);
  else if (endLine == startLine) endLine = startLine + 1;
  return definiteLines(startLine, endLine);
}

// §8.5. "Major" is the axis grid-auto-flow fills last (rows for `row`), "minor" the one a cursor sweeps along.
GridPlacementResult placeGridItems(const std::vector<const style::ComputedStyle*>& items, style::GridAutoFlow flow,
                                   const GridAxisDefinition& columns, const GridAxisDefinition& rows) {
  const GridAxis majorAxis = style::isColumn(flow) ? GridAxis::Columns : GridAxis::Rows;
  const GridAxis minorAxis = otherAxis(majorAxis);
  const bool dense = style::isDense(flow);
  const auto definitionOf = [&](GridAxis a) -> const GridAxisDefinition& { return a == GridAxis::Columns ? columns : rows; };
  const GridAxisDefinition& major = definitionOf(majorAxis);
  const GridAxisDefinition& minor = definitionOf(minorAxis);

  struct Item {
    GridResolvedLines lines[2];
    GridSpan span[2];
    bool placed[2] = {false, false};
  };
  std::vector<Item> list(items.size());
  int minLine[2] = {0, 0}, maxLine[2] = {columns.explicitTracks, rows.explicitTracks};
  int negativeLines[2] = {0, 0};
  for (size_t i = 0; i < items.size(); ++i) {
    for (GridAxis axis : {GridAxis::Columns, GridAxis::Rows}) {
      GridResolvedLines lines = resolveGridLines(*items[i], axis, definitionOf(axis));
      // §9.2: no implicit tracks in a subgridded axis. What Chrome makes of lines outside it: those before the first count as the
      // first, but leave that many more tracks to the cursor of auto-placement; the end of what has its place in both axes
      // stays where it is while placing, as if there were more tracks; all of it goes to the edge tracks in the end (below).
      const GridAxisDefinition& d = definitionOf(axis);
      if (d.subgridded && lines.definite) {
        negativeLines[axisIndex(axis)] = std::max(negativeLines[axisIndex(axis)], -lines.start);
        lines.start = std::max(lines.start, 0);
        lines.end = std::max(lines.end, lines.start + 1);
      } else if (d.subgridded) {
        lines.spanSize = std::min(lines.spanSize, std::max(d.explicitTracks, 1));
      }
      list[i].lines[axisIndex(axis)] = lines;
      if (lines.definite && !d.subgridded) {
        minLine[axisIndex(axis)] = std::min(minLine[axisIndex(axis)], lines.start);
        maxLine[axisIndex(axis)] = std::max(maxLine[axisIndex(axis)], lines.end);
      }
    }
  }
  GridPlacementResult result;
  result.startOffset[0] = -minLine[0];
  result.startOffset[1] = -minLine[1];
  const int majorIndex = static_cast<int>(axisIndex(majorAxis)), minorIndex = static_cast<int>(axisIndex(minorAxis));
  for (Item& item : list) {
    for (int a = 0; a < 2; ++a) {
      if (!item.lines[a].definite) continue;
      item.span[a] = {item.lines[a].start + result.startOffset[a], item.lines[a].end + result.startOffset[a]};
      item.placed[a] = true;
    }
  }
  int minorCount = maxLine[minorIndex] + result.startOffset[minorIndex] + negativeLines[minorIndex];
  int majorCount = maxLine[majorIndex] + result.startOffset[majorIndex];
  if (minor.subgridded) {
    // See above: with a place in the minor axis alone, an item is at the edge of the subgrid from the start.
    for (Item& item : list) {
      if (!item.placed[minorIndex] || item.placed[majorIndex]) continue;
      GridSpan& span = item.span[minorIndex];
      span.start = std::clamp(span.start, 0, std::max(minor.explicitTracks - 1, 0));
      span.end = std::clamp(span.end, span.start + 1, std::max(minor.explicitTracks, span.start + 1));
    }
  }

  // Step 1: what is not auto-positioned takes its place.
  Occupancy occupancy;
  for (Item& item : list) {
    if (item.placed[0] && item.placed[1]) occupancy.add(item.span[majorIndex], item.span[minorIndex]);
  }
  // Step 2: items locked to a line of the major axis, each past those before it there unless dense.
  std::map<int, int> lockedCursors;
  for (Item& item : list) {
    if (!item.placed[majorIndex] || item.placed[minorIndex]) continue;
    const int spanSize = item.lines[minorIndex].spanSize;
    int& cursor = lockedCursors[item.span[majorIndex].start];
    int start = dense ? 0 : cursor;
    while (true) {
      const int collision = occupancy.collision(item.span[majorIndex], {start, start + spanSize});
      if (collision < 0) break;
      start = collision;
    }
    item.span[minorIndex] = {start, start + spanSize};
    item.placed[minorIndex] = true;
    occupancy.add(item.span[majorIndex], item.span[minorIndex]);
    cursor = start + spanSize;
    minorCount = std::max(minorCount, start + spanSize);
  }
  // Step 3: the minor axis of the implicit grid fits the largest minor span of what is left.
  for (Item& item : list) {
    if (!item.placed[minorIndex]) minorCount = std::max(minorCount, item.lines[minorIndex].spanSize);
  }
  // Step 4: the rest. Occupied cells only ever grow, so for items of one shape a dense search goes on from the last hit.
  int cursorMajor = 0, cursorMinor = 0;
  std::map<std::tuple<int, int, int>, std::pair<int, int>> denseHints;
  const auto capMajor = [&](int start, int spanSize) { return std::max(0, std::min(start, kMaxAutoPlacedTracks - spanSize)); };
  for (Item& item : list) {
    if (item.placed[majorIndex]) continue;
    const int majorSpan = std::min(item.lines[majorIndex].spanSize, kMaxAutoPlacedTracks);
    if (item.placed[minorIndex]) {
      // Definite minor position, automatic major position.
      const GridSpan minorSpan = item.span[minorIndex];
      int start;
      if (dense) {
        int& hint = denseHints[{minorSpan.start, minorSpan.size(), -majorSpan}].first;
        start = hint;
        while (start + majorSpan < kMaxAutoPlacedTracks && occupancy.collision({start, start + majorSpan}, minorSpan) >= 0) ++start;
        hint = start;
      } else {
        if (minorSpan.start < cursorMinor) ++cursorMajor;
        cursorMinor = minorSpan.start;
        start = cursorMajor;
        while (start + majorSpan < kMaxAutoPlacedTracks && occupancy.collision({start, start + majorSpan}, minorSpan) >= 0) ++start;
        cursorMajor = start;
      }
      start = capMajor(start, majorSpan);
      item.span[majorIndex] = {start, start + majorSpan};
    } else {
      // Automatic in both axes.
      const int minorSpan = item.lines[minorIndex].spanSize;
      std::pair<int, int>* hint = dense ? &denseHints[{-1, minorSpan, majorSpan}] : nullptr;
      int searchMajor = dense ? hint->first : cursorMajor, searchMinor = dense ? hint->second : cursorMinor;
      while (searchMajor + majorSpan < kMaxAutoPlacedTracks) {
        const int collision = searchMinor + minorSpan > minorCount
                                  ? searchMinor + 1
                                  : occupancy.collision({searchMajor, searchMajor + majorSpan}, {searchMinor, searchMinor + minorSpan});
        if (collision < 0) break;
        searchMinor = collision;
        if (searchMinor + minorSpan > minorCount) {
          ++searchMajor;
          searchMinor = 0;
        }
      }
      searchMajor = capMajor(searchMajor, majorSpan);
      if (searchMinor + minorSpan > minorCount) searchMinor = std::max(0, minorCount - minorSpan);
      if (dense) *hint = {searchMajor, searchMinor};
      else { cursorMajor = searchMajor; cursorMinor = searchMinor; }
      item.span[majorIndex] = {searchMajor, searchMajor + majorSpan};
      item.span[minorIndex] = {searchMinor, searchMinor + minorSpan};
    }
    item.placed[0] = item.placed[1] = true;
    occupancy.add(item.span[majorIndex], item.span[minorIndex]);
  }
  // A subgrid had rows to spare while placing; §9.2 puts what ended up past its explicit grid into its last tracks.
  const auto clampArea = [](GridSpan& s, int tracks) {
    s.start = std::clamp(s.start, 0, std::max(tracks - 1, 0));
    s.end = std::clamp(s.end, s.start + 1, std::max(tracks, s.start + 1));
  };
  result.areas.reserve(list.size());
  for (Item& item : list) {
    if (major.subgridded) clampArea(item.span[majorIndex], major.explicitTracks);
    if (minor.subgridded) clampArea(item.span[minorIndex], minor.explicitTracks);
    majorCount = std::max(majorCount, item.span[majorIndex].end);
    minorCount = std::max(minorCount, item.span[minorIndex].end);
    GridArea area;
    area.columns = item.span[0];
    area.rows = item.span[1];
    result.areas.push_back(area);
  }
  result.trackCount[majorIndex] = major.subgridded ? major.explicitTracks : majorCount;
  result.trackCount[minorIndex] = minor.subgridded ? minor.explicitTracks : minorCount;
  return result;
}

}  // namespace web::layout
