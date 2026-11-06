// js_unit: script execution (docs/design/js.md §7, HTML §8.1): Subresource
// Integrity, the module request scanner, import maps, classic scripts with
// document positions, module graphs over file: and http: (served by
// tools/http_test_server.py, routes in tests/http_routes/js-script-execution.py),
// JSON and CSS module scripts, import.meta, dynamic import, event handler
// content attributes, javascript: URLs, unhandled rejections, reportError,
// queueMicrotask and the script time limit.
#if CPP_HTML_ENABLE_JS

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/time.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/ui_events.h"
#include "dom/promise_hooks.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "js/binding_support.h"
#include "js/callback.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/script/integrity.h"
#include "js/script/module_map.h"
#include "js/script/script_host.h"
#include "js/script/script_internal.h"
#include "js/script/specifier_scanner.h"
#include "loader/resource_loader.h"
#include "test_bindings.h"
#include "url/url.h"

using namespace web;
using namespace web::js;
using jstest::runOnEngineThread;

namespace {

std::string hex(const std::string& bytes) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  for (unsigned char c : bytes) out += std::string{digits[c >> 4], digits[c & 15]};
  return out;
}

std::string resourcesDir() { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/bindings/scripts/resources/"; }
std::string resourceURL(const std::string& name) { return url::URL::fromFilePath(resourcesDir() + name).serialize(); }

class TestHost final : public dom::DocumentHost {
 public:
  TestHost() : fetcher_(loop_) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return window; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return String("test"); }
  dom::EventTarget* window = nullptr;

 private:
  EventLoop loop_;
  loader::ResourceFetcher fetcher_;
};

// A page: host (loop + fetcher), document, Window stand-in, runtime,
// ScriptHostImpl and realm, with `record(x)` and `byId(id)` globals; error,
// unhandledrejection and rejectionhandled events at the window are logged.
struct ScriptEnv {
  explicit ScriptEnv(const std::string& url = resourceURL("page.html")) {
    jstest::installTestTypes();
    html::registerHTMLElements();
    current = this;
    doc = dom::Document::createHTML(url::URL::parse(std::string_view(url)));
    doc->setHost(&host);
    window = makeRef<jstest::TestWindow>();
    host.window = window.get();
    runtime = std::make_unique<Runtime>(host.eventLoop());
    scripts = std::make_unique<ScriptHostImpl>(runtime.get());
    doc->setScriptHost(scripts.get());
    realm = std::make_unique<Realm>(*runtime, Realm::GlobalKind::Window, *window, static_cast<dom::ExecutionContext&>(*doc));
    realm->addRoot(*doc);
    JSContext* c = ctx();
    JSValueConst g = global(*realm);
    JS_SetPropertyStr(c, g, "record", JS_NewCFunction(c, recordFn, "record", 1));
    JS_SetPropertyStr(c, g, "byId", JS_NewCFunction(c, byIdFn, "byId", 1));
    JS_SetPropertyStr(c, g, "entryIsPage", JS_NewCFunction(c, entryFn, "entryIsPage", 0));
    for (const char* type : {"error", "unhandledrejection", "rejectionhandled"})
      window->addEventListener(AtomicString(type), adoptRef(new dom::NativeEventListener([this](dom::Event& e) { onEvent(e); })));
  }
  ~ScriptEnv() {
    doc->setScriptHost(nullptr);
    realm.reset();
    runtime->shutdown();  // CHECKs zero wrappers and zero QuickJS objects
    scripts.reset();
    doc->setHost(nullptr);
    current = nullptr;
  }

  JSContext* ctx() const { return context(*realm); }
  std::string eval(const std::string& source, int line = 1) {
    ClassicScriptResult r = evaluateClassicScript(*realm, String::fromUtf8(source), doc->url(), line);
    return r.ok ? toUtf8ForDisplay(ctx(), raw(r.value)) : "<exception>";
  }
  void drain(double seconds = 10) {
    double end = monotonicNow() + seconds;
    while (monotonicNow() < end) {
      host.eventLoop().runReadyTasks();
      host.eventLoop().performMicrotaskCheckpoint();
      if (!host.eventLoop().hasPendingWork() && host.fetcher().isIdle()) return;
      host.eventLoop().waitForWork(0.02);
    }
  }
  void parse(const std::string& markup) {
    html::HTMLDocumentParser::Options options;
    options.scriptingFlag = true;
    html::HTMLDocumentParser parser(*doc, options);
    parser.append(String::fromUtf8(markup).view());
    parser.finish();
    drain();
    // js_unit has no generated bindings: every element converts as an Element.
    std::function<void(dom::Node&)> type = [&](dom::Node& n) {
      if (n.isElementNode() && !n.wrapperTypeKey()->info) n.wrapperTypeKey()->info = &jstest::kElementType;
      for (dom::Node* c = n.firstChild(); c; c = c->nextSibling()) type(*c);
    };
    type(*doc);
  }
  // fetchModuleGraph and wait for `ready`: "null" (fetch failure), "error"
  // (a parse error) or "ok".
  std::string graph(const dom::ModuleSource& source, RefPtr<dom::ModuleScript>* out = nullptr,
                    const dom::ModuleFetchOptions& options = dom::ModuleFetchOptions()) {
    bool done = false;
    RefPtr<dom::ModuleScript> script;
    scripts->fetchModuleGraph(*doc, source, options, [&](RefPtr<dom::ModuleScript> s) {
      script = s;
      done = true;
    });
    double end = monotonicNow() + 20;
    while (!done && monotonicNow() < end) drain(0.05);
    if (out) *out = script;
    return !done ? "timeout" : !script ? "null" : script->hasParseError() ? "error" : "ok";
  }
  std::string runModule(const std::string& url) {
    dom::ModuleSource source;
    source.url = url::URL::parse(std::string_view(url));
    RefPtr<dom::ModuleScript> script;
    std::string r = graph(source, &script);
    if (script) scripts->evaluateModuleScript(*doc, *script);
    drain();
    return r;
  }
  std::string runInlineModule(const std::string& text) {
    dom::ModuleSource source;
    source.inlineText = String::fromUtf8(text);
    source.baseURL = doc->baseURL();
    RefPtr<dom::ModuleScript> script;
    std::string r = graph(source, &script);
    if (script) scripts->evaluateModuleScript(*doc, *script);
    drain();
    return r;
  }

