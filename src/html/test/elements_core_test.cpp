// html-elements-core: HTMLElement, metadata, sections, text-level, tables, obsolete elements and event handlers.
#include <algorithm>
#include <map>

#include "base/base64.h"
#include "css/om/css_rule.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/event.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "style/computed/computed_style_declaration.h"
#include "style/style_engine.h"
#include "html/elements/metadata/document_glue.h"
#include "html/elements/metadata/html_link_element.h"
#include "html/elements/metadata/html_metadata_elements.h"
#include "html/elements/metadata/html_style_element.h"
#include "html/elements/obsolete/html_obsolete_elements.h"
#include "html/elements/sections/aria_reflection.h"
#include "html/elements/sections/core_support.h"
#include "html/elements/sections/html_sections.h"
#include "html/elements/tables/html_table_elements.h"
#include "html/elements/text/html_text_elements.h"
#include "html/event_handlers.h"
#include "html/serializer.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::html;

#define EXPECT_KEYWORD(actual, expected) \
  do {                                    \
    const char* wt_k_ = (actual);         \
    EXPECT_TRUE(wt_k_ != nullptr);        \
    if (wt_k_) { EXPECT_EQ(std::string(wt_k_), std::string(expected)); } \
  } while (0)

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
  void navigate(const url::URL& url, const String& target, bool replace) override {
    navigations.push_back(url.serialize() + "|" + target.toUtf8() + (replace ? "|replace" : ""));
  }
  String userAgent() const override { return "test"; }
  void didChangeTitle(const String& title) override { titles.push_back(title.toUtf8()); }
  void requestFocusChange(dom::Element* element) override { focused = element; }
  void runAll() {
    for (int i = 0; i < 400; ++i) {
      loop_.performMicrotaskCheckpoint();
      loop_.runReadyTasks();
      loop_.performMicrotaskCheckpoint();
      if (fetcher_.isIdle() && !loop_.hasPendingWork()) return;
      if (!fetcher_.isIdle()) loop_.waitForWork(0.02);
    }
  }
  std::vector<std::string> navigations, titles;
  dom::Element* focused = nullptr;
  EventLoop loop_;

 private:
  loader::ResourceFetcher fetcher_;

 public:
  RefPtr<WindowTarget> window;
};

// A script host whose attribute handlers record the event type and the body they were made from.
class RecordingScriptHost final : public dom::ScriptHost {
 public:
  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document&, const String&, const url::URL&, int, bool) override { return true; }
  void fetchModuleGraph(dom::Document&, const dom::ModuleSource&, const dom::ModuleFetchOptions&, std::function<void(RefPtr<dom::ModuleScript>)> ready) override { ready(nullptr); }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript&) override {}
  void registerImportMap(dom::Document&, const String&, const url::URL&) override {}
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString& type, const String& body, const url::URL&, int) override {
    created.push_back(type.toUtf8() + ":" + body.toUtf8());
    std::string label = type.toUtf8() + ":" + body.toUtf8();
    return makeRef<dom::NativeEventListener>([this, label](dom::Event&) { fired.push_back(label); });
  }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
  std::vector<std::string> created, fired;
};

struct Collector : dom::PresentationalHintCollector {
  void add(const char* property, const String& value) override { declarations[property] = value.toUtf8(); }
  std::map<std::string, std::string> declarations;
  std::string operator[](const char* k) { return declarations.count(k) ? declarations[k] : std::string("<none>"); }
};

struct Fixture {
  explicit Fixture(bool scripting = false) {
    registerHTMLElements();
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("http://example.test/dir/page.html"));
    init.host = &host;
    doc = dom::Document::create(init);
    if (scripting) doc->setScriptHost(&scripts);
    html = doc->createElement(AtomicString("html"), es);
    doc->appendChild(html, es);
    head = doc->createElement(AtomicString("head"), es);
    html->appendChild(head, es);
    body = doc->createElement(AtomicString("body"), es);
    html->appendChild(body, es);
  }
  template <class T>
  RefPtr<T> make(const char* tag) {
    return RefPtr<T>(dynamic_cast<T*>(doc->createElement(AtomicString(tag), es).get()));
  }
  void markup(const char16_t* text) {
    ExceptionState e;
    body->setTextContent("", e);
    setInnerHTML(*body, text, e);
  }
  void record(dom::EventTarget& target, const char* type, const std::string& label) {
    target.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([this, label](dom::Event&) { events.push_back(label); }));
  }
  Host host;
  RecordingScriptHost scripts;
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> html, head, body;
  ExceptionState es;
  std::vector<std::string> events;
};

dom::QualifiedName qn(const char* name) { return dom::QualifiedName::attribute(AtomicString(name)); }
AtomicString attr(const char* s) { return AtomicString(s); }

std::string cssURL(const std::string& text) { return "data:text/css;base64," + base64Encode(asBytes(text)); }
Collector hints(const dom::Element& e) {
  Collector c;
  e.collectPresentationalHints(c);
  return c;
}
void fire(dom::EventTarget& target, const char* type) { target.dispatchEvent(*dom::Event::create(AtomicString(type), false, false)); }

}  // namespace

// --- event handlers (HTML §8.1.8.1) --------------------------------------------------------------------------------------------

TEST(CoreEventHandlers, ValueKeepsItsListenerPosition) {
  Fixture f;
  auto div = f.make<HTMLDivElement>("div");
  std::vector<std::string> order;
  auto make = [&](const char* label) {
    return RefPtr<dom::EventListener>(makeRef<dom::NativeEventListener>([&order, label](dom::Event&) { order.push_back(label); }));
  };
  div->setAttributeEventHandler(AtomicString("click"), make("handler-1"));
  div->addEventListener(AtomicString("click"), make("listener"), false);
  div->setAttributeEventHandler(AtomicString("click"), make("handler-2"));  // replaced: same position
  fire(*div, "click");
  EXPECT_EQ(order, (std::vector<std::string>{"handler-2", "listener"}));
  EXPECT_TRUE(div->onclick() != nullptr);
  div->setAttributeEventHandler(AtomicString("click"), nullptr);  // deactivated
  EXPECT_TRUE(div->onclick() == nullptr);
  order.clear();
  fire(*div, "click");
  EXPECT_EQ(order, (std::vector<std::string>{"listener"}));
  div->setAttributeEventHandler(AtomicString("click"), make("handler-3"));  // re-activated: now last
  order.clear();
  fire(*div, "click");
  EXPECT_EQ(order, (std::vector<std::string>{"listener", "handler-3"}));
}

TEST(CoreEventHandlers, ContentAttributesUseTheScriptHost) {
  Fixture f(true);
  auto div = f.make<HTMLDivElement>("div");
  div->setAttribute(qn("onclick"), attr("a()"));
  div->setAttribute(qn("onfoo"), attr("never()"));  // not an event handler content attribute
  div->setAttribute(qn("onpointerdown"), attr("p()"));
  EXPECT_EQ(f.scripts.created, (std::vector<std::string>{"click:a()", "pointerdown:p()"}));
  fire(*div, "click");
  EXPECT_EQ(f.scripts.fired, (std::vector<std::string>{"click:a()"}));
  div->removeAttribute(qn("onclick"));
  EXPECT_TRUE(div->onclick() == nullptr);
  fire(*div, "click");
  EXPECT_EQ(f.scripts.fired.size(), 1u);
  // Without scripting the attribute creates no handler.
  Fixture off;
  auto d2 = off.make<HTMLDivElement>("div");
  d2->setAttribute(qn("onclick"), attr("a()"));
  EXPECT_TRUE(d2->onclick() == nullptr);
}

TEST(CoreEventHandlers, BodyAndFramesetHandlersAreTheWindows) {
  Fixture f(true);
  auto frameset = f.make<HTMLFrameSetElement>("frameset");
  f.body->setAttribute(qn("onload"), attr("loaded()"));
  f.body->setAttribute(qn("onclick"), attr("clicked()"));  // an ordinary handler stays on the element
  auto* body = static_cast<HTMLBodyElement*>(f.body.get());
  EXPECT_TRUE(body->onload() != nullptr);
  EXPECT_TRUE(windowEventHandlers(*f.doc).get(AtomicString("load")) != nullptr);
  EXPECT_TRUE(windowEventHandlers(*f.doc).get(AtomicString("click")) == nullptr);
  fire(*f.host.window, "load");
  EXPECT_EQ(f.scripts.fired, (std::vector<std::string>{"load:loaded()"}));
  // The frameset shares the map: setting its onunload replaces nothing else and onload is already set.
  frameset->setOnunload(makeRef<dom::NativeEventListener>([&f](dom::Event&) { f.events.push_back("unload"); }));
  fire(*f.host.window, "unload");
  EXPECT_EQ(f.events, (std::vector<std::string>{"unload"}));
  EXPECT_TRUE(isWindowReflectingHandlerType(AtomicString("scroll")));
  EXPECT_TRUE(isWindowReflectingHandlerType(AtomicString("beforeunload")));
  EXPECT_FALSE(isWindowReflectingHandlerType(AtomicString("click")));
  EXPECT_TRUE(isGlobalEventHandlerType(AtomicString("touchstart")));
}

// --- HTMLElement ---------------------------------------------------------------------------------------------------------------

