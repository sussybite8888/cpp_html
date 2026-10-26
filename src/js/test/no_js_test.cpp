// js_unit (JS off, docs/design/js.md §9): the inert public API links and
// behaves as "scripting disabled"; structured clone works for C++ callers.
#if !CPP_HTML_ENABLE_JS

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/document.h"
#include "framework/test.h"
#include "js/console.h"
#include "js/promise_bridge.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "js/structured_clone.h"
#include "js/value.h"

using namespace web;
using namespace web::js;

namespace {
class NoJsGlobal final : public RefCounted<NoJsGlobal>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();
};
}  // namespace

TEST(NoJs, ScriptingDisabled) {
  EventLoop loop;
  Runtime runtime(loop);
  ScriptHostImpl host(&runtime);
  EXPECT_FALSE(host.scriptingEnabled());
  EXPECT_EQ(Runtime::current(), &runtime);
  ScriptValue v = ScriptValue::null();
  EXPECT_TRUE(v.isEmpty());
  EXPECT_TRUE(v.isUndefined());
  runtime.shutdown();
  EXPECT_TRUE(runtime.isShutdown());
  EXPECT_EQ(runtime.liveWrapperCount(), 0u);
}

// Every public declaration has a definition (the JS-off parity of js.md §9),
// untyped realms have a global type, and nothing CHECK-fails.
TEST(NoJs, PublicApiParity) {
  EventLoop loop;
  Runtime runtime(loop);
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  RefPtr<NoJsGlobal> window = makeRef<NoJsGlobal>();
  {
    Realm realm(runtime, Realm::GlobalKind::Window, *window, *doc);
    const WrapperTypeInfo& type = realm.globalType();  // a placeholder, no CHECK failure
    EXPECT_NE(static_cast<const void*>(&type), nullptr);
    EXPECT_NE(realm.serial(), 0u);
    EXPECT_EQ(Realm::forDocument(*doc), &realm);
    EXPECT_EQ(Realm::forExecutionContext(*doc), &realm);
    EXPECT_FALSE(realm.isAlive());
    ExceptionState es;
    RefPtr<SerializedScriptValue> data = StructuredSerializer::serialize(realm, ScriptValue(), {}, es);
    ASSERT_TRUE(data);
    EXPECT_TRUE(StructuredSerializer::deserialize(realm, *data, es).isUndefined());
    EXPECT_TRUE(structuredClone(*doc, ScriptValue(), StructuredSerializeOptions{}, es).isUndefined());
    EXPECT_FALSE(es.hadException());
    RefPtr<ScriptPromiseResolver> resolver = ScriptPromiseResolver::create(realm);
    resolver->resolveUndefined();
    EXPECT_TRUE(resolver->isSettled());
    ClassicScriptResult r = evaluateClassicScript(realm, String("1"), doc->url(), 1);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.interrupted);
    // The reused initial about:blank Window follows its new document.
    RefPtr<dom::Document> next = dom::Document::createHTML();
    realm.setDocument(*next);
    EXPECT_EQ(Realm::forDocument(*next), &realm);
    EXPECT_EQ(Realm::forDocument(*doc), nullptr);
    EXPECT_EQ(realm.document(), next.get());
    realm.setDocument(*doc);
  }
  // The js-module-only members are inert, not missing.
  EXPECT_EQ(runtime.rawRuntime(), nullptr);
  EXPECT_EQ(runtime.utilityContext(), nullptr);
  EXPECT_EQ(Runtime::fromRaw(nullptr), nullptr);
  EXPECT_FALSE(runtime.shouldInterrupt());
  EXPECT_FALSE(runtime.consumeInterrupted());
  runtime.setDeterministic(true);
  EXPECT_TRUE(runtime.isDeterministic());
  runtime.scriptStarted();
  runtime.setInGC(true);
  runtime.adjustWrapperCount(1);
  EXPECT_EQ(runtime.temporaryRootCount() + runtime.activeWrapperCount() + runtime.pendingRehomingCount(), 0u);
  int ran = 0;
  runtime.enqueueCppMicrotask([&ran] { ++ran; });
  loop.performMicrotaskCheckpoint();
  EXPECT_EQ(ran, 1);
  setConsoleSink(nullptr, nullptr);
  runtime.shutdown();
}

#endif  // !CPP_HTML_ENABLE_JS