  void onEvent(dom::Event& e) {
    if (e.type() == "error") {
      auto& err = static_cast<dom::ErrorEvent&>(e);
      errors.push_back(err.message().toUtf8() + "|" + err.filename().toUtf8() + "|" + std::to_string(err.lineno()) + "|" +
                       std::to_string(err.colno()));
    } else {
      auto& rej = static_cast<dom::PromiseRejectionEvent&>(e);
      rejections.push_back(e.type().string().toUtf8() + ":" + toUtf8ForDisplay(ctx(), raw(rej.reason())));
      if (preventRejections) e.preventDefault();
    }
  }

  static JSValue recordFn(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
    current->log.push_back(argc > 0 ? toUtf8ForDisplay(c, argv[0]) : std::string());
    return JS_UNDEFINED;
  }
  // The execution-context stack (js.md §7): the entry realm is the page's
  // while its script runs.
  static JSValue entryFn(JSContext* c, JSValueConst, int, JSValueConst*) {
    return JS_NewBool(c, Realm::entry() == current->realm.get() && Realm::executionContextDepth() > 0);
  }
  static JSValue byIdFn(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
    BindingCallScope scope(c);
    std::string id = argc > 0 ? toUtf8ForDisplay(c, argv[0]) : "";
    dom::Element* el = current->doc->getElementById(AtomicString(String::fromUtf8(id)));
    return el ? toJS(*current->realm, el) : JS_NULL;
  }

  TestHost host;
  RefPtr<dom::Document> doc;
  RefPtr<jstest::TestWindow> window;
  std::unique_ptr<Runtime> runtime;
  std::unique_ptr<ScriptHostImpl> scripts;
  std::unique_ptr<Realm> realm;
  std::vector<std::string> log, errors, rejections;
  bool preventRejections = false;
  static ScriptEnv* current;
};
ScriptEnv* ScriptEnv::current = nullptr;

}  // namespace

// --- Subresource Integrity ------------------------------------------------------------

TEST(ScriptIntegrity, Sha2KnownAnswers) {
  // FIPS 180-4 example vectors.
  EXPECT_EQ(hex(sha2Digest(DigestAlgorithm::Sha256, asBytes("abc"))),
            std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  EXPECT_EQ(hex(sha2Digest(DigestAlgorithm::Sha384, asBytes("abc"))),
            std::string("cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"));
  EXPECT_EQ(hex(sha2Digest(DigestAlgorithm::Sha512, asBytes(""))),
            std::string("cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f"
                        "63b931bd47417a81a538327af927da3e"));
  std::string twoBlocks(1000, 'a');  // padding that spills into a second block
  EXPECT_EQ(hex(sha2Digest(DigestAlgorithm::Sha256, asBytes(twoBlocks))),
            std::string("41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"));
}

TEST(ScriptIntegrity, MetadataMatching) {
  ByteSpan body = asBytes("alert('Hello, world.');");
  // SRI §3.3 examples (the digest of the body above).
  const char* sha256 = "sha256-qznLcsROx4GACP2dm0UCKCzCG+HiZ1guq6ZZDob/Tng=";
  const char* sha384 = "sha384-H8BRh8j48O9oYatfu5AZzq6A9RINhZO5H16dQZngK7T62em8MUt1FLm52t+eX6xO";
  EXPECT_TRUE(integrityMatches(sha256, body));
  EXPECT_TRUE(integrityMatches(sha384, body));
  EXPECT_TRUE(integrityMatches("", body));                       // no metadata
  EXPECT_TRUE(integrityMatches("md5-abc unknown-xyz", body));    // no valid token
  EXPECT_FALSE(integrityMatches("sha256-AAAA", body));
  // Only the strongest algorithm counts: a wrong sha384 fails despite a good sha256.
  EXPECT_FALSE(integrityMatches(std::string(sha256) + " sha384-AAAA", body));
  EXPECT_TRUE(integrityMatches(std::string("sha256-AAAA ") + sha384 + "?opt", body));
  // Chrome parity: base64url and "sha-256" prefixes.
  EXPECT_TRUE(integrityMatches("SHA-256-qznLcsROx4GACP2dm0UCKCzCG-HiZ1guq6ZZDob_Tng", body));
}

// --- the module request scanner --------------------------------------------------------

TEST(ScriptScanner, FindsStaticAndDynamicRequests) {
  auto r = scanModuleRequests(
      "import a from './a.js';\n"
      "import {b as c} from \"./b.js\" with { type: 'json' };\n"
      "import * as ns from './ns.js'; import './side.js';\n"
      "export * from './star.js'; export * as e from './e.js'; export { x, y as z } from './xy.js' assert {type:\"css\"};\n"
      "const m = import('./dyn.js', { with: { type: 'json' } }); import.meta.url;\n"
      "obj.import('./no.js'); export const from = 1;\n"
      "import x from './attrs.js' with { kind: 'x' };");
  std::vector<std::string> got;
  for (auto& q : r)
    got.push_back(q.specifier + (q.hasType ? "#" + q.type : "") + (q.dynamic ? "!" : "") + (q.otherAttributes ? "?" : ""));
  std::vector<std::string> want = {"./a.js",  "./b.js#json", "./ns.js", "./side.js", "./star.js",
                                   "./e.js",  "./xy.js#css", "./dyn.js#json!", "./attrs.js?"};
  EXPECT_EQ(got, want);
}

TEST(ScriptScanner, IgnoresStringsCommentsTemplatesAndRegExps) {
  auto r = scanModuleRequests(
      "// import a from './c1.js'\n"
      "/* import b from './c2.js' */\n"
      "const s = \"import c from './s.js'\";\n"
      "const t = `import d from './t.js' ${ `nested ${ {a: 1}.a }` } import e from './t2.js'`;\n"
      "const re = /import f from '.\\/re.js'/g; const div = a / b / c;\n"
      "if (x) /import g from 'x'/.test(y);\n"
      "import real from './real.js';\n"
      "const esc = '\\u0041'; import u from '\\u002e/esc.js';");
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r[0].specifier, std::string("./real.js"));
  EXPECT_EQ(r[1].specifier, std::string("./esc.js"));
}

