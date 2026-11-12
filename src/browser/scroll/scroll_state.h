// The per-scroller state ScrollManager keeps between frames. Not a public header.
#pragma once

#include <optional>

#include "base/ref_counted.h"
#include "browser/scroll/scroll_anchor.h"
#include "browser/scroll/scroll_animation.h"
#include "browser/scroll/scroll_snap.h"
#include "dom/node.h"

namespace web::browser {

struct ScrollerState {
  RefPtr<dom::Node> node;  // the Document for the viewport scroller, else the element
  // The running smooth scroll (programmatic, or the animated part of keyboard and wheel input).
  std::optional<ScrollOffsetAnimation> anim;
  bool animStarted = false;  // its clock has been set by a frame
  bool animUser = false;     // started by input rather than script
  ScrollAnchor anchor;
  // The snap data seen at the last layout, and the areas the scroller is snapped to.
  SnapContainer snap;
  bool snapKnown = false;
  RefPtr<dom::Node> snapTargetX, snapTargetY;
  const void* snapLayout = nullptr;  // the layout the snap data was built from (the root fragment)
  bool deferred = false;             // a frame was asked for once because layout was pending
  // The animation finished; `scrollend` follows one frame later, as in Chrome (the compositor reports the end to the main
  // thread). Loop time, ms; negative: none due.
  double scrollEndDueMs = -1;
  // Scroll offsets changed since the last `scrollend` was queued.
  bool scrolledSinceEnd = false;
  // The layout that was last scanned for snap containers (the viewport scroller's state only).
  const void* scannedLayout = nullptr;
};

}  // namespace web::browser
