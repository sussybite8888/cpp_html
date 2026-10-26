// ScriptHostImpl and classic script evaluation (docs/design/js.md §7, HTML
// §8.1.4). Owner after wave 0: js-script-execution, which adds module
// graphs, import maps, event handler attributes and javascript: URLs; wave 0
// gives those inert neutral answers.
#if CPP_HTML_ENABLE_JS

#include "js/script/script_host.h"

#include <cstdio>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/event_target.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/wrapper.h"
#include "url/url.h"

namespace web::js {

// HTML §8.1.4.4 "run a classic script": prepare to run script (Realm::Scope),
// ScriptEvaluation of the global script, report an abrupt completion, clean
// up after running script (a microtask checkpoint when the stack empties).
namespace {
ClassicScriptResult evaluateInScope(Realm& realm, const String& source, const url::URL& sourceUrl, int startLine,
                                    bool mutedErrors) {
  ClassicScriptResult result;
  JSContext* ctx = context(realm);
  // QuickJS parses UTF-8 and needs a NUL after the input; lone surrogates in
  // the source become U+FFFD (they can only occur in string literals and
  // comments of a well-formed script).
  std::string code = source.toUtf8();
  std::string filename = sourceUrl.isValid() ? sourceUrl.serialize() : std::string("<anonymous>");
  Realm::Scope scope(realm);
  applyPendingRehoming(realm.runtime());
  JSEvalOptions options{};
  options.version = JS_EVAL_OPTIONS_VERSION;
  options.eval_flags = JS_EVAL_TYPE_GLOBAL;
  options.filename = filename.c_str();
  options.line_num = startLine > 0 ? startLine : 1;  // inline scripts report document positions
  JSValue value = JS_Eval2(ctx, code.c_str(), code.size(), &options);
  if (JS_IsException(value)) {
    reportPendingException(ctx, mutedErrors);
    return result;
  }
  result.ok = true;
  result.value = adopt(ctx, value);
  return result;
}
}  // namespace

ClassicScriptResult evaluateClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl,
                                          int startLine, bool mutedErrors) {
  if (!realm.isAlive()) return {};
  Runtime& runtime = realm.runtime();
  runtime.consumeInterrupted();
  ClassicScriptResult result = evaluateInScope(realm, source, sourceUrl, startLine, mutedErrors);
  // The scope's checkpoint has run by now and may have hit the limit too.
  if (Runtime::isLive(&runtime) && !runtime.isShutdown() && runtime.consumeInterrupted()) result.interrupted = true;
  return result;
}

bool runClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl, int startLine,
                      bool mutedErrors) {
  return evaluateClassicScript(realm, source, sourceUrl, startLine, mutedErrors).ok;
}

ScriptHostImpl::ScriptHostImpl(Runtime* runtime) : runtime_(runtime) {}
ScriptHostImpl::~ScriptHostImpl() = default;

bool ScriptHostImpl::scriptingEnabled() const { return enabled_ && runtime_ && !runtime_->isShutdown(); }

bool ScriptHostImpl::runClassicScript(dom::Document& doc, const String& source, const url::URL& sourceUrl,
                                      int startLine, bool mutedErrors) {
  if (!scriptingEnabled()) return false;
  Realm* realm = Realm::forDocument(doc);
  if (!realm) return false;
  return js::runClassicScript(*realm, source, sourceUrl, startLine, mutedErrors);
}

void ScriptHostImpl::fetchModuleGraph(dom::Document& doc, const dom::ModuleSource&, const dom::ModuleFetchOptions&,
                                      std::function<void(RefPtr<dom::ModuleScript>)> ready) {
  // Module graphs are js-script-execution's: report a fetch failure (null)
  // asynchronously, as the contract requires.
  if (!ready) return;
  doc.eventLoop().postTask(TaskSource::Networking, [ready = std::move(ready)] { ready(nullptr); }, &doc.taskGroup());
}

void ScriptHostImpl::evaluateModuleScript(dom::Document&, dom::ModuleScript&) {}

void ScriptHostImpl::registerImportMap(dom::Document&, const String&, const url::URL&) {}

RefPtr<dom::EventListener> ScriptHostImpl::createAttributeEventHandler(dom::Element&, const AtomicString&,
                                                                       const String&, const url::URL&, int) {
  return nullptr;  // lazily compiled handlers: js-script-execution
}

std::optional<String> ScriptHostImpl::runJavascriptUrl(dom::Document&, const String&) { return std::nullopt; }

// ARCHITECTURE.md §6.9: drop the realm roots so the old tree is collectable.
void ScriptHostImpl::documentDetached(dom::Document& doc) {
  if (Realm* realm = Realm::forDocument(doc)) realm->releaseRoots();
}

void ScriptHostImpl::performMicrotaskCheckpoint() {
  if (runtime_ && !runtime_->isShutdown()) runtime_->eventLoop().performMicrotaskCheckpoint();
}

// HTML §8.1.4.6 "report an exception" steps 5-7: fire a cancelable
// ErrorEvent at the global; unless it was cancelled, log the error (stderr,
// Chrome's "Uncaught ..." console line). The "in error reporting mode" flag
// keeps an error thrown by an onerror handler from recursing.
void ScriptHostImpl::reportException(dom::Document& doc, const String& message, const url::URL& url, int line,
                                     int column) {
  static bool inErrorReportingMode = false;
  bool canceled = false;
  Realm* realm = Realm::forDocument(doc);
  auto* target = realm && realm->isAlive() ? dynamic_cast<dom::EventTarget*>(&realm->globalObject()) : nullptr;
  if (target && !inErrorReportingMode) {
    inErrorReportingMode = true;
    dom::ErrorEvent::Init init;
    init.cancelable = true;
    init.message = message;
    init.filename = url.isValid() ? url.toString() : String("");
    init.lineno = line > 0 ? static_cast<unsigned>(line) : 0;
    init.colno = column > 0 ? static_cast<unsigned>(column) : 0;
    // The thrown value (null for muted errors) when js reported it.
    if (JSValueConst error = reportedExceptionValue(); !JS_IsUndefined(error))
      setSlot(init.error, context(*realm), error);
    RefPtr<dom::ErrorEvent> event = makeRef<dom::ErrorEvent>(AtomicString("error"), init);
    RefPtr<dom::EventTarget> keep(target);
    target->dispatchEvent(*event);
    canceled = event->defaultPrevented();
    inErrorReportingMode = false;
  }
  if (!canceled) std::fprintf(stderr, "%s\n", message.toUtf8().c_str());
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
