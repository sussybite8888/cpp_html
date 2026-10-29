// ScriptHostImpl: the js implementation of dom::ScriptHost (docs/design/js.md
// §7). Public header: no QuickJS types (no_js.cpp provides the JS-off
// variant, whose scriptingEnabled() is false).
//
// Classic scripts (JS_Eval with the source URL and JSEvalOptions.line_num =
// startLine), module graphs (module_loader.cpp), import maps, lazily compiled
// event handler content attributes (event_handler.cpp), javascript: URLs,
// uncaught exception reporting (ErrorEvent) and unhandled promise rejections
// (unhandledrejection / rejectionhandled). The host installs, for its
// runtime, the QuickJS module normalizer and loader, the promise rejection
// tracker and the event loop's microtask runner (the runtime's checkpoint,
// then "notify about rejected promises").
#pragma once

#include <optional>

#include "base/ref_counted.h"
#include "dom/document.h"
#include "js/value.h"

namespace web::dom {
class Element;
class ExecutionContext;
}  // namespace web::dom

namespace web::js {

class Realm;
class Runtime;
struct ExecutionState;

class ScriptHostImpl final : public dom::ScriptHost {
 public:
  // `runtime` may be null (scripting disabled, as with JS compiled out).
  explicit ScriptHostImpl(Runtime* runtime);
  ~ScriptHostImpl() override;

  Runtime* runtime() const { return runtime_; }
  // html_render --no-js: scripting off at runtime with JS compiled in.
  void setScriptingEnabled(bool enabled) { enabled_ = enabled; }

  bool scriptingEnabled() const override;
  bool runClassicScript(dom::Document& doc, const String& source, const url::URL& sourceUrl, int startLine,
                        bool mutedErrors) override;
  void fetchModuleGraph(dom::Document& doc, const dom::ModuleSource& source, const dom::ModuleFetchOptions& options,
                        std::function<void(RefPtr<dom::ModuleScript>)> ready) override;
  void evaluateModuleScript(dom::Document& doc, dom::ModuleScript& script) override;
  void registerImportMap(dom::Document& doc, const String& json, const url::URL& baseURL) override;
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element& element, const AtomicString& eventType,
                                                         const String& body, const url::URL& sourceUrl,
                                                         int line) override;
  // `source` is the javascript: URL (its scheme is removed and the rest
  // percent-decoded, HTML §7.4.6.3) or, without the scheme, the script text.
  std::optional<String> runJavascriptUrl(dom::Document& doc, const String& source) override;
  void documentDetached(dom::Document& doc) override;
  void performMicrotaskCheckpoint() override;
  void reportException(dom::Document& doc, const String& message, const url::URL& url, int line,
                       int column) override;

 private:
  Runtime* runtime_;
  bool enabled_ = true;
  [[maybe_unused]] ExecutionState* state_ = nullptr;  // JS on, with a runtime
};

// Realm-level entry points (workers, tests, html_render --probe), shared by
// ScriptHostImpl. HTML §8.1.4.4 "run a classic script": evaluates `source` as
// a global script of `realm` inside Realm::Scope (a microtask checkpoint runs
// when the execution-context stack empties); an exception is reported
// (muted errors as "Script error.") and the result is not ok. A script the
// time limit stopped is `interrupted` and reports nothing.
struct ClassicScriptResult {
  bool ok = false;
  bool interrupted = false;
  ScriptValue value;  // the completion value when ok
};
ClassicScriptResult evaluateClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl,
                                          int startLine, bool mutedErrors = false);
bool runClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl, int startLine,
                      bool mutedErrors = false);

// WebIDL `callback VoidFunction = undefined ()` (manifest js_script.json).
class VoidFunction : public RefCounted<VoidFunction> {
 public:
  ~VoidFunction() override = default;
  virtual void call() = 0;
};
// HTML §8.1.7.2 queueMicrotask(callback): the callback runs as a microtask
// (exceptions are reported).
void queueMicrotask(dom::ExecutionContext& context, RefPtr<VoidFunction> callback);
// HTML §8.1.4.6 reportError(e): report the exception e for the global.
void reportError(dom::ExecutionContext& context, const ScriptValue& error);

// The form owner used for an event handler's scope chain (HTML §8.1.8.1 step
// 3.8). Without a resolver, the form-associated elements' `form` attribute,
// else their nearest form ancestor, is used. Header-only, so code built with
// JavaScript off can install one too.
using FormOwnerResolver = dom::Element* (*)(dom::Element&);
inline FormOwnerResolver& formOwnerResolver() {
  static FormOwnerResolver resolver = nullptr;
  return resolver;
}
inline void setFormOwnerResolver(FormOwnerResolver resolver) { formOwnerResolver() = resolver; }

}  // namespace web::js