TEST(ScriptScanner, FunctionBodyCheck) {
  EXPECT_TRUE(isSelfContainedFunctionBody("return a(b[0], {c: 1});"));
  EXPECT_TRUE(isSelfContainedFunctionBody("var s = '}}})'; /* } */ // }\n return `${ {x: '}'}.x }`;"));
  EXPECT_TRUE(isSelfContainedFunctionBody("if (a) { b(); } else { c(/[}]/.test(d)); }"));
  EXPECT_FALSE(isSelfContainedFunctionBody("}}}}); evil(); ((function(){"));
  EXPECT_FALSE(isSelfContainedFunctionBody("a(]"));
  EXPECT_FALSE(isSelfContainedFunctionBody("'unterminated"));
  EXPECT_FALSE(isSelfContainedFunctionBody("/* never closed"));
  EXPECT_FALSE(isSelfContainedFunctionBody("{"));
}

TEST(ScriptScanner, HostileInputNeverCrashes) {
  std::string base =
      "import a from './a.js' with {type:'json'}; export {x} from 'y'; `${`${/re/}`}` /* */ // \n'\\u{10FFFF}' "
      "import('z') <!-- x\n--> y\n";
  for (size_t n = 0; n <= base.size(); ++n) {
    scanModuleRequests(base.substr(0, n));
    isSelfContainedFunctionBody(base.substr(0, n));
  }
  std::mt19937 rng(7);
  const char alphabet[] = "import{}()[]`'\"/\\*$ \n.,:;";
  for (int round = 0; round < 300; ++round) {
    std::string s;
    for (int i = 0; i < 200; ++i) s += alphabet[rng() % (sizeof(alphabet) - 1)];
    scanModuleRequests(s, 64);
    isSelfContainedFunctionBody(s);
  }
  std::string deep(20000, '`');
  scanModuleRequests(deep);
  scanModuleRequests(std::string(2u << 20, ';'));  // memory stays bounded by the lookahead
  std::string imports;
  for (int i = 0; i < 20000; ++i) imports += "import a ";
  EXPECT_TRUE(scanModuleRequests(imports).empty());  // linear: every clause scan stops at the next import
  std::string braces(20000, '{');
  EXPECT_FALSE(isSelfContainedFunctionBody(braces));
}

// --- import maps (HTML §8.1.5.5-§8.1.5.6) ---------------------------------------------------

TEST(ScriptImportMaps, ParseResolveAndMerge) {
  runOnEngineThread([] {
    ScriptEnv env("https://example.com/app/page.html");
    url::URL base = env.doc->url();
    ImportMap map;
    ASSERT_TRUE(parseImportMapString(env.ctx(),
                                     String(u"{\"imports\": {\"a\": \"/x/a.js\", \"pkg/\": \"./lib/\", \"blocked\": null,"
                                            u" \"bad\": 5, \"\": \"/e.js\", \"slash/\": \"/no-slash\"},"
                                            u" \"scopes\": {\"/app/scoped/\": {\"a\": \"/scoped-a.js\"}},"
                                            u" \"integrity\": {\"/x/a.js\": \"sha256-abc\"}, \"other\": 1}"),
                                     base, map));
    ModuleMap& mm = env.realm->moduleMap();
    mm.mergeImportMap(map);
    std::string error;
    EXPECT_EQ(mm.resolve("a", base, &error, true).value_or("fail"), std::string("https://example.com/x/a.js"));
    EXPECT_EQ(mm.resolve("pkg/m/n.js", base, &error, true).value_or("fail"),
              std::string("https://example.com/app/lib/m/n.js"));
    EXPECT_FALSE(mm.resolve("pkg/../../etc.js", base, &error, false).has_value());  // backtracking
    EXPECT_FALSE(mm.resolve("blocked", base, &error, false).has_value());
    EXPECT_FALSE(mm.resolve("bad", base, &error, false).has_value());  // a non-string address is null
    EXPECT_FALSE(mm.resolve("slash/x", base, &error, false).has_value());
    EXPECT_FALSE(mm.resolve("unmapped", base, &error, false).has_value());
    EXPECT_TRUE(error.find("Failed to resolve module specifier") != std::string::npos);
    EXPECT_EQ(mm.resolve("./rel.js", base, &error, false).value_or("fail"), std::string("https://example.com/app/rel.js"));
    url::URL scoped = url::URL::parse(std::string_view("https://example.com/app/scoped/m.js"));
    EXPECT_EQ(mm.resolve("a", scoped, &error, true).value_or("fail"), std::string("https://example.com/scoped-a.js"));
    EXPECT_EQ(mm.integrityFor("https://example.com/x/a.js"), std::string("sha256-abc"));

    // A second map cannot change resolved specifiers or existing rules.
    ImportMap second;
    ASSERT_TRUE(parseImportMapString(env.ctx(),
                                     String(u"{\"imports\": {\"a\": \"/other.js\", \"new\": \"/new.js\", \"pkg/m/\": \"/p/\"},"
                                            u" \"scopes\": {\"/app/scoped/\": {\"a\": \"/x.js\", \"b\": \"/b.js\"}}}"),
                                     base, second));
    mm.mergeImportMap(second);
    EXPECT_EQ(mm.resolve("a", base, &error, false).value_or("fail"), std::string("https://example.com/x/a.js"));
    EXPECT_EQ(mm.resolve("new", base, &error, false).value_or("fail"), std::string("https://example.com/new.js"));
    EXPECT_EQ(mm.resolve("pkg/m/n.js", base, &error, false).value_or("fail"),
              std::string("https://example.com/app/lib/m/n.js"));  // "pkg/m/" would affect a resolved specifier
    EXPECT_EQ(mm.resolve("a", scoped, &error, false).value_or("fail"), std::string("https://example.com/scoped-a.js"));
    EXPECT_EQ(mm.resolve("b", scoped, &error, false).value_or("fail"), std::string("https://example.com/b.js"));
  });
}

