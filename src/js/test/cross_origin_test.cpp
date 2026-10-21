// js_unit: CrossOriginWindowProxy / CrossOriginLocation (HTML §7.2.3,
// docs/design/js.md §4) between two realms of one runtime.
#if CPP_HTML_ENABLE_JS

#include <string>
#include <vector>

#include "framework/test.h"
#include "js/cross_origin.h"
#include "js/exceptions.h"
#include "js/script/script_host.h"
#include "test_bindings.h"
#include "url/url.h"

using namespace web;
using namespace web::js;
using jstest::runOnEngineThread;

namespace {

std::vector<std::string> g_calls;

class TestLocation final : public RefCounted<TestLocation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::string href = "https://b.example/";
};

JSValue hrefGet(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  WrapperData* data = wrapperDataOf(thisValue);
  auto* loc = data ? dynamic_cast<TestLocation*>(data->object) : nullptr;
  return loc ? JS_NewString(ctx, loc->href.c_str()) : JS_ThrowTypeError(ctx, "Illegal invocation");
}
JSValue hrefSet(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  WrapperData* data = wrapperDataOf(thisValue);
  auto* loc = data ? dynamic_cast<TestLocation*>(data->object) : nullptr;
  if (!loc) return JS_ThrowTypeError(ctx, "Illegal invocation");
  loc->href = argc > 0 ? toUtf8ForDisplay(ctx, argv[0]) : "";
  g_calls.push_back("href=" + loc->href);
  return JS_UNDEFINED;
}
JSValue replaceFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  g_calls.push_back("replace " + (argc > 0 ? toUtf8ForDisplay(ctx, argv[0]) : std::string()));
  return JS_UNDEFINED;
}
// [LegacyUnforgeable] members are own properties of the Location instance.
void locationUnforgeables(Realm& realm, JSValue instance) {
  JSContext* ctx = context(realm);
  JSAtom href = JS_NewAtom(ctx, "href");
  JS_DefinePropertyGetSet(ctx, instance, href, JS_NewCFunction(ctx, hrefGet, "href", 0),
                          JS_NewCFunction(ctx, hrefSet, "href", 1), JS_PROP_ENUMERABLE);
  JS_FreeAtom(ctx, href);
  JS_DefinePropertyValueStr(ctx, instance, "replace", JS_NewCFunction(ctx, replaceFn, "replace", 1),
                            JS_PROP_ENUMERABLE);
}
ScriptWrappable* identity(void* p) { return static_cast<ScriptWrappable*>(p); }
const WrapperTypeInfo kLocationType{
    .interfaceName = "Location", .installUnforgeable = locationUnforgeables, .toNative = identity};

JSValue postMessageFn(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  Realm* r = runtimeFor(ctx)->realmForGlobal(JS_VALUE_GET_PTR(thisValue));
  g_calls.push_back(std::string(r ? "global " : "other ") + (argc > 0 ? toUtf8ForDisplay(ctx, argv[0]) : ""));
  return JS_UNDEFINED;
}

struct TwoOrigins {
  EventLoop loop;
  RefPtr<dom::Document> docA = dom::Document::createHTML(url::URL::parse(std::string_view("https://a.example/")));
  RefPtr<dom::Document> docB = dom::Document::createHTML(url::URL::parse(std::string_view("https://b.example/")));
  RefPtr<jstest::TestWindow> winA = makeRef<jstest::TestWindow>();
  RefPtr<jstest::TestWindow> winB = makeRef<jstest::TestWindow>();
  RefPtr<TestLocation> location = makeRef<TestLocation>();
  Runtime runtime{loop};
  std::unique_ptr<Realm> a, b;
  TwoOrigins() {
    jstest::installTestTypes();
    TestLocation::kWrapperTypeKey.info = &kLocationType;
    a = std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *winA, static_cast<dom::ExecutionContext&>(*docA));
    b = std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *winB, static_cast<dom::ExecutionContext&>(*docB));
    JSContext* cb = context(*b);
    JS_SetPropertyStr(cb, global(*b), "postMessage", JS_NewCFunction(cb, postMessageFn, "postMessage", 1));
    JS_SetPropertyStr(cb, global(*b), "location", toJS(*b, location.get()));  // keeps the wrapper alive
    JS_SetPropertyStr(cb, global(*b), "secret", JS_NewString(cb, "b's"));
    JSContext* ca = context(*a);
    JS_SetPropertyStr(ca, global(*a), "w", CrossOriginWindowProxy::create(*a, *b));
    JS_SetPropertyStr(ca, global(*a), "loc", CrossOriginLocation::create(*a, *location));
  }
  ~TwoOrigins() {
    a.reset();
    b.reset();
    runtime.shutdown();
  }
  std::string eval(Realm& realm, const char* source) {
    ClassicScriptResult r = evaluateClassicScript(realm, String::fromUtf8(source), docA->url(), 1);
    return r.ok ? toUtf8ForDisplay(context(realm), raw(r.value)) : "<exception>";
  }
};

}  // namespace

