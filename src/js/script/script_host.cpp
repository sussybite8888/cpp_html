// ScriptHostImpl and classic script evaluation (docs/design/js.md §7, HTML
// §8.1.4): classic scripts, the module entry points (module_loader.cpp),
// import maps, event handler attributes (event_handler.cpp), javascript:
// URLs, exception reporting, promise rejection tracking, queueMicrotask and
// reportError.
#if CPP_HTML_ENABLE_JS

#include "js/script/script_host.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#include "base/event_loop.h"
#include "base/log.h"
#include "dom/document.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/event_target.h"
#include "dom/events/ui_events.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_internal.h"
#include "js/state.h"
#include "js/wrapper.h"
#include "url/url.h"

namespace web::js {

namespace {

std::unordered_map<const Runtime*, ExecutionState*>& states() {
  static auto* map = new std::unordered_map<const Runtime*, ExecutionState*>();
  return *map;
}

dom::EventTarget* globalTarget(Realm& realm) { return dynamic_cast<dom::EventTarget*>(&realm.globalObject()); }

// --- promise rejection tracking (HTML §8.1.6.4, §8.1.7.? "notify about rejected promises") ---

// The mark on a promise: 1 while its unhandledrejection notification is
// pending, 2 while it is in the outstanding rejected promises weak set, 0
// when it was handled meanwhile (absent otherwise).
int rejectionMark(ExecutionState& st, JSContext* ctx, JSValueConst promise) {
  JSValue v = JS_GetProperty(ctx, promise, st.rejectionMark);
  int mark = JS_IsNumber(v) ? JS_VALUE_GET_INT(v) : -1;
  if (JS_IsException(v)) JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, v);
  return mark;
}

void setRejectionMark(ExecutionState& st, JSContext* ctx, JSValueConst promise, int mark) {
  if (mark < 0)
    JS_DeleteProperty(ctx, promise, st.rejectionMark, 0);
  else
    JS_DefinePropertyValue(ctx, promise, st.rejectionMark, JS_NewInt32(ctx, mark),
                           JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
  if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
}

// Fires a PromiseRejectionEvent at the realm's global; true unless canceled.
bool firePromiseRejectionEvent(Realm& realm, const char* type, const ScriptValue& promise, bool cancelable) {
  dom::EventTarget* target = globalTarget(realm);
  if (!target) return true;
  JSContext* ctx = context(realm);
  dom::PromiseRejectionEvent::Init init;
  init.cancelable = cancelable;
  setSlot(init.promise, ctx, raw(promise));
  adoptIntoSlot(init.reason, ctx, JS_PromiseResult(ctx, raw(promise)));
  RefPtr<dom::PromiseRejectionEvent> event = makeRef<dom::PromiseRejectionEvent>(AtomicString(type), init);
  RefPtr<dom::EventTarget> keep(target);
  target->dispatchEvent(*event);
  return !event->defaultPrevented();
}

void rejectionTracker(JSContext* ctx, JSValueConst promise, JSValueConst, bool isHandled, void* opaque) {
  auto& st = *static_cast<ExecutionState*>(opaque);
  // Step 1: rejections inside a script with muted errors are not reported.
  if (!st.mutedScripts.empty() && st.mutedScripts.back()) return;
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive() || st.runtime->isShutdown()) return;
  if (!isHandled) {  // operation "reject"
    st.aboutToBeNotified.push_back({realm, realm->serial(), copyValue(ctx, promise)});
    return;
  }
  // Operation "handle".
  auto it = std::find_if(st.aboutToBeNotified.begin(), st.aboutToBeNotified.end(), [&](const auto& p) {
    return JS_VALUE_GET_PTR(raw(p.promise)) == JS_VALUE_GET_PTR(promise);
  });
  if (it != st.aboutToBeNotified.end()) {
    st.aboutToBeNotified.erase(it);
    return;
  }
  int mark = rejectionMark(st, ctx, promise);
  if (mark == 1) setRejectionMark(st, ctx, promise, 0);
  if (mark != 2) return;
  setRejectionMark(st, ctx, promise, -1);
  // Queue a global task to fire rejectionhandled.
  ScriptValue p = copyValue(ctx, promise);
  Realm* r = realm;
  uint64_t serial = realm->serial();
  dom::ExecutionContext& ec = realm->executionContext();
  ec.eventLoop().postTask(
      TaskSource::DOMManipulation,
      [r, serial, p] {
        if (Realm* live = liveRealm(r, serial)) firePromiseRejectionEvent(*live, "rejectionhandled", p, false);
      },
      &ec.taskGroup());
}

// "Notify about rejected promises" for every global, at the end of each
// microtask checkpoint.
void notifyRejectedPromises(ExecutionState& st) {
  if (st.aboutToBeNotified.empty() || st.runtime->isShutdown()) return;
  std::vector<ExecutionState::PendingRejection> list;
  list.swap(st.aboutToBeNotified);
  while (!list.empty()) {
    Realm* realm = list.front().realm;
    uint64_t serial = list.front().serial;
    std::vector<ScriptValue> promises;
    for (auto& p : list)
      if (p.realm == realm && p.serial == serial) promises.push_back(p.promise);
    std::erase_if(list, [&](const auto& p) { return p.realm == realm && p.serial == serial; });
    Realm* live = liveRealm(realm, serial);
    if (!live) continue;
    JSContext* ctx = context(*live);
    for (const ScriptValue& p : promises) setRejectionMark(st, ctx, raw(p), 1);
    ExecutionState* state = &st;
    dom::ExecutionContext& ec = live->executionContext();
    ec.eventLoop().postTask(
        TaskSource::DOMManipulation,
        [state, realm, serial, promises] {
          Realm* r = liveRealm(realm, serial);
          if (!r || executionStateFor(&r->runtime()) != state) return;
          JSContext* c = context(*r);
          for (const ScriptValue& p : promises) {
            if (rejectionMark(*state, c, raw(p)) != 1) {  // handled meanwhile
              setRejectionMark(*state, c, raw(p), -1);
              continue;
            }
            if (firePromiseRejectionEvent(*r, "unhandledrejection", p, true)) {
              JSValue reason = JS_PromiseResult(c, raw(p));
              std::fprintf(stderr, "Uncaught (in promise) %s\n", toUtf8ForDisplay(c, reason).c_str());
              JS_FreeValue(c, reason);
            }
            // Still unhandled: into the outstanding rejected promises set.
            setRejectionMark(*state, c, raw(p), rejectionMark(*state, c, raw(p)) == 1 ? 2 : -1);
          }
        },
        &ec.taskGroup());
  }
}

}  // namespace

