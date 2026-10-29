// Module scripts (docs/design/js.md §7, HTML §8.1.5): asynchronous graph
// fetching through the loader, the QuickJS normalizer / loader / import
// attribute hooks, JSON and CSS module scripts, import.meta, and "run a
// module script".
//
// QuickJS resolves (and so loads) every static import while it compiles a
// module, synchronously. The graph is therefore prefetched first: the root,
// then every request the specifier scanner finds, into the realm's module map.
// When nothing is in flight the scanner-known graph is checked (fetch
// failures make the whole fetch fail, a dependency's SyntaxError becomes the
// root's error to rethrow, HTML §8.1.5.4 "fetch the descendants of and link"
// and "find the first parse error"), and only then is the root compiled; the
// loader serves the map.
//
// The loader never fails a request: QuickJS frees a module whose resolution
// fails while modules compiled meanwhile may still point at it (an import
// cycle), so a request that cannot be served (a fetch the scanner missed
// failing, a bad JSON body, an invalid module type, an unresolvable
// specifier) gets a "poisoned" module whose evaluation throws the error.
#if CPP_HTML_ENABLE_JS

#include <cstring>
#include <optional>

#include "base/event_loop.h"
#include "css/om/css_style_sheet.h"
#include "encoding/encoding.h"
#include "js/exceptions.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/integrity.h"
#include "js/script/script_internal.h"
#include "js/script/specifier_scanner.h"
#include "js/state.h"
#include "js/wrapper.h"
#include "loader/resource_loader.h"
#include "url/url.h"

