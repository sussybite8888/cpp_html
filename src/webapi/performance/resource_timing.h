// Resource Timing 2 and Navigation Timing 2 entries made from the loader's records: what browser::Page and
// browser::FrameLoader hand the PerformanceTimeline when a fetch ends or a document is committed.
// Owner: webapi-observers-perf.
#pragma once

#include "loader/fetcher.h"
#include "webapi/performance/performance.h"

namespace web::webapi {

// Whether a fetch gets a PerformanceResourceTiming entry at all: not a navigation (those are the navigation entry), not
// data:, blob:, about: or javascript: URLs, not a cancelled or blocked load.
bool reportsResourceTiming(const loader::Resource& resource);

// Resource Timing 2 §4.1 "mark resource timing": the entry of a finished fetch. `documentOrigin` decides the
// cross-origin restriction of §4.5 (without a Timing-Allow-Origin match the entry keeps only startTime, fetchStart,
// responseEnd, duration, initiatorType and the sizes' zeros).
RefPtr<PerformanceResourceTiming> makeResourceTimingEntry(const PerformanceTimeline&, const loader::ResourceTimingEvent&,
                                                          const std::string& documentOrigin);

// The fields of the navigation entry of a document fetched as `resource`.
ResourceTimingInfo makeNavigationTimingInfo(const PerformanceTimeline&, const loader::Resource&, const loader::ResourceTimingEvent*);

// Records that `document` was committed from a fetch (or that the fetch has since finished): creates or refreshes its
// navigation entry.
void recordNavigationFetch(dom::Document& document, const loader::Resource& resource, NavigationTimingType type);

}  // namespace web::webapi
