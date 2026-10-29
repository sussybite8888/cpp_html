// Grid track list helpers (CSS Grid 2 §7.2.3).
#include "style/types/grid.h"

#include <algorithm>

namespace web::style {

GridTrackSize GridTrackSize::breadth(const GridTrackBreadth& b) {
  GridTrackSize s;
  s.kind = Kind::Breadth;
  // §7.2.3: a lone <flex> is minmax(auto, <flex>); any other breadth b is minmax(b, b).
  s.min = b.isFlex() ? GridTrackBreadth() : b;
  s.max = b;
  return s;
}

GridTrackSize GridTrackSize::minmax(const GridTrackBreadth& min, const GridTrackBreadth& max) {
  GridTrackSize s;
  // Chrome (Blink ConsumeGridTrackSize): minmax(auto, <flex>) is the same track as the bare <flex>.
  s.kind = min.kind == GridTrackBreadth::Kind::Auto && max.isFlex() ? Kind::Breadth : Kind::MinMax;
  s.min = min;
  s.max = max;
  return s;
}

GridTrackSize GridTrackSize::fitContent(Length limit) {
  GridTrackSize s;
  s.kind = Kind::FitContent;
  s.min = GridTrackBreadth::keyword(GridTrackBreadth::Kind::Auto);   // §7.2.3.2: fit-content(L) = minmax(auto, max-content) clamped
  s.max = GridTrackBreadth::keyword(GridTrackBreadth::Kind::MaxContent);
  s.fitContentLimit = std::move(limit);
  return s;
}

bool GridTrackEntry::operator==(const GridTrackEntry& o) const {
  if (kind != o.kind) return false;
  switch (kind) {
    case Kind::Track: return size == o.size;
    case Kind::Names: return names == o.names;
    case Kind::Repeat: return repeat == o.repeat || (repeat && o.repeat && *repeat == *o.repeat);
  }
  return false;
}

namespace {

bool entriesHaveAuto(const std::vector<GridTrackEntry>& entries) {
  for (const auto& e : entries)
    if (e.kind == GridTrackEntry::Kind::Repeat && e.repeat && e.repeat->isAuto()) return true;
  return false;
}

size_t countTracks(const std::vector<GridTrackEntry>& entries, size_t depth) {
  size_t n = 0;
  for (const auto& e : entries) {
    if (e.kind == GridTrackEntry::Kind::Track) {
      ++n;
    } else if (e.kind == GridTrackEntry::Kind::Repeat && e.repeat && depth < 8) {
      size_t inner = countTracks(e.repeat->entries, depth + 1);
      n += e.repeat->isAuto() ? inner : inner * static_cast<size_t>(std::max(1, e.repeat->count));
    }
    if (n > static_cast<size_t>(kGridMaxTracks)) return static_cast<size_t>(kGridMaxTracks);
  }
  return n;
}

struct Expander {
  GridTrackSizes* tracks;
  std::vector<std::vector<AtomicString>>* lines;
  size_t autoCount;
  bool subgrid;
  size_t trackCount = 0;
  std::vector<AtomicString> pending;   // names waiting for the next line

  bool full() const {
    return trackCount >= static_cast<size_t>(kGridMaxTracks) || (lines && lines->size() > static_cast<size_t>(kGridMaxTracks));
  }

  // Line i's name set is appended to when two name groups meet without a track between (§7.2.3.2).
  void flushLine() {
    if (lines) lines->push_back(std::move(pending));
    pending.clear();
  }
  void run(const std::vector<GridTrackEntry>& entries, int depth) {
    for (const auto& e : entries) {
      if (full()) return;
      switch (e.kind) {
        case GridTrackEntry::Kind::Names:
          pending.insert(pending.end(), e.names.begin(), e.names.end());
          if (subgrid) flushLine();   // each [..] of a subgrid name list names one line
          break;
        case GridTrackEntry::Kind::Track:
          flushLine();
          if (tracks) tracks->push_back(e.size);
          ++trackCount;
          break;
        case GridTrackEntry::Kind::Repeat:
          if (!e.repeat || depth > 8) break;
          for (size_t i = 0, n = e.repeat->isAuto() ? autoCount : static_cast<size_t>(std::max(1, e.repeat->count));
               i < n; ++i) {
            run(e.repeat->entries, depth + 1);
            if (full()) return;
          }
          break;
      }
    }
  }
};

}  // namespace

bool GridTrackList::hasAutoRepeat() const { return entriesHaveAuto(entries); }

size_t GridTrackList::explicitTrackCount() const { return subgrid ? 0 : countTracks(entries, 0); }

void GridTrackList::expand(size_t autoRepeatCount, GridTrackSizes* tracks,
                           std::vector<std::vector<AtomicString>>* lineNames) const {
  if (tracks) tracks->clear();
  if (lineNames) lineNames->clear();
  Expander ex{tracks, lineNames, std::min<size_t>(autoRepeatCount, kGridMaxTracks), subgrid};
  ex.run(entries, 0);
  if (!subgrid) ex.flushLine();   // the last line (names after the final track)
}

}  // namespace web::style
