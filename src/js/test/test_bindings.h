// js_unit: hand-written wrapper classes over real dom classes (the bindings
// generator is bindings-generator's), and a page-like fixture. Every test
// runs on a 64 MB "engine thread" (ARCHITECTURE.md §6.8) and ends with
// Runtime::shutdown(), whose Release-mode CHECK requires zero live wrappers
// and zero QuickJS objects.
#pragma once

#if CPP_HTML_ENABLE_JS

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/value.h"
#include "js/wrapper.h"

namespace jstest {

void runOnEngineThread(const std::function<void()>& fn);

// The Window stand-in: an EventTarget whose JS form is the realm's global.
class TestWindow final : public web::dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();
};

// An HTMLDivElement stand-in: the most-derived class of the tests' nodes.
class TestDivElement final : public web::dom::Element {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit TestDivElement(web::dom::Document& document);
  ~TestDivElement() override;
  static int destroyed;                    // destructor count
  static std::vector<std::string>* order;      // destruction log (tag names), when set
  static std::vector<std::string>* finalized;  // wrapper finalizer log (tag names), when set
  void traceJS(web::JSTracer& tracer) const override;
  std::string tag;
  web::JSValueSlot stash;  // deliberately NOT reported by traceJS (a realm root)
};

// A Range stand-in: keeps a boundary node's wrapper alive through a
// WrapperRef reported by traceJS (ARCHITECTURE.md §6.4).
class TestRange final : public web::RefCounted<TestRange>, public web::ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  web::WrapperRef<web::dom::Node> start;
  void traceJS(web::JSTracer& tracer) const override { tracer.trace(start); }
  static int destroyed;
  ~TestRange() override { ++destroyed; }
};

// An XMLHttpRequest stand-in (ARCHITECTURE.md §6.5): active while sending;
// its onload handler is a ValueHandle reported by traceJS.
class TestXHR final : public web::RefCounted<TestXHR>, public web::ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return sending; }
  void traceJS(web::JSTracer& tracer) const override { onload.trace(tracer); }
  void send();
  void finish();  // fires onload, then stops being active
  bool sending = false;
  web::js::ValueHandle onload;
  static web::RefPtr<TestXHR> inFlight;  // the "loader" reference
  static int destroyed;
  ~TestXHR() override { ++destroyed; }
};

// Sets every test type's WrapperTypeKey::info (what the generated registry does).
void installTestTypes();
extern const web::js::WrapperTypeInfo kDivType;
extern const web::js::WrapperTypeInfo kElementType;
extern const web::js::WrapperTypeInfo kCollectionType;

// A page: loop, document (with a root <div id=root>), runtime, one Window
// realm with `document`, `root`, `gc()`, `createDiv(tag)`, `createRange()`,
// `XHR`, `record(x)` and the node/event methods of the test types.
struct DomEnv {
  DomEnv();
  ~DomEnv();
  web::EventLoop loop;
  web::RefPtr<web::dom::Document> doc;
  web::RefPtr<TestDivElement> root;
  web::RefPtr<TestWindow> window;
  std::unique_ptr<web::js::Runtime> runtime;
  std::unique_ptr<web::js::Realm> realm;
  std::vector<std::string> log;     // record()
  std::vector<std::string> errors;  // reported exceptions
  JSContext* ctx() const { return web::js::context(*realm); }
  web::js::ScriptValue value(const char* source);
  std::string eval(const char* source);  // ToString of the completion value, "<exception>" on error
  bool truthy(const char* source);
  void gc() { runtime->runGC(); }
  void checkpoint() { loop.performMicrotaskCheckpoint(); }
  static DomEnv* current;
};

}  // namespace jstest

#endif  // CPP_HTML_ENABLE_JS