TEST(ScriptImportMaps, ParseErrorsAreReported) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.scripts->registerImportMap(*env.doc, String(u"{not json"), env.doc->url());
    env.scripts->registerImportMap(*env.doc, String(u"[1, 2]"), env.doc->url());
    env.scripts->registerImportMap(*env.doc, String(u"{\"imports\": []}"), env.doc->url());
    env.scripts->registerImportMap(*env.doc, String(u"{\"scopes\": {\"/x/\": 3}}"), env.doc->url());
    ASSERT_EQ(env.errors.size(), 4u);
    EXPECT_EQ(env.errors[0].rfind("Uncaught SyntaxError", 0), 0u);
    for (size_t i = 1; i < 4; ++i) EXPECT_EQ(env.errors[i].rfind("Uncaught TypeError", 0), 0u);
    // Hostile maps: truncations of a valid one never crash.
    std::string valid = "{\"imports\":{\"a/\":\"./b/\",\"c\":null},\"scopes\":{\"./s/\":{\"d\":\"/e\"}},\"integrity\":{\"/f\":\"g\"}}";
    for (size_t n = 0; n <= valid.size(); ++n)
      env.scripts->registerImportMap(*env.doc, String::fromUtf8(valid.substr(0, n)), env.doc->url());
  });
}

// --- classic scripts ----------------------------------------------------------------------

TEST(ScriptClassic, InlineScriptErrorReportsDocumentLine) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.parse("<!doctype html>\n<title>t</title>\n<p>x</p>\n<script>\nvar ok = 1;\nnull.boom;\n</script>\n"
              "<script>record(typeof ok)</script>");
    ASSERT_EQ(env.errors.size(), 1u);
    // The script element starts on line 4; `null.boom` is on line 6 of the document.
    EXPECT_EQ(env.errors[0].substr(0, env.errors[0].find('|')).rfind("Uncaught TypeError", 0), 0u);
    EXPECT_TRUE(env.errors[0].find("|" + env.doc->url().serialize() + "|6|") != std::string::npos) << env.errors[0];
    EXPECT_EQ(env.log, std::vector<std::string>{"number"});
  });
}

TEST(ScriptClassic, MutedErrorsAndErrorValue) {
  runOnEngineThread([] {
    ScriptEnv env;
    evaluateClassicScript(*env.realm, String(u"throw new Error('secret')"),
                          url::URL::parse(std::string_view("https://other.example/x.js")), 1, true);
    ASSERT_EQ(env.errors.size(), 1u);
    EXPECT_EQ(env.errors[0], std::string("Script error.||0|0"));
  });
}

TEST(ScriptClassic, TimeLimitTerminatesWithoutErrorEvent) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.runtime->setExecutionTimeLimit(0.2);
    ClassicScriptResult r = evaluateClassicScript(*env.realm, String(u"for (;;) {}"), env.doc->url(), 1);
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(r.interrupted);
    EXPECT_TRUE(env.errors.empty());
    env.runtime->setExecutionTimeLimit(0);
    EXPECT_EQ(env.eval("1 + 1"), std::string("2"));
  });
}

TEST(ScriptClassic, JavascriptURLs) {
  runOnEngineThread([] {
    ScriptEnv env;
    EXPECT_EQ(env.scripts->runJavascriptUrl(*env.doc, String(u"javascript:'a%20b'+(1+1)")).value_or(String(u"none")),
              String(u"a b2"));
    EXPECT_FALSE(env.scripts->runJavascriptUrl(*env.doc, String(u"javascript:void 0")).has_value());
    EXPECT_FALSE(env.scripts->runJavascriptUrl(*env.doc, String(u"JavaScript:42")).has_value());  // not a String
    EXPECT_FALSE(env.scripts->runJavascriptUrl(*env.doc, String(u"javascript:throw 1")).has_value());
    EXPECT_EQ(env.errors.size(), 1u);
    EXPECT_EQ(env.scripts->runJavascriptUrl(*env.doc, String(u"'raw' + '%'")).value_or(String()), String(u"raw%"));
  });
}

// --- module graphs over file: ------------------------------------------------------------

TEST(ScriptModules, GraphWithCycleJsonCssAndMeta) {
  runOnEngineThread([] {
    ScriptEnv env;
    EXPECT_EQ(env.runInlineModule(
                  "import url, { a, viaCycle } from './a.mjs';\n"
                  "import data from './data.json' with { type: 'json' };\n"
                  "import sheet from './style.css' with { type: 'css' };\n"
                  "import * as meta from './meta.mjs';\n"
                  "import { renamedA, b, data as ns } from './reexport.mjs';\n"
                  "record([a, viaCycle(), url.endsWith('/a.mjs'), data.answer, data.list.length, typeof sheet,\n"
                  "        renamedA, b, ns.default.answer].join(','));\n"
                  "record(entryIsPage());\n"
                  "record(meta.url.endsWith('/meta.mjs') + ',' + meta.resolved.endsWith('/resources/sub/x.mjs') + ',' + meta.keys);\n"),
              std::string("ok"));
    ASSERT_EQ(env.log.size(), 3u);
    EXPECT_EQ(env.log[0], std::string("ab,ab,true,42,3,object,ab,b,42"));
    EXPECT_EQ(env.log[1], std::string("true"));
    EXPECT_EQ(env.log[2], std::string("true,true,resolve,url"));
    EXPECT_TRUE(env.errors.empty()) << (env.errors.empty() ? "" : env.errors[0]);
  });
}

TEST(ScriptModules, ModuleMapEvaluatesOnce) {
  runOnEngineThread([] {
    ScriptEnv env;
    EXPECT_EQ(env.runModule(resourceURL("counter.mjs")), std::string("ok"));
    EXPECT_EQ(env.runInlineModule("import { runs } from './counter.mjs'; record(runs);"), std::string("ok"));
    EXPECT_EQ(env.eval("globalThis.counterRuns"), std::string("1"));
    EXPECT_EQ(env.log, std::vector<std::string>{"1"});
    EXPECT_TRUE(env.realm->moduleMap().contains(resourceURL("counter.mjs"), "javascript-or-wasm"));
  });
}