TEST(CoreHTMLElement, HiddenAndEnumeratedAttributes) {
  Fixture f;
  auto d = f.make<HTMLElement>("span");
  d->setHidden(HiddenValue(std::variant<bool, double, String>(true)));
  EXPECT_TRUE(d->hasAttribute(qn("hidden")));
  EXPECT_TRUE(std::get<bool>(*d->hidden()));
  d->setHidden(HiddenValue(std::variant<bool, double, String>(String("Until-Found"))));
  EXPECT_EQ(d->getAttribute(qn("hidden")).string(), String("until-found"));
  EXPECT_EQ(std::get<String>(*d->hidden()), String("until-found"));
  d->setHidden(HiddenValue(std::variant<bool, double, String>(0.0)));
  EXPECT_FALSE(d->hasAttribute(qn("hidden")));
  d->setHidden(HiddenValue(std::variant<bool, double, String>(String("anything"))));
  EXPECT_EQ(d->getAttribute(qn("hidden")).string(), String(""));
  d->setHidden(std::nullopt);
  EXPECT_FALSE(d->hasAttribute(qn("hidden")));

  d->setAttribute(qn("dir"), attr("RTL"));
  EXPECT_EQ(d->dir(), String("rtl"));
  d->setAttribute(qn("dir"), attr("sideways"));
  EXPECT_EQ(d->dir(), String(""));
  d->setAttribute(qn("inputmode"), attr("NUMERIC"));
  EXPECT_EQ(d->inputMode(), String("numeric"));
  d->setAttribute(qn("inputmode"), attr("bogus"));
  EXPECT_EQ(d->inputMode(), String(""));
  d->setAttribute(qn("enterkeyhint"), attr("Go"));
  EXPECT_EQ(d->enterKeyHint(), String("go"));
  EXPECT_EQ(d->autocapitalize(), String(""));
  d->setAttribute(qn("autocapitalize"), attr("bogus"));
  EXPECT_EQ(d->autocapitalize(), String("sentences"));  // Chrome
  d->setAttribute(qn("autocapitalize"), attr("off"));
  EXPECT_EQ(d->autocapitalize(), String("none"));
  d->setAttribute(qn("autocapitalize"), attr("on"));
  EXPECT_EQ(d->autocapitalize(), String("sentences"));
  EXPECT_EQ(d->writingSuggestions(), String("true"));
  d->setWritingSuggestions("false");
  EXPECT_EQ(d->writingSuggestions(), String("false"));
  d->setAttribute(qn("writingsuggestions"), attr("maybe"));
  EXPECT_EQ(d->writingSuggestions(), String("true"));
  EXPECT_TRUE(d->autocorrect());
  d->setAutocorrect(false);
  EXPECT_EQ(d->getAttribute(qn("autocorrect")).string(), String("off"));
  EXPECT_FALSE(d->autocorrect());
  EXPECT_EQ(d->headingOffset(), 0u);
  d->setAttribute(qn("headingoffset"), attr("99"));
  EXPECT_EQ(d->headingOffset(), 8u);  // clamped to the range
}

TEST(CoreHTMLElement, PopoverContentEditableAndTabIndex) {
  Fixture f;
  auto d = f.make<HTMLElement>("div");
  EXPECT_TRUE(d->popover().isNull());
  d->setAttribute(qn("popover"), attr(""));
  EXPECT_EQ(d->popover(), String("auto"));
  d->setAttribute(qn("popover"), attr("HINT"));
  EXPECT_EQ(d->popover(), String("hint"));
  d->setAttribute(qn("popover"), attr("whatever"));
  EXPECT_EQ(d->popover(), String("manual"));
  d->setPopover(String());
  EXPECT_FALSE(d->hasAttribute(qn("popover")));

  ExceptionState es;
  d->setContentEditable("PLAINTEXT-ONLY", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(d->contentEditable(), String("plaintext-only"));
  EXPECT_TRUE(d->isContentEditable());
  ExceptionState bad;
  d->setContentEditable("maybe", bad);
  EXPECT_TRUE(bad.hadException());
  d->setContentEditable("inherit", es);
  EXPECT_FALSE(d->hasAttribute(qn("contenteditable")));
  Collector c;
  d->setAttribute(qn("contenteditable"), attr("true"));
  d->collectPresentationalHints(c);
  EXPECT_EQ(c["-webkit-user-modify"], "read-write");

  d->removeAttribute(qn("contenteditable"));
  EXPECT_EQ(d->tabIndex(), -1);
  d->setTabIndex(3);
  EXPECT_EQ(d->getAttribute(qn("tabindex")).string(), String("3"));
  EXPECT_EQ(d->tabIndex(), 3);
  auto a = f.make<HTMLAnchorElement>("a");
  EXPECT_EQ(a->tabIndex(), 0);  // Chrome: 0 with or without href
  a->setAttribute(qn("tabindex"), attr("-2"));
  EXPECT_EQ(a->tabIndex(), -2);
  a->removeAttribute(qn("tabindex"));
  a->setAttribute(qn("href"), attr("x"));
  EXPECT_EQ(a->tabIndex(), 0);
  EXPECT_TRUE(a->draggable());
}

TEST(CoreHTMLElement, DirectionalityFollowsTheSpec) {
  Fixture f;
  f.markup(u"<div id=a dir=auto>אב abc</div><div id=b dir=auto><bdi>א</bdi> abc</div><div dir=rtl><p id=c>x</p></div>"
           u"<div id=d dir=auto><span dir=ltr>א</span>ב</div><bdi id=e>א</bdi><p dir=auto id=g>123</p>");
  auto dirOf = [&](const char* id) { return f.doc->getElementById(AtomicString(id))->directionality(); };
  EXPECT_TRUE(dirOf("a") == gfx::TextDirection::Rtl);  // first strong character
  EXPECT_TRUE(dirOf("b") == gfx::TextDirection::Ltr);  // bdi is skipped
  EXPECT_TRUE(dirOf("c") == gfx::TextDirection::Rtl);  // inherited
  EXPECT_TRUE(dirOf("d") == gfx::TextDirection::Rtl);  // the dir=ltr child is skipped, the text after it counts
  EXPECT_TRUE(dirOf("e") == gfx::TextDirection::Rtl);  // bdi without dir behaves as auto
  EXPECT_TRUE(dirOf("g") == gfx::TextDirection::Ltr);  // no strong character
  // A deeply nested tree does not overflow the stack.
  auto outer = f.make<HTMLElement>("div");
  outer->setAttribute(qn("dir"), attr("auto"));
  dom::Node* cursor = outer.get();
  for (int i = 0; i < 5000; ++i) {
    auto e = f.make<HTMLElement>("span");
    cursor->appendChildInternal(e);
    cursor = e.get();
  }
  EXPECT_TRUE(outer->directionality() == gfx::TextDirection::Ltr);
}

TEST(CoreHTMLElement, InnerTextFallsBackToTextContentWhenNotRendered) {
  Fixture f;
  f.markup(u"<div id=a>one <b>two</b>\n<br>three</div>");
  auto* a = static_cast<HTMLElement*>(f.doc->getElementById(AtomicString("a")));
  EXPECT_EQ(a->innerText(), a->textContent());  // no layout objects: the descendant text content
  a->setInnerText("x\ny\r\nz");
  EXPECT_EQ(a->childCount(), 5u);  // text, br, text, br, text
  EXPECT_TRUE(a->firstChild()->nextSibling()->isElementNode());
  EXPECT_EQ(a->textContent(), String("xyz"));
  ExceptionState es;
  a->setOuterText("p\nq", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(f.doc->getElementById(AtomicString("a")) == nullptr);
  EXPECT_EQ(f.body->textContent(), String("pq"));
  auto orphan = f.make<HTMLElement>("div");
  ExceptionState es2;
  orphan->setOuterText("x", es2);
  EXPECT_TRUE(es2.hadException());
  HTMLElement::setInnerTextProvider([](const HTMLElement&) { return std::optional<String>(String("provided")); });
  // The provider is only consulted for rendered elements.
  EXPECT_EQ(f.body->textContent(), String("pq"));
  HTMLElement::setInnerTextProvider(nullptr);
}

TEST(CoreHTMLElement, ClickSkipsDisabledAndNestedClicks) {
  Fixture f;
  auto a = f.make<HTMLAnchorElement>("a");
  a->setAttribute(qn("href"), attr("/go"));
  f.body->appendChild(a, f.es);
  int clicks = 0;
  a->addEventListener(AtomicString("click"), makeRef<dom::NativeEventListener>([&](dom::Event&) {
    ++clicks;
    a->click();  // a click already in progress does not nest
  }));
  a->click();
  EXPECT_EQ(clicks, 1);
  ASSERT_EQ(f.host.navigations.size(), 1u);
  EXPECT_EQ(f.host.navigations[0], "http://example.test/go|");
}

TEST(CoreHTMLElement, AutofocusFocusesTheFirstFocusableCandidate) {
  Fixture f;
  f.markup(u"<div id=a autofocus></div><div id=b autofocus tabindex=0></div><div id=c autofocus tabindex=0></div>");
  f.host.runAll();
  ASSERT_TRUE(f.host.focused != nullptr);
  EXPECT_EQ(f.host.focused->idAttribute(), AtomicString("b"));
}

// --- title, base, meta -------------------------------------------------------------------------------------------------------

TEST(CoreMetadata, TitleTextAndHostNotification) {
  Fixture f;
  auto title = f.make<HTMLTitleElement>("title");
  f.head->appendChild(title, f.es);
  title->setText("  Hello \n World ");
  EXPECT_EQ(title->text(), String("  Hello \n World "));
  EXPECT_EQ(f.doc->title(), String("Hello World"));
  ASSERT_FALSE(f.host.titles.empty());
  EXPECT_EQ(f.host.titles.back(), "Hello World");
  title->remove();
  EXPECT_EQ(f.host.titles.back(), "");
}

TEST(CoreMetadata, BaseElementSetsTheDocumentBaseURL) {
  Fixture f;
  auto first = f.make<HTMLBaseElement>("base");
  auto second = f.make<HTMLBaseElement>("base");
  first->setAttribute(qn("href"), attr("/other/"));
  second->setAttribute(qn("href"), attr("http://second.test/"));
  f.head->appendChild(first, f.es);
  f.head->appendChild(second, f.es);
  EXPECT_EQ(f.doc->baseURL().serialize(), "http://example.test/other/");  // the first base element with an href
  first->setAttribute(qn("href"), attr("http://[bad"));                    // unparsable: the fallback applies... to this one
  EXPECT_EQ(f.doc->baseURL().serialize(), "http://example.test/dir/page.html");
  first->removeAttribute(qn("href"));
  EXPECT_EQ(f.doc->baseURL().serialize(), "http://second.test/");
  first->remove();
  second->remove();
  EXPECT_EQ(f.doc->baseURL().serialize(), "http://example.test/dir/page.html");
  EXPECT_EQ(second->href(), String("http://second.test/"));
  auto none = f.make<HTMLBaseElement>("base");
  EXPECT_EQ(none->href(), String("http://example.test/dir/page.html"));
}

TEST(CoreMetadata, RefreshContentParsing) {
  url::URL doc = url::URL::parse(std::string_view("http://example.test/a/b"));
  auto parse = [&](const char16_t* s) { return parseRefreshContent(s, doc); };
  auto r = parse(u"5");
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->seconds, 5.0);
  EXPECT_EQ(r->url.serialize(), "http://example.test/a/b");
  r = parse(u"0; url=/next");
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->url.serialize(), "http://example.test/next");
  r = parse(u" 3 , URL = 'x y.html' ");
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->seconds, 3.0);
  EXPECT_EQ(r->url.serialize(), "http://example.test/a/x%20y.html");
  r = parse(u"1.7;url=other");
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->seconds, 1.0);
  EXPECT_FALSE(parse(u"").has_value());
  EXPECT_FALSE(parse(u"soon").has_value());
  EXPECT_FALSE(parse(u"2x").has_value());
  for (size_t cut = 0; cut < 20; ++cut) parse(std::u16string(u"12; url=\"http://x.test/\"abc").substr(0, cut).c_str());
}

