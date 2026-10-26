// js::Realm: one JS realm per global (Window or dedicated worker global),
// docs/design/js.md §2, ARCHITECTURE.md §6.3 and §6.9.
//
// Public header: no QuickJS types (no_js.cpp implements it inertly).
//
// Creation follows js.md §2 steps 1-5 (raw context with the explicit
// intrinsic list, the global's prototype chain over the registry's
// prototypes, eager interface installation, the global -> Realm map, the
// virtual-clock Date, no SharedArrayBuffer), then the wave-0 bootstrap
// globals fill the names the registry has not defined (realm.cpp).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace web {
class ScriptWrappable;
}
namespace web::dom {
class Document;
class ExecutionContext;
}  // namespace web::dom
namespace web::url {
class URL;
}

namespace web::js {

class ModuleMap;
class Runtime;
class ScriptValue;
struct WrapperTypeInfo;

class Realm {
 public:
  enum class GlobalKind : uint8_t { Window, DedicatedWorker };

  Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, const WrapperTypeInfo& globalType,
        dom::ExecutionContext& context);
  // Addition: the global's type is read from globalObject.wrapperTypeKey()
  // (filled by the generated registry), else a built-in placeholder Window /
  // DedicatedWorkerGlobalScope type with the EventTarget parent.
  Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, dom::ExecutionContext& context);
  ~Realm();  // only with its Window / WorkerGlobalScope
  Realm(const Realm&) = delete;
  Realm& operator=(const Realm&) = delete;

  Runtime& runtime() const;
  dom::ExecutionContext& executionContext() const;
  GlobalKind globalKind() const;
  ScriptWrappable& globalObject() const;
  const WrapperTypeInfo& globalType() const;
  // False once the runtime has shut down (the context is gone).
  bool isAlive() const;

  // HTML environment settings object.
  dom::Document* document() const;
  const url::URL& baseURL() const;
  const std::string& origin() const;

  // Realm roots: counted, deliberately unreported (ARCHITECTURE.md §6.3).
  void addRoot(ScriptWrappable& object);  // document, location, history, navigator, ...
  void releaseRoots();                    // ScriptHost::documentDetached
  size_t rootCount() const;

  ModuleMap& moduleMap();

  // The realm of the running C function when a binding call is active
  // (BindingCallScope, js/wrapper.h), else the top of the execution-context
  // stack; null when no script runs.
  static Realm* current();
  static Realm* entry();      // bottom of the execution-context stack (js.md §7)
  static Realm* incumbent();  // approximated by entry()
  static Realm* forDocument(dom::Document& document);
  static Realm* relevantFor(const ScriptValue& object);  // realm recorded in the object's WrapperData
  // Addition: the realm whose global's settings object is `context` (the
  // realm of a WindowOrWorkerGlobalScope free function such as
  // structuredClone); null when none exists.
  static Realm* forExecutionContext(dom::ExecutionContext& context);
  // Addition: a serial unique among every Realm of the process (never
  // reused, unlike the address), recorded in WrapperData.
  uint64_t serial() const;
  // Addition: HTML "create and initialize a Document object" when the initial
  // about:blank Window is reused for the navigated-to document: the realm
  // (global, wrappers, roots) stays and its settings object now stands for
  // `document`, so forDocument / forExecutionContext / document() follow.
  // The previous document's entry is dropped (its node wrappers stay in this
  // realm until they are collected).
  void setDocument(dom::Document& document);

  // "Prepare to run script" / "clean up after running script" (HTML §8.1.4.4):
  // pushes the realm on the host execution-context stack; when the stack
  // becomes empty again a microtask checkpoint runs.
  // A realm destroyed while it is on the stack leaves a null entry (its
  // scope still pops exactly one entry; current() / entry() read null).
  class Scope {
   public:
    explicit Scope(Realm& realm);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

   private:
    Runtime* runtime_ = nullptr;
  };
  static size_t executionContextDepth();

  // --- js module only ------------------------------------------------------------
  struct State;
  State& state() const { return *state_; }

 private:
  void create(const WrapperTypeInfo& globalType);
  std::unique_ptr<State> state_;
};

using InterfaceInstaller = void (*)(Realm&);  // generated registry: defines every exposed interface on the global
void setInterfaceInstaller(InterfaceInstaller installer);  // called by web::bindings::initialize()
InterfaceInstaller interfaceInstaller();

}  // namespace web::js
