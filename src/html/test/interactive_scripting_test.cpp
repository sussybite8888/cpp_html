// html-interactive-scripting: the script processing model (HTML §4.12.1.1), template, slot, details/summary,
// dialog, popover, close watchers, invokers and the Document APIs.
#include <string>
#include <vector>

#include "base/base64.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/event.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/elements/interactive/html_details_element.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/invokers.h"
#include "html/elements/interactive/popover.h"
#include "html/elements/scripting/document_apis.h"
#include "html/elements/scripting/html_script_element.h"
#include "html/elements/scripting/html_template_slot.h"
#include "html/elements/scripting/script_runner.h"
#include "html/elements/scripting/subresource_integrity.h"
#include "html/parser/html_parser.h"
#include "html/serializer.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::html;

namespace {

class WindowTarget final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();
};

class Host final : public dom::DocumentHost {
 public:
  Host() : fetcher_(loop_), window(makeRef<WindowTarget>()) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return window.get(); }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }
  void requestFocusChange(dom::Element* element) override { focusDocument->setFocusedElement(element); }
  void runAll() {
    for (int i = 0; i < 400; ++i) {
      loop_.performMicrotaskCheckpoint();
      loop_.runReadyTasks();
      loop_.performMicrotaskCheckpoint();
      if (fetcher_.isIdle() && !loop_.hasPendingWork()) return;
      if (!fetcher_.isIdle()) loop_.waitForWork(0.02);
    }
  }
  EventLoop loop_;
  dom::Document* focusDocument = nullptr;

 private:
  loader::ResourceFetcher fetcher_;

 public:
  RefPtr<WindowTarget> window;
};

class FakeModule final : public dom::ModuleScript {
 public:
  explicit FakeModule(std::string name) : name(std::move(name)) {}
  bool hasParseError() const override { return false; }
  const JSValueSlot& errorValue() const override { return slot; }
  std::string name;
  JSValueSlot slot;
};

// Records every script it is asked to run, in order: "classic:<source>@<line>", "module-fetch:<url or text>",
// "module:<name>", "importmap:<json>". Module graphs complete in a task ("fail" in the text: a null result).
class RecordingScripts final : public dom::ScriptHost {
 public:
  std::vector<std::string> log;
  dom::Document* doc = nullptr;
  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document& d, const String& source, const url::URL&, int line, bool muted) override {
    log.push_back("classic:" + source.toUtf8() + (line > 1 ? "@" + std::to_string(line) : "") + (muted ? "(muted)" : ""));
    if (onRun) onRun(d, source);
    return true;
  }
  void fetchModuleGraph(dom::Document& d, const dom::ModuleSource& source, const dom::ModuleFetchOptions&,
                        std::function<void(RefPtr<dom::ModuleScript>)> ready) override {
    std::string name = source.url ? source.url->serialize() : source.inlineText.toUtf8();
    log.push_back("module-fetch:" + name);
    d.eventLoop().postTask(TaskSource::Networking, [name, ready] {
      ready(name.find("fail") != std::string::npos ? nullptr : adoptRef(new FakeModule(name)));
    });
  }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript& m) override { log.push_back("module:" + static_cast<FakeModule&>(m).name); }
  void registerImportMap(dom::Document&, const String& json, const url::URL&) override { log.push_back("importmap:" + json.toUtf8()); }
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString&, const String&, const url::URL&, int) override {
    return nullptr;
  }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
  std::function<void(dom::Document&, const String&)> onRun;
};

struct Fixture {
  Fixture() {
    registerHTMLElements();
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("http://example.test/dir/page.html"));
    init.host = &host;
    doc = dom::Document::create(init);
    host.focusDocument = doc.get();
    doc->setScriptHost(&scripts);
    scripts.doc = doc.get();
    ExceptionState es;
    RefPtr<dom::Element> html = doc->createElement(AtomicString("html"), es);
    doc->appendChild(html, es);
    body = doc->createElement(AtomicString("body"), es);
    html->appendChild(body, es);
  }
  ~Fixture() {
    host.loop_.clear();
    doc->setScriptHost(nullptr);
  }
  template <class T = HTMLElement>
  RefPtr<T> make(const char* tag) {
    ExceptionState es;
    return RefPtr<T>(static_cast<T*>(doc->createElement(AtomicString(tag), es).get()));
  }
  RefPtr<HTMLElement> byId(const char* id) { return RefPtr<HTMLElement>(static_cast<HTMLElement*>(doc->getElementById(AtomicString(id)))); }
  void markup(const char16_t* text) {
    ExceptionState es;
    setInnerHTML(*body, text, es);
  }
  void record(dom::EventTarget& target, const char* type, const std::string& label) {
    target.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([this, label](dom::Event& e) {
      std::string entry = label + ":" + e.type().string().toUtf8();
      if (std::string_view(e.interfaceName()) == "ToggleEvent") {
        auto& t = static_cast<dom::ToggleEvent&>(e);
        entry += "(" + t.oldState().toUtf8() + ">" + t.newState().toUtf8() + ")";
      }
      events.push_back(entry);
    }));
  }
  // Parses a whole document through the network parser and runs its tasks.
  void parse(const char16_t* text) {
    doc->removeAllChildren();
    HTMLDocumentParser parser(*doc, HTMLDocumentParser::Options{});
    parser.append(text);
    parser.finish();
    host.runAll();
  }
  RefPtr<dom::PointerEvent> pointer(const char* type, dom::Element& target) {
    dom::PointerEvent::Init init;
    init.bubbles = true;
    RefPtr<dom::PointerEvent> e = makeRef<dom::PointerEvent>(AtomicString(type), init);
    e->setTrusted(true);
    e->setTarget(&target);
    return e;
  }
  Host host;
  RecordingScripts scripts;
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> body;
  std::vector<std::string> events;
};

std::string join(const std::vector<std::string>& v) {
  std::string out;
  for (const std::string& s : v) out += (out.empty() ? "" : " ") + s;
  return out;
}

std::string hex(const std::string& bytes) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  for (unsigned char c : bytes) out += std::string{digits[c >> 4], digits[c & 15]};
  return out;
}

}  // namespace

// --- Subresource Integrity (FIPS 180-4, W3C SRI §3.3) ------------------------------------------------------------

