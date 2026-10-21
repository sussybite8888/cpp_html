// ScriptHostImpl: the js implementation of dom::ScriptHost (docs/design/js.md
// §7). Public header: no QuickJS types (no_js.cpp provides the JS-off
// variant, whose scriptingEnabled() is false).
//
// Wave 0 (w0-js-bindings): runClassicScript is real (JS_Eval with the source
// URL and JSEvalOptions.line_num = startLine, exceptions reported); module
// scripts, import maps, event handler attributes and javascript: URLs are
// js-script-execution's.
#pragma once

#include <optional>

#include "dom/document.h"
#include "js/value.h"

namespace web::js {

class Realm;
class Runtime;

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
  std::optional<String> runJavascriptUrl(dom::Document& doc, const String& source) override;
  void documentDetached(dom::Document& doc) override;
  void performMicrotaskCheckpoint() override;
  void reportException(dom::Document& doc, const String& message, const url::URL& url, int line,
                       int column) override;

 private:
  Runtime* runtime_;
  bool enabled_ = true;
};

// Realm-level entry points (workers, tests, html_render --probe), shared by
// ScriptHostImpl. HTML §8.1.4.4 "run a classic script": evaluates `source` as
// a global script of `realm` inside Realm::Scope (a microtask checkpoint runs
// when the execution-context stack empties); an exception is reported
// (muted errors as "Script error.") and the result is not ok.
struct ClassicScriptResult {
  bool ok = false;
  ScriptValue value;         // the completion value when ok
  bool interrupted = false;  // the execution time limit stopped the script (or its microtasks)
};
ClassicScriptResult evaluateClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl,
                                          int startLine, bool mutedErrors = false);
bool runClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl, int startLine,
                      bool mutedErrors = false);

}  // namespace web::js
