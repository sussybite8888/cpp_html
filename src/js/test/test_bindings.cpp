// js_unit fixture: hand-written bindings for the GC / wrapper tests (see
// test_bindings.h).
#if CPP_HTML_ENABLE_JS

#include "test_bindings.h"

#include <pthread.h>

#include "dom/collections.h"
#include "dom/event.h"
#include "js/binding_support.h"
#include "js/callback.h"
#include "js/exceptions.h"
#include "js/gc.h"
#include "js/script/script_host.h"

using namespace web;
using namespace web::js;

namespace jstest {

int TestDivElement::destroyed = 0;
std::vector<std::string>* TestDivElement::order = nullptr;
std::vector<std::string>* TestDivElement::finalized = nullptr;
int TestRange::destroyed = 0;
int TestXHR::destroyed = 0;
RefPtr<TestXHR> TestXHR::inFlight;
DomEnv* DomEnv::current = nullptr;

void runOnEngineThread(const std::function<void()>& fn) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 64u << 20);
  pthread_t thread;
  auto body = [](void* p) -> void* {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
  };
  pthread_create(&thread, &attr, body, const_cast<std::function<void()>*>(&fn));
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
}

TestDivElement::TestDivElement(dom::Document& document) : dom::Element(document, dom::QualifiedName::html("div")) {}
// The releasing tracer only ever runs as step 1 of the wrapper finalizer.
void TestDivElement::traceJS(JSTracer& tracer) const {
  if (finalized && dynamic_cast<ReleasingTracer*>(&tracer)) finalized->push_back(tag);
  dom::Element::traceJS(tracer);
}

TestDivElement::~TestDivElement() {
  ++destroyed;
  if (order) order->push_back(tag);
}

void TestXHR::send() {
  sending = true;
  inFlight = this;
  notifyPendingActivity(*this);
}

void TestXHR::finish() {
  if (!onload.isEmpty() && DomEnv::current) {
    Realm& realm = *DomEnv::current->realm;
    JSContext* ctx = context(realm);
    Realm::Scope scope(realm);
    JSValue fn = dupSlot(ctx, onload.slot());
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, 0, nullptr);
    if (JS_IsException(r)) reportPendingException(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, fn);
  }
  sending = false;
  inFlight = nullptr;  // the loader lets go
}

namespace {

template <class T>
T* self(JSValueConst thisValue) {
  WrapperData* data = wrapperDataOf(thisValue);
  return data ? dynamic_cast<T*>(data->object) : nullptr;
}

Realm& realmOf(JSContext* ctx) { return *realmFor(ctx); }

void method(JSContext* ctx, JSValueConst proto, const char* name, JSCFunction* fn, int length) {
  JS_DefinePropertyValueStr(ctx, proto, name, JS_NewCFunction(ctx, fn, name, length),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
}

void accessor(JSContext* ctx, JSValueConst proto, const char* name, JSCFunction* get, JSCFunction* set = nullptr) {
  JSAtom atom = JS_NewAtom(ctx, name);
  JSValue g = JS_NewCFunction2(ctx, get, name, 0, JS_CFUNC_generic, 0);
  JSValue s = set ? JS_NewCFunction2(ctx, set, name, 1, JS_CFUNC_generic, 0) : JS_UNDEFINED;
  JS_DefinePropertyGetSet(ctx, proto, atom, g, s, JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE);
  JS_FreeAtom(ctx, atom);
}

JSValue illegal(JSContext* ctx) { return JS_ThrowTypeError(ctx, "Illegal invocation"); }

// --- EventTarget / Node / Element ----------------------------------------------------------

JSValue addEventListenerFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  auto* target = self<dom::EventTarget>(thisValue);
  if (!target || argc < 2) return illegal(ctx);
  ExceptionState es;
  AtomicString type = toAtomicString(ctx, argv[0], es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  RefPtr<JSEventListener> listener = JSEventListener::create(realmOf(ctx), ctx, argv[1]);
  if (listener) target->addEventListener(type, listener);
  return JS_UNDEFINED;
}

// dispatch(type): a C++-created event, as the engine would fire it.
JSValue dispatchFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  auto* target = self<dom::EventTarget>(thisValue);
  if (!target || argc < 1) return illegal(ctx);
  ExceptionState es;
  AtomicString type = toAtomicString(ctx, argv[0], es);
  RefPtr<dom::Event> event = dom::Event::create(type, true, true);
  RefPtr<dom::EventTarget> keep(target);
  target->dispatchEvent(*event);
  return JS_UNDEFINED;
}

JSValue appendChildFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  auto* parent = self<dom::Node>(thisValue);
  ExceptionState es;
  auto* child = argc > 0 ? fromJS<dom::Node>(ctx, argv[0], es) : nullptr;
  if (!parent || !child) return throwIfException(ctx, es) ? JS_EXCEPTION : illegal(ctx);
  parent->appendChild(RefPtr<dom::Node>(child), es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  return JS_DupValue(ctx, argv[0]);
}

JSValue removeChildFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  auto* parent = self<dom::Node>(thisValue);
  ExceptionState es;
  auto* child = argc > 0 ? fromJS<dom::Node>(ctx, argv[0], es) : nullptr;
  if (!parent || !child) return throwIfException(ctx, es) ? JS_EXCEPTION : illegal(ctx);
  RefPtr<dom::Node> keep(child);
  parent->removeChild(*child, es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  return JS_DupValue(ctx, argv[0]);
}

JSValue parentNodeFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* node = self<dom::Node>(thisValue);
  if (!node) return illegal(ctx);
  return toJS(*relevantRealmOf(thisValue), node->parentNode());
}