TEST(ScriptModules, FetchFailuresAndParseErrors) {
  runOnEngineThread([] {
    ScriptEnv env;
    // A missing dependency or a wrong MIME type fails the whole fetch (no script runs).
    EXPECT_EQ(env.runModule(resourceURL("imports-missing.mjs")), std::string("null"));
    EXPECT_EQ(env.runModule(resourceURL("imports-text.mjs")), std::string("null"));
    EXPECT_EQ(env.runModule(resourceURL("not-js.txt")), std::string("null"));
    EXPECT_EQ(env.runModule(resourceURL("nope.mjs")), std::string("null"));
    EXPECT_EQ(env.eval("typeof ranImportsMissing"), std::string("undefined"));
    EXPECT_TRUE(env.errors.empty());
    // A dependency's SyntaxError is the root's error to rethrow, reported at evaluation.
    EXPECT_EQ(env.runModule(resourceURL("imports-broken.mjs")), std::string("error"));
    EXPECT_EQ(env.eval("typeof ranImportsBroken"), std::string("undefined"));
    ASSERT_EQ(env.errors.size(), 1u);
    EXPECT_EQ(env.errors[0].rfind("Uncaught SyntaxError", 0), 0u) << env.errors[0];
    EXPECT_TRUE(env.errors[0].find("broken.mjs") != std::string::npos) << env.errors[0];
    // Evaluation errors are reported once, after the module's earlier statements ran.
    EXPECT_EQ(env.runModule(resourceURL("throws.mjs")), std::string("ok"));
    ASSERT_EQ(env.errors.size(), 2u);
    EXPECT_EQ(env.errors[1].rfind("Uncaught Error: module threw", 0), 0u) << env.errors[1];
    EXPECT_EQ(env.eval("beforeThrow"), std::string("true"));
    EXPECT_TRUE(env.rejections.empty());  // the evaluation promise's rejection is handled
  });
}

TEST(ScriptModules, IntegrityOfTheRootAndFromTheImportMap) {
  runOnEngineThread([] {
    ScriptEnv env;
    dom::ModuleSource source;
    source.url = url::URL::parse(std::string_view(resourceURL("mapped-target.mjs")));
    dom::ModuleFetchOptions bad;
    bad.integrity = String(u"sha256-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=");
    EXPECT_EQ(env.graph(source, nullptr, bad), std::string("null"));
    env.scripts->registerImportMap(*env.doc,
                                   String::fromUtf8("{\"imports\": {\"bare-name\": \"./mapped-target.mjs\"},"
                                                    " \"integrity\": {\"./mapped-target.mjs\": \"sha384-AAAA\"}}"),
                                   env.doc->url());
    EXPECT_EQ(env.runModule(resourceURL("uses-bare.mjs")), std::string("null"));  // the mapped integrity fails
  });
}

TEST(ScriptModules, ImportMapsTopLevelAwaitAndDynamicImport) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.scripts->registerImportMap(*env.doc, String(u"{\"imports\": {\"bare-name\": \"./mapped-target.mjs\"}}"),
                                   env.doc->url());
    EXPECT_EQ(env.runInlineModule("import v from './uses-bare.mjs'; import { value } from './tla.mjs';\n"
                                  "record(v + ',' + value);\n"
                                  "const ns = await import('./dynamic.mjs'); record(await ns.later);\n"
                                  "import('./b' + '.mjs').then(m => record('computed ' + m.b));\n"
                                  "import('./data.json', { with: { type: 'json' } }).then(m => record(m.default.answer));\n"
                                  "import('./data.json').catch(e => record(e.name));\n"
                                  "import('./a.mjs', { with: { type: 'nope' } }).catch(e => record(e.name));\n"
                                  "import('./a.mjs', { with: { other: 'x' } }).catch(e => record(e.name));\n"
                                  "import('unmapped-bare').catch(e => record(e.name));\n"),
              std::string("ok"));
    std::vector<std::string> want = {"mapped target,7", "ab", "computed b", "42", "TypeError", "TypeError",
                                     "SyntaxError", "TypeError"};
    std::sort(want.begin() + 2, want.end());
    std::vector<std::string> got = env.log;
    if (got.size() > 2) std::sort(got.begin() + 2, got.end());
    EXPECT_EQ(got, want);
    // Dynamic import from a classic script resolves against the document.
    env.eval("import('./b.mjs').then(m => record('classic ' + m.b))");
    env.drain();
    EXPECT_EQ(env.log.back(), std::string("classic b"));
  });
}

TEST(ScriptModules, HostileModuleSourcesNeverCrash) {
  runOnEngineThread([] {
    ScriptEnv env;
    std::string base =
        "import { b } from './b.mjs'; import d from './data.json' with { type: 'json' };\n"
        "export const x = `${b}`; export { b as c } from './b.mjs'; await import('./a.mjs');\n";
    for (size_t n = 0; n <= base.size(); n += 7) env.runInlineModule(base.substr(0, n));
    env.runInlineModule("import x from 'data:text/javascript,export default import(\"./self\")';");
    env.runInlineModule("import {missing} from './b.mjs';");  // a link error, reported
    EXPECT_FALSE(env.errors.empty());
  });
}

// --- module graphs over http: ------------------------------------------------------------

