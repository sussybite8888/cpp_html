// Engine initialisation. Owner after wave 0: browser-core.
#include "browser/engine.h"

#include "browser/view_transition_hooks.h"
#include "canvas2d/registration.h"
#include "generated/dom/element_names.h"
#include "html/elements/html_element.h"
#include "html/mathml/mathml_element.h"
#include "svg/registration.h"
#include "unicode/properties.h"

namespace web::browser {

namespace {
bool g_initialized = false;
}

void initializeEngine() {
  if (g_initialized) return;
  g_initialized = true;
  initWellKnownNames();
  unicode::installCaseMappers();
  html::registerHTMLElements();
  html::registerMathMLElements();
  svg::registerSVGModule();
  canvas2d::registerCanvasContexts();
  registerViewTransitions();
}

bool isEngineInitialized() { return g_initialized; }

}  // namespace web::browser