JSValue firstChildFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* node = self<dom::Node>(thisValue);
  if (!node) return illegal(ctx);
  return toJS(*relevantRealmOf(thisValue), node->firstChild());
}

// Element.children: [SameObject], slot 0 (counted in every Element subtype).
JSValue childrenFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* element = self<dom::Element>(thisValue);
  if (!element) return illegal(ctx);
  return sameObject(
      ctx, thisValue, 0,
      [](JSContext* c, void* data) {
        auto* e = static_cast<dom::Element*>(data);
        return toJS(*realmFor(c), e->children());
      },
      element);
}

JSValue stashFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  auto* div = self<TestDivElement>(thisValue);
  if (!div) return illegal(ctx);
  setSlot(div->stash, ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
  return JS_UNDEFINED;
}

JSValue tagFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* div = self<TestDivElement>(thisValue);
  return div ? JS_NewString(ctx, div->tag.c_str()) : illegal(ctx);
}

// --- Event -----------------------------------------------------------------------------

JSValue eventTargetFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* event = self<dom::Event>(thisValue);
  if (!event) return illegal(ctx);
  return toJS(*relevantRealmOf(thisValue), event->target());
}

// --- HTMLCollection (legacy platform object) -----------------------------------------------

int collectionIndexed(JSContext* ctx, ScriptWrappable& native, uint32_t index, JSValue* out) {
  auto& c = static_cast<dom::HTMLCollection&>(native);
  dom::Element* e = c.item(index);
  if (!e) return 0;
  Realm* realm = relevantRealmOf(JS_MKPTR(JS_TAG_OBJECT, native.wrapperObject()));
  *out = toJS(realm ? *realm : *realmFor(ctx), e);
  return JS_IsException(*out) ? -1 : 1;
}
uint32_t collectionLength(ScriptWrappable& native) { return static_cast<dom::HTMLCollection&>(native).length(); }
int collectionNamed(JSContext* ctx, ScriptWrappable& native, const AtomicString& name, JSValue* out) {
  auto& c = static_cast<dom::HTMLCollection&>(native);
  dom::Element* e = c.namedItem(name);
  if (!e) return 0;
  *out = toJS(*realmFor(ctx), e);
  return 1;
}
std::vector<AtomicString> collectionNames(ScriptWrappable& native) {
  std::vector<AtomicString> out;
  for (const String& s : static_cast<dom::HTMLCollection&>(native).supportedPropertyNames()) out.emplace_back(s);
  return out;
}
const LegacyPlatformObjectOps kCollectionOps{collectionIndexed, collectionLength, nullptr, collectionNamed,
                                             collectionNames,   nullptr,          nullptr, false, true};

JSValue lengthFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* c = self<dom::HTMLCollection>(thisValue);
  return c ? JS_NewUint32(ctx, c->length()) : illegal(ctx);
}

// --- Range / XHR ---------------------------------------------------------------------------

JSValue setStartFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  auto* range = self<TestRange>(thisValue);
  ExceptionState es;
  auto* node = argc > 0 ? fromJS<dom::Node>(ctx, argv[0], es) : nullptr;
  if (!range || !node) return throwIfException(ctx, es) ? JS_EXCEPTION : illegal(ctx);
  range->start = node;
  return JS_UNDEFINED;
}

JSValue startContainerFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* range = self<TestRange>(thisValue);
  return range ? toJS(*relevantRealmOf(thisValue), range->start.get()) : illegal(ctx);
}

JSValue sendFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* xhr = self<TestXHR>(thisValue);
  if (!xhr) return illegal(ctx);
  xhr->send();
  return JS_UNDEFINED;
}