TEST(CoreMetadata, MetaRefreshNavigatesOnceAndPragmasAreRecorded) {
  Fixture f;
  auto meta = f.make<HTMLMetaElement>("meta");
  meta->setAttribute(qn("http-equiv"), attr("Refresh"));
  meta->setAttribute(qn("content"), attr("0;url=/moved"));
  f.head->appendChild(meta, f.es);
  auto second = f.make<HTMLMetaElement>("meta");
  second->setAttribute(qn("http-equiv"), attr("refresh"));
  second->setAttribute(qn("content"), attr("0;url=/other"));
  f.head->appendChild(second, f.es);
  f.host.runAll();
  EXPECT_EQ(f.host.navigations, (std::vector<std::string>{"http://example.test/moved|" + std::string("|replace")}));
  auto csp = f.make<HTMLMetaElement>("meta");
  csp->setAttribute(qn("http-equiv"), attr("Content-Security-Policy"));
  csp->setAttribute(qn("content"), attr("default-src 'self'"));
  f.head->appendChild(csp, f.es);
  EXPECT_EQ(metaContentSecurityPolicies(*f.doc), (std::vector<String>{"default-src 'self'"}));
}

// --- link and style ------------------------------------------------------------------------------------------------------------

TEST(CoreLink, StylesheetLoadsFiresLoadAndCreatesTheSheet) {
  Fixture f;
  auto link = f.make<HTMLLinkElement>("link");
  f.record(*link, "load", "load");
  f.record(*link, "error", "error");
  link->setAttribute(qn("rel"), attr("Stylesheet"));
  link->setAttribute(qn("title"), attr("T"));
  link->setAttribute(qn("media"), attr("screen"));
  link->setAttribute(qn("href"), attr(cssURL("p { color: red } /* é */").c_str()));
  f.head->appendChild(link, f.es);
  EXPECT_TRUE(link->isLoading());
  EXPECT_EQ(f.doc->loadEventDelayCount(), 1);
  EXPECT_TRUE(link->sheet() == nullptr);
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  ASSERT_TRUE(link->sheet() != nullptr);
  EXPECT_EQ(link->sheet()->rules().size(), 1u);
  EXPECT_TRUE(link->sheet()->ownerNode() == link.get());
  EXPECT_EQ(link->sheet()->title(), String("T"));
  EXPECT_EQ(f.doc->loadEventDelayCount(), 0);
  SheetOwnerState state = sheetOwnerState(*link);
  EXPECT_TRUE(state.sheet == link->sheet());
  EXPECT_FALSE(state.alternate);
  // disabled: the sheet is removed (not fetched) until the attribute is cleared.
  link->setAttribute(qn("disabled"), attr(""));
  EXPECT_TRUE(link->sheet() != nullptr && link->sheet()->disabled());
  link->remove();
  EXPECT_TRUE(link->sheet() == nullptr);
}

TEST(CoreLink, DocumentsWithoutABrowsingContextDoNotFetch) {
  registerHTMLElements();
  RefPtr<dom::Document> inert = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> html = inert->createElement(AtomicString("html"), es);
  inert->appendChild(html, es);
  RefPtr<dom::Element> keep = inert->createElement(AtomicString("link"), es);
  auto* link = dynamic_cast<HTMLLinkElement*>(keep.get());
  ASSERT_TRUE(link != nullptr);
  link->setAttribute(qn("rel"), attr("stylesheet"));
  link->setAttribute(qn("href"), attr(cssURL("p{}").c_str()));
  html->appendChild(keep, es);
  EXPECT_FALSE(link->isLoading());
  EXPECT_TRUE(link->sheet() == nullptr);
  // A style element still gets its sheet (style.sheet works in DOMParser documents), without fetching @imports.
  RefPtr<dom::Element> keepStyle = inert->createElement(AtomicString("style"), es);
  auto* style = dynamic_cast<HTMLStyleElement*>(keepStyle.get());
  ASSERT_TRUE(style != nullptr);
  style->setTextContent("@import \"x.css\"; p{}", es);
  html->appendChild(keepStyle, es);
  EXPECT_TRUE(style->sheet() != nullptr);
  EXPECT_FALSE(style->isLoading());
}

TEST(CoreLink, ErrorsForMissingWrongTypeAndBadMime) {
  Fixture f;
  auto missing = f.make<HTMLLinkElement>("link");
  f.record(*missing, "error", "missing:error");
  f.record(*missing, "load", "missing:load");
  missing->setAttribute(qn("rel"), attr("stylesheet"));
  missing->setAttribute(qn("href"), attr("file:///nonexistent/dir/none.css"));
  f.head->appendChild(missing, f.es);
  auto wrongMime = f.make<HTMLLinkElement>("link");
  f.record(*wrongMime, "error", "mime:error");
  wrongMime->setAttribute(qn("rel"), attr("stylesheet"));
  wrongMime->setAttribute(qn("href"), attr(("data:text/plain;base64," + base64Encode(asBytes(std::string("p{}")))).c_str()));
  f.head->appendChild(wrongMime, f.es);
  auto wrongType = f.make<HTMLLinkElement>("link");
  f.record(*wrongType, "error", "type:error");
  wrongType->setAttribute(qn("rel"), attr("stylesheet"));
  wrongType->setAttribute(qn("type"), attr("text/x-other"));
  wrongType->setAttribute(qn("href"), attr(cssURL("p{}").c_str()));
  f.head->appendChild(wrongType, f.es);
  f.host.runAll();
  std::sort(f.events.begin(), f.events.end());
  EXPECT_EQ(f.events, (std::vector<std::string>{"mime:error", "missing:error"}));
  EXPECT_TRUE(missing->sheet() == nullptr && wrongMime->sheet() == nullptr && wrongType->sheet() == nullptr);
  EXPECT_FALSE(wrongType->isLoading());
}

TEST(CoreLink, ImportsAreLoadedRecursivelyBeforeLoadFires) {
  Fixture f;
  std::string leaf = cssURL("b{color:blue}");
  std::string mid = cssURL("@import url(" + leaf + "); m{color:green}");
  auto link = f.make<HTMLLinkElement>("link");
  f.record(*link, "load", "load");
  link->setAttribute(qn("rel"), attr("stylesheet"));
  link->setAttribute(qn("href"), attr(cssURL("@import \"" + mid + "\"; a{color:red}").c_str()));
  f.head->appendChild(link, f.es);
  f.host.runAll();
  ASSERT_TRUE(link->sheet() != nullptr);
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  auto imports = link->sheet()->pendingImports();
  EXPECT_TRUE(imports.empty());
  ASSERT_GE(link->sheet()->rules().size(), 1u);
  auto* rule = static_cast<css::CSSImportRule*>(link->sheet()->rules()[0].get());
  ASSERT_TRUE(rule->styleSheet() != nullptr);
  auto* nested = static_cast<css::CSSImportRule*>(rule->styleSheet()->rules()[0].get());
  ASSERT_TRUE(nested->styleSheet() != nullptr);
  EXPECT_EQ(nested->styleSheet()->rules().size(), 1u);
}

TEST(CoreLink, ImportCyclesAndFanOutAreBounded) {
  Fixture f;
  // A sheet that imports itself through a file: URL cycle cannot be written with data: URLs; many distinct imports can.
  std::string css;
  for (int i = 0; i < 300; ++i) css += "@import \"" + cssURL("x" + std::to_string(i) + "{}") + "\";";
  auto link = f.make<HTMLLinkElement>("link");
  f.record(*link, "load", "load");
  link->setAttribute(qn("rel"), attr("stylesheet"));
  link->setAttribute(qn("href"), attr(cssURL(css).c_str()));
  f.head->appendChild(link, f.es);
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  size_t loaded = 0;
  for (auto& r : link->sheet()->rules())
    if (static_cast<css::CSSImportRule*>(r.get())->styleSheet()) ++loaded;
  EXPECT_EQ(loaded, static_cast<size_t>(SheetLoader::kMaxImports));
}

TEST(CoreLink, BlockingAndAlternateRules) {
  Fixture f;
  ExceptionState es;
  setInnerHTML(*f.head, String("<link rel=stylesheet href='") + cssURL("a{}").c_str() + "'><link rel='alternate stylesheet' title=alt href='" + cssURL("b{}").c_str() + "'>", es);
  // Parser-inserted, in the head, not alternate: script- and render-blocking until it loaded; the alternate one blocks nothing.
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 1);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 1);
  auto* alt = dynamic_cast<HTMLLinkElement*>(f.head->lastChild());
  ASSERT_TRUE(alt != nullptr);
  EXPECT_TRUE(alt->isAlternate());
  f.host.runAll();
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 0);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 0);
  ASSERT_TRUE(alt->sheet() != nullptr);
  SheetOwnerState s = sheetOwnerState(*alt);
  EXPECT_TRUE(s.alternate);
  EXPECT_EQ(s.sheet->title(), String("alt"));
  // A dynamically inserted stylesheet link blocks neither scripts nor rendering, unless blocking=render.
  auto dyn = f.make<HTMLLinkElement>("link");
  dyn->setAttribute(qn("rel"), attr("stylesheet"));
  dyn->setAttribute(qn("href"), attr(cssURL("c{}").c_str()));
  f.head->appendChild(dyn, f.es);
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 0);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 0);
  auto render = f.make<HTMLLinkElement>("link");
  render->setAttribute(qn("rel"), attr("stylesheet"));
  render->setAttribute(qn("blocking"), attr("render"));
  render->setAttribute(qn("href"), attr(cssURL("d{}").c_str()));
  f.head->appendChild(render, f.es);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 1);
  f.host.runAll();
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 0);
}