namespace web::js {

namespace {

constexpr char kPoisonPrefix = '\x01';  // normalizer results that carry an error message
constexpr size_t kMaxGraphModules = 10000;

bool isWindowRealm(const Realm& realm) { return realm.globalKind() == Realm::GlobalKind::Window; }

std::string realmKey(const Realm& realm, const std::string& name) {
  return std::to_string(realm.serial()) + " " + name;
}

JSValue takeError(JSContext* ctx) {
  JSValue e = JS_GetException(ctx);
  return JS_IsUninitialized(e) ? JS_NULL : e;
}

JSValue newTypeError(JSContext* ctx, const std::string& message) {
  JS_ThrowTypeError(ctx, "%s", message.c_str());
  return takeError(ctx);
}

// The module type string of a request's attributes (HTML "module type from
// module request"): the "type" attribute, else "javascript-or-wasm".
bool typeAttribute(JSContext* ctx, JSValueConst attributes, std::string& type) {
  if (!JS_IsObject(attributes)) return false;
  JSValue v = JS_GetPropertyStr(ctx, attributes, "type");
  bool has = JS_IsString(v);
  if (has) type = toUtf8ForDisplay(ctx, v);
  if (JS_IsException(v)) JS_FreeValue(ctx, takeError(ctx));
  JS_FreeValue(ctx, v);
  return has;
}

// --- syntax probe ------------------------------------------------------------------------

// Parses `source` as a module in a separate, loader-less runtime: true unless
// that is a SyntaxError (an unresolvable import is fine here).
bool probeModuleSyntax(ExecutionState& st, const std::string& source, const std::string& name) {
  if (!st.probeRuntime) {
    st.probeRuntime = JS_NewRuntime();
    if (!st.probeRuntime) return true;
    JS_SetMemoryLimit(st.probeRuntime, 512u << 20);
    JS_SetMaxStackSize(st.probeRuntime, 4u << 20);
  }
  JS_UpdateStackTop(st.probeRuntime);
  JSContext* pc = JS_NewContextRaw(st.probeRuntime);
  if (!pc) return true;
  JS_AddIntrinsicBaseObjects(pc);     // SyntaxError objects
  JS_AddIntrinsicEval(pc);            // the parser
  JS_AddIntrinsicRegExpCompiler(pc);  // regular expression literals parse
  JSEvalOptions options{};
  options.version = JS_EVAL_OPTIONS_VERSION;
  options.eval_flags = JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY;
  options.filename = name.c_str();
  options.line_num = 1;
  JSValue v = JS_Eval2(pc, source.c_str(), source.size(), &options);
  bool ok = true;
  if (JS_IsException(v)) {
    JSValue e = JS_GetException(pc);
    const char* text = JS_ToCString(pc, e);
    ok = !(text && std::strncmp(text, "SyntaxError", 11) == 0);
    JS_FreeCString(pc, text);
    JS_FreeValue(pc, e);
  } else {
    JS_FreeValue(pc, v);  // the context's module list keeps its own reference
  }
  JS_FreeContext(pc);
  return ok;
}

// --- fetching ----------------------------------------------------------------------------

loader::ResourceRequest moduleRequest(Realm& realm, const std::string& url, const std::string& integrity,
                                      const std::string& referrer, const dom::ModuleFetchOptions& options) {
  loader::ResourceRequest req;
  req.url = url::URL::parse(std::string_view(url));
  req.type = loader::ResourceType::Module;
  req.mode = loader::RequestMode::Cors;  // HTML §8.1.5.3: module scripts are always CORS fetches
  req.credentials = options.credentials;
  req.referrerPolicy = options.referrerPolicy;
  req.referrer = url::URL::parse(std::string_view(referrer));
  req.origin = realm.executionContext().origin();
  req.integrity = integrity;
  return req;
}

// HTML §8.1.5.3 "fetch a single module script", processResponseConsumeBody:
// an ok status, the MIME type the module type requires, the integrity
// metadata, then the UTF-8 decoded body. Deliberate deviation: file: modules
// load (Chrome blocks them as CORS failures unless file access is allowed),
// since the engine's pages and tests are local files.
void acceptResponse(ModuleMap::Entry& e, const loader::Resource* res, const std::string& integrity) {
  e.state = ModuleMap::Entry::State::Failed;
  if (!res || !res->isLoaded()) {
    e.failure = "Failed to fetch module script " + e.url;
    return;
  }
  const loader::ResourceResponse& r = res->response();
  if (r.status != 0 && (r.status < 200 || r.status > 299)) {
    e.failure = "Failed to load module script " + e.url + ": HTTP status " + std::to_string(r.status);
    return;
  }
  const std::string& mime = r.mimeType;
  bool ok = e.moduleType == "json" ? loader::isJSONMimeType(mime)
            : e.moduleType == "css" ? mime == "text/css"
                                    : loader::isJavaScriptMimeType(mime);
  if (!ok) {
    e.failure = "Failed to load module script: Expected a " +
                std::string(e.moduleType == "json" ? "JSON" : e.moduleType == "css" ? "CSS" : "JavaScript") +
                " module script but the server responded with a MIME type of \"" + mime + "\".";
    return;
  }
  if (!integrityMatches(integrity, res->dataSpan())) {
    e.failure = "Failed to find a valid digest in the 'integrity' attribute for resource '" + e.url + "'.";
    return;
  }
  e.source = encoding::utf8Decode(res->dataSpan());
  e.responseURL = r.url.isValid() ? r.url.serialize() : e.url;
  e.state = ModuleMap::Entry::State::Fetched;
  e.failure.clear();
}

}  // namespace

// One asynchronous single-module fetch into a module map entry.
class ModuleFetchClient final : public loader::ResourceClient {
 public:
  ModuleFetchClient(ExecutionState& st, Realm& realm, std::string url, std::string type, std::string integrity)
      : st_(st), realm_(&realm), serial_(realm.serial()), url_(std::move(url)), type_(std::move(type)),
        integrity_(std::move(integrity)) {}
  ~ModuleFetchClient() override {
    if (resource_ && resource_->hasClient(this)) resource_->removeClient(this);
  }
  void start(const loader::ResourceRequest& request) {
    resource_ = realm_->executionContext().fetcher().fetch(request, this);
  }
  void loadFinished(loader::Resource& r) override { complete(&r); }
  void loadFailed(loader::Resource&, loader::LoadError) override { complete(nullptr); }

 private:
  void complete(const loader::Resource* r) {
    if (resource_) resource_->removeClient(this);
    if (Realm* realm = liveRealm(realm_, serial_)) {
      ModuleMap& map = realm->moduleMap();
      if (ModuleMap::Entry* e = map.find(url_, type_); e && e->state == ModuleMap::Entry::State::Fetching) {
        acceptResponse(*e, r, integrity_);
        map.settle(*e);
      }
    }
    // Last: this object goes away.
    ExecutionState& st = st_;
    for (auto it = st.fetches.begin(); it != st.fetches.end(); ++it) {
      if (it->get() == this) {
        std::unique_ptr<ModuleFetchClient, ModuleFetchClientDeleter> self = std::move(*it);
        st.fetches.erase(it);
        return;  // `self` deletes this
      }
    }
  }