TEST(InteractiveScripting, Sha2KnownAnswers) {
  ByteSpan abc(reinterpret_cast<const uint8_t*>("abc"), 3);
  EXPECT_EQ(hex(sha2(IntegrityAlgorithm::Sha256, abc)), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(hex(sha2(IntegrityAlgorithm::Sha384, abc)),
            "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
  EXPECT_EQ(hex(sha2(IntegrityAlgorithm::Sha512, abc)),
            "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
  EXPECT_EQ(hex(sha2(IntegrityAlgorithm::Sha256, ByteSpan())), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  // A two-block message (56 bytes needs a second padding block).
  std::string m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  EXPECT_EQ(hex(sha2(IntegrityAlgorithm::Sha256, ByteSpan(reinterpret_cast<const uint8_t*>(m.data()), m.size()))),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(InteractiveScripting, IntegrityMetadataMatching) {
  std::string body = "alert(1)";
  ByteSpan span(reinterpret_cast<const uint8_t*>(body.data()), body.size());
  std::string d256 = sha2(IntegrityAlgorithm::Sha256, span), d384 = sha2(IntegrityAlgorithm::Sha384, span);
  std::string b256 = base64Encode(ByteSpan(reinterpret_cast<const uint8_t*>(d256.data()), d256.size()));
  std::string b384 = base64Encode(ByteSpan(reinterpret_cast<const uint8_t*>(d384.data()), d384.size()));
  EXPECT_TRUE(scriptIntegrityMatches("", span));
  EXPECT_TRUE(scriptIntegrityMatches("md5-abc unknown", span));  // no valid metadata
  EXPECT_TRUE(scriptIntegrityMatches("sha256-" + b256, span));
  EXPECT_TRUE(scriptIntegrityMatches("  SHA256-" + b256 + "?foo  ", span));
  EXPECT_FALSE(scriptIntegrityMatches("sha256-AAAA", span));
  // The strongest algorithm decides: a wrong sha384 fails even with a matching sha256.
  EXPECT_FALSE(scriptIntegrityMatches("sha256-" + b256 + " sha384-AAAA", span));
  EXPECT_TRUE(scriptIntegrityMatches("sha256-AAAA sha384-" + b384, span));
  // Corrupt inputs never crash.
  for (const char* junk : {"sha256-", "sha256-%%%", "-", "sha512-????", "sha-384-\x01\x02", "sha256-==="}) scriptIntegrityMatches(junk, span);
}

// --- the script element ---------------------------------------------------------------------------------------

TEST(InteractiveScripting, ScriptElementReflection) {
  Fixture f;
  RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
  EXPECT_TRUE(s->async());  // force async
  s->setAsync(false);
  EXPECT_FALSE(s->async());
  s->setAttribute(AtomicString("async"), AtomicString(""), *std::make_unique<ExceptionState>());
  EXPECT_TRUE(s->async());
  EXPECT_TRUE(s->crossOrigin().isNull());
  s->setCrossOrigin("bogus");
  EXPECT_EQ(s->crossOrigin(), String("anonymous"));
  s->setCrossOrigin("USE-credentials");
  EXPECT_EQ(s->crossOrigin(), String("use-credentials"));
  s->setCrossOrigin(String());
  EXPECT_FALSE(s->hasAttribute(AtomicString("crossorigin")));
  EXPECT_EQ(s->referrerPolicy(), String(""));
  s->setReferrerPolicy("No-Referrer");
  EXPECT_EQ(s->referrerPolicy(), String("no-referrer"));
  EXPECT_EQ(s->fetchPriority(), String("auto"));
  s->setFetchPriority("HIGH");
  EXPECT_EQ(s->fetchPriority(), String("high"));
  s->setSrc("a.js?x");
  EXPECT_EQ(s->src(), String("http://example.test/dir/a.js?x"));
  s->setText("one");
  EXPECT_EQ(s->text(), String("one"));
  EXPECT_TRUE(HTMLScriptElement::supports("module"));
  EXPECT_TRUE(HTMLScriptElement::supports("importmap"));
  EXPECT_FALSE(HTMLScriptElement::supports("Module"));
  EXPECT_FALSE(HTMLScriptElement::supports("text/javascript"));
  EXPECT_TRUE(s->blocking()->supports("render", *std::make_unique<ExceptionState>()));
}

TEST(InteractiveScripting, InlineScriptsRunWhenInsertedAndOnlyOnce) {
  Fixture f;
  RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
  RefPtr<dom::Element> seen;
  f.scripts.onRun = [&](dom::Document& d, const String&) { seen = d.currentScript(); };
  ExceptionState es;
  f.body->appendChild(s, es);  // empty: not started
  EXPECT_FALSE(s->alreadyStarted());
  s->appendChild(f.doc->createTextNode("A"), es);  // children changed steps
  EXPECT_EQ(join(f.scripts.log), "classic:A");
  EXPECT_EQ(seen.get(), s.get());
  EXPECT_EQ(f.doc->currentScript(), nullptr);
  s->appendChild(f.doc->createTextNode("B"), es);  // already started
  s->remove();
  f.body->appendChild(s, es);
  EXPECT_EQ(join(f.scripts.log), "classic:A");
  // Clones copy "already started".
  RefPtr<dom::Node> clone = s->cloneNode(true);
  f.body->appendChild(clone, es);
  EXPECT_EQ(join(f.scripts.log), "classic:A");
  // Types: unknown types, nomodule classic scripts, language attributes and event/for.
  auto add = [&](const char16_t* markup) {
    RefPtr<dom::DocumentFragment> frag = parseFragment(*f.body, markup);
    for (dom::Node* n = frag->firstChild(); n; n = n->nextSibling())
      if (n->isElementNode()) {
        static_cast<HTMLScriptElement*>(n)->setAlreadyStarted(false);
        static_cast<HTMLScriptElement*>(n)->setParserInserted(false);
      }
    f.body->appendChild(frag, es);
  };
  add(u"<script type='text/plain'>no</script><script type=' TEXT/JavaScript '>T</script><script language='javascript'>L</script>"
      u"<script nomodule>no</script><script type=''>E</script><script event='onload' for='window'>W</script>"
      u"<script event='onclick' for='window'>no</script><script type='text/javascript; charset=utf-8'>no</script>");
  EXPECT_EQ(join(f.scripts.log), "classic:A classic:T classic:L classic:E classic:W");
}

TEST(InteractiveScripting, FragmentParsedScriptsNeverRun) {
  Fixture f;
  f.markup(u"<script>X</script><div><script>Y</script></div>");
  f.host.runAll();
  EXPECT_TRUE(f.scripts.log.empty());
  auto* s = static_cast<HTMLScriptElement*>(dom::ElementTraversal::firstWithin(*f.body));
  ASSERT_TRUE(s && s->alreadyStarted());
  // Unmarking (createContextualFragment, DOM Parsing §2.2 step 6) lets the clone run on insertion.
  RefPtr<dom::Node> copy = s->cloneNode(true);
  static_cast<HTMLScriptElement&>(*copy).setAlreadyStarted(false);
  ExceptionState es;
  f.body->appendChild(copy, es);
  EXPECT_EQ(join(f.scripts.log), "classic:X");
}

TEST(InteractiveScripting, ParserScriptOrdering) {
  Fixture f;
  f.parse(u"<!doctype html><html><head>"
          u"<script>inline1</script>"
          u"<script defer src='data:text/javascript,defer1'></script>"
          u"<script src='data:text/javascript,blocking1'></script>"
          u"<script type=module>import-inline</script>"
          u"<script defer src='data:text/javascript,defer2'></script>"
          u"<script type=module src='m.js'></script>"
          u"<script>\n\ninline2</script>"
          u"</head><body></body></html>");
  // Parser-inserted blocking scripts run in order, deferred and module scripts after parsing in document order.
  EXPECT_EQ(join(f.scripts.log),
            "classic:inline1 classic:blocking1 module-fetch:import-inline module-fetch:http://example.test/dir/m.js "
            "classic:\n\ninline2 classic:defer1 module:import-inline classic:defer2 module:http://example.test/dir/m.js");
  EXPECT_EQ(f.doc->readyState(), dom::DocumentReadyState::Interactive);
}

TEST(InteractiveScripting, DynamicScriptsAsyncAndInOrder) {
  Fixture f;
  ExceptionState es;
  std::vector<RefPtr<HTMLScriptElement>> list;
  for (const char* name : {"o1", "o2", "o3"}) {
    RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
    s->setAsync(false);  // the list of scripts that will execute in order as soon as possible
    s->setAttribute(AtomicString("src"), AtomicString(String("data:text/javascript,") + name), es);
    f.record(*s, "load", name);
    f.body->appendChild(s, es);
    list.push_back(s);
  }
  EXPECT_TRUE(ScriptRunner::of(*f.doc).hasPendingAsapScripts());
  bool done = false;
  ScriptRunner::of(*f.doc).whenAsapScriptsDone([&] { done = true; });
  f.host.runAll();
  EXPECT_EQ(join(f.scripts.log), "classic:o1 classic:o2 classic:o3");
  EXPECT_EQ(join(f.events), "o1:load o2:load o3:load");
  EXPECT_TRUE(done);
  EXPECT_FALSE(ScriptRunner::of(*f.doc).hasPendingAsapScripts());
  // A src attribute set on a connected script prepares it; a second src change does nothing.
  RefPtr<HTMLScriptElement> late = f.make<HTMLScriptElement>("script");
  f.body->appendChild(late, es);
  late->setAttribute(AtomicString("src"), AtomicString("data:text/javascript,late"), es);
  late->setAttribute(AtomicString("src"), AtomicString("data:text/javascript,again"), es);
  f.host.runAll();
  EXPECT_EQ(f.scripts.log.back(), "classic:late");
}

TEST(InteractiveScripting, ErrorAndLoadEvents) {
  Fixture f;
  ExceptionState es;
  auto addScript = [&](const char* label, const char* src, const char* type = nullptr) {
    RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
    if (type) s->setAttribute(AtomicString("type"), AtomicString(type), es);
    s->setAttribute(AtomicString("src"), AtomicString(src), es);
    f.record(*s, "load", label);
    f.record(*s, "error", label);
    f.body->appendChild(s, es);
    f.host.runAll();
  };
  addScript("empty", "");
  addScript("badurl", "http://[");
  addScript("image", "data:image/png,abc");          // blocked by its MIME type
  addScript("missing", "file:///definitely/not/here.js");
  addScript("ok", "data:text/javascript,fine");
  addScript("map", "data:application/json,{}", "importmap");  // external import maps are an error
  addScript("modfail", "fail.js", "module");
  addScript("mod", "ok.js", "module");
  EXPECT_EQ(join(f.events), "empty:error badurl:error image:error missing:error ok:load map:error modfail:error mod:load");
  EXPECT_EQ(join(f.scripts.log),
            "classic:fine module-fetch:http://example.test/dir/fail.js module-fetch:http://example.test/dir/ok.js "
            "module:http://example.test/dir/ok.js");
}

TEST(InteractiveScripting, IntegrityIsVerifiedForClassicScripts) {
  Fixture f;
  ExceptionState es;
  std::string body = "checked";
  std::string digest = sha2(IntegrityAlgorithm::Sha256, ByteSpan(reinterpret_cast<const uint8_t*>(body.data()), body.size()));
  std::string good = "sha256-" + base64Encode(ByteSpan(reinterpret_cast<const uint8_t*>(digest.data()), digest.size()));
  for (const std::string& integrity : {good, std::string("sha256-AAAA")}) {
    RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
    s->setAttribute(AtomicString("integrity"), AtomicString::fromUtf8(integrity), es);
    s->setAttribute(AtomicString("src"), AtomicString("data:text/javascript,checked"), es);
    f.record(*s, "error", integrity == good ? "good" : "bad");
    f.record(*s, "load", integrity == good ? "good" : "bad");
    f.body->appendChild(s, es);
    f.host.runAll();
  }
  EXPECT_EQ(join(f.events), "good:load bad:error");
  EXPECT_EQ(join(f.scripts.log), "classic:checked");
}

TEST(InteractiveScripting, ImportMapsAndSpeculationRules) {
  Fixture f;
  ExceptionState es;
  f.markup(u"");
  RefPtr<dom::DocumentFragment> frag = parseFragment(*f.body, u"<script type=importmap>{\"imports\":{}}</script>"
                                                              u"<script type=speculationrules>{}</script>");
  for (dom::Node* n = frag->firstChild(); n; n = n->nextSibling()) {
    static_cast<HTMLScriptElement*>(n)->setAlreadyStarted(false);
    static_cast<HTMLScriptElement*>(n)->setParserInserted(false);
  }
  f.body->appendChild(frag, es);
  EXPECT_EQ(join(f.scripts.log), "importmap:{\"imports\":{}}");
}

TEST(InteractiveScripting, ScriptingDisabledRunsNothing) {
  Fixture f;
  f.doc->setScriptHost(nullptr);
  RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
  s->setText("x");
  ExceptionState es;
  f.body->appendChild(s, es);
  EXPECT_TRUE(s->alreadyStarted());  // HTML §4.12.1.1 step 11 runs before the scripting check
  EXPECT_TRUE(f.scripts.log.empty());
  f.doc->setScriptHost(&f.scripts);
}

TEST(InteractiveScripting, MovedScriptsDoNotExecute) {
  Fixture f;
  ExceptionState es;
  RefPtr<HTMLScriptElement> s = f.make<HTMLScriptElement>("script");
  s->setAttribute(AtomicString("src"), AtomicString("data:text/javascript,moved"), es);
  f.body->appendChild(s, es);
  RefPtr<dom::Document> other = dom::Document::createHTML();
  other->adoptNode(*s, es);
  f.host.runAll();
  EXPECT_TRUE(f.scripts.log.empty());
}

// --- template and slot ----------------------------------------------------------------------------------------

TEST(InteractiveScripting, TemplateContentsCloningAndAdoption) {
  Fixture f;
  f.markup(u"<template id=t><p>a</p><span>b</span></template>");
  RefPtr<HTMLTemplateElement> t(static_cast<HTMLTemplateElement*>(f.byId("t").get()));
  ASSERT_TRUE(t);
  dom::DocumentFragment* content = t->content();
  EXPECT_EQ(content, t->content());
  EXPECT_EQ(content->childCount(), 2u);
  EXPECT_EQ(t->childCount(), 0u);
  EXPECT_TRUE(content->document().isTemplateDocument());
  EXPECT_EQ(content->fragmentHost(), t.get());
  RefPtr<dom::Node> deep = t->cloneNode(true);
  EXPECT_EQ(static_cast<HTMLTemplateElement&>(*deep).content()->childCount(), 2u);
  EXPECT_NE(static_cast<HTMLTemplateElement&>(*deep).content()->firstChild(), content->firstChild());
  RefPtr<dom::Node> shallow = t->cloneNode(false);
  EXPECT_EQ(static_cast<HTMLTemplateElement&>(*shallow).content()->childCount(), 0u);
  EXPECT_EQ(serializeFragment(*f.body), String("<template id=\"t\"><p>a</p><span>b</span></template>"));
  RefPtr<dom::Document> other = dom::Document::createHTML();
  ExceptionState es;
  other->adoptNode(*t, es);
  EXPECT_EQ(&t->content()->document(), &other->ensureTemplateDocument());
  EXPECT_EQ(&t->content()->firstChild()->document(), &other->ensureTemplateDocument());
  EXPECT_EQ(t->shadowRootMode(), String(""));
  t->setShadowRootMode("OPEN");
  EXPECT_EQ(t->shadowRootMode(), String("open"));
  EXPECT_EQ(t->shadowRootSlotAssignment(), String("named"));
  t->setShadowRootSlotAssignment("Manual");
  EXPECT_EQ(t->shadowRootSlotAssignment(), String("manual"));
}

TEST(InteractiveScripting, SlotAssignedNodesFlattenAndAssign) {
  Fixture f;
  ExceptionState es;
  RefPtr<dom::Element> host = f.make("div");
  f.body->appendChild(host, es);
  RefPtr<dom::Element> a = f.make("span"), b = f.make("b");
  b->setAttribute(AtomicString("slot"), AtomicString("x"), es);
  host->appendChild(a, es);
  host->appendChild(b, es);
  dom::ShadowRootInit init;
  RefPtr<dom::ShadowRoot> root = host->attachShadow(init, es);
  RefPtr<HTMLSlotElement> def = f.make<HTMLSlotElement>("slot"), named = f.make<HTMLSlotElement>("slot");
  named->setAttribute(AtomicString("name"), AtomicString("x"), es);
  root->appendChild(def, es);
  root->appendChild(named, es);
  ASSERT_EQ(def->assignedNodes(AssignedNodesOptions{}).size(), 1u);
  EXPECT_EQ(def->assignedNodes(AssignedNodesOptions{})[0].get(), a.get());
  EXPECT_EQ(named->assignedElements(AssignedNodesOptions{})[0].get(), b.get());
  // Flatten: a slot inside a slot's fallback contributes its own assigned nodes.
  RefPtr<HTMLSlotElement> inner = f.make<HTMLSlotElement>("slot");
  EXPECT_TRUE(inner->assignedNodes(AssignedNodesOptions{true}).empty());  // not in a shadow tree
  // Manual assignment.
  RefPtr<dom::Element> host2 = f.make("div");
  f.body->appendChild(host2, es);
  RefPtr<dom::Element> c = f.make("i");
  host2->appendChild(c, es);
  dom::ShadowRootInit manual;
  manual.slotAssignment = dom::SlotAssignmentMode::Manual;
  RefPtr<dom::ShadowRoot> root2 = host2->attachShadow(manual, es);
  RefPtr<HTMLSlotElement> s2 = f.make<HTMLSlotElement>("slot");
  root2->appendChild(s2, es);
  EXPECT_TRUE(s2->assignedNodes(AssignedNodesOptions{}).empty());
  s2->assign({std::variant<RefPtr<dom::Element>, RefPtr<dom::Text>>(c)});
  ASSERT_EQ(s2->assignedNodes(AssignedNodesOptions{}).size(), 1u);
  EXPECT_EQ(c->assignedSlotInternal(), s2.get());
}

TEST(InteractiveScripting, NoscriptRendersOnlyWithoutScripting) {
  Fixture f;
  RefPtr<HTMLElement> n = f.make("noscript");
  EXPECT_FALSE(n->layoutObjectIsNeeded());
  f.doc->setScriptHost(nullptr);
  EXPECT_TRUE(n->layoutObjectIsNeeded());
  f.doc->setScriptHost(&f.scripts);
}

// --- details and summary -------------------------------------------------------------------------------------

TEST(InteractiveScripting, DetailsToggleEventsAndShadowTree) {
  Fixture f;
  f.markup(u"<details id=d><summary id=s>S</summary><p id=p>body</p></details>");
  RefPtr<HTMLDetailsElement> d(static_cast<HTMLDetailsElement*>(f.byId("d").get()));
  f.record(*d, "toggle", "d");
  dom::ShadowRoot* root = d->userAgentShadowRoot();
  ASSERT_TRUE(root);
  EXPECT_EQ(d->summarySlot()->getAttribute(AtomicString("id")), AtomicString("details-summary"));
  EXPECT_EQ(d->contentSlot()->getAttribute(AtomicString("pseudo")), AtomicString("details-content"));
  EXPECT_EQ(f.byId("s")->assignedSlotInternal(), d->summarySlot());
  EXPECT_EQ(f.byId("p")->assignedSlotInternal(), d->contentSlot());
  EXPECT_TRUE(d->contentSlot()->getAttribute(AtomicString("style")).string().contains(u"content-visibility: hidden"));
  // Summary activation toggles; open then close in one task coalesces into one event.
  auto& summary = static_cast<HTMLSummaryElement&>(*f.byId("s"));
  EXPECT_TRUE(summary.hasActivationBehavior());
  EXPECT_EQ(summary.tabIndex(), 0);
  RefPtr<dom::Event> click = dom::Event::create(AtomicString("click"));
  summary.activationBehavior(*click);
  EXPECT_TRUE(d->isOpen());
  EXPECT_FALSE(d->contentSlot()->getAttribute(AtomicString("style")).string().contains(u"content-visibility"));
  f.host.runAll();
  summary.activationBehavior(*click);
  summary.activationBehavior(*click);
  summary.activationBehavior(*click);
  f.host.runAll();
  EXPECT_EQ(join(f.events), "d:toggle(closed>open) d:toggle(open>closed)");
  // A second summary is not the summary for its parent details; a summary inserted first takes the slot.
  f.markup(u"<details id=d2><p>x</p><summary id=s1>1</summary><summary id=s2>2</summary></details>");
  auto* d2 = static_cast<HTMLDetailsElement*>(f.byId("d2").get());
  EXPECT_FALSE(static_cast<HTMLSummaryElement&>(*f.byId("s2")).hasActivationBehavior());
  EXPECT_EQ(d2->summaryForDetails(), f.byId("s1").get());
  ExceptionState es;
  RefPtr<dom::Element> first = f.make("summary");
  d2->insertBefore(first, d2->firstChild(), es);
  EXPECT_EQ(d2->summaryForDetails(), first.get());
  EXPECT_EQ(first->assignedSlotInternal(), d2->summarySlot());
  EXPECT_EQ(f.byId("s1")->assignedSlotInternal(), d2->contentSlot());
}

TEST(InteractiveScripting, DetailsExclusiveAccordion) {
  Fixture f;
  f.markup(u"<details id=a name=g open></details><details id=b name=g></details><details id=c name=G></details>"
           u"<details id=e name=''></details>");
  ExceptionState es;
  auto open = [&](const char* id) { f.byId(id)->setAttribute(AtomicString("open"), AtomicString(""), es); };
  auto isOpen = [&](const char* id) { return f.byId(id)->hasAttribute(AtomicString("open")); };
  open("b");
  EXPECT_FALSE(isOpen("a"));
  EXPECT_TRUE(isOpen("b"));
  open("c");  // names are case-sensitive
  EXPECT_TRUE(isOpen("b"));
  // Inserting an open member of a group that has one closes the inserted element.
  RefPtr<dom::Element> late = f.make("details");
  late->setAttribute(AtomicString("name"), AtomicString("g"), es);
  late->setAttribute(AtomicString("open"), AtomicString(""), es);
  f.body->appendChild(late, es);
  EXPECT_FALSE(late->hasAttribute(AtomicString("open")));
  EXPECT_TRUE(isOpen("b"));
  // Giving an open element a group name that has an open member closes it.
  open("e");
  f.byId("e")->setAttribute(AtomicString("name"), AtomicString("g"), es);
  EXPECT_FALSE(isOpen("e"));
}

// --- dialog ----------------------------------------------------------------------------------------------------

TEST(InteractiveScripting, DialogShowCloseAndEvents) {
  Fixture f;
  f.markup(u"<button id=outside>o</button><dialog id=d><input id=i><span id=b tabindex=0 autofocus>b</span></dialog>");
  RefPtr<HTMLDialogElement> d(static_cast<HTMLDialogElement*>(f.byId("d").get()));
  for (const char* t : {"beforetoggle", "toggle", "close", "cancel"}) f.record(*d, t, "d");
  ExceptionState es;
  f.byId("outside")->setAttribute(AtomicString("tabindex"), AtomicString("0"), es);
  f.byId("outside")->focus();
  d->show(es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(d->hasAttribute(AtomicString("open")));
  EXPECT_FALSE(d->isModal());
  EXPECT_EQ(openDialogs(*f.doc).size(), 1u);
  d->show(es);  // already open non-modally: nothing
  EXPECT_FALSE(es.hadException());
  d->showModal(es);  // open but not modal: InvalidStateError
  EXPECT_TRUE(es.hadException());
  d->close("v1");
  EXPECT_EQ(d->returnValue(), String("v1"));
  EXPECT_FALSE(d->hasAttribute(AtomicString("open")));
  EXPECT_TRUE(openDialogs(*f.doc).empty());
  f.host.runAll();
  EXPECT_EQ(join(f.events),
            "d:beforetoggle(closed>open) d:beforetoggle(open>closed) d:toggle(closed>closed) d:close");
  // Modal: top layer, :modal, autofocus delegate, focus restored on close.
  f.events.clear();
  ExceptionState es2;
  d->showModal(es2);
  EXPECT_FALSE(es2.hadException());
  EXPECT_TRUE(d->isModal());
  EXPECT_EQ(activeModalDialog(*f.doc), d.get());
  ASSERT_FALSE(f.doc->topLayerElements().empty());
  EXPECT_EQ(f.doc->topLayerElements().back().get(), d.get());
  EXPECT_EQ(f.doc->focusedElement(), f.byId("b").get());
  EXPECT_TRUE(isBlockedByModalDialog(*f.byId("outside")));
  EXPECT_FALSE(isBlockedByModalDialog(*f.byId("i")));
  EXPECT_EQ(d->closedBy(), String("closerequest"));
  d->close(String());
  EXPECT_EQ(d->returnValue(), String("v1"));  // no return value: unchanged
  EXPECT_FALSE(d->isModal());
  EXPECT_TRUE(f.doc->topLayerElements().empty());
  EXPECT_EQ(f.doc->focusedElement(), f.byId("outside").get());
  EXPECT_EQ(d->closedBy(), String("none"));
  f.host.runAll();
}

TEST(InteractiveScripting, DialogRequestCloseAndCloseWatchers) {
  Fixture f;
  f.markup(u"<dialog id=d></dialog>");
  RefPtr<HTMLDialogElement> d(static_cast<HTMLDialogElement*>(f.byId("d").get()));
  bool prevent = true;
  d->addEventListener(AtomicString("cancel"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
    f.events.push_back(e.cancelable() ? "cancel(cancelable)" : "cancel");
    if (prevent) e.preventDefault();
  }));
  f.record(*d, "close", "d");
  ExceptionState es;
  d->showModal(es);
  d->requestClose("rv");  // the cancel event is cancelable for requestClose()
  EXPECT_TRUE(d->hasAttribute(AtomicString("open")));
  prevent = false;
  d->requestClose("rv");
  EXPECT_FALSE(d->hasAttribute(AtomicString("open")));
  EXPECT_EQ(d->returnValue(), String("rv"));
  f.host.runAll();
  EXPECT_EQ(join(f.events), "cancel(cancelable) cancel(cancelable) d:close");
  // Escape (process close watchers) without user activation: the cancel event is not cancelable.
  f.events.clear();
  prevent = true;
  d->showModal(es);
  EXPECT_TRUE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  EXPECT_FALSE(d->hasAttribute(AtomicString("open")));
  f.host.runAll();
  EXPECT_EQ(join(f.events), "cancel d:close");
  // closedby=none: a close request does nothing; a non-modal dialog ignores it by default.
  f.events.clear();
  d->setClosedBy("none");
  d->showModal(es);
  EXPECT_FALSE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  EXPECT_TRUE(d->hasAttribute(AtomicString("open")));
  d->close(String());
  d->removeAttribute(AtomicString("closedby"));
  d->show(es);
  EXPECT_FALSE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  EXPECT_TRUE(d->hasAttribute(AtomicString("open")));
  d->setClosedBy("ANY");
  EXPECT_EQ(d->closedBy(), String("any"));
  EXPECT_TRUE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  EXPECT_FALSE(d->hasAttribute(AtomicString("open")));
  f.host.runAll();
}

TEST(InteractiveScripting, DialogRemovalAndAttributeRemoval) {
  Fixture f;
  f.markup(u"<dialog id=d></dialog>");
  RefPtr<HTMLDialogElement> d(static_cast<HTMLDialogElement*>(f.byId("d").get()));
  ExceptionState es;
  d->showModal(es);
  d->remove();
  EXPECT_FALSE(d->isModal());
  EXPECT_TRUE(f.doc->topLayerElements().empty());
  EXPECT_TRUE(openDialogs(*f.doc).empty());
  EXPECT_EQ(CloseWatcherManager::of(*f.doc).groupCount(), 0u);
  d->showModal(es);  // not connected
  EXPECT_TRUE(es.hadException());
  f.body->appendChild(d, es);
  ExceptionState es2;
  d->showModal(es2);
  d->removeAttribute(AtomicString("open"));  // Chrome: leaves the top layer, no events
  EXPECT_FALSE(d->isModal());
  EXPECT_TRUE(f.doc->topLayerElements().empty());
  // An open dialog inserted later is set up (close watcher, open dialogs list).
  RefPtr<HTMLDialogElement> late = f.make<HTMLDialogElement>("dialog");
  late->setAttribute(AtomicString("open"), AtomicString(""), es);
  EXPECT_TRUE(openDialogs(*f.doc).empty());
  f.body->appendChild(late, es);
  EXPECT_EQ(openDialogs(*f.doc).size(), 1u);
  f.host.runAll();
}

TEST(InteractiveScripting, DialogLightDismiss) {
  Fixture f;
  f.markup(u"<dialog id=d closedby=any><p id=inner>x</p></dialog><p id=out>y</p>");
  RefPtr<HTMLDialogElement> d(static_cast<HTMLDialogElement*>(f.byId("d").get()));
  ExceptionState es;
  d->showModal(es);
  auto outside = [](dom::Event&, HTMLDialogElement&) { return true; };
  auto inside = [](dom::Event&, HTMLDialogElement&) { return false; };
  lightDismissOpenDialogs(*f.pointer("pointerdown", *f.byId("inner")), inside);
  lightDismissOpenDialogs(*f.pointer("pointerup", *f.byId("inner")), inside);
  EXPECT_TRUE(d->hasAttribute(AtomicString("open")));
  lightDismissOpenDialogs(*f.pointer("pointerdown", *d), outside);  // the ::backdrop
  lightDismissOpenDialogs(*f.pointer("pointerup", *d), outside);
  EXPECT_FALSE(d->hasAttribute(AtomicString("open")));
  f.host.runAll();
}

// --- popover ---------------------------------------------------------------------------------------------------

TEST(InteractiveScripting, PopoverShowHideToggle) {
  Fixture f;
  f.markup(u"<div id=p popover>p</div><div id=none>n</div>");
  RefPtr<HTMLElement> p = f.byId("p");
  for (const char* t : {"beforetoggle", "toggle"}) f.record(*p, t, "p");
  ExceptionState es;
  EXPECT_EQ(popoverAttributeState(*p), PopoverState::Auto);
  showPopover(*p, nullptr, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(isPopoverShowing(*p));
  EXPECT_EQ(showingAutoPopovers(*f.doc).size(), 1u);
  EXPECT_EQ(f.doc->topLayerElements().back().get(), p.get());
  showPopover(*p, nullptr, es);  // already showing: nothing
  EXPECT_FALSE(es.hadException());
  hidePopover(*p, es);
  EXPECT_FALSE(isPopoverShowing(*p));
  EXPECT_TRUE(f.doc->topLayerElements().empty());
  f.host.runAll();
  EXPECT_EQ(join(f.events), "p:beforetoggle(closed>open) p:beforetoggle(open>closed) p:toggle(closed>closed)");
  EXPECT_TRUE(togglePopover(*p, true, nullptr, es));
  EXPECT_TRUE(togglePopover(*p, true, nullptr, es));
  EXPECT_FALSE(togglePopover(*p, std::nullopt, nullptr, es));
  EXPECT_FALSE(es.hadException());
  // Errors.
  ExceptionState e1, e2, e3;
  showPopover(*f.byId("none"), nullptr, e1);
  EXPECT_EQ(e1.code(), DOMExceptionCode::NotSupportedError);
  RefPtr<HTMLElement> detached = f.make("div");
  detached->setAttribute(AtomicString("popover"), AtomicString("manual"), e2);
  showPopover(*detached, nullptr, e2);
  EXPECT_EQ(e2.code(), DOMExceptionCode::InvalidStateError);
  hidePopover(*detached, e3);  // hiding a hidden popover: nothing
  EXPECT_FALSE(e3.hadException());
  // beforetoggle can cancel showing.
  f.events.clear();
  p->addEventListener(AtomicString("beforetoggle"), makeRef<dom::NativeEventListener>([](dom::Event& e) {
    if (static_cast<dom::ToggleEvent&>(e).newState() == "open") e.preventDefault();
  }));
  showPopover(*p, nullptr, es);
  EXPECT_FALSE(isPopoverShowing(*p));
  f.host.runAll();
}

TEST(InteractiveScripting, PopoverAutoStackAndNesting) {
  Fixture f;
  f.markup(u"<div id=a popover><div id=b popover></div></div><div id=c popover></div><div id=m popover=manual></div>"
           u"<div id=h popover=hint></div><button id=inv popovertarget=c>c</button>");
  ExceptionState es;
  RefPtr<HTMLElement> a = f.byId("a"), b = f.byId("b"), c = f.byId("c"), m = f.byId("m"), h = f.byId("h");
  showPopover(*a, nullptr, es);
  showPopover(*b, nullptr, es);  // nested in a: a stays open
  EXPECT_TRUE(isPopoverShowing(*a) && isPopoverShowing(*b));
  EXPECT_EQ(showingAutoPopovers(*f.doc).size(), 2u);
  showPopover(*m, nullptr, es);  // manual popovers do not close auto ones
  EXPECT_TRUE(isPopoverShowing(*a) && isPopoverShowing(*m));
  showPopover(*h, nullptr, es);  // hint popovers do not close auto ones
  EXPECT_TRUE(isPopoverShowing(*a) && isPopoverShowing(*h));
  EXPECT_EQ(showingHintPopovers(*f.doc).size(), 1u);
  showPopover(*c, nullptr, es);  // unrelated auto popover: hides the stack and the hint popover
  EXPECT_FALSE(isPopoverShowing(*a) || isPopoverShowing(*b) || isPopoverShowing(*h));
  EXPECT_TRUE(isPopoverShowing(*c) && isPopoverShowing(*m));
  hidePopover(*c, es);
  // The invoker (source) makes the popover its ancestor's child: showing c from an invoker inside a keeps a.
  showPopover(*a, nullptr, es);
  RefPtr<HTMLElement> innerInvoker = f.make("button");
  a->appendChild(innerInvoker, es);
  showPopover(*c, innerInvoker.get(), es);
  EXPECT_TRUE(isPopoverShowing(*a) && isPopoverShowing(*c));
  EXPECT_EQ(popoverInvoker(*c), innerInvoker.get());
  EXPECT_EQ(popoverImplicitAnchor(*c), innerInvoker.get());
  // Hiding a hides its descendants in the stack.
  hidePopover(*a, es);
  EXPECT_FALSE(isPopoverShowing(*c));
  EXPECT_EQ(popoverInvoker(*c), nullptr);
  // The popover attribute changing state hides a showing popover.
  showPopover(*a, nullptr, es);
  popoverAttributeChanged(*a, AtomicString(""), AtomicString("manual"));
  EXPECT_FALSE(isPopoverShowing(*a));
  // Removal hides (the removing steps; also detected lazily).
  showPopover(*b, nullptr, es);
  showPopover(*a, nullptr, es);
  a->remove();
  popoverRemovingSteps(*a);
  EXPECT_FALSE(isPopoverShowing(*a));
  f.host.runAll();
}

TEST(InteractiveScripting, PopoverLightDismissAndTargetActivation) {
  Fixture f;
  f.markup(u"<div id=a popover><span id=in>in</span></div><p id=out>out</p>"
           u"<button id=t popovertarget=a>t</button><button id=s popovertarget=a popovertargetaction=show>s</button>"
           u"<button id=h popovertarget=a popovertargetaction=HIDE>h</button><button id=d disabled popovertarget=a>d</button>");
  RefPtr<HTMLElement> a = f.byId("a");
  ExceptionState es;
  showPopover(*a, nullptr, es);
  lightDismissOpenPopovers(*f.pointer("pointerdown", *f.byId("in")));
  lightDismissOpenPopovers(*f.pointer("pointerup", *f.byId("in")));
  EXPECT_TRUE(isPopoverShowing(*a));
  // Pointer down inside, up outside: different targets, nothing happens.
  lightDismissOpenPopovers(*f.pointer("pointerdown", *f.byId("in")));
  lightDismissOpenPopovers(*f.pointer("pointerup", *f.byId("out")));
  EXPECT_TRUE(isPopoverShowing(*a));
  lightDismissOpenPopovers(*f.pointer("pointerdown", *f.byId("out")));
  lightDismissOpenPopovers(*f.pointer("pointerup", *f.byId("out")));
  EXPECT_FALSE(isPopoverShowing(*a));
  // A click on the invoker does not light dismiss its popover (the invoker counts as inside).
  showPopover(*a, nullptr, es);
  lightDismissOpenPopovers(*f.pointer("pointerdown", *f.byId("t")));
  lightDismissOpenPopovers(*f.pointer("pointerup", *f.byId("t")));
  EXPECT_TRUE(isPopoverShowing(*a));
  hidePopover(*a, es);
  EXPECT_EQ(popoverTargetAction(*f.byId("h")), String("hide"));
  EXPECT_EQ(popoverTargetAction(*f.byId("t")), String("toggle"));
  runPopoverTargetActivation(*f.byId("t"), f.byId("t").get());
  EXPECT_TRUE(isPopoverShowing(*a));
  EXPECT_EQ(popoverInvoker(*a), f.byId("t").get());
  runPopoverTargetActivation(*f.byId("s"), f.byId("s").get());
  EXPECT_TRUE(isPopoverShowing(*a));
  runPopoverTargetActivation(*f.byId("t"), f.byId("t").get());
  EXPECT_FALSE(isPopoverShowing(*a));
  runPopoverTargetActivation(*f.byId("h"), f.byId("h").get());
  EXPECT_FALSE(isPopoverShowing(*a));
  runPopoverTargetActivation(*f.byId("d"), f.byId("d").get());
  EXPECT_FALSE(isPopoverShowing(*a));
  f.host.runAll();
}

TEST(InteractiveScripting, CommandInvokers) {
  Fixture f;
  f.markup(u"<div id=p popover>p</div><dialog id=dlg></dialog><div id=plain></div>"
           u"<button id=tp commandfor=p command=toggle-popover>1</button>"
           u"<button id=sm commandfor=dlg command=show-modal>2</button>"
           u"<button id=cl commandfor=dlg command=close value=bye>3</button>"
           u"<button id=cu commandfor=plain command=--custom>4</button>"
           u"<button id=bad commandfor=plain command=show-modal>5</button>"
           u"<button id=unk commandfor=p command=nonsense>6</button>");
  std::vector<std::string> commands;
  for (const char* id : {"p", "dlg", "plain"})
    f.byId(id)->addEventListener(AtomicString("command"), makeRef<dom::NativeEventListener>([&, id](dom::Event& e) {
      auto& c = static_cast<dom::CommandEvent&>(e);
      commands.push_back(std::string(id) + ":" + c.command().toUtf8() + (c.source() ? "@" + c.source()->idAttribute().string().toUtf8() : ""));
    }));
  RefPtr<dom::Event> click = dom::Event::create(AtomicString("click"));
  auto activate = [&](const char* id) { return runButtonInvokerActivation(*f.byId(id), *click); };
  EXPECT_EQ(commandState(*f.byId("cu")), CommandState::Custom);
  EXPECT_EQ(commandState(*f.byId("unk")), CommandState::Unknown);
  EXPECT_TRUE(activate("tp"));
  EXPECT_TRUE(isPopoverShowing(*f.byId("p")));
  EXPECT_TRUE(activate("tp"));
  EXPECT_FALSE(isPopoverShowing(*f.byId("p")));
  auto* dlg = static_cast<HTMLDialogElement*>(f.byId("dlg").get());
  EXPECT_TRUE(activate("sm"));
  EXPECT_TRUE(dlg->isModal());
  EXPECT_TRUE(activate("cl"));
  EXPECT_FALSE(dlg->hasAttribute(AtomicString("open")));
  EXPECT_EQ(dlg->returnValue(), String("bye"));
  EXPECT_TRUE(activate("cu"));
  EXPECT_TRUE(activate("bad"));  // a div has no command steps: no event
  EXPECT_TRUE(activate("unk"));
  RefPtr<HTMLElement> lone = f.make("button");
  EXPECT_FALSE(runButtonInvokerActivation(*lone, *click));
  EXPECT_EQ(join(commands), "p:toggle-popover@tp p:toggle-popover@tp dlg:show-modal@sm dlg:close@cl plain:--custom@cu");
  f.host.runAll();
}

TEST(InteractiveScripting, CloseWatcherInterface) {
  Fixture f;
  ExceptionState es;
  RefPtr<CloseWatcher> w1 = CloseWatcher::create(*f.doc, {}, es);
  RefPtr<CloseWatcher> w2 = CloseWatcher::create(*f.doc, {}, es);
  ASSERT_TRUE(w1 && w2);
  // Without user activation every watcher joins the one allowed group.
  EXPECT_EQ(CloseWatcherManager::of(*f.doc).groupCount(), 1u);
  f.record(*w1, "cancel", "w1");
  f.record(*w1, "close", "w1");
  f.record(*w2, "cancel", "w2");
  f.record(*w2, "close", "w2");
  w2->requestClose();
  EXPECT_FALSE(w2->hasPendingActivity());
  EXPECT_EQ(join(f.events), "w2:cancel w2:close");
  w2->requestClose();  // inactive now
  // With user activation the next watcher starts a new group; a close request then only closes that group.
  CloseWatcherManager::of(*f.doc).notifyUserActivation();
  RefPtr<CloseWatcher> w3 = CloseWatcher::create(*f.doc, {}, es);
  f.record(*w3, "close", "w3");
  EXPECT_EQ(CloseWatcherManager::of(*f.doc).groupCount(), 2u);
  f.events.clear();
  EXPECT_TRUE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  EXPECT_EQ(join(f.events), "w3:close");
  EXPECT_TRUE(w1->hasPendingActivity());
  w1->destroy();
  EXPECT_FALSE(CloseWatcherManager::of(*f.doc).processCloseWatchers());
  // An aborted signal destroys the watcher.
  RefPtr<dom::AbortController> controller = dom::AbortController::create(*f.doc);
  CloseWatcherOptions options;
  options.signal = &controller->signal();
  RefPtr<CloseWatcher> w4 = CloseWatcher::create(*f.doc, options, es);
  EXPECT_TRUE(w4->hasPendingActivity());
  controller->abort(JSValueSlot());
  EXPECT_FALSE(w4->hasPendingActivity());
  // A document without a browsing context cannot create one.
  RefPtr<dom::Document> inert = dom::Document::createHTML();
  ExceptionState e2;
  EXPECT_FALSE(CloseWatcher::create(*inert, {}, e2));
  EXPECT_EQ(e2.code(), DOMExceptionCode::InvalidStateError);
}

// --- Document APIs --------------------------------------------------------------------------------------------

TEST(InteractiveScripting, DesignModeAndExecCommand) {
  Fixture f;
  EXPECT_EQ(designMode(*f.doc), String("off"));
  setDesignMode(*f.doc, "ON");
  EXPECT_EQ(designMode(*f.doc), String("on"));
  setDesignMode(*f.doc, "maybe");  // ignored
  EXPECT_EQ(designMode(*f.doc), String("on"));
  setDesignMode(*f.doc, "off");
  EXPECT_EQ(designMode(*f.doc), String("off"));
  ExceptionState es;
  EXPECT_FALSE(execCommand(*f.doc, "bold", false, "", es));
  EXPECT_TRUE(queryCommandSupported(*f.doc, "BOLD", es));
  EXPECT_FALSE(queryCommandSupported(*f.doc, "frobnicate", es));
  EXPECT_FALSE(queryCommandState(*f.doc, "bold", es));
  EXPECT_EQ(queryCommandValue(*f.doc, "fontName", es), String(""));
  struct Handler final : EditingCommandHandler {
    std::vector<std::string> calls;
    bool execCommand(dom::Document&, const String& c, bool, const String& v) override {
      calls.push_back(c.toUtf8() + "=" + v.toUtf8());
      return true;
    }
    bool queryCommandEnabled(dom::Document&, const String&) override { return true; }
    bool queryCommandIndeterm(dom::Document&, const String&) override { return false; }
    bool queryCommandState(dom::Document&, const String&) override { return true; }
    String queryCommandValue(dom::Document&, const String&) override { return "x"; }
  } handler;
  setEditingCommandHandler(&handler);
  EXPECT_TRUE(execCommand(*f.doc, "insertText", false, "hi", es));
  EXPECT_FALSE(execCommand(*f.doc, "nonsense", false, "hi", es));
  EXPECT_TRUE(queryCommandEnabled(*f.doc, "bold", es));
  EXPECT_EQ(queryCommandValue(*f.doc, "bold", es), String("x"));
  setEditingCommandHandler(nullptr);
  EXPECT_EQ(join(handler.calls), "insertText=hi");
  dom::Document::Init xml;
  xml.type = dom::DocumentType_::XML;
  xml.contentType = "application/xml";
  RefPtr<dom::Document> xmlDoc = dom::Document::create(xml);
  ExceptionState e2;
  execCommand(*xmlDoc, "bold", false, "", e2);
  EXPECT_EQ(e2.code(), DOMExceptionCode::InvalidStateError);
}

TEST(InteractiveScripting, DocumentOpenWriteClose) {
  Fixture f;
  f.parse(u"<!doctype html><p>old</p>");
  ExceptionState es;
  EXPECT_EQ(openDocument(*f.doc, String(), String(), es), f.doc.get());
  writeDocument(*f.doc, {u"<p id=new>new</p>"}, es);
  writelnDocument(*f.doc, {u"<i>", u"x</i>"}, es);
  documentClose(*f.doc, es);
  f.host.runAll();
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(f.doc->getElementById(AtomicString("new")));
  EXPECT_EQ(f.doc->body()->textContent(), String("newx\n"));
  // The window form needs a browsing context and the browser's hook.
  EXPECT_EQ(openDocument(*f.doc, "u", "n", "f", es), nullptr);
  RefPtr<dom::Document> inert = dom::Document::createHTML();
  ExceptionState e2;
  openDocument(*inert, "u", "n", "f", e2);
  EXPECT_EQ(e2.code(), DOMExceptionCode::InvalidAccessError);
}

// Untrusted input: markup with every element of the package in odd states, mutated and parsed, must not crash.
TEST(InteractiveScripting, RobustnessSweep) {
  Fixture f;
  const char16_t* fragments[] = {
      u"<details open name=x><summary><details open name=x><summary>",
      u"<dialog open><dialog open><form method=dialog><button>",
      u"<div popover=hint><div popover><div popover=manual>",
      u"<template><script>no</script><template><slot>",
      u"<script type=module src=''></script><script src=javascript:1></script><script type=importmap src=x>",
      u"<button commandfor=x command=show-modal><dialog id=x popover open>",
      u"<slot name=a><slot name=b></slot></slot><noscript><p>",
  };
  ExceptionState es;
  for (int round = 0; round < 3; ++round) {
    for (const char16_t* m : fragments) {
      f.markup(m);
      for (dom::Element* e = dom::ElementTraversal::firstWithin(*f.body); e; e = dom::ElementTraversal::next(*e, f.body.get())) {
        if (!e->isHTMLElement()) continue;
        auto& h = static_cast<HTMLElement&>(*e);
        IgnoredExceptionState ignored;
        if (HTMLDialogElement* d = asDialog(e)) {
          d->showModal(ignored);
          d->requestClose("x");
          d->show(ignored);
          d->close(String());
        }
        if (popoverAttributeState(h) != PopoverState::None) {
          showPopover(h, nullptr, ignored);
          togglePopover(h, round == 1, nullptr, ignored);
        }
        RefPtr<dom::Event> click = dom::Event::create(AtomicString("click"));
        runButtonInvokerActivation(h, *click);
        runPopoverTargetActivation(h, e);
        h.toggleAttribute(AtomicString("open"), std::nullopt, es);
      }
      CloseWatcherManager::of(*f.doc).processCloseWatchers();
      f.host.runAll();
      f.body->removeAllChildren();
      f.host.runAll();
    }
  }
  EXPECT_TRUE(openDialogs(*f.doc).empty());
}

// Event handlers that show and hide popovers from inside beforetoggle (the "showing or hiding" guards of HTML §6.12.2)
// leave a consistent state and never recurse without bound.
TEST(InteractiveScripting, PopoverReentrancy) {
  Fixture f;
  f.markup(u"<div id=a popover></div><div id=b popover></div><div id=c popover=hint></div>");
  RefPtr<HTMLElement> a = f.byId("a"), b = f.byId("b"), c = f.byId("c");
  int depth = 0;
  auto handler = [&](HTMLElement& self, HTMLElement& other) {
    return makeRef<dom::NativeEventListener>([&, self = RefPtr<HTMLElement>(&self), other = RefPtr<HTMLElement>(&other)](dom::Event&) {
      if (++depth > 50) return;
      IgnoredExceptionState es;
      togglePopover(*other, std::nullopt, nullptr, es);
      hidePopover(*self, es);
      showPopover(*self, nullptr, es);
    });
  };
  a->addEventListener(AtomicString("beforetoggle"), handler(*a, *b));
  b->addEventListener(AtomicString("beforetoggle"), handler(*b, *c));
  c->addEventListener(AtomicString("beforetoggle"), handler(*c, *a));
  for (int i = 0; i < 4; ++i) {
    ExceptionState es;
    togglePopover(*a, std::nullopt, nullptr, es);
    togglePopover(*c, std::nullopt, nullptr, es);
    f.host.runAll();
  }
  // Every showing popover is in the top layer and in exactly one list.
  size_t showing = 0;
  for (const RefPtr<HTMLElement>& p : {a, b, c}) {
    if (!isPopoverShowing(*p)) continue;
    ++showing;
    const auto& top = f.doc->topLayerElements();
    EXPECT_TRUE(std::any_of(top.begin(), top.end(), [&](const RefPtr<dom::Element>& e) { return e == p; }));
  }
  EXPECT_EQ(showing, showingAutoPopovers(*f.doc).size() + showingHintPopovers(*f.doc).size());
  EXPECT_EQ(showing, f.doc->topLayerElements().size());
}

// Truncations of a document mixing every script kind with dialogs, details and popovers, parsed by the network
// parser with scripting on: no crash, and every parse ends (no script left blocking the parser).
TEST(InteractiveScripting, ParserTruncationSweep) {
  const std::u16string page =
      u"<!doctype html><script>a</script><script src='data:text/javascript,b'></script><script defer src='data:,c'>"
      u"</script><script type=module>m</script><script async src='data:,d'></script><script type=importmap>{}</script>"
      u"<details name=n open><summary>s</summary>x</details><details name=n open></details><dialog open>d</dialog>"
      u"<div popover>p</div><template><script>t</script></template><noscript><p>n</p></noscript><script>e</script>";
  for (size_t cut = 0; cut <= page.size(); cut += 7) {
    Fixture f;
    f.parse(std::u16string(page.substr(0, cut)).c_str());
    EXPECT_EQ(ScriptRunner::of(*f.doc).pendingParsingBlockingScript(), nullptr);
    EXPECT_FALSE(ScriptRunner::of(*f.doc).hasPendingAsapScripts());
  }
}