TEST(CoreLink, RelKeywordsAndPreload) {
  Fixture f;
  auto link = f.make<HTMLLinkElement>("link");
  link->setAttribute(qn("rel"), attr("  Alternate  STYLESHEET alternate icon"));
  EXPECT_EQ(link->relKeywords(), (std::vector<String>{"alternate", "stylesheet", "icon"}));
  EXPECT_TRUE(link->isStyleSheetLink());
  EXPECT_TRUE(link->isAlternate());
  auto preload = f.make<HTMLLinkElement>("link");
  f.record(*preload, "load", "preload:load");
  f.record(*preload, "error", "preload:error");
  preload->setAttribute(qn("rel"), attr("preload"));
  preload->setAttribute(qn("as"), attr("style"));
  preload->setAttribute(qn("href"), attr(cssURL("p{}").c_str()));
  f.head->appendChild(preload, f.es);
  auto noAs = f.make<HTMLLinkElement>("link");
  f.record(*noAs, "error", "noas:error");
  noAs->setAttribute(qn("rel"), attr("preload"));
  noAs->setAttribute(qn("href"), attr(cssURL("p{}").c_str()));
  f.head->appendChild(noAs, f.es);
  f.host.runAll();
  EXPECT_EQ(f.events.size(), 2u);
  EXPECT_TRUE(preload->sheet() == nullptr);  // preload is fetch only
  EXPECT_EQ(link->crossOrigin(), String());
  link->setAttribute(qn("crossorigin"), attr("whatever"));
  EXPECT_EQ(link->crossOrigin(), String("anonymous"));
  EXPECT_EQ(link->as(), String(""));
  EXPECT_EQ(link->fetchPriority(), String("auto"));
}

TEST(CoreStyle, SheetFollowsTheTextAndFiresLoad) {
  Fixture f;
  auto style = f.make<HTMLStyleElement>("style");
  f.record(*style, "load", "load");
  style->setTextContent("p { color: red }", f.es);
  EXPECT_TRUE(style->sheet() == nullptr);  // not connected
  f.head->appendChild(style, f.es);
  ASSERT_TRUE(style->sheet() != nullptr);
  EXPECT_EQ(style->sheet()->rules().size(), 1u);
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  RefPtr<css::CSSStyleSheet> first = style->sheet();
  style->setTextContent("p { color: red } q { color: blue }", f.es);
  EXPECT_EQ(style->sheet()->rules().size(), 2u);
  EXPECT_TRUE(style->sheet() != first.get());
  style->setAttribute(qn("media"), attr("print"));
  EXPECT_TRUE(style->sheet() != nullptr);
  EXPECT_TRUE(style->disabled() == false);
  style->setDisabled(true);
  EXPECT_TRUE(style->sheet()->disabled());
  style->setAttribute(qn("type"), attr("text/less"));
  EXPECT_TRUE(style->sheet() == nullptr);
  style->setAttribute(qn("type"), attr("TEXT/CSS"));
  EXPECT_TRUE(style->sheet() != nullptr);
  style->remove();
  EXPECT_TRUE(style->sheet() == nullptr);
  EXPECT_TRUE(sheetOwnerState(*style).sheet == nullptr);
}

TEST(CoreStyle, ParserInsertedStyleWaitsForItsText) {
  Fixture f;
  f.markup(u"<style>a{color:red}b{color:blue}</style><style media=print>c{}</style>");
  auto* s = dynamic_cast<HTMLStyleElement*>(f.body->firstChild());
  ASSERT_TRUE(s != nullptr);
  ASSERT_TRUE(s->sheet() != nullptr);
  EXPECT_EQ(s->sheet()->rules().size(), 2u);
}

TEST(CoreStyle, ImportsBlockScriptsUntilLoaded) {
  Fixture f;
  f.markup(u"");
  std::string css = "@import \"" + cssURL("z{}") + "\"; y{}";
  ExceptionState es;
  setInnerHTML(*f.head, String("<style>") + css.c_str() + "</style>", es);
  auto* style = dynamic_cast<HTMLStyleElement*>(f.head->firstChild());
  ASSERT_TRUE(style != nullptr);
  f.record(*style, "load", "load");
  EXPECT_TRUE(style->isLoading());
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 1);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 1);  // in the head
  f.host.runAll();
  EXPECT_FALSE(style->isLoading());
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 0);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 0);
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
}

// --- sections, text-level ---------------------------------------------------------------------------------------------------------

TEST(CoreSections, LegacyAttributesBecomeHints) {
  Fixture f;
  f.body->setAttribute(qn("bgcolor"), attr("#ff8800"));
  f.body->setAttribute(qn("text"), attr("red"));
  f.body->setAttribute(qn("marginwidth"), attr("5"));
  f.body->setAttribute(qn("topmargin"), attr("7"));
  f.body->setAttribute(qn("background"), attr("img/bg.png"));
  Collector b = hints(*f.body);
  EXPECT_EQ(b["background-color"], "#ff8800");
  EXPECT_EQ(b["color"], "red");
  EXPECT_EQ(b["margin-left"], "5px");
  EXPECT_EQ(b["margin-right"], "5px");
  EXPECT_EQ(b["margin-top"], "7px");
  EXPECT_EQ(b["background-image"], "url(\"http://example.test/dir/img/bg.png\")");
  auto hr = f.make<HTMLHRElement>("hr");
  hr->setAttribute(qn("align"), attr("left"));
  hr->setAttribute(qn("size"), attr("10"));
  hr->setAttribute(qn("width"), attr("0"));
  hr->setAttribute(qn("noshade"), attr(""));
  Collector h = hints(*hr);
  EXPECT_EQ(h["margin-left"], "0");
  EXPECT_EQ(h["margin-right"], "auto");
  EXPECT_EQ(h["height"], "8px");
  EXPECT_EQ(h["width"], "1px");
  EXPECT_EQ(h["border-style"], "solid");
  auto div = f.make<HTMLDivElement>("div");
  div->setAttribute(qn("align"), attr("CENTER"));
  EXPECT_EQ(hints(*div)["text-align"], "-webkit-center");
  auto ol = f.make<HTMLOListElement>("ol");
  EXPECT_EQ(ol->start(), 1);
  ol->setAttribute(qn("start"), attr("-3"));
  EXPECT_EQ(ol->start(), -3);
  ol->setAttribute(qn("type"), attr("a"));
  EXPECT_EQ(hints(*ol)["list-style-type"], "lower-alpha");
  ol->setAttribute(qn("type"), attr("A"));
  EXPECT_EQ(hints(*ol)["list-style-type"], "upper-alpha");
  auto ul = f.make<HTMLUListElement>("ul");
  ul->setAttribute(qn("type"), attr("SQUARE"));
  EXPECT_EQ(hints(*ul)["list-style-type"], "square");
  ul->setAttribute(qn("type"), attr("a"));
  EXPECT_EQ(hints(*ul)["list-style-type"], "<none>");
  auto pre = f.make<HTMLPreElement>("pre");
  pre->setAttribute(qn("wrap"), attr(""));
  EXPECT_EQ(hints(*pre)["white-space"], "pre-wrap");
}

TEST(CoreSections, RegistrationMapsTagsToClasses) {
  Fixture f;
  for (const char* tag : {"h1", "h6"}) EXPECT_TRUE(f.make<HTMLHeadingElement>(tag) != nullptr);
  for (const char* tag : {"pre", "listing", "xmp"}) EXPECT_TRUE(f.make<HTMLPreElement>(tag) != nullptr);
  for (const char* tag : {"blockquote", "q"}) EXPECT_TRUE(f.make<HTMLQuoteElement>(tag) != nullptr);
  for (const char* tag : {"ins", "del"}) EXPECT_TRUE(f.make<HTMLModElement>(tag) != nullptr);
  for (const char* tag : {"col", "colgroup"}) EXPECT_TRUE(f.make<HTMLTableColElement>(tag) != nullptr);
  for (const char* tag : {"td", "th"}) EXPECT_TRUE(f.make<HTMLTableCellElement>(tag) != nullptr);
  for (const char* tag : {"thead", "tbody", "tfoot"}) EXPECT_TRUE(f.make<HTMLTableSectionElement>(tag) != nullptr);
  EXPECT_TRUE(f.make<HTMLFontElement>("font") != nullptr);
  EXPECT_TRUE(f.make<HTMLMarqueeElement>("marquee") != nullptr);
  EXPECT_TRUE(f.make<HTMLDirectoryElement>("dir") != nullptr);
  EXPECT_TRUE(f.make<HTMLParamElement>("param") != nullptr);
  EXPECT_TRUE(f.make<HTMLElement>("section") != nullptr);
  EXPECT_TRUE(dynamic_cast<HTMLUnknownElement*>(f.make<HTMLElement>("foo").get()) != nullptr);
}