TEST(JsCrossOrigin, WindowProxyAllowsOnlyCrossOriginProperties) {
  runOnEngineThread([] {
    g_calls.clear();
    TwoOrigins env;
    ASSERT_NE(env.docA->origin(), env.docB->origin());
    const char* checks[] = {
        "Object.getPrototypeOf(w) === null",
        "typeof w.postMessage === 'function' && w.postMessage === w.postMessage",
        "w.window === w && w.self === w",
        "w.then === undefined && w[Symbol.toStringTag] === undefined",
        "var names = Object.getOwnPropertyNames(w); names.includes('postMessage') && names.includes('location') &&"
        " !names.includes('secret')",
        "var e1; try { w.secret; } catch (e) { e1 = e.name; } e1 === 'SecurityError'",
        "var e2; try { w.secret = 1; } catch (e) { e2 = e.name; } e2 === 'SecurityError'",
        "var e3; try { delete w.close; } catch (e) { e3 = e.name; } e3 === 'SecurityError'",
        "var e4; try { Object.defineProperty(w, 'x', {value: 1}); } catch (e) { e4 = e.name; } e4 === 'SecurityError'",
        "var e5; try { 'secret' in w; } catch (e) { e5 = e.name; } e5 === 'SecurityError'",
        "var d = Object.getOwnPropertyDescriptor(w, 'window'); typeof d.get === 'function' && d.set === undefined &&"
        " !d.enumerable && d.configurable",
        "w.postMessage('hi'); true",
        "w.location === loc",  // a cross-origin Location comes out wrapped (and cached)
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(*env.a, check), std::string("true")) << check;
    ASSERT_EQ(g_calls.size(), 1u);
    EXPECT_EQ(g_calls[0], std::string("global hi"));  // `this` is the target global
    // The same accessing realm gets the same proxy; the target sees it as a
    // proxy, never its own global.
    JSValue again = CrossOriginWindowProxy::create(*env.a, *env.b);
    EXPECT_TRUE(CrossOriginWindowProxy::is(again));
    EXPECT_EQ(CrossOriginWindowProxy::targetRealm(again), env.b.get());
    JSContext* ca = context(*env.a);
    JSValue w = JS_GetPropertyStr(ca, global(*env.a), "w");
    EXPECT_EQ(JS_VALUE_GET_PTR(w), JS_VALUE_GET_PTR(again));
    JS_FreeValue(ca, w);
    JS_FreeValue(ca, again);
    EXPECT_EQ(env.eval(*env.b, "secret"), std::string("b's"));
  });
}

TEST(JsCrossOrigin, LocationAllowsHrefSetterAndReplace) {
  runOnEngineThread([] {
    g_calls.clear();
    TwoOrigins env;
    const char* checks[] = {
        "loc.href = 'https://c.example/'; true",
        "var e1; try { loc.href; } catch (e) { e1 = e.name; } e1 === 'SecurityError'",
        "typeof loc.replace === 'function' && loc.replace === loc.replace",
        "loc.replace('https://d.example/'); true",
        "var e2; try { loc.reload(); } catch (e) { e2 = e.name; } e2 === 'SecurityError'",
        "Object.getOwnPropertyNames(loc).join() === 'href,replace,then'",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(*env.a, check), std::string("true")) << check;
    ASSERT_EQ(g_calls.size(), 2u);
    EXPECT_EQ(g_calls[0], std::string("href=https://c.example/"));
    EXPECT_EQ(g_calls[1], std::string("replace https://d.example/"));
    EXPECT_EQ(env.location->href, std::string("https://c.example/"));
  });
}

#endif  // CPP_HTML_ENABLE_JS