#ifdef CPP_HTML_ENABLE_CURL
namespace {

struct ServerProcess {
  pid_t pid = -1;
  int stdinFd = -1;
  int port = 0;
  ServerProcess() {
    signal(SIGPIPE, SIG_IGN);
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return;
    std::string script = std::string(CPP_HTML_SOURCE_DIR) + "/tools/http_test_server.py";
    const char* py = std::getenv("CPP_HTML_PYTHON");
    std::vector<std::string> args = {py ? py : "python3", "-I", script, "--port", "0"};
    pid = fork();
    if (pid == 0) {
      dup2(in[0], 0);
      dup2(out[1], 1);
      for (int fd : {in[0], in[1], out[0], out[1]}) close(fd);
      std::vector<char*> argv;
      for (auto& a : args) argv.push_back(a.data());
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    close(in[0]);
    close(out[1]);
    stdinFd = in[1];
    std::string line;
    for (int waited = 0; waited < 15000 && line.find('\n') == std::string::npos;) {
      pollfd p{out[0], POLLIN, 0};
      if (poll(&p, 1, 100) > 0) {
        char buf[64];
        ssize_t n = read(out[0], buf, sizeof buf);
        if (n <= 0) break;
        line.append(buf, static_cast<size_t>(n));
      } else {
        waited += 100;
      }
    }
    close(out[0]);
    if (line.rfind("PORT ", 0) == 0) port = std::atoi(line.c_str() + 5);
  }
  ~ServerProcess() {
    if (stdinFd >= 0) close(stdinFd);
    if (pid > 0) {
      kill(pid, SIGTERM);
      waitpid(pid, nullptr, 0);
    }
  }
  std::string origin(const char* host = "127.0.0.1") const { return std::string("http://") + host + ":" + std::to_string(port); }
};

std::string encode(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.') {
      out += static_cast<char>(c);
    } else {
      char buf[4];
      snprintf(buf, sizeof buf, "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

// /jse/m serving `src` (relative URLs inside resolve against the /jse/ path).
std::string moduleURL(const std::string& src, const std::string& extra = "") { return "m?src=" + encode(src) + extra; }

}  // namespace

TEST(ScriptModulesHttp, GraphMimeAndCors) {
  ServerProcess server;
  ASSERT_TRUE(server.port > 0);
  runOnEngineThread([&server] {
    ScriptEnv env(server.origin() + "/jse/page.html");
    std::string leaf = moduleURL("export const leaf = 'leaf';");
    std::string mid = moduleURL("import { leaf } from './" + leaf + "'; export const mid = leaf + '+mid';");
    EXPECT_EQ(env.runInlineModule("import { mid } from './" + mid + "'; record(mid + ',' + import.meta.url);"),
              std::string("ok"));
    ASSERT_EQ(env.log.size(), 1u);
    EXPECT_EQ(env.log[0], "leaf+mid," + server.origin() + "/jse/page.html");
    // A JSON MIME type for a JavaScript module, a 404, and a cross-origin
    // module without Access-Control-Allow-Origin all fail the fetch.
    EXPECT_EQ(env.runInlineModule("import './" + moduleURL("record('bad mime')", "&ct=application/json") + "';"),
              std::string("null"));
    EXPECT_EQ(env.runInlineModule("import './" + moduleURL("record('404')", "&status=404") + "';"), std::string("null"));
    std::string cross = server.origin("localhost") + "/jse/";
    EXPECT_EQ(env.runInlineModule("import '" + cross + moduleURL("record('cors')") + "';"), std::string("null"));
    EXPECT_EQ(env.runInlineModule("import '" + cross + moduleURL("record('cors ok')", "&acao=*") + "';"),
              std::string("ok"));
    // A dynamic import with a literal specifier is prefetched with the graph.
    EXPECT_EQ(env.runInlineModule("import('./" + moduleURL("export default 'dyn'") + "').then(m => record(m.default));"),
              std::string("ok"));
    EXPECT_EQ(env.log, (std::vector<std::string>{env.log[0], "cors ok", "dyn"}));
    // Two graphs fetching the same module at once share one fetch (the module map's "fetching" entry).
    std::string shared = "export default 'shared';";
    dom::ModuleSource one, two;
    one.inlineText = String::fromUtf8("import s from './" + moduleURL(shared) + "'; record('one ' + s);");
    two.inlineText = String::fromUtf8("import s from './" + moduleURL(shared) + "'; record('two ' + s);");
    one.baseURL = two.baseURL = env.doc->baseURL();
    int ready = 0;
    std::vector<RefPtr<dom::ModuleScript>> scripts;
    for (const dom::ModuleSource* src : {&one, &two})
      env.scripts->fetchModuleGraph(*env.doc, *src, dom::ModuleFetchOptions(), [&](RefPtr<dom::ModuleScript> m) {
        ++ready;
        scripts.push_back(m);
      });
    for (int i = 0; i < 400 && ready < 2; ++i) env.drain(0.05);
    ASSERT_EQ(ready, 2);
    for (auto& m : scripts) env.scripts->evaluateModuleScript(*env.doc, *m);
    env.drain();
    EXPECT_EQ(env.runInlineModule("import n from './count?src=" + encode(shared) + "'; record('fetched ' + n);"),
              std::string("ok"));
    EXPECT_EQ(env.log.back(), std::string("fetched 1"));
    EXPECT_EQ(env.log[env.log.size() - 3], std::string("one shared"));
    // A redirected module's base URL is its response URL.
    std::string target = "/jse/" + moduleURL("export { leaf } from './" + leaf + "';");
    EXPECT_EQ(env.runInlineModule("import { leaf } from '" + server.origin() + "/redirect?to=" + encode(target) +
                                  "'; record('redirected ' + leaf);"),
              std::string("ok"));
    EXPECT_EQ(env.log.back(), std::string("redirected leaf"));
  });
}
#endif  // CPP_HTML_ENABLE_CURL

// --- event handler content attributes (HTML §8.1.8.1) -----------------------------------------

TEST(ScriptEventHandlers, FormOwnerScopeAndReturnValue) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.parse("<!doctype html><form id=f><button id=b onclick=\"submit(); record(this === byId('b') && entryIsPage()); return false\">x</button>"
              "<div id=d onclick=\"record(typeof submit + ',' + typeof children + ',' + marker)\"></div></form>");
    ASSERT_TRUE(env.doc->getElementById(AtomicString("b")));
    // `submit` is found on the form owner (an expando here; HTMLFormElement's
    // submit() where the forms implementation exists).
    env.eval("byId('f').submit = function() { record('form submit ' + (this === byId('f'))); }; byId('d').marker = 'm';");
    RefPtr<dom::Event> click = dom::Event::create(AtomicString("click"), true, true);
    env.doc->getElementById(AtomicString("b"))->dispatchEvent(*click);
    EXPECT_TRUE(click->defaultPrevented());  // `return false` cancels
    // A div has no form owner: `submit` is looked up on the element, the
    // document and the global (none has it); `children` and `marker` come
    // from the element.
    env.doc->getElementById(AtomicString("d"))->dispatchSimpleEvent(AtomicString("click"), true, true);
    EXPECT_EQ(env.log, (std::vector<std::string>{"form submit true", "true", "undefined,object,m"}));
    EXPECT_TRUE(env.errors.empty()) << (env.errors.empty() ? "" : env.errors[0]);
  });
}