JSValue onloadGetFn(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  auto* xhr = self<TestXHR>(thisValue);
  return xhr ? toJS(ctx, xhr->onload.get()) : illegal(ctx);
}

JSValue onloadSetFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  auto* xhr = self<TestXHR>(thisValue);
  if (!xhr) return illegal(ctx);
  setHandle(xhr->onload, *xhr, ctx, argc > 0 ? argv[0] : JS_UNDEFINED);
  return JS_UNDEFINED;
}

// --- installers ----------------------------------------------------------------------------

void installEventTarget(Realm& realm, JSValue proto) {
  JSContext* ctx = context(realm);
  method(ctx, proto, "addEventListener", addEventListenerFn, 2);
  method(ctx, proto, "dispatch", dispatchFn, 1);
}
void installNode(Realm& realm, JSValue proto) {
  JSContext* ctx = context(realm);
  method(ctx, proto, "appendChild", appendChildFn, 1);
  method(ctx, proto, "removeChild", removeChildFn, 1);
  accessor(ctx, proto, "parentNode", parentNodeFn);
  accessor(ctx, proto, "firstChild", firstChildFn);
}
void installElement(Realm& realm, JSValue proto) { accessor(context(realm), proto, "children", childrenFn); }
void installDiv(Realm& realm, JSValue proto) {
  accessor(context(realm), proto, "tag", tagFn);
  method(context(realm), proto, "stash", stashFn, 1);
}
void installEvent(Realm& realm, JSValue proto) { accessor(context(realm), proto, "target", eventTargetFn); }
void installCollection(Realm& realm, JSValue proto) { accessor(context(realm), proto, "length", lengthFn); }
void installRange(Realm& realm, JSValue proto) {
  JSContext* ctx = context(realm);
  method(ctx, proto, "setStart", setStartFn, 1);
  accessor(ctx, proto, "startContainer", startContainerFn);
}
void installXHR(Realm& realm, JSValue proto) {
  JSContext* ctx = context(realm);
  method(ctx, proto, "send", sendFn, 0);
  accessor(ctx, proto, "onload", onloadGetFn, onloadSetFn);
}

ScriptWrappable* toNativeIdentity(void* p) { return static_cast<ScriptWrappable*>(p); }

}  // namespace

const WrapperTypeInfo kEventTargetType{.interfaceName = "EventTarget",
                                       .installPrototype = installEventTarget,
                                       .toNative = toNativeIdentity,
                                       .exposureMask = kExposedWindow};
const WrapperTypeInfo kNodeType{.interfaceName = "Node",
                                .parent = &kEventTargetType,
                                .installPrototype = installNode,
                                .toNative = toNativeIdentity,
                                .exposureMask = kExposedWindow,
                                .isNode = true};
const WrapperTypeInfo kElementType{.interfaceName = "Element",
                                   .parent = &kNodeType,
                                   .installPrototype = installElement,
                                   .toNative = toNativeIdentity,
                                   .exposureMask = kExposedWindow,
                                   .sameObjectSlotCount = 1,
                                   .isNode = true};
const WrapperTypeInfo kDivType{.interfaceName = "HTMLDivElement",
                               .parent = &kElementType,
                               .installPrototype = installDiv,
                               .toNative = toNativeIdentity,
                               .exposureMask = kExposedWindow,
                               .sameObjectSlotCount = 1,
                               .isNode = true};
const WrapperTypeInfo kDocumentType{.interfaceName = "Document",
                                    .parent = &kNodeType,
                                    .toNative = toNativeIdentity,
                                    .exposureMask = kExposedWindow,
                                    .isNode = true};
const WrapperTypeInfo kEventType{.interfaceName = "Event",
                                 .installPrototype = installEvent,
                                 .toNative = toNativeIdentity,
                                 .exposureMask = kExposedWindow};
const WrapperTypeInfo kCollectionType{.interfaceName = "HTMLCollection",
                                      .installPrototype = installCollection,
                                      .toNative = toNativeIdentity,
                                      .exotic = &LegacyPlatformExotic<kCollectionOps>::methods,
                                      .exposureMask = kExposedWindow,
                                      .isLegacyPlatformObject = true};
const WrapperTypeInfo kRangeType{.interfaceName = "Range",
                                 .installPrototype = installRange,
                                 .toNative = toNativeIdentity,
                                 .exposureMask = kExposedWindow};
const WrapperTypeInfo kXHRType{.interfaceName = "XMLHttpRequest",
                               .parent = &kEventTargetType,
                               .installPrototype = installXHR,
                               .toNative = toNativeIdentity,
                               .exposureMask = kExposedWindow,
                               .isActive = true};