TEST(CoreText, AnchorDecompositionAndActivation) {
  Fixture f;
  auto a = f.make<HTMLAnchorElement>("a");
  EXPECT_EQ(a->protocol(), String(":"));
  EXPECT_EQ(a->href(), String(""));
  a->setAttribute(qn("href"), attr("https://user:pw@host.test:8443/p/q?x=1#frag"));
  EXPECT_EQ(a->protocol(), String("https:"));
  EXPECT_EQ(a->username(), String("user"));
  EXPECT_EQ(a->password(), String("pw"));
  EXPECT_EQ(a->host(), String("host.test:8443"));
  EXPECT_EQ(a->hostname(), String("host.test"));
  EXPECT_EQ(a->port(), String("8443"));
  EXPECT_EQ(a->pathname(), String("/p/q"));
  EXPECT_EQ(a->search(), String("?x=1"));
  EXPECT_EQ(a->hash(), String("#frag"));
  EXPECT_EQ(a->origin(), String("https://host.test:8443"));
  a->setPathname("/new path");
  a->setSearch("a b");
  a->setHash("");
  a->setPort("");
  EXPECT_EQ(a->href(), String("https://user:pw@host.test/new%20path?a%20b"));
  a->setProtocol("http");
  EXPECT_EQ(a->protocol(), String("http:"));
  // Relative hrefs resolve against the document base URL.
  a->setAttribute(qn("href"), attr("../up?z"));
  EXPECT_EQ(a->href(), String("http://example.test/up?z"));
  a->setAttribute(qn("href"), attr("mailto:x@y.test"));
  a->setUsername("ignored");  // cannot have a username
  EXPECT_EQ(a->href(), String("mailto:x@y.test"));
  a->setAttribute(qn("href"), attr("http://[bad"));
  EXPECT_EQ(a->href(), String("http://[bad"));  // an unparsable href reflects as written
  EXPECT_EQ(a->pathname(), String(""));

  a->setAttribute(qn("href"), attr("/dest"));
  a->setAttribute(qn("target"), attr("_blank"));
  f.body->appendChild(a, f.es);
  a->click();
  a->setAttribute(qn("download"), attr(""));
  a->click();  // a download is not navigated
  auto base = f.make<HTMLBaseElement>("base");
  base->setAttribute(qn("target"), attr("frame1"));
  f.head->appendChild(base, f.es);
  a->removeAttribute(qn("target"));
  a->removeAttribute(qn("download"));
  a->click();
  EXPECT_EQ(f.host.navigations, (std::vector<std::string>{"http://example.test/dest|_blank", "http://example.test/dest|frame1"}));
  EXPECT_EQ(hyperlinkTarget(*a), String("frame1"));
}

TEST(CoreText, AnchorColorComesFromTheBodyLinkAttribute) {
  Fixture f;
  f.body->setAttribute(qn("link"), attr("#00f"));
  auto a = f.make<HTMLAnchorElement>("a");
  EXPECT_EQ(hints(*a)["color"], "<none>");
  a->setAttribute(qn("href"), attr("x"));
  f.body->appendChild(a, f.es);
  EXPECT_EQ(hints(*a)["color"], "#0000ff");
  auto br = f.make<HTMLBRElement>("br");
  br->setAttribute(qn("clear"), attr("ALL"));
  EXPECT_EQ(hints(*br)["clear"], "both");
  auto q = f.make<HTMLQuoteElement>("q");
  q->setAttribute(qn("cite"), attr("src"));
  EXPECT_EQ(q->cite(), String("http://example.test/dir/src"));
  auto del = f.make<HTMLModElement>("del");
  del->setCite("rel");
  EXPECT_EQ(del->cite(), String("http://example.test/dir/rel"));
}

// --- tables (HTML §4.9) -------------------------------------------------------------------------------------------------------------

TEST(CoreTables, CreateAndDeleteSectionsKeepSourceOrder) {
  Fixture f;
  auto table = f.make<HTMLTableElement>("table");
  f.body->appendChild(table, f.es);
  EXPECT_TRUE(table->caption() == nullptr);
  auto caption = table->createCaption();
  EXPECT_TRUE(table->caption() == caption.get());
  EXPECT_TRUE(table->createCaption() == caption);
  auto colgroup = f.make<HTMLTableColElement>("colgroup");
  table->appendChild(colgroup, f.es);
  auto foot = table->createTFoot();
  auto body1 = table->createTBody();
  auto head = table->createTHead();  // after caption and colgroup, before everything else
  auto body2 = table->createTBody();  // after the last tbody
  std::string order;
  for (dom::Node* n = table->firstChild(); n; n = n->nextSibling()) order += static_cast<dom::Element*>(n)->localName().toUtf8() + ",";
  EXPECT_EQ(order, "caption,colgroup,thead,tfoot,tbody,tbody,");
  EXPECT_TRUE(table->tHead() == head.get());
  EXPECT_TRUE(table->tFoot() == foot.get());
  EXPECT_EQ(table->tBodies()->length(), 2u);
  EXPECT_TRUE(table->tBodies() == table->tBodies());  // SameObject
  ExceptionState bad;
  table->setTHead(body1.get(), bad);  // a tbody is not a thead
  EXPECT_TRUE(bad.hadException());
  ExceptionState bad2;
  table->setTFoot(head.get(), bad2);
  EXPECT_TRUE(bad2.hadException());
  auto newHead = f.make<HTMLTableSectionElement>("thead");
  ExceptionState ok;
  table->setTHead(newHead.get(), ok);
  EXPECT_FALSE(ok.hadException());
  EXPECT_TRUE(table->tHead() == newHead.get());
  EXPECT_TRUE(head->parentNode() == nullptr);
  table->deleteTHead();
  table->deleteTFoot();
  table->deleteCaption();
  EXPECT_TRUE(table->tHead() == nullptr && table->tFoot() == nullptr && table->caption() == nullptr);
  (void)body2;
}

TEST(CoreTables, InsertAndDeleteRowFollowTheRowsCollection) {
  Fixture f;
  auto table = f.make<HTMLTableElement>("table");
  f.body->appendChild(table, f.es);
  ExceptionState es;
  auto r0 = table->insertRow(es);  // no rows, no tbody: a tbody is created
  ASSERT_TRUE(r0 != nullptr);
  EXPECT_EQ(static_cast<dom::Element*>(r0->parentNode())->localName(), AtomicString("tbody"));
  EXPECT_EQ(table->rows()->length(), 1u);
  auto r1 = table->insertRow(-1, es);
  auto r2 = table->insertRow(0, es);  // before the first row
  EXPECT_EQ(table->rows()->length(), 3u);
  EXPECT_TRUE(table->rows()->item(0) == r2.get());
  EXPECT_TRUE(table->rows()->item(2) == r1.get());
  EXPECT_EQ(r2->rowIndex(), 0);
  EXPECT_EQ(r1->rowIndex(), 2);
  EXPECT_EQ(r1->sectionRowIndex(), 2);
  ExceptionState tooBig;
  table->insertRow(4, tooBig);
  EXPECT_TRUE(tooBig.hadException());
  ExceptionState tooSmall;
  table->insertRow(-2, tooSmall);
  EXPECT_TRUE(tooSmall.hadException());
  ExceptionState d1;
  table->deleteRow(3, d1);
  EXPECT_TRUE(d1.hadException());
  table->deleteRow(-1, es);  // the last row
  EXPECT_EQ(table->rows()->length(), 2u);
  EXPECT_TRUE(r1->parentNode() == nullptr);
  table->deleteRow(0, es);
  table->deleteRow(0, es);
  EXPECT_EQ(table->rows()->length(), 0u);
  table->deleteRow(-1, es);  // nothing to delete: not an error
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(r0->rowIndex(), -1);
}

TEST(CoreTables, RowIndexUsesHeadBodyFootOrder) {
  Fixture f;
  f.markup(u"<table><tfoot><tr id=foot><td>f</td></tr></tfoot><tbody><tr id=b1><td>1</td></tr><tr id=b2></tr></tbody><thead><tr id=head></tr></thead></table>");
  auto* table = dynamic_cast<HTMLTableElement*>(f.body->firstChild());
  ASSERT_TRUE(table != nullptr);
  auto index = [&](const char* id) { return static_cast<HTMLTableRowElement*>(f.doc->getElementById(AtomicString(id)))->rowIndex(); };
  EXPECT_EQ(index("head"), 0);
  EXPECT_EQ(index("b1"), 1);
  EXPECT_EQ(index("b2"), 2);
  EXPECT_EQ(index("foot"), 3);
  EXPECT_EQ(table->orderedRows().size(), 4u);
}

TEST(CoreTables, SectionRowsAndCells) {
  Fixture f;
  auto section = f.make<HTMLTableSectionElement>("tbody");
  ExceptionState es;
  auto row = section->insertRow(es);
  auto row2 = section->insertRow(0, es);
  EXPECT_EQ(section->rows()->length(), 2u);
  EXPECT_TRUE(section->rows()->item(0) == row2.get());
  ExceptionState big;
  section->insertRow(3, big);
  EXPECT_TRUE(big.hadException());
  auto c0 = row->insertCell(es);
  auto c1 = row->insertCell(-1, es);
  auto c2 = row->insertCell(0, es);
  EXPECT_EQ(row->cells()->length(), 3u);
  EXPECT_EQ(c2->cellIndex(), 0);
  EXPECT_EQ(c1->cellIndex(), 2);
  EXPECT_EQ(c0->cellIndex(), 1);
  ExceptionState bad;
  row->deleteCell(3, bad);
  EXPECT_TRUE(bad.hadException());
  row->deleteCell(-1, es);
  EXPECT_EQ(row->cells()->length(), 2u);
  EXPECT_EQ(c1->cellIndex(), -1);
  section->deleteRow(-1, es);
  EXPECT_EQ(section->rows()->length(), 1u);
  EXPECT_EQ(row2->rowIndex(), -1);  // not in a table
  EXPECT_EQ(row2->sectionRowIndex(), 0);
}