ExecutionState* executionStateFor(Runtime* runtime) {
  auto it = states().find(runtime);
  return it == states().end() ? nullptr : it->second;
}

// HTML §8.1.4.4 "run a classic script": prepare to run script (Realm::Scope),
// ScriptEvaluation of the global script, report an abrupt completion, clean
// up after running script (a microtask checkpoint when the stack empties).
ClassicScriptResult evaluateClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl,
                                          int startLine, bool mutedErrors) {
  ClassicScriptResult result;
  if (!realm.isAlive()) return result;
  JSContext* ctx = context(realm);
  // QuickJS parses UTF-8 and needs a NUL after the input; lone surrogates in
  // the source become U+FFFD (they can only occur in string literals and
  // comments of a well-formed script).
  std::string code = source.toUtf8();
  std::string filename = sourceUrl.isValid() ? sourceUrl.serialize() : std::string("<anonymous>");
  ExecutionState* st = executionStateFor(&realm.runtime());
  Realm::Scope scope(realm);
  applyPendingRehoming(realm.runtime());
  JSEvalOptions options{};
  options.version = JS_EVAL_OPTIONS_VERSION;
  options.eval_flags = JS_EVAL_TYPE_GLOBAL;
  options.filename = filename.c_str();
  options.line_num = startLine > 0 ? startLine : 1;  // inline scripts report document positions
  if (st) st->mutedScripts.push_back(mutedErrors);
  JSValue value = JS_Eval2(ctx, code.c_str(), code.size(), &options);
  if (st) st->mutedScripts.pop_back();
  if (JS_IsException(value)) {
    JSValue exception = JS_GetException(ctx);
    if (JS_IsUncatchableError(exception)) {
      // ARCHITECTURE.md §6.8: the time limit terminated the script; that is
      // not an exception, so no error event fires.
      result.interrupted = true;
      LOG(Error) << "js: " << filename << " exceeded the script time limit and was terminated";
    } else {
      reportException(ctx, exception, mutedErrors);
    }
    JS_FreeValue(ctx, exception);
    return result;
  }
  result.ok = true;
  result.value = adopt(ctx, value);
  return result;
}