const WrapperTypeInfo kWindowType{.interfaceName = "Window",
                                  .parent = &kEventTargetType,
                                  .toNative = toNativeIdentity,
                                  .exposureMask = kExposedWindow,
                                  .isGlobal = true};

void installTestTypes() {
  dom::EventTarget::kWrapperTypeKey.info = &kEventTargetType;
  dom::Node::kWrapperTypeKey.info = &kNodeType;
  dom::Element::kWrapperTypeKey.info = &kElementType;
  TestDivElement::kWrapperTypeKey.info = &kDivType;
  dom::Document::kWrapperTypeKey.info = &kDocumentType;
  dom::Event::kWrapperTypeKey.info = &kEventType;
  dom::HTMLCollection::kWrapperTypeKey.info = &kCollectionType;
  TestRange::kWrapperTypeKey.info = &kRangeType;
  TestXHR::kWrapperTypeKey.info = &kXHRType;
  TestWindow::kWrapperTypeKey.info = &kWindowType;
}

namespace {

JSValue gcFn(JSContext*, JSValueConst, int, JSValueConst*) {
  if (DomEnv::current) DomEnv::current->gc();
  return JS_UNDEFINED;
}

JSValue recordFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  if (DomEnv::current) DomEnv::current->log.push_back(argc > 0 ? toUtf8ForDisplay(ctx, argv[0]) : std::string());
  return JS_UNDEFINED;
}

JSValue createDivFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  RefPtr<TestDivElement> div = adoptRef(new TestDivElement(*DomEnv::current->doc));
  if (argc > 0) div->tag = toUtf8ForDisplay(ctx, argv[0]);
  return toJS(realmOf(ctx), div.get());
}

JSValue createRangeFn(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  return toJS(realmOf(ctx), adoptRef(new TestRange()).get());
}

JSValue createXHRFn(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  return toJS(realmOf(ctx), adoptRef(new TestXHR()).get());
}

void exceptionSink(const ExceptionDetails& details, void* data) {
  static_cast<DomEnv*>(data)->errors.push_back(details.message.toUtf8());
}

}  // namespace

DomEnv::DomEnv() {
  installTestTypes();
  current = this;
  doc = dom::Document::createHTML();
  root = adoptRef(new TestDivElement(*doc));
  root->tag = "root";
  ExceptionState es;
  doc->appendChild(root, es);
  window = makeRef<TestWindow>();
  runtime = std::make_unique<Runtime>(loop);
  realm = std::make_unique<Realm>(*runtime, Realm::GlobalKind::Window, *window, kWindowType,
                                  static_cast<dom::ExecutionContext&>(*doc));
  setExceptionObserver(exceptionSink, this);
  realm->addRoot(*doc);  // the document wrapper is a realm root (ARCHITECTURE.md §6.3)
  JSContext* c = ctx();
  JSValueConst g = global(*realm);
  JS_SetPropertyStr(c, g, "document", toJS(*realm, doc.get()));
  JS_SetPropertyStr(c, g, "root", toJS(*realm, root.get()));
  JS_SetPropertyStr(c, g, "gc", JS_NewCFunction(c, gcFn, "gc", 0));
  JS_SetPropertyStr(c, g, "record", JS_NewCFunction(c, recordFn, "record", 1));
  JS_SetPropertyStr(c, g, "createDiv", JS_NewCFunction(c, createDivFn, "createDiv", 1));
  JS_SetPropertyStr(c, g, "createRange", JS_NewCFunction(c, createRangeFn, "createRange", 0));
  JS_SetPropertyStr(c, g, "XHR", JS_NewCFunction(c, createXHRFn, "XHR", 0));
}

DomEnv::~DomEnv() {
  setExceptionObserver(nullptr, nullptr);
  TestXHR::inFlight = nullptr;
  realm.reset();
  runtime->shutdown();  // CHECKs zero wrappers and zero QuickJS objects (Release too)
  current = nullptr;
}

ScriptValue DomEnv::value(const char* source) {
  ClassicScriptResult r = evaluateClassicScript(*realm, String::fromUtf8(source), doc->url(), 1);
  return r.ok ? r.value : ScriptValue();
}

std::string DomEnv::eval(const char* source) {
  ClassicScriptResult r = evaluateClassicScript(*realm, String::fromUtf8(source), doc->url(), 1);
  if (!r.ok) return "<exception>";
  return toUtf8ForDisplay(ctx(), raw(r.value));
}

bool DomEnv::truthy(const char* source) { return eval(source) == "true"; }

}  // namespace jstest

#endif  // CPP_HTML_ENABLE_JS