TEST(CoreTables, SpansClampAndScopeIsEnumerated) {
  Fixture f;
  auto td = f.make<HTMLTableCellElement>("td");
  EXPECT_EQ(td->colSpan(), 1u);
  EXPECT_EQ(td->rowSpan(), 1u);
  td->setAttribute(qn("colspan"), attr("0"));
  EXPECT_EQ(td->colSpan(), 1u);
  td->setAttribute(qn("colspan"), attr("5000"));
  EXPECT_EQ(td->colSpan(), 1000u);
  td->setAttribute(qn("colspan"), attr("-4"));
  EXPECT_EQ(td->colSpan(), 1u);
  td->setAttribute(qn("colspan"), attr("junk"));
  EXPECT_EQ(td->colSpan(), 1u);
  td->setAttribute(qn("rowspan"), attr("0"));
  EXPECT_EQ(td->rowSpan(), 0u);
  td->setAttribute(qn("rowspan"), attr("70000"));
  EXPECT_EQ(td->rowSpan(), 65534u);
  td->setColSpan(7);
  EXPECT_EQ(td->getAttribute(qn("colspan")).string(), String("7"));
  td->setColSpan(4000000000u);  // beyond long: the default is stored
  EXPECT_EQ(td->getAttribute(qn("colspan")).string(), String("1"));
  // The binding-facing shim reads through getAttribute(AtomicString): clamped values, as the generated code sees them.
  td->setAttribute(qn("colspan"), attr("2000"));
  EXPECT_EQ(td->getAttribute(AtomicString("colspan")).string(), String("1000"));
  auto col = f.make<HTMLTableColElement>("col");
  EXPECT_EQ(col->span(), 1u);
  col->setAttribute(qn("span"), attr("3"));
  EXPECT_EQ(col->span(), 3u);
  auto th = f.make<HTMLTableCellElement>("th");
  th->setAttribute(qn("scope"), attr("ROWGROUP"));
  EXPECT_EQ(th->scope(), String("rowgroup"));
  th->setAttribute(qn("scope"), attr("diagonal"));
  EXPECT_EQ(th->scope(), String(""));
  th->setAttribute(qn("scope"), attr("auto"));
  EXPECT_EQ(th->scope(), String(""));  // Chrome limits the known values to row, col, rowgroup and colgroup
}

TEST(CoreTables, LegacyAttributesBecomeHints) {
  Fixture f;
  f.markup(u"<table id=t border=2 cellpadding=6 cellspacing=3 width=50% bgcolor='#eee' align=center><tr id=r bgcolor=red valign=top><td id=d width=20 nowrap align=right>x</td></tr></table>");
  Collector t = hints(*f.doc->getElementById(AtomicString("t")));
  EXPECT_EQ(t["border-width"], "2px");
  EXPECT_EQ(t["border-top-style"], "outset");
  EXPECT_EQ(t["width"], "50%");
  EXPECT_EQ(t["background-color"], "#eeeeee");
  EXPECT_EQ(t["border-spacing"], "3px");
  EXPECT_EQ(t["margin-left"], "auto");
  Collector d = hints(*f.doc->getElementById(AtomicString("d")));
  EXPECT_EQ(d["padding"], "6px");
  EXPECT_EQ(d["border-width"], "1px");
  EXPECT_EQ(d["border-style"], "inset");
  EXPECT_EQ(d["width"], "20px");
  EXPECT_EQ(d["white-space"], "nowrap");
  EXPECT_EQ(d["text-align"], "-webkit-right");
  Collector r = hints(*f.doc->getElementById(AtomicString("r")));
  EXPECT_EQ(r["background-color"], "red");
  EXPECT_EQ(r["vertical-align"], "top");
  f.doc->getElementById(AtomicString("t"))->setAttribute(qn("rules"), attr("none"));
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["border-width"], "<none>");
  f.doc->getElementById(AtomicString("t"))->setAttribute(qn("rules"), attr("rows"));
  Collector rows = hints(*f.doc->getElementById(AtomicString("d")));
  EXPECT_EQ(rows["border-left-style"], "none");
  EXPECT_EQ(rows["border-top-style"], "solid");
  f.doc->getElementById(AtomicString("t"))->setAttribute(qn("frame"), attr("hsides"));
  Collector frame = hints(*f.doc->getElementById(AtomicString("t")));
  EXPECT_EQ(frame["border-left-style"], "hidden");  // Blink and Chrome 156: excluded sides are hidden
  EXPECT_EQ(frame["border-top-style"], "solid");
  auto empty = f.make<HTMLTableElement>("table");
  empty->setAttribute(qn("border"), attr(""));
  EXPECT_EQ(hints(*empty)["border-width"], "1px");
  empty->setAttribute(qn("border"), attr("0"));
  EXPECT_EQ(hints(*empty)["border-width"], "<none>");
}

TEST(CoreTables, CellPaddingBorderAndRulesMatchBlink) {
  Fixture f;
  f.markup(u"<table id=t><tr><td id=d>x</td></tr></table>");
  dom::Element* t = f.doc->getElementById(AtomicString("t"));
  auto padding = [&] { return hints(*f.doc->getElementById(AtomicString("d")))["padding"]; };
  EXPECT_EQ(padding(), "1px");  // no cellpadding: Blink's default of 1
  const struct { const char* value; const char* expected; } cases[] = {{"", "1px"}, {"3.9", "3px"}, {"10%", "10px"}, {"-3", "0px"}, {"abc", "0px"}, {"6", "6px"}};
  for (const auto& c : cases) {
    t->setAttribute(qn("cellpadding"), attr(c.value));
    EXPECT_EQ(padding(), c.expected);
  }
  auto cell = f.make<HTMLTableCellElement>("td");  // outside a table: the UA stylesheet's own padding
  EXPECT_EQ(hints(*cell)["padding"], "<none>");
  t->setAttribute(qn("border"), attr("x"));  // an unparsable table border counts as 1
  EXPECT_EQ(hints(*t)["border-width"], "1px");
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["border-style"], "inset");
  t->setAttribute(qn("rules"), attr("bogus"));  // unknown rules: the same as none given
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["border-style"], "inset");
  t->removeAttribute(qn("border"));
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["border-width"], "<none>");
  t->setAttribute(qn("rules"), attr("all"));
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["border-style"], "solid");
  f.doc->getElementById(AtomicString("d"))->setAttribute(qn("align"), attr("absmiddle"));
  EXPECT_EQ(hints(*f.doc->getElementById(AtomicString("d")))["text-align"], "center");
}

TEST(CoreHTMLElement, HiddenAndDirArePresentationAttributes) {
  Fixture f;
  f.markup(u"<div id=a hidden>x</div><div id=b hidden=until-found>x</div><p id=c dir=rtl>x</p><p id=d dir=bogus>x</p>"
           u"<div id=e dir=auto>\u05d0</div><embed id=g hidden>");
  auto get = [&](const char* id) { return f.doc->getElementById(AtomicString(id)); };
  EXPECT_EQ(hints(*get("a"))["display"], "none");
  EXPECT_EQ(hints(*get("b"))["display"], "<none>");
  EXPECT_EQ(hints(*get("b"))["content-visibility"], "hidden");
  EXPECT_EQ(hints(*get("g"))["display"], "<none>");
  EXPECT_EQ(hints(*get("c"))["direction"], "rtl");
  EXPECT_EQ(hints(*get("d"))["direction"], "<none>");
  EXPECT_EQ(hints(*get("e"))["direction"], "rtl");
  EXPECT_TRUE(get("a")->isPresentationAttribute(qn("hidden")));
  EXPECT_TRUE(get("a")->isPresentationAttribute(qn("dir")));
  f.body->setAttribute(qn("dir"), attr("sideways"));
  EXPECT_EQ(hints(*f.body)["direction"], "ltr");
}

TEST(CoreMetadata, DocumentGlobalEventHandlersStoreAndFire) {
  Fixture f;
  int seen = 0;
  EXPECT_TRUE(documentOnclick(*f.doc) == nullptr);
  setDocumentOnclick(*f.doc, makeRef<dom::NativeEventListener>([&seen](dom::Event&) { ++seen; }));
  EXPECT_TRUE(documentOnclick(*f.doc) != nullptr);
  f.body->dispatchEvent(*dom::Event::create(AtomicString("click"), true, false));  // bubbles to the document
  EXPECT_EQ(seen, 1);
  setDocumentOnclick(*f.doc, nullptr);
  f.body->dispatchEvent(*dom::Event::create(AtomicString("click"), true, false));
  EXPECT_EQ(seen, 1);
  setDocumentOnpointerdown(*f.doc, makeRef<dom::NativeEventListener>([&seen](dom::Event&) { seen += 10; }));
  f.body->dispatchEvent(*dom::Event::create(AtomicString("pointerdown"), true, false));
  EXPECT_EQ(seen, 11);
}

TEST(CoreSections, HrNoshadeAndSizeFollowBlink) {
  Fixture f;
  auto hr = f.make<HTMLHRElement>("hr");
  hr->setAttribute(qn("noshade"), attr(""));
  EXPECT_EQ(hints(*hr)["background-color"], "#808080");
  hr->setAttribute(qn("size"), attr("x"));
  EXPECT_EQ(hints(*hr)["border-bottom-width"], "0");
  auto marquee = f.make<HTMLMarqueeElement>("marquee");
  EXPECT_EQ(hints(*marquee)["white-space"], "nowrap");
}

// --- obsolete, microsyntaxes --------------------------------------------------------------------------------------------------------

TEST(CoreObsolete, FontSizeKeywordsAndHints) {
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"3"), "medium");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"1"), "x-small");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u" +2"), "x-large");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"-1"), "small");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"+9"), "xxx-large");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"-9"), "x-small");
  EXPECT_KEYWORD(legacyFontSizeKeyword(u"99999999999999999999"), "xxx-large");
  EXPECT_TRUE(legacyFontSizeKeyword(u"") == nullptr);
  EXPECT_TRUE(legacyFontSizeKeyword(u"big") == nullptr);
  EXPECT_TRUE(legacyFontSizeKeyword(u"+") == nullptr);
  Fixture f;
  auto font = f.make<HTMLFontElement>("font");
  font->setAttribute(qn("size"), attr("5"));
  font->setAttribute(qn("color"), attr("Blue"));
  font->setAttribute(qn("face"), attr("Arial, sans-serif"));
  Collector c = hints(*font);
  EXPECT_EQ(c["font-size"], "x-large");
  EXPECT_EQ(c["color"], "blue");
  EXPECT_EQ(c["font-family"], "Arial, sans-serif");
}

