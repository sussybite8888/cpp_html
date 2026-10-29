// Internal state and entry points shared by the script/ sources (docs/design/
// js.md §7). QuickJS types: included only by src/js (and src/bindings).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dom/document.h"
#include "js/quickjs_interop.h"
#include "js/script/module_map.h"
#include "js/script/script_host.h"

namespace web::js {

class ModuleFetchClient;
struct ModuleFetchClientDeleter {
  void operator()(ModuleFetchClient* client) const;  // module_loader.cpp
};

// Per-runtime script execution state, owned by the runtime's ScriptHostImpl.
struct ExecutionState {
  Runtime* runtime = nullptr;
  ScriptHostImpl* host = nullptr;

  // HTML §8.1.6.4 HostPromiseRejectionTracker: the about-to-be-notified
  // rejected promises (per global) and, as a private-symbol mark on the
  // promise itself, membership of the outstanding rejected promises weak set.
  struct PendingRejection {
    Realm* realm;
    uint64_t serial;
    ScriptValue promise;
  };
  std::vector<PendingRejection> aboutToBeNotified;
  JSAtom rejectionMark = 0;
  bool inCheckpoint = false;
  // Muted-errors flag of each running classic script (rejections of muted
  // scripts are not tracked).
  std::vector<bool> mutedScripts;
  // HTML §8.1.4.6 "in error reporting mode", per global (realm serial).
  std::unordered_set<uint64_t> errorReportingMode;

  // Modules: a parse-only runtime for syntax probes, the in-flight fetches,
  // the base URLs of inline module scripts ("<serial> <name>" -> base URL)
  // and the counter that keeps poisoned module names unique.
  JSRuntime* probeRuntime = nullptr;
  std::vector<std::unique_ptr<ModuleFetchClient, ModuleFetchClientDeleter>> fetches;
  std::unordered_map<std::string, std::string> inlineBases;
  uint64_t nextPoisonId = 1;
};

// The state of the ScriptHostImpl serving `runtime` (null when none).
ExecutionState* executionStateFor(Runtime* runtime);

// --- module_loader.cpp -----------------------------------------------------------------
void installModuleLoader(ExecutionState& state);
void uninstallModuleLoader(ExecutionState& state);
void fetchModuleGraph(ExecutionState& state, dom::Document& document, const dom::ModuleSource& source,
                      const dom::ModuleFetchOptions& options, std::function<void(RefPtr<dom::ModuleScript>)> ready);
void evaluateModuleScript(ExecutionState& state, dom::ModuleScript& script);
// The base URL a script or module named `name` resolves specifiers against
// (HTML "the script's base URL"; for inline scripts the document's base URL).
url::URL baseURLForScriptName(ExecutionState* state, Realm& realm, const std::string& name);

// --- import_map.cpp --------------------------------------------------------------------
// HTML §8.1.5.6.1 "parse an import map string" with JSON.parse semantics;
// false with an exception pending in `ctx` (SyntaxError, TypeError).
bool parseImportMapString(JSContext* ctx, const String& input, const url::URL& baseURL, ImportMap& out);

// --- event_handler.cpp -----------------------------------------------------------------
RefPtr<dom::EventListener> createLazyEventHandler(dom::Element& element, const AtomicString& eventType,
                                                  const String& body, const url::URL& sourceURL, int line);
// HTML §8.1.8.1 "getting the current value of the event handler" for the IDL
// attribute getter: compiles a lazy content-attribute handler first; the
// handler's function (new reference) or null.
JSValue eventHandlerValue(JSContext* ctx, dom::EventListener* listener);

}  // namespace web::js
