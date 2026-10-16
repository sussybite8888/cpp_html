// The view transition hook table (docs/design/browser.md §5). Owner after wave 0: browser-core.
#include "browser/view_transition_hooks.h"

namespace web::browser {

namespace {
ViewTransitionHooks& hooks() {
  static auto* h = new ViewTransitionHooks();
  return *h;
}
}  // namespace

void setViewTransitionHooks(ViewTransitionHooks h) { hooks() = std::move(h); }
const ViewTransitionHooks& viewTransitionHooks() { return hooks(); }

}  // namespace web::browser