bool runClassicScript(Realm& realm, const String& source, const url::URL& sourceUrl, int startLine,
                      bool mutedErrors) {
  return evaluateClassicScript(realm, source, sourceUrl, startLine, mutedErrors).ok;
}

ScriptHostImpl::ScriptHostImpl(Runtime* runtime) : runtime_(runtime) {
  if (!runtime_ || runtime_->isShutdown()) return;
  state_ = new ExecutionState();
  state_->runtime = runtime_;
  state_->host = this;
  states()[runtime_] = state_;
  JSRuntime* rt = runtime_->rawRuntime();
  JSValue symbol = JS_NewPrivateSymbol(runtime_->utilityContext(), "rejection");
  state_->rejectionMark = JS_ValueToAtom(runtime_->utilityContext(), symbol);
  JS_FreeValue(runtime_->utilityContext(), symbol);
  JS_SetHostPromiseRejectionTracker(rt, rejectionTracker, state_);
  installModuleLoader(*state_);
  // HTML §8.1.7.4 "perform a microtask checkpoint": the runtime drains the
  // jobs (C++ microtasks included), then rejected promises are notified.
  ExecutionState* st = state_;
  runtime_->eventLoop().setMicrotaskRunner([st] {
    if (st->inCheckpoint) return;
    st->inCheckpoint = true;
    st->runtime->performMicrotaskCheckpoint();
    notifyRejectedPromises(*st);
    st->inCheckpoint = false;
  });
}

ScriptHostImpl::~ScriptHostImpl() {
  if (!state_) return;
  auto it = states().find(runtime_);
  if (it != states().end() && it->second == state_) states().erase(it);
  uninstallModuleLoader(*state_);
  if (Runtime::isLive(runtime_) && !runtime_->isShutdown()) {
    JSRuntime* rt = runtime_->rawRuntime();
    JS_SetHostPromiseRejectionTracker(rt, nullptr, nullptr);
    JS_FreeAtomRT(rt, state_->rejectionMark);
    Runtime* r = runtime_;
    runtime_->eventLoop().setMicrotaskRunner([r] { r->performMicrotaskCheckpoint(); });
  }
  delete state_;
}

bool ScriptHostImpl::scriptingEnabled() const { return enabled_ && runtime_ && !runtime_->isShutdown(); }

bool ScriptHostImpl::runClassicScript(dom::Document& doc, const String& source, const url::URL& sourceUrl,
                                      int startLine, bool mutedErrors) {
  if (!scriptingEnabled()) return false;
  Realm* realm = Realm::forDocument(doc);
  if (!realm) return false;
  return js::runClassicScript(*realm, source, sourceUrl, startLine, mutedErrors);
}

void ScriptHostImpl::fetchModuleGraph(dom::Document& doc, const dom::ModuleSource& source,
                                      const dom::ModuleFetchOptions& options,
                                      std::function<void(RefPtr<dom::ModuleScript>)> ready) {
  if (!scriptingEnabled() || !state_) {
    // A fetch failure (null), asynchronously, as the contract requires.
    if (ready)
      doc.eventLoop().postTask(TaskSource::Networking, [ready = std::move(ready)] { ready(nullptr); }, &doc.taskGroup());
    return;
  }
  js::fetchModuleGraph(*state_, doc, source, options, std::move(ready));
}

void ScriptHostImpl::evaluateModuleScript(dom::Document&, dom::ModuleScript& script) {
  if (scriptingEnabled() && state_) js::evaluateModuleScript(*state_, script);
}

// HTML §8.1.5.6 "register an import map": parse (an error is reported at
// the global, the "error to rethrow"), then merge into the global's map.
void ScriptHostImpl::registerImportMap(dom::Document& doc, const String& json, const url::URL& baseURL) {
  if (!scriptingEnabled()) return;
  Realm* realm = Realm::forDocument(doc);
  if (!realm || !realm->isAlive()) return;
  JSContext* ctx = context(*realm);
  Realm::Scope scope(*realm);
  ImportMap map;
  if (!parseImportMapString(ctx, json, baseURL.isValid() ? baseURL : doc.baseURL(), map)) {
    reportPendingException(ctx);
    return;
  }
  realm->moduleMap().mergeImportMap(map);
}