TEST(ScriptEventHandlers, LazyCompilationErrorsAndLines) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.parse("<!doctype html><div id=a onclick=\"record('a')\"></div><div id=s onclick=\"}}}}); record('escaped'); ((function(){\"></div>"
              "<div id=e onclick=\"1 +\"></div>");
    dom::Element* a = env.doc->getElementById(AtomicString("a"));
    ASSERT_TRUE(a);
    EXPECT_TRUE(env.errors.empty());  // nothing is compiled before first use
    env.doc->getElementById(AtomicString("s"))->dispatchSimpleEvent(AtomicString("click"));
    env.doc->getElementById(AtomicString("e"))->dispatchSimpleEvent(AtomicString("click"));
    env.doc->getElementById(AtomicString("e"))->dispatchSimpleEvent(AtomicString("click"));  // stays null
    a->dispatchSimpleEvent(AtomicString("click"));
    EXPECT_EQ(env.log, std::vector<std::string>{"a"});
    ASSERT_EQ(env.errors.size(), 2u);
    EXPECT_EQ(env.errors[0].rfind("Uncaught SyntaxError", 0), 0u) << env.errors[0];
    EXPECT_EQ(env.errors[1].rfind("Uncaught SyntaxError", 0), 0u) << env.errors[1];
    // A handler created with a source line reports positions from there.
    RefPtr<dom::EventListener> h =
        env.scripts->createAttributeEventHandler(*a, AtomicString("custom"), String(u"\n\nnull.x"), env.doc->url(), 10);
    a->addEventListener(AtomicString("custom"), h);
    a->dispatchSimpleEvent(AtomicString("custom"));
    ASSERT_EQ(env.errors.size(), 3u);
    EXPECT_TRUE(env.errors[2].find("|12|") != std::string::npos) << env.errors[2];
    // The IDL getter's view: the compiled function.
    JSValue fn = eventHandlerValue(env.ctx(), h.get());
    EXPECT_TRUE(JS_IsFunction(env.ctx(), fn));
    JSValue name = JS_GetPropertyStr(env.ctx(), fn, "name");
    EXPECT_EQ(toUtf8ForDisplay(env.ctx(), name), std::string("oncustom"));
    EXPECT_EQ(toUtf8ForDisplay(env.ctx(), fn), std::string("function oncustom(event) {\n\n\nnull.x\n}"));
    JS_FreeValue(env.ctx(), name);
    JS_FreeValue(env.ctx(), fn);
  });
}

TEST(ScriptEventHandlers, BodyOnErrorIsAWindowHandler) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.parse("<!doctype html><body id=body>");
    dom::Element* body = env.doc->getElementById(AtomicString("body"));
    ASSERT_TRUE(body);
    RefPtr<dom::EventListener> h = env.scripts->createAttributeEventHandler(
        *body, AtomicString("error"),
        String(u"record([typeof event, source.length > 0, lineno, colno, error && error.message, this === globalThis,"
               u" typeof id].join()); return true"),
        env.doc->url(), 1);
    env.window->addEventListener(AtomicString("error"), h);
    env.eval("throw new Error('boom')", 3);
    ASSERT_EQ(env.log.size(), 1u);
    EXPECT_EQ(env.log[0].substr(0, 14), std::string("string,true,3,"));  // colno: QuickJS's column of the throw
    EXPECT_EQ(env.log[0].substr(env.log[0].find(",boom")), std::string(",boom,true,undefined"));
    EXPECT_TRUE(env.errors.size() == 1u);  // the C++ listener saw it too; `return true` cancelled the console log
  });
}

// --- promise rejections, reportError, queueMicrotask ------------------------------------------

TEST(ScriptRejections, UnhandledAndHandledLater) {
  runOnEngineThread([] {
    ScriptEnv env;
    env.eval("globalThis.p = Promise.reject(1); Promise.reject(2).catch(() => {});"
             "new Promise((_, reject) => reject(3)).then(() => {});");
    env.drain();
    std::vector<std::string> got = env.rejections;
    std::sort(got.begin(), got.end());
    EXPECT_EQ(got, (std::vector<std::string>{"unhandledrejection:1", "unhandledrejection:3"}));
    env.eval("p.catch(() => record('caught'))");
    env.drain();
    EXPECT_EQ(env.rejections.back(), std::string("rejectionhandled:1"));
    EXPECT_EQ(env.log, std::vector<std::string>{"caught"});
    // A rejection handled during the unhandledrejection event is not outstanding.
    env.rejections.clear();
    env.preventRejections = true;
    env.eval("globalThis.q = Promise.reject(4)");
    env.drain();
    env.eval("q.catch(() => {})");
    env.drain();
    EXPECT_EQ(env.rejections, (std::vector<std::string>{"unhandledrejection:4", "rejectionhandled:4"}));
    // Muted scripts' rejections are not reported.
    env.rejections.clear();
    evaluateClassicScript(*env.realm, String(u"Promise.reject(5)"), url::URL::parse(std::string_view("https://x.test/a.js")),
                          1, true);
    env.drain();
    EXPECT_TRUE(env.rejections.empty());
  });
}

namespace {
class CppVoidFunction final : public VoidFunction {
 public:
  explicit CppVoidFunction(std::vector<std::string>& log) : log_(log) {}
  void call() override { log_.push_back("cpp microtask"); }

