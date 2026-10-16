// web::bindings::initialize() (docs/design/js.md §1). Owner after wave 0:
// bindings-generator.
#include "bindings/bindings.h"

#include "generated/bindings/registry.h"
#include "js/realm.h"

namespace web::bindings {

namespace {
bool g_initialized = false;
}

void initialize() {
  if (g_initialized) return;
  g_initialized = true;
  registerWrapperTypes();
  js::setInterfaceInstaller(&installAll);
}

bool isInitialized() { return g_initialized; }

}  // namespace web::bindings