TEST(CoreObsolete, MarqueeDefaultsAndLoop) {
  Fixture f;
  auto m = f.make<HTMLMarqueeElement>("marquee");
  EXPECT_EQ(m->scrollAmount(), 6u);
  EXPECT_EQ(m->scrollDelay(), 85u);
  EXPECT_EQ(m->loop(), -1);
  m->setAttribute(qn("loop"), attr("3"));
  EXPECT_EQ(m->loop(), 3);
  m->setAttribute(qn("loop"), attr("infinite"));
  EXPECT_EQ(m->loop(), -1);
  ExceptionState es;
  m->setLoop(0, es);
  EXPECT_TRUE(es.hadException());
  ExceptionState ok;
  m->setLoop(-1, ok);
  EXPECT_FALSE(ok.hadException());
  // The binding-facing shim answers the defaults for absent attributes.
  EXPECT_EQ(m->getAttribute(AtomicString("scrollamount")).string(), String("6"));
  m->setAttribute(qn("behavior"), attr("Alternate"));
  m->setAttribute(qn("bgcolor"), attr("lime"));
  Collector c = hints(*m);
  EXPECT_EQ(c["-webkit-marquee-style"], "alternate");
  EXPECT_EQ(c["background-color"], "lime");
  m->start();
  m->stop();
}

TEST(CoreMicrosyntax, LegacyColorParsing) {
  auto color = [](const char16_t* s) {
    auto c = core::parseLegacyColor(s);
    return c ? c->toUtf8() : std::string("<fail>");
  };
  EXPECT_EQ(color(u""), "<fail>");
  EXPECT_EQ(color(u"transparent"), "<fail>");
  EXPECT_EQ(color(u"  Red "), "red");
  EXPECT_EQ(color(u"#abc"), "#aabbcc");
  EXPECT_EQ(color(u"#a1b2c3"), "#a1b2c3");
  EXPECT_EQ(color(u"ff8800"), "#ff8800");
  EXPECT_EQ(color(u"chucknorris"), "#c00000");
  EXPECT_EQ(color(u"#zzz"), "#000000");
  EXPECT_EQ(color(u"12"), "#010200");
  EXPECT_EQ(color(u"1234567890abcdef"), "#1278cd");
  EXPECT_EQ(color(u"\U0001F600"), "#000000");
  std::u16string longer(500, u'f');
  EXPECT_EQ(color(longer.c_str()), "#ffffff");
  // Truncation and corruption sweeps never crash.
  const std::u16string seed = u"#0a1B2c3Dé\U0001F600 rebeccapurple";
  for (size_t cut = 0; cut <= seed.size(); ++cut) core::parseLegacyColor(StringView(seed).substr(0, cut));
  EXPECT_EQ(core::dimensionToCSS(u"50%").value_or("x"), String("50%"));
  EXPECT_EQ(core::dimensionToCSS(u"12.5abc").value_or("x"), String("12.5px"));
  EXPECT_FALSE(core::dimensionToCSS(u"abc").has_value());
}

// --- ARIA element references ------------------------------------------------------------------------------------------------

TEST(CoreAria, ElementReferencesPreferTheExplicitElements) {
  Fixture f;
  f.markup(u"<div id=host aria-controls='a b missing a' aria-activedescendant=a><i id=a></i><i id=b></i></div><i id=outside></i>");
  dom::Element* host = f.doc->getElementById(AtomicString("host"));
  dom::Element* a = f.doc->getElementById(AtomicString("a"));
  dom::Element* b = f.doc->getElementById(AtomicString("b"));
  EXPECT_TRUE(ariaActiveDescendantElement(*host) == a);
  auto controls = ariaControlsElements(*host);
  ASSERT_TRUE(controls.has_value());
  ASSERT_EQ(controls->size(), 2u);  // missing IDs and duplicates are dropped
  EXPECT_TRUE((*controls)[1].get() == b);
  EXPECT_FALSE(ariaOwnsElements(*host).has_value());
  // Setting an element stores it and empties the content attribute.
  setAriaActiveDescendantElement(*host, b);
  EXPECT_EQ(host->getAttribute(qn("aria-activedescendant")).string(), String(""));
  EXPECT_TRUE(ariaActiveDescendantElement(*host) == b);
  // An explicit element outside the host's tree is not reachable and reads as null.
  auto stray = f.doc->createElement(AtomicString("i"), f.es);
  setAriaActiveDescendantElement(*host, stray.get());
  EXPECT_TRUE(ariaActiveDescendantElement(*host) == nullptr);
  // Changing the content attribute forgets the explicit element.
  setAriaActiveDescendantElement(*host, b);
  host->setAttribute(qn("aria-activedescendant"), attr("a"));
  EXPECT_TRUE(ariaActiveDescendantElement(*host) == a);
  setAriaControlsElements(*host, std::vector<RefPtr<dom::Element>>{RefPtr<dom::Element>(b)});
  ASSERT_TRUE(ariaControlsElements(*host).has_value());
  EXPECT_EQ(ariaControlsElements(*host)->size(), 1u);
  setAriaControlsElements(*host, std::nullopt);
  EXPECT_FALSE(host->hasAttribute(qn("aria-controls")));
  EXPECT_FALSE(ariaControlsElements(*host).has_value());
}

// --- Document members -------------------------------------------------------------------------------------------------------------

