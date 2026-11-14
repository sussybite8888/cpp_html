// Engine initialisation. Owner after wave 0: browser-core.
#include "browser/engine.h"

#include "browser/view_transition_hooks.h"
#include "browser/window.h"
#include "canvas2d/registration.h"
#include "generated/dom/element_names.h"
#include "html/elements/html_element.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/elements/scripting/document_apis.h"
#include "html/mathml/mathml_element.h"
#include "style/types/transforms.h"
#include "svg/registration.h"
#include "unicode/properties.h"

namespace web::browser {

namespace {
bool g_initialized = false;

Window* windowOf(dom::Document& document) {
  dom::EventTarget* target = document.windowEventTarget();
  return target && target->isWindow() ? static_cast<Window*>(target) : nullptr;
}

// document.open(url, name, features): HTML §8.4.1 "return the result of running the window open steps".
dom::EventTarget* openFromDocument(dom::Document& document, const String& url, const String& name, const String& features,
                                   ExceptionState& es) {
  Window* window = windowOf(document);
  return window ? window->open(url, name, features, es) : nullptr;
}

// HTML §6.4.3 for CloseWatcher: "has history-action activation" and its consumption.
bool hasHistoryActionActivation(dom::Document& document) {
  Window* window = windowOf(document);
  return window && window->hasHistoryActionActivation();
}
void consumeHistoryActionActivation(dom::Document& document) {
  if (Window* window = windowOf(document)) window->consumeHistoryActionActivation();
}
}  // namespace

void initializeEngine() {
  if (g_initialized) return;
  g_initialized = true;
  initWellKnownNames();
  unicode::installCaseMappers();
  html::registerHTMLElements();
  html::registerMathMLElements();
  svg::registerSVGModule();
  canvas2d::registerCanvasContexts();
  style::installTransformListParser();   // DOMMatrix(string) (dom cannot depend on css or style)
  registerViewTransitions();
  html::setWindowOpenHook(&openFromDocument);
  html::setHistoryActionActivationQuery(&hasHistoryActionActivation);
  html::setConsumeHistoryActionActivation(&consumeHistoryActionActivation);
}

bool isEngineInitialized() { return g_initialized; }

}  // namespace web::browser