RefPtr<dom::EventListener> ScriptHostImpl::createAttributeEventHandler(dom::Element& element, const AtomicString& type,
                                                                       const String& body, const url::URL& sourceUrl,
                                                                       int line) {
  if (!runtime_) return nullptr;
  return createLazyEventHandler(element, type, body, sourceUrl, line);
}

// HTML §7.4.6.3 "evaluate a javascript: URL" steps 2-8: the script source
// is the percent-decoded URL after "javascript:", run as a classic script
// with the document's base URL; a String completion value is the result.
std::optional<String> ScriptHostImpl::runJavascriptUrl(dom::Document& doc, const String& source) {
  if (!scriptingEnabled()) return std::nullopt;
  Realm* realm = Realm::forDocument(doc);
  if (!realm || !realm->isAlive()) return std::nullopt;
  String script = source;
  if (source.startsWithIgnoringASCIICase(u"javascript:"))
    script = url::percentDecodeToString(source.substring(11).toUtf8());
  ClassicScriptResult r = evaluateClassicScript(*realm, script, doc.url(), 1, false);
  if (!r.ok || !JS_IsString(raw(r.value))) return std::nullopt;
  return toStringValue(context(*realm), raw(r.value));
}

// ARCHITECTURE.md §6.9: drop the realm roots so the old tree is collectable.
void ScriptHostImpl::documentDetached(dom::Document& doc) {
  if (Realm* realm = Realm::forDocument(doc)) {
    if (state_)
      std::erase_if(state_->inlineBases, [&](const auto& e) {
        return e.first.rfind(std::to_string(realm->serial()) + " ", 0) == 0;
      });
    realm->releaseRoots();
  }
}

void ScriptHostImpl::performMicrotaskCheckpoint() {
  if (runtime_ && !runtime_->isShutdown()) runtime_->eventLoop().performMicrotaskCheckpoint();
}

// HTML §8.1.4.6 "report an exception" steps 5-7: unless the global is in
// error reporting mode, fire a cancelable ErrorEvent (message, filename,
// lineno, colno, error) at it; unless that was cancelled, log the error
// (stderr, Chrome's "Uncaught ..." console line).
void ScriptHostImpl::reportException(dom::Document& doc, const String& message, const url::URL& url, int line,
                                     int column) {
  static std::unordered_set<uint64_t> fallbackMode;
  std::unordered_set<uint64_t>& reportingMode = state_ ? state_->errorReportingMode : fallbackMode;
  bool canceled = false;
  Realm* realm = Realm::forDocument(doc);
  dom::EventTarget* target = realm && realm->isAlive() ? globalTarget(*realm) : nullptr;
  if (target && reportingMode.insert(realm->serial()).second) {
    uint64_t serial = realm->serial();
    dom::ErrorEvent::Init init;
    init.cancelable = true;
    init.message = message;
    init.filename = url.isValid() ? url.toString() : String("");
    init.lineno = line > 0 ? static_cast<unsigned>(line) : 0;
    init.colno = column > 0 ? static_cast<unsigned>(column) : 0;
    if (JSValueConst e = reportedExceptionValue(); !JS_IsUndefined(e)) setSlot(init.error, context(*realm), e);
    RefPtr<dom::ErrorEvent> event = makeRef<dom::ErrorEvent>(AtomicString("error"), init);
    RefPtr<dom::EventTarget> keep(target);
    target->dispatchEvent(*event);
    canceled = event->defaultPrevented();
    reportingMode.erase(serial);
  }
  if (!canceled) std::fprintf(stderr, "%s\n", message.toUtf8().c_str());
}

void queueMicrotask(dom::ExecutionContext& context, RefPtr<VoidFunction> callback) {
  if (!callback) return;
  context.eventLoop().queueMicrotask([callback] { callback->call(); });
}

void reportError(dom::ExecutionContext& context, const ScriptValue& error) {
  Realm* realm = Realm::forExecutionContext(context);
  if (!realm || !realm->isAlive()) return;
  reportException(js::context(*realm), raw(error));
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