TEST(CoreDocument, LegacyColorsDomainAndHandlers) {
  Fixture f;
  setFgColor(*f.doc, "red");
  setLinkColor(*f.doc, "blue");
  setBgColor(*f.doc, "#fff");
  EXPECT_EQ(f.body->getAttribute(qn("text")).string(), String("red"));
  EXPECT_EQ(fgColor(*f.doc), String("red"));
  EXPECT_EQ(linkColor(*f.doc), String("blue"));
  EXPECT_EQ(bgColor(*f.doc), String("#fff"));
  EXPECT_EQ(vlinkColor(*f.doc), String(""));
  EXPECT_EQ(domain(*f.doc), String("example.test"));
  ExceptionState es;
  setDomain(*f.doc, "test", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(domain(*f.doc), String("test"));
  ExceptionState bad;
  setDomain(*f.doc, "other.test", bad);
  EXPECT_TRUE(bad.hadException());
  setOnreadystatechange(*f.doc, makeRef<dom::NativeEventListener>([&f](dom::Event&) { f.events.push_back("rs"); }));
  f.doc->setReadyState(dom::DocumentReadyState::Interactive);
  EXPECT_EQ(f.events, (std::vector<std::string>{"rs"}));
  EXPECT_TRUE(onreadystatechange(*f.doc) != nullptr);
  EXPECT_TRUE(visibilityState(*f.doc) == DocumentVisibilityState::Visible);
}

TEST(CoreDocument, CookieUsesTheJarExceptForOpaqueOrigins) {
  Fixture f;
  ExceptionState es;
  setCookie(*f.doc, "a=1; path=/", es);
  setCookie(*f.doc, "b=2", es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(cookie(*f.doc, es), String("b=2; a=1"));  // the longer path (/dir) first, RFC 6265 §5.4
  // A file: page reads no cookies and ignores writes (as Chrome); other opaque origins throw.
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("file:///tmp/page.html"));
  init.host = &f.host;
  RefPtr<dom::Document> file = dom::Document::create(init);
  ExceptionState read, write;
  cookie(*file, read);
  setCookie(*file, "x=1", write);
  EXPECT_FALSE(read.hadException());
  EXPECT_FALSE(write.hadException());
  EXPECT_EQ(cookie(*file, read), String(""));
  dom::Document::Init dinit;
  dinit.url = url::URL::parse(std::string_view("data:text/html,x"));
  dinit.host = &f.host;
  RefPtr<dom::Document> data = dom::Document::create(dinit);
  ExceptionState dread, dwrite;
  cookie(*data, dread);
  setCookie(*data, "x=1", dwrite);
  EXPECT_TRUE(dread.hadException());
  EXPECT_TRUE(dwrite.hadException());
  // Without a browsing context there are no cookies.
  RefPtr<dom::Document> inert = dom::Document::createHTML();
  ExceptionState quiet;
  EXPECT_EQ(cookie(*inert, quiet), String(""));
}

// --- robustness (untrusted input never crashes) ------------------------------------------------------------------------------------

namespace {
struct Rng {
  uint64_t state = 0x9e3779b97f4a7c15ull;
  uint32_t next() {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<uint32_t>(state >> 11);
  }
  uint32_t below(uint32_t n) { return next() % n; }
};
}  // namespace

TEST(CoreRobustness, MicrosyntaxSweeps) {
  const std::u16string seeds[] = {u"  12.5%; url = \"http://x.test/\" ", u"#a1b2c3d4e5f6", u"+3", u"1e400", u"\U0001F600\xD800", u"0;url=", u"99999999999999999999;",
                                  u"rgb(1,2,3)", u"-.5", u"1;URL=\x27", u"\t\n 7"};
  for (const std::u16string& seed : seeds) {
    for (size_t cut = 0; cut <= seed.size(); ++cut) {
      StringView v = StringView(seed).substr(0, cut);
      parseRefreshContent(v, url::URL::parse(std::string_view("http://a.test/")));
      core::parseLegacyColor(v);
      core::dimensionToCSS(v);
      legacyFontSizeKeyword(v);
    }
    Rng rng;
    for (int i = 0; i < 200; ++i) {  // corruption: replace one code unit
      std::u16string m = seed;
      if (!m.empty()) m[rng.below(static_cast<uint32_t>(m.size()))] = static_cast<char16_t>(rng.below(0x3000));
      parseRefreshContent(m, url::URL::parse(std::string_view("http://a.test/")));
      core::parseLegacyColor(m);
      core::dimensionToCSS(m);
      legacyFontSizeKeyword(m);
    }
  }
}

TEST(CoreRobustness, HostileAttributeValuesNeverCrashTheHints) {
  Fixture f;
  const char* tags[] = {"body", "table", "td", "tr", "col", "tbody", "caption", "hr", "font", "marquee", "ol", "ul", "li", "div", "p", "h2", "pre", "br", "a", "span"};
  const char* attrs[] = {"width", "height", "bgcolor", "background", "align", "valign", "border", "cellpadding", "cellspacing", "frame", "rules", "color", "face",
                         "size", "type", "start", "text", "link", "marginwidth", "topmargin", "scrollamount", "loop", "behavior", "span", "colspan", "rowspan", "clear", "wrap"};
  const char* values[] = {"", "0", "-1", "99999999999999999999", "1e9", "50%", "#", "#zzzzzz", "javascript:alert(1)", "\"\\\n", "\xC3\xA9\xF0\x9F\x98\x80", "red", "all", "none", "+7", "x y z"};
  Rng rng;
  for (const char* tag : tags) {
    auto e = f.make<HTMLElement>(tag);
    f.body->appendChild(e, f.es);
    for (int i = 0; i < 60; ++i) {
      e->setAttribute(qn(attrs[rng.below(28)]), AtomicString::fromUtf8(values[rng.below(16)]));
      Collector c;
      e->collectPresentationalHints(c);
    }
  }
}

TEST(CoreRobustness, RandomTableOperationsKeepTheTreeConsistent) {
  Fixture f;
  auto table = f.make<HTMLTableElement>("table");
  f.body->appendChild(table, f.es);
  Rng rng;
  std::vector<RefPtr<dom::Element>> sections;
  for (int i = 0; i < 1500; ++i) {
    ExceptionState es;
    int index = static_cast<int>(rng.below(9)) - 3;
    switch (rng.below(10)) {
      case 0: table->insertRow(index, es); break;
      case 1: table->deleteRow(index, es); break;
      case 2: sections.push_back(RefPtr<dom::Element>(table->createTBody().get())); break;
      case 3: table->createTHead(); break;
      case 4: table->createTFoot(); break;
      case 5: table->deleteTHead(); break;
      case 6:
        if (!sections.empty()) {
          auto* s = dynamic_cast<HTMLTableSectionElement*>(sections[rng.below(static_cast<uint32_t>(sections.size()))].get());
          if (s && rng.below(2)) s->insertRow(index, es);
          else if (s) s->deleteRow(index, es);
        }
        break;
      case 7:
        if (table->rows()->length()) {
          auto* r = dynamic_cast<HTMLTableRowElement*>(table->rows()->item(rng.below(table->rows()->length())));
          if (r && rng.below(2)) r->insertCell(index, es);
          else if (r) r->deleteCell(index, es);
        }
        break;
      case 8: table->deleteTFoot(); break;
      default: table->createCaption(); break;
    }
  }
  // Every row reachable through rows() has a consistent rowIndex.
  std::vector<HTMLTableRowElement*> ordered = table->orderedRows();
  for (size_t i = 0; i < ordered.size(); ++i) EXPECT_EQ(ordered[i]->rowIndex(), static_cast<int>(i));
}

TEST(CoreRobustness, RemovingOwnersWhileSheetsLoad) {
  Fixture f;
  for (int round = 0; round < 40; ++round) {
    auto link = f.make<HTMLLinkElement>("link");
    link->setAttribute(qn("rel"), attr("stylesheet"));
    link->setAttribute(qn("href"), attr(cssURL("@import \"" + cssURL("a{}") + "\"; p{}").c_str()));
    f.head->appendChild(link, f.es);
    auto style = f.make<HTMLStyleElement>("style");
    style->setTextContent(("@import \"" + cssURL("b{}") + "\";").c_str(), f.es);
    f.head->appendChild(style, f.es);
    if (round % 3 == 0) f.host.runAll();
    if (round % 3 == 1) {
      link->setAttribute(qn("href"), attr("data:text/css,q%7B%7D"));  // restarts the load
      style->setTextContent("r{}", f.es);
    }
    link->remove();
    style->remove();
  }
  f.host.runAll();
  EXPECT_EQ(f.doc->loadEventDelayCount(), 0);
  EXPECT_EQ(f.doc->scriptBlockingStyleSheetCount(), 0);
  EXPECT_EQ(f.doc->renderBlockingResourceCount(), 0);
}

// --- computed style through the style engine (no hint-collector shortcut between the test and the cascade) ----------------

namespace {

struct StyledPage {
  explicit StyledPage(Fixture& fixture) : f(fixture), engine(*fixture.doc) {
    f.doc->setRenderingHost(&engine);
    f.doc->setSelectorEngine(&engine);
    engine.recalcStyle();
  }
  ~StyledPage() {
    f.doc->setRenderingHost(nullptr);
    f.doc->setSelectorEngine(nullptr);
  }
  std::string value(const char* id, const char* property) {
    dom::Element* e = f.doc->getElementById(AtomicString(id));
    if (!e) return "<missing element>";
    return style::getComputedStyle(*e, String(""))->getPropertyValue(String(property)).toUtf8();
  }
  Fixture& f;
  style::StyleEngine engine;
};

}  // namespace

TEST(CoreStyle, AttributeLessTableCellsAndTagHints) {
  Fixture f;
  f.markup(u"<table id=t1 border=1 cellpadding=4><tr><td id=a>x</td><td id=b class=c>y</td></tr></table>"
           u"<table id=t2><tr><td id=n>z</td></tr></table>"
           u"<table id=t3 border=1><tr><td id=nested><table><tr><td id=inner>q</td></tr></table></td></tr></table>"
           u"<bdi id=bd>\u05e9\u05dc\u05d5\u05dd</bdi><marquee id=m>x</marquee>");
  StyledPage p(f);
  // A cell without attributes still gets the table's padding and borders (Blink's shared cell style).
  EXPECT_EQ(p.value("a", "padding-top"), "4px");
  EXPECT_EQ(p.value("a", "border-top-style"), "inset");
  EXPECT_EQ(p.value("a", "border-top-width"), "1px");
  EXPECT_EQ(p.value("b", "padding-top"), "4px");
  EXPECT_EQ(p.value("n", "padding-top"), "1px");
  EXPECT_EQ(p.value("n", "border-top-style"), "none");
  EXPECT_EQ(p.value("nested", "border-top-style"), "inset");
  EXPECT_EQ(p.value("inner", "border-top-style"), "none");  // the inner table has no border of its own
  EXPECT_EQ(p.value("inner", "padding-top"), "1px");
  EXPECT_EQ(p.value("bd", "direction"), "rtl");
  EXPECT_EQ(p.value("m", "white-space-collapse"), "collapse");
  EXPECT_EQ(p.value("m", "text-wrap-mode"), "nowrap");
  // The cell border color is inherited from the table (Blink border-color: inherit).
  EXPECT_EQ(p.value("a", "border-top-color"), "rgb(0, 0, 0)");
}

TEST(CoreStyle, TableBorderColorRulesAndPaddingOverflowMatchBlink) {
  Fixture f;
  f.markup(u"<table id=t1 border=1 bordercolor=red><tr><td id=a>x</td></tr></table>"
           u"<table id=t2 rules=all><tr><td id=b>x</td></tr></table>"
           u"<table id=t3 border=1 rules=none><tr><td id=c>x</td></tr></table>"
           u"<table id=t4 cellpadding=99999999999><tr><td id=d>x</td></tr></table>"
           u"<table id=t5 bordercolor=red frame=void><tr><td id=e>x</td></tr></table>"
           u"<table id=t6 border=\"0\" cellpadding=\"0\" cellspacing=\"0\" style=\"border-collapse:collapse\" "
           u"bordercolor=\"#111111\"><tr><td>x</td></tr></table>"
           u"<table id=t7 bordercolor=red><tr><td>x</td></tr></table>"
           u"<table id=t8 bordercolor=red rules=all><tr><td>x</td></tr></table>"
           u"<table id=t9 border=0 bordercolor=red rules=rows><tr><td>x</td></tr></table>"
           u"<table id=t10 border=3 frame=above><tr><td>x</td></tr></table>");
  StyledPage p(f);
  EXPECT_EQ(p.value("t1", "border-top-style"), "solid");
  EXPECT_EQ(p.value("t1", "border-top-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(p.value("a", "border-top-style"), "solid");
  EXPECT_EQ(p.value("a", "border-top-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(p.value("t2", "border-top-style"), "hidden");
  EXPECT_EQ(p.value("b", "border-top-style"), "solid");
  EXPECT_EQ(p.value("c", "border-top-style"), "none");
  EXPECT_EQ(p.value("d", "padding-top"), "0px");
  EXPECT_EQ(p.value("t5", "border-top-style"), "hidden");  // frame decides the sides; excluded sides are hidden
  // Chrome 156: bordercolor without border or frame draws no table border; a recognized rules value makes it hidden.
  const char* noBorder[][2] = {{"t6", "none"}, {"t7", "none"}, {"t8", "hidden"}, {"t9", "hidden"}};
  for (const auto& c : noBorder) {
    EXPECT_EQ(p.value(c[0], "border-top-width"), "0px") << c[0];
    EXPECT_EQ(p.value(c[0], "border-top-style"), c[1]) << c[0];
  }
  EXPECT_EQ(p.value("t10", "border-top-style"), "solid");
  EXPECT_EQ(p.value("t10", "border-top-width"), "3px");
  EXPECT_EQ(p.value("t10", "border-bottom-style"), "hidden");
  EXPECT_EQ(p.value("t10", "border-left-style"), "hidden");
}

// HTML §4.6.7: an alternate sheet whose title is the preferred set named by the default-style pragma applies.
TEST(CoreStyle, AlternateSheetInThePreferredSetApplies) {
  Fixture f;
  ExceptionState es;
  setInnerHTML(*f.head,
               String("<meta http-equiv=default-style content=Alt><link rel='alternate stylesheet' title=Alt href='") +
                   cssURL("#x{margin-left:7px}").c_str() + "'><link rel='alternate stylesheet' title=Other href='" +
                   cssURL("#x{margin-right:9px}").c_str() + "'>",
               es);
  f.host.runAll();
  f.markup(u"<div id=x>x</div>");
  StyledPage p(f);
  EXPECT_EQ(p.value("x", "margin-left"), "7px");
  EXPECT_EQ(p.value("x", "margin-right"), "0px");
}