 private:
  std::vector<std::string>& log_;
};
}  // namespace

TEST(ScriptMicrotasks, QueueMicrotaskReportErrorAndEntryRealm) {
  runOnEngineThread([] {
    ScriptEnv env;
    queueMicrotask(*env.doc, adoptRef(new CppVoidFunction(env.log)));
    env.eval("record('script'); Promise.resolve().then(() => record('promise'));");
    EXPECT_EQ(env.log, (std::vector<std::string>{"script", "cpp microtask", "promise"}));
    ClassicScriptResult r = evaluateClassicScript(*env.realm, String(u"var e = new RangeError('reported'); e"), env.doc->url(), 1);
    ASSERT_TRUE(r.ok);
    reportError(*env.doc, r.value);
    ASSERT_EQ(env.errors.size(), 1u);
    EXPECT_EQ(env.errors[0].rfind("Uncaught RangeError: reported", 0), 0u) << env.errors[0];
    EXPECT_EQ(Realm::entry(), nullptr);
    EXPECT_EQ(Realm::executionContextDepth(), 0u);
  });
}

// --- bridged web::Promise lifetime (proto-followups item 2) -----------------------------------------------------

// A pending web::Promise that native code can still settle keeps its JS promise, and the reactions script attached to it,
// alive when script dropped every reference of its own: `fetch(url).then(cb)` must call cb.
TEST(ScriptPromises, PendingBridgedPromiseKeepsItsReactionsAcrossGC) {
  runOnEngineThread([] {
    ScriptEnv env;
    const size_t baseline = env.runtime->liveWrapperCount();
    RefPtr<Promise> producer = Promise::create();  // the in-flight operation's reference
    {
      ScriptValue js = toScriptValue(*env.realm, *producer);
      JS_SetPropertyStr(env.ctx(), global(*env.realm), "p", dupSlot(env.ctx(), js.slot()));
    }
    env.eval("p.then((v) => record('then:' + v)); p = undefined;");
    env.runtime->runGC();
    env.runtime->runGC();
    env.drain();
    EXPECT_TRUE(env.log.empty());
    producer->resolve(PromiseValue(42.0));
    env.drain();
    EXPECT_EQ(env.log, std::vector<std::string>{"then:42"});
    // Settled: the hold is gone, and nothing outlives script's own references.
    producer = nullptr;
    env.runtime->runGC();
    EXPECT_LE(env.runtime->liveWrapperCount(), baseline);
  });
}

TEST(ScriptPromises, RejectionOfAPendingPromiseReachesAHandlerAfterGC) {
  runOnEngineThread([] {
    ScriptEnv env;
    RefPtr<Promise> producer = Promise::create();
    {
      ScriptValue js = toScriptValue(*env.realm, *producer);
      JS_SetPropertyStr(env.ctx(), global(*env.realm), "p", dupSlot(env.ctx(), js.slot()));
    }
    env.eval("p.catch((e) => record('caught:' + e.name)); p = undefined;");
    env.runtime->runGC();
    producer->rejectWithDOMException(DOMExceptionCode::NetworkError);
    env.drain();
    EXPECT_EQ(env.log, std::vector<std::string>{"caught:NetworkError"});
    EXPECT_TRUE(env.rejections.empty());
  });
}

// A promise nothing can settle any more is not held: a thousand of them leave the table bounded (sweeps) and collectable.
TEST(ScriptPromises, AbandonedPendingPromisesAreNotHeldForever) {
  runOnEngineThread([] {
    ScriptEnv env;
    size_t before = env.runtime->liveWrapperCount();
    for (int i = 0; i < 300; ++i) {
      RefPtr<Promise> orphan = Promise::create();
      ScriptValue js = toScriptValue(*env.realm, *orphan);
    }
    env.runtime->runGC();
    EXPECT_LT(env.runtime->liveWrapperCount(), before + 300u);  // the sweep released the abandoned ones
    // Shutdown (the fixture's destructor) CHECKs that no wrapper or QuickJS object is left.
  });
}

// Fonts 4 section 2.4 / HTML section 8.1.7.3: a failed FontFace.loaded is marked handled before script reads it.
TEST(ScriptPromises, MarkPromiseHandledSuppressesUnhandledRejection) {
  runOnEngineThread([] {
    ScriptEnv env;
    RefPtr<Promise> failed = Promise::create();
    failed->rejectWithDOMException(DOMExceptionCode::NetworkError);
    dom::markPromiseHandled(*failed);  // before any wrapper exists
    RefPtr<Promise> failedLater = Promise::create();
    {
      ScriptValue js = toScriptValue(*env.realm, *failedLater);  // bridged while pending, then rejected and marked
      JS_SetPropertyStr(env.ctx(), global(*env.realm), "later", dupSlot(env.ctx(), js.slot()));
    }
    failedLater->rejectWithDOMException(DOMExceptionCode::SyntaxError);
    dom::markPromiseHandled(*failedLater);
    {
      ScriptValue js = toScriptValue(*env.realm, *failed);
      JS_SetPropertyStr(env.ctx(), global(*env.realm), "loaded", dupSlot(env.ctx(), js.slot()));
    }
    env.drain();
    EXPECT_TRUE(env.rejections.empty()) << env.rejections.size();
    // The control: an unmarked rejected promise is reported.
    RefPtr<Promise> unmarked = Promise::create();
    unmarked->rejectWithDOMException(DOMExceptionCode::NetworkError);
    {
      ScriptValue js = toScriptValue(*env.realm, *unmarked);
      JS_SetPropertyStr(env.ctx(), global(*env.realm), "unmarked", dupSlot(env.ctx(), js.slot()));
    }
    env.drain();
    EXPECT_EQ(env.rejections.size(), 1u);
    // The marked one still rejects for a script that does look at it.
    env.eval("loaded.catch((e) => record(e.name))");
    env.drain();
    EXPECT_EQ(env.log, std::vector<std::string>{"NetworkError"});
  });
}

#endif  // CPP_HTML_ENABLE_JS