  ExecutionState& st_;
  Realm* realm_;
  uint64_t serial_;
  std::string url_, type_, integrity_;
  RefPtr<loader::Resource> resource_;
};

void ModuleFetchClientDeleter::operator()(ModuleFetchClient* client) const { delete client; }

namespace {

// --- module records ----------------------------------------------------------------------

class ModuleScriptImpl final : public dom::ModuleScript {
 public:
  ModuleScriptImpl(Realm& realm, JSModuleDef* record) : realm_(&realm), serial_(realm.serial()), record_(record) {}
  bool hasParseError() const override { return parseError_; }
  const JSValueSlot& errorValue() const override { return error_; }
  void setError(JSContext* ctx, JSValue error) {
    parseError_ = true;
    adoptIntoSlot(error_, ctx, error);
  }
  Realm* realm() const { return liveRealm(realm_, serial_); }
  JSModuleDef* record() const { return record_; }

 private:
  Realm* realm_;
  uint64_t serial_;
  JSModuleDef* record_;
  bool parseError_ = false;
  JSValueSlot error_;
};

int poisonInit(JSContext* ctx, JSModuleDef* m) {
  JS_Throw(ctx, JS_GetModulePrivateValue(ctx, m));
  return -1;
}

int defaultExportInit(JSContext* ctx, JSModuleDef* m) {
  return JS_SetModuleExport(ctx, m, "default", JS_GetModulePrivateValue(ctx, m));
}

// A module whose evaluation throws `error` (taken).
JSModuleDef* poisonedModule(ExecutionState& st, JSContext* ctx, JSValue error) {
  std::string name = "poisoned-module:" + std::to_string(st.nextPoisonId++);
  JSModuleDef* m = JS_NewCModule(ctx, name.c_str(), poisonInit);
  if (!m) {
    JS_FreeValue(ctx, error);
    return nullptr;
  }
  JS_SetModulePrivateValue(ctx, m, error);
  return m;
}

// A synthetic module whose default export is `value` (taken): JSON module
// scripts and CSS module scripts (HTML §8.1.4.2).
JSModuleDef* defaultExportModule(JSContext* ctx, const std::string& name, JSValue value) {
  JSModuleDef* m = JS_NewCModule(ctx, name.c_str(), defaultExportInit);
  if (!m || JS_AddModuleExport(ctx, m, "default") < 0) {
    JS_FreeValue(ctx, value);
    return nullptr;
  }
  JS_SetModulePrivateValue(ctx, m, value);
  return m;
}

// HTML §8.1.6.2 HostGetImportMetaProperties / FinalizeImportMeta:
// import.meta.url and import.meta.resolve(specifier).
JSValue importMetaResolve(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValueConst* data) {
  Realm* realm = realmFor(ctx);
  if (!realm) return JS_ThrowTypeError(ctx, "import.meta.resolve: no realm");
  std::optional<String> specifier = toStringValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
  if (!specifier) return JS_EXCEPTION;
  url::URL base = url::URL::parse(std::string_view(toUtf8ForDisplay(ctx, data[0])));
  std::string error;
  std::optional<std::string> r =
      realm->moduleMap().resolve(specifier->toUtf8(), base, &error, isWindowRealm(*realm));
  if (!r) return JS_ThrowTypeError(ctx, "%s", error.c_str());
  return newStringUtf8(ctx, *r);
}

void finalizeImportMeta(JSContext* ctx, JSModuleDef* m, const std::string& baseURL) {
  JSValue meta = JS_GetImportMeta(ctx, m);
  if (JS_IsException(meta)) {
    JS_FreeValue(ctx, takeError(ctx));
    return;
  }
  JSValue url = newStringUtf8(ctx, baseURL);
  JS_DefinePropertyValueStr(ctx, meta, "url", JS_DupValue(ctx, url), JS_PROP_C_W_E);
  JS_DefinePropertyValueStr(ctx, meta, "resolve", JS_NewCFunctionData(ctx, importMetaResolve, 1, 0, 1, &url),
                            JS_PROP_C_W_E);
  JS_FreeValue(ctx, url);
  JS_FreeValue(ctx, meta);
}

// Compiles a JavaScript module (QuickJS resolves its imports through the
// loader meanwhile). Null with an exception pending on failure.
JSModuleDef* compileJavaScriptModule(JSContext* ctx, const String& source, const std::string& name, int line,
                                     const std::string& baseURL) {
  std::string code = source.toUtf8();
  JSEvalOptions options{};
  options.version = JS_EVAL_OPTIONS_VERSION;
  options.eval_flags = JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY;
  options.filename = name.c_str();
  options.line_num = line > 0 ? line : 1;
  JSValue v = JS_Eval2(ctx, code.c_str(), code.size(), &options);
  if (JS_IsException(v)) return nullptr;
  if (JS_VALUE_GET_TAG(v) != JS_TAG_MODULE) {
    JS_FreeValue(ctx, v);
    JS_ThrowTypeError(ctx, "not a module");
    return nullptr;
  }
  auto* m = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(v));
  JS_FreeValue(ctx, v);  // the context's module list keeps the record
  finalizeImportMeta(ctx, m, baseURL);
  return m;
}

// Fetches `url` synchronously into its entry (the loader's fallback for a
// request the prefetch did not cover, js.md §7).
ModuleMap::Entry& fetchNow(Realm& realm, const std::string& url, const std::string& type, const std::string& referrer) {
  ModuleMap& map = realm.moduleMap();
  ModuleMap::Entry& e = map.ensure(url, type);
  std::string integrity = map.integrityFor(url);
  dom::ModuleFetchOptions options;
  RefPtr<loader::Resource> res =
      realm.executionContext().fetcher().fetchSync(moduleRequest(realm, url, integrity, referrer, options));
  acceptResponse(e, res.get(), integrity);
  map.settle(e);
  return e;
}

// The module record of a fetched entry, created on first use.
JSModuleDef* instantiate(ExecutionState& st, JSContext* ctx, Realm& realm, ModuleMap::Entry& e) {
  if (e.record) return static_cast<JSModuleDef*>(e.record);
  if (e.state != ModuleMap::Entry::State::Fetched)
    return poisonedModule(st, ctx, newTypeError(ctx, e.failure.empty() ? "Failed to fetch module " + e.url : e.failure));
  JSModuleDef* m = nullptr;
  if (e.moduleType == "json") {
    // HTML §8.1.4.2 "create a JSON module script": ParseJSONModule(source).
    std::string text = e.source.toUtf8();
    JSValue value = JS_ParseJSON(ctx, text.c_str(), text.size(), e.url.c_str());
    if (JS_IsException(value)) return poisonedModule(st, ctx, takeError(ctx));
    m = defaultExportModule(ctx, e.url, value);
  } else if (e.moduleType == "css") {
    // "Create a CSS module script": a constructed CSSStyleSheet whose rules
    // are replaced synchronously (replaceSync drops @import rules).
    dom::Document* document = realm.document();
    if (!document) return poisonedModule(st, ctx, newTypeError(ctx, "CSS module scripts need a document"));
    RefPtr<css::CSSStyleSheet> sheet = css::CSSStyleSheet::createConstructed(*document, String::fromUtf8(e.responseURL),
                                                                             String(""), false);
    ExceptionState es;
    sheet->replaceSync(e.source, es);
    if (es.hadException()) return poisonedModule(st, ctx, exceptionToValue(ctx, es));
    JSValue value = toJS(realm, sheet.get());
    if (JS_IsException(value)) return poisonedModule(st, ctx, takeError(ctx));
    m = defaultExportModule(ctx, e.url, value);
  } else {
    // A SyntaxError here fails before any resolution, so no other module
    // points at the freed record.
    m = compileJavaScriptModule(ctx, e.source, e.url, 1, e.responseURL);
    if (!m) return poisonedModule(st, ctx, takeError(ctx));
  }
  if (!m) return poisonedModule(st, ctx, newTypeError(ctx, "out of memory"));
  e.record = m;
  return m;
}

// --- QuickJS hooks -----------------------------------------------------------------------

// HTML §8.1.6.5 HostLoadImportedModule, resolution part: "resolve a module
// specifier" with the referrer's base URL and the global's import map.
char* normalizeModule(JSContext* ctx, const char* baseName, const char* specifier, JSValueConst, void* opaque) {
  auto* st = static_cast<ExecutionState*>(opaque);
  Realm* realm = realmFor(ctx);
  std::string result;
  if (!realm) {
    result = std::string(1, kPoisonPrefix) + "Cannot import a module without a realm";
  } else {
    url::URL base = baseURLForScriptName(st, *realm, baseName ? baseName : "");
    std::string error;
    std::optional<std::string> r = realm->moduleMap().resolve(specifier, base, &error, isWindowRealm(*realm));
    result = r ? *r : std::string(1, kPoisonPrefix) + error;
  }
  return js_strdup(ctx, result.c_str());
}

// HTML §8.1.6.5 HostLoadImportedModule, loading part: serve the module map
// (fetching synchronously what the prefetch missed); never fails, see the
// file comment.
JSModuleDef* loadModule(JSContext* ctx, const char* name, void* opaque, JSValueConst attributes) {
  auto& st = *static_cast<ExecutionState*>(opaque);
  Realm* realm = realmFor(ctx);
  std::string url = name ? name : "";
  if (!realm) return nullptr;
  if (!url.empty() && url[0] == kPoisonPrefix) return poisonedModule(st, ctx, newTypeError(ctx, url.substr(1)));
  std::string typeValue;
  bool hasType = typeAttribute(ctx, attributes, typeValue);
  std::optional<std::string> type = allowedModuleType(hasType, typeValue, isWindowRealm(*realm));
  if (!type) return poisonedModule(st, ctx, newTypeError(ctx, "\"" + typeValue + "\" is not a valid module type."));
  ModuleMap::Entry* e = realm->moduleMap().find(url, *type);
  if (!e || e->state != ModuleMap::Entry::State::Fetched) {
    std::string ref;
    if (JSAtom referrer = JS_GetScriptOrModuleName(ctx, 0); referrer != JS_ATOM_NULL) {
      JSValue v = JS_AtomToValue(ctx, referrer);
      ref = toUtf8ForDisplay(ctx, v);
      JS_FreeValue(ctx, v);
      JS_FreeAtom(ctx, referrer);
    }
    e = &fetchNow(*realm, url, *type, ref.empty() ? realm->executionContext().url().serialize() : ref);
  }
  return instantiate(st, ctx, *realm, *e);
}

// ECMA-262 HostGetSupportedImportAttributes is « "type" »: any other key is
// a SyntaxError (§16.2.1.7.1 / EvaluateImportCall).
int checkImportAttributes(JSContext* ctx, void*, JSValueConst attributes) {
  if (!JS_IsObject(attributes)) return 0;
  JSPropertyEnum* props = nullptr;
  uint32_t count = 0;
  if (JS_GetOwnPropertyNames(ctx, &props, &count, attributes, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) return -1;
  int result = 0;
  for (uint32_t i = 0; i < count && result == 0; ++i) {
    const char* key = JS_AtomToCString(ctx, props[i].atom);
    if (!key || std::strcmp(key, "type") != 0) {
      JS_ThrowSyntaxError(ctx, "Import attribute \"%s\" is not supported", key ? key : "");
      result = -1;
    }
    JS_FreeCString(ctx, key);
  }
  JS_FreePropertyEnum(ctx, props, count);
  return result;
}

// --- graph fetching ----------------------------------------------------------------------

// HTML §8.1.5.4 "fetch a module script graph" / "fetch an inline module
// script graph" and "fetch the descendants of and link a module script".
class GraphFetch final : public RefCounted<GraphFetch> {
 public:
  GraphFetch(ExecutionState&, Realm& realm, dom::Document& doc, const dom::ModuleFetchOptions& options,
             std::function<void(RefPtr<dom::ModuleScript>)> ready)
      : runtime_(&realm.runtime()), realm_(&realm), serial_(realm.serial()), doc_(&doc), options_(options),
        ready_(std::move(ready)) {}  // `st` is looked up again when needed: the host may go away first

  void startExternal(const std::string& url) {
    rootURL_ = url;
    fetch(url, "javascript-or-wasm", options_.integrity.toUtf8(), doc_->url().serialize());
    maybeFinish();
  }

  void startInline(const String& text, const url::URL& baseURL) {
    inline_ = true;
    inlineText_ = text;
    inlineBase_ = baseURL.serialize();
    if (Realm* realm = liveRealm(realm_, serial_))
      if (ExecutionState* st = state()) st->inlineBases[realmKey(*realm, doc_->url().serialize())] = inlineBase_;
    scan(text, inlineBase_, rootRequests_);
    maybeFinish();
  }

 private:
  void fetch(const std::string& url, const std::string& type, const std::string& integrity, const std::string& referrer) {
    Realm* realm = liveRealm(realm_, serial_);
    ExecutionState* st = state();
    if (!realm || !st || visited_.size() >= kMaxGraphModules || !visited_.insert(url + "\n" + type).second) return;
    ModuleMap& map = realm->moduleMap();
    bool fresh = !map.find(url, type);
    ModuleMap::Entry& e = map.ensure(url, type);
    ++pending_;
    if (!fresh && e.state == ModuleMap::Entry::State::Fetched) {
      onSettled(url, type);
      return;
    }
    e.waiters.push_back([self = RefPtr<GraphFetch>(this), url, type] { self->onSettled(url, type); });
    if (fresh || e.state == ModuleMap::Entry::State::Failed) {
      // A failed entry is fetched again (HTML removes failures from the map).
      e.state = ModuleMap::Entry::State::Fetching;
      std::unique_ptr<ModuleFetchClient, ModuleFetchClientDeleter> client(
          new ModuleFetchClient(*st, *realm, url, type, integrity));
      ModuleFetchClient* raw = client.get();
      st->fetches.push_back(std::move(client));
      raw->start(moduleRequest(*realm, url, integrity, referrer, options_));
    }
  }

  // Resolves and fetches the requests of a module's source.
  void scan(const String& source, const std::string& baseURL,
            std::vector<std::pair<std::string, std::string>>& staticRequests) {
    Realm* realm = liveRealm(realm_, serial_);
    if (!realm) return;
    url::URL base = url::URL::parse(std::string_view(baseURL));
    for (const ScannedModuleRequest& r : scanModuleRequests(source.toUtf8())) {
      if (r.otherAttributes) continue;  // a SyntaxError when compiled
      std::optional<std::string> type = allowedModuleType(r.hasType, r.type, isWindowRealm(*realm));
      std::optional<std::string> url = realm->moduleMap().resolve(r.specifier, base, nullptr, false);
      if (!type || !url) continue;  // the loader poisons it
      if (!r.dynamic) staticRequests.emplace_back(*url, *type);
      fetch(*url, *type, realm->moduleMap().integrityFor(*url), baseURL);
    }
  }

  void onSettled(const std::string& url, const std::string& type) {
    Realm* realm = liveRealm(realm_, serial_);
    ModuleMap::Entry* e = realm ? realm->moduleMap().find(url, type) : nullptr;
    if (e && e->state == ModuleMap::Entry::State::Fetched && type == "javascript-or-wasm" && !e->scanned) {
      e->scanned = true;
      std::vector<std::pair<std::string, std::string>> requests;
      scan(e->source, e->responseURL, requests);
      if (ModuleMap::Entry* again = realm->moduleMap().find(url, type)) again->staticRequests = std::move(requests);
    } else if (e && e->state == ModuleMap::Entry::State::Fetched && type == "javascript-or-wasm") {
      std::vector<std::pair<std::string, std::string>> requests = e->staticRequests;
      for (const auto& [u, t] : requests) fetch(u, t, realm->moduleMap().integrityFor(u), e->responseURL);
    }
    --pending_;
    maybeFinish();
  }

  void maybeFinish() {
    if (pending_ > 0 || finished_) return;
    finished_ = true;
    RefPtr<GraphFetch> self(this);
    doc_->eventLoop().postTask(TaskSource::Networking, [self] { self->complete(); }, &doc_->taskGroup());
  }

  // Walks the scanner-known static graph: false on a fetch failure; a
  // SyntaxError found in a dependency becomes `error`.
  bool checkGraph(ExecutionState& st, JSContext* ctx, Realm& realm, const std::vector<std::pair<std::string, std::string>>& requests,
                  std::unordered_set<std::string>& seen, JSValue& error) {
    for (const auto& [url, type] : requests) {
      if (!JS_IsUndefined(error)) return true;
      if (!seen.insert(url + "\n" + type).second) continue;
      ModuleMap::Entry* e = realm.moduleMap().find(url, type);
      if (!e || e->state != ModuleMap::Entry::State::Fetched) return false;
      if (type == "json" && !e->record) {
        std::string text = e->source.toUtf8();
        JSValue v = JS_ParseJSON(ctx, text.c_str(), text.size(), url.c_str());
        if (JS_IsException(v)) error = takeError(ctx);
        JS_FreeValue(ctx, v);
      } else if (type == "javascript-or-wasm" && !e->record) {
        if (e->syntax == 0) e->syntax = probeModuleSyntax(st, e->source.toUtf8(), url) ? 1 : 2;
        if (e->syntax == 2) {
          // The genuine SyntaxError: parsing fails before any resolution, so
          // compiling it alone touches no other module.
          if (!compileJavaScriptModule(ctx, e->source, url, 1, e->responseURL)) error = takeError(ctx);
          continue;
        }
        std::vector<std::pair<std::string, std::string>> next = e->staticRequests;
        if (!checkGraph(st, ctx, realm, next, seen, error)) return false;
      }
    }
    return true;
  }

  void complete() {
    std::function<void(RefPtr<dom::ModuleScript>)> ready = std::move(ready_);
    Realm* realm = liveRealm(realm_, serial_);
    if (!ready) return;
    ExecutionState* st = state();
    if (!realm || !st) return ready(nullptr);
    JSContext* ctx = context(*realm);
    ModuleMap& map = realm->moduleMap();
    ModuleMap::Entry* root = inline_ ? nullptr : map.find(rootURL_, "javascript-or-wasm");
    if (!inline_ && (!root || root->state != ModuleMap::Entry::State::Fetched)) return ready(nullptr);
    std::string name = inline_ ? doc_->url().serialize() : root->url;
    std::string base = inline_ ? inlineBase_ : root->responseURL;
    String source = inline_ ? inlineText_ : root->source;
    // The root's own SyntaxError comes first ("create a JavaScript module
    // script"), then the descendants' fetch failures and parse errors.
    JSValue error = JS_UNDEFINED;
    if (root && root->record) return ready(adoptRef(new ModuleScriptImpl(*realm, static_cast<JSModuleDef*>(root->record))));
    if (probeModuleSyntax(*st, source.toUtf8(), name)) {
      std::unordered_set<std::string> seen;
      if (!checkGraph(*st, ctx, *realm, inline_ ? rootRequests_ : root->staticRequests, seen, error)) {
        JS_FreeValue(ctx, error);
        return ready(nullptr);
      }
    }
    RefPtr<ModuleScriptImpl> script;
    if (!JS_IsUndefined(error)) {
      script = adoptRef(new ModuleScriptImpl(*realm, nullptr));
      script->setError(ctx, error);
      return ready(script);
    }
    JSModuleDef* m = compileJavaScriptModule(ctx, source, name, 1, base);
    script = adoptRef(new ModuleScriptImpl(*realm, m));
    if (!m) {
      script->setError(ctx, takeError(ctx));
    } else if (root) {
      root->record = m;
      root->syntax = 1;
    }
    ready(script);
  }

  ExecutionState* state() const { return Runtime::isLive(runtime_) ? executionStateFor(runtime_) : nullptr; }

  Runtime* runtime_;
  Realm* realm_;
  uint64_t serial_;
  RefPtr<dom::Document> doc_;
  dom::ModuleFetchOptions options_;
  std::function<void(RefPtr<dom::ModuleScript>)> ready_;
  std::unordered_set<std::string> visited_;
  std::vector<std::pair<std::string, std::string>> rootRequests_;
  std::string rootURL_, inlineBase_;
  String inlineText_;
  bool inline_ = false;
  bool finished_ = false;
  int pending_ = 0;
};

JSValue reportEvaluationRejection(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  JSValueConst reason = argc > 0 ? argv[0] : JS_UNDEFINED;
  if (!JS_IsUncatchableError(reason)) reportException(ctx, reason);  // a terminated script reports nothing
  return JS_UNDEFINED;
}

}  // namespace

url::URL baseURLForScriptName(ExecutionState* st, Realm& realm, const std::string& name) {
  if (const ModuleMap::Entry* e = realm.moduleMap().findByURL(name))
    return url::URL::parse(std::string_view(e->responseURL));
  if (st) {
    auto it = st->inlineBases.find(realmKey(realm, name));
    if (it != st->inlineBases.end()) return url::URL::parse(std::string_view(it->second));
  }
  // Inline classic scripts, event handlers and javascript: URLs are named
  // after the document; their base URL is the document's base URL.
  const url::URL& documentURL = realm.executionContext().url();
  if (name.empty() || (documentURL.isValid() && name == documentURL.serialize())) return realm.baseURL();
  url::URL parsed = url::URL::parse(std::string_view(name));
  return parsed.isValid() ? parsed : realm.baseURL();
}

void installModuleLoader(ExecutionState& st) {
  JSRuntime* rt = st.runtime->rawRuntime();
  JS_SetModuleLoaderFunc2(rt, nullptr, loadModule, checkImportAttributes, &st);
  JS_SetModuleNormalizeFunc2(rt, normalizeModule);
}

void uninstallModuleLoader(ExecutionState& st) {
  st.fetches.clear();
  if (st.probeRuntime) JS_FreeRuntime(st.probeRuntime);
  st.probeRuntime = nullptr;
  if (Runtime::isLive(st.runtime) && !st.runtime->isShutdown())
    JS_SetModuleLoaderFunc2(st.runtime->rawRuntime(), nullptr, nullptr, nullptr, nullptr);
}

void fetchModuleGraph(ExecutionState& st, dom::Document& doc, const dom::ModuleSource& source,
                      const dom::ModuleFetchOptions& options, std::function<void(RefPtr<dom::ModuleScript>)> ready) {
  Realm* realm = Realm::forDocument(doc);
  if (!realm || !realm->isAlive()) {
    if (ready)
      doc.eventLoop().postTask(TaskSource::Networking, [ready = std::move(ready)] { ready(nullptr); }, &doc.taskGroup());
    return;
  }
  RefPtr<GraphFetch> graph = adoptRef(new GraphFetch(st, *realm, doc, options, std::move(ready)));
  if (source.url) {
    if (!source.url->isValid()) return graph->startExternal(std::string());  // fails: no such entry
    graph->startExternal(source.url->serialize());
  } else {
    graph->startInline(source.inlineText, source.baseURL.isValid() ? source.baseURL : doc.baseURL());
  }
}

// HTML §8.1.4.4 "run a module script": prepare to run script; a parse error
// is reported; otherwise Evaluate() and report a rejection of its promise.
void evaluateModuleScript(ExecutionState&, dom::ModuleScript& script) {
  auto* impl = dynamic_cast<ModuleScriptImpl*>(&script);
  Realm* realm = impl ? impl->realm() : nullptr;
  if (!realm) return;
  JSContext* ctx = context(*realm);
  Realm::Scope scope(*realm);
  if (impl->hasParseError()) {
    reportException(ctx, raw(impl->errorValue()));
    return;
  }
  if (!impl->record()) return;
  JSValue promise = JS_EvalFunction(ctx, JS_DupValue(ctx, JS_MKPTR(JS_TAG_MODULE, impl->record())));
  if (JS_IsException(promise)) {
    JSValue e = takeError(ctx);
    if (!JS_IsUncatchableError(e)) reportException(ctx, e);
    JS_FreeValue(ctx, e);
    return;
  }
  JSValue onRejected = JS_NewCFunction(ctx, reportEvaluationRejection, "", 1);
  JSValue chained = JS_PromiseThen(ctx, promise, JS_UNDEFINED, onRejected);
  JS_FreeValue(ctx, chained);
  JS_FreeValue(ctx, onRejected);
  JS_FreeValue(ctx, promise);
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
