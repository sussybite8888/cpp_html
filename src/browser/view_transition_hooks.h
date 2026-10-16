// View transition hooks of "update the rendering" (ARCHITECTURE.md §8.4 steps 12 and 16, docs/design/browser.md
// §5). browser::Page calls them for every fully active document; the view-transitions package installs them from
// registerViewTransitions() (src/browser/view_transition/registration.cpp, empty until that package lands).
// Owner after wave 0: browser-core (the hook table); view-transitions (the registration body).
#pragma once

#include <functional>

namespace web::dom {
class Document;
}

namespace web::browser {

struct ViewTransitionHooks {
  std::function<void(dom::Document&)> performPendingOperations;    // §8.4 step 12
  std::function<void(dom::Document&)> captureState;                // §8.4 step 16 (old/new snapshots, before paint)
  std::function<bool(const dom::Document&)> isRenderingSuppressed;  // during the update callback
};

void setViewTransitionHooks(ViewTransitionHooks hooks);
const ViewTransitionHooks& viewTransitionHooks();

// Installs the view-transition hooks, element/pseudo support and bindings glue. Called by initializeEngine().
void registerViewTransitions();

}  // namespace web::browser
