// Load-performance counters (tools/bench_load.py, html_render --perf-stats): how much style, layout and paint work a
// page load does. One set per thread (perfStats() is thread_local): an engine's counters are those of the thread it
// runs on, read there; reading them changes nothing. Counters are cheap enough to stay on in every build (a few
// increments per restyled element).
#pragma once

#include <cstdint>

namespace web::style {

struct PerfStats {
  // StyleEngine::recalcStyle
  uint64_t recalcs = 0;             // recalcStyle calls that walked the tree
  uint64_t forcedRecalcs = 0;       // of those, forced outside "update the rendering" (script reading style/layout)
  uint64_t elementsRestyled = 0;    // elements whose style the walk resolved
  uint64_t forcedElementsRestyled = 0;
  uint64_t maxRestyledPerForced = 0;
  uint64_t pseudoResolves = 0;      // pseudo-element styles resolved (::before, ::after, ::marker, ...)
  uint64_t pseudoSkipped = 0;       // ::before/::after whose matched rules cannot generate content (no cascade run)
  uint64_t pseudoStylesBuilt = 0;   // pseudo-element styles the cascade built
  uint64_t fontRefreshes = 0;       // styles given a web font load's generation without the cascade
  uint64_t mpcHits = 0, mpcMisses = 0;  // matched properties cache lookups
  // Rules the selector checker ran on (after the bucket and the ancestor filter), and those that matched.
  uint64_t rulesConsidered = 0, rulesMatched = 0;
  double recalcMs = 0;
  // StyleEngine::updateActiveStyleSheets
  uint64_t sheetUpdates = 0;        // active style sheet set updates
  uint64_t ruleSetBuilds = 0;       // tree-scope rule sets built from scratch
  uint64_t ruleSetAppends = 0;      // sheets appended to an existing rule set
  uint64_t rulesIndexed = 0;        // RuleData entries added to any author/user rule set
  uint64_t sheetUpdateFullRestyles = 0;  // updates that restyled the whole document
  double sheetUpdateMs = 0;
  // browser::Frame lifecycle (style above; the rest here)
  uint64_t layouts = 0;
  double layoutTreeMs = 0, layoutMs = 0, prePaintMs = 0, paintMs = 0;
  uint64_t renderingUpdates = 0;
  bool inRenderingUpdate = false;   // set by browser::Page::updateRendering
};

PerfStats& perfStats();
double perfNowMs();  // monotonic wall clock in ms, for the phase timers

// Adds the elapsed time to `slot` when it goes out of scope.
class PerfTimer {
 public:
  explicit PerfTimer(double& slot) : slot_(slot), start_(perfNowMs()) {}
  ~PerfTimer() { slot_ += perfNowMs() - start_; }
  PerfTimer(const PerfTimer&) = delete;
  PerfTimer& operator=(const PerfTimer&) = delete;

 private:
  double& slot_;
  double start_;
};

}  // namespace web::style
