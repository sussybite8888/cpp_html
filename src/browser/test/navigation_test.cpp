// browser-navigation: session history, permissions, synthesized documents, and main-frame behaviour that a page's own script cannot
// observe across a navigation. The rest of what Chrome does is compared whole: tests/probes/browser-navigation/*.chrome.json, against
// tools/http_test_server.py with the routes in tests/http_routes/browser-navigation.py. JS-level tests: tests/bindings/navigation.
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/time.h"
#include "browser/engine.h"
#include "browser/frame.h"
#include "browser/headless.h"
#include "browser/navigation/document_factory.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/navigation_policy.h"
#include "browser/navigation/session_history.h"
#include "browser/page.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/event_target.h"
#include "dom/events/ui_events.h"
#include "js/realm.h"
#include "framework/test.h"

#if CPP_HTML_HAVE_BINDINGS
#include "bindings/bindings.h"
#endif

using namespace web;
using namespace web::browser;

namespace {

void useBindings() {
#if CPP_HTML_HAVE_BINDINGS
  initializeEngine();
  web::bindings::initialize();
#endif
}

bool jsAvailable(Page& page) {
  js::Realm* realm = page.mainFrame().realm();
  return realm && realm->isAlive();
}

// tools/http_test_server.py as a child process; its stdin pipe keeps it alive.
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
    for (int waited = 0; waited < 15000 && line.find('\n') == std::string::npos; waited += 100) {
      pollfd p{out[0], POLLIN, 0};
      if (poll(&p, 1, 100) > 0) {
        char buf[64];
        ssize_t n = read(out[0], buf, sizeof buf);
        if (n <= 0) break;
        line.append(buf, static_cast<size_t>(n));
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
  std::string url(const std::string& path) const { return "http://127.0.0.1:" + std::to_string(port) + path; }
};

ServerProcess& server() {
  static ServerProcess process;
  return process;
}

std::string probeDir() { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/browser-navigation/"; }

void compareJson(const JsonValue& chrome, const JsonValue& ours, const std::string& path, std::vector<std::string>& out) {
  if (chrome.isObject() && ours.isObject()) {
    for (const auto& [key, value] : chrome.asObject()) {
      if (!ours.has(key)) out.push_back(path + "." + key + ": only Chrome has it");
      else compareJson(value, ours[key], path + "." + key, out);
    }
    for (const auto& [key, value] : ours.asObject())
      if (!chrome.has(key)) out.push_back(path + "." + key + ": only we have it, " + value.serialize(0));
    return;
  }
  if (chrome.serialize(0) != ours.serialize(0)) out.push_back(path + ": Chrome " + chrome.serialize(0) + ", ours " + ours.serialize(0));
}

// `allowed`: the paths that may differ, each with its reason where the list is written. One that no longer differs is reported too,
// so that the list cannot go stale.
void expectSameAsChrome(const JsonValue& chrome, const JsonValue& ours, std::vector<std::string> allowed) {
  std::vector<std::string> differences;
  compareJson(chrome, ours, "", differences);
  std::string report;
  for (const std::string& difference : differences) {
    auto it = std::find_if(allowed.begin(), allowed.end(), [&](const std::string& a) { return difference.rfind(a + ":", 0) == 0; });
    if (it != allowed.end()) allowed.erase(it);
    else report += difference + "\n";
  }
  for (const std::string& a : allowed) report += "no longer differs, take it off the list: " + a + "\n";
  EXPECT_TRUE(report.empty()) << report;
}

std::optional<JsonValue> readChrome(const std::string& name) {
  std::optional<std::string> text = readTextFile(probeDir() + name + ".chrome.json");
  return text ? JsonValue::parse(*text) : std::nullopt;
}

std::string evalString(HeadlessRenderer& r, const std::string& script) {
  std::optional<String> value = r.evaluate(String::fromUtf8(script), "about:blank");
  return value ? value->toUtf8() : std::string("<threw>");
}

std::string documentURL(HeadlessRenderer& r) {
  dom::Document* document = r.page().mainFrame().document();
  return document ? document->url().serialize() : std::string();
}

// The page navigated to `url`, and its load event has run.
bool waitForURL(HeadlessRenderer& r, const std::string& url) {
  r.runUntil([&] { return documentURL(r) == url && r.page().isLoadComplete(); });
  return documentURL(r) == url;
}

}  // namespace

// --- the session history model ----------------------------------------------------------------------------------------------

namespace {
RefPtr<SessionHistoryEntry> entryAt(int step, const char* url) {
  RefPtr<SessionHistoryEntry> entry = makeRef<SessionHistoryEntry>();
  entry->step = step;
  entry->url = url::URL::parse(std::string_view(url));
  entry->documentState = makeRef<DocumentState>();
  return entry;
}
}  // namespace

TEST(SessionHistoryModel, TheEntryAtAStepIsTheNewestNotAboveIt) {
  HistoryList list;
  list.entries.push_back(entryAt(0, "http://a.test/0"));
  list.entries.push_back(entryAt(3, "http://a.test/3"));
  EXPECT_EQ(list.entryAtStep(0)->url.pathname(), std::string("/0"));
  EXPECT_EQ(list.entryAtStep(2)->url.pathname(), std::string("/0"));
  EXPECT_EQ(list.entryAtStep(3)->url.pathname(), std::string("/3"));
  EXPECT_EQ(list.entryAtStep(9)->url.pathname(), std::string("/3"));
  EXPECT_TRUE(list.entryAtStep(-1) == nullptr);
}

TEST(SessionHistoryModel, LengthCountsTheStepsOfEveryListIncludingNestedOnes) {
  SessionHistory history;
  RefPtr<SessionHistoryEntry> top = entryAt(0, "http://a.test/");
  history.rootList().entries.push_back(top);
  EXPECT_EQ(history.length(), 1u);
  HistoryList& nested = top->documentState->nestedHistory("/0");
  nested.entries.push_back(entryAt(0, "about:blank"));
  EXPECT_EQ(history.length(), 1u);  // a new frame's initial entry adds nothing
  int step = history.pushStep();
  EXPECT_EQ(step, 1);
  nested.entries.push_back(entryAt(step, "http://a.test/kid"));
  EXPECT_EQ(history.length(), 2u);
  EXPECT_EQ(history.index(), 1u);
  EXPECT_EQ(*history.stepForDelta(-1), 0);
  EXPECT_FALSE(history.stepForDelta(1).has_value());
  EXPECT_FALSE(history.stepForDelta(-2).has_value());
  EXPECT_EQ(&top->documentState->nestedHistory("/0"), &nested);
}

TEST(SessionHistoryModel, PushingClearsForwardEntriesInEveryList) {
  SessionHistory history;
  RefPtr<SessionHistoryEntry> top = entryAt(0, "http://a.test/");
  history.rootList().entries.push_back(top);
  HistoryList& nested = top->documentState->nestedHistory("/0");
  nested.entries.push_back(entryAt(0, "about:blank"));
  nested.entries.push_back(entryAt(history.pushStep(), "http://a.test/1"));
  nested.entries.push_back(entryAt(history.pushStep(), "http://a.test/2"));
  EXPECT_EQ(history.length(), 3u);
  history.setCurrentStep(0);
  history.rootList().entries.push_back(entryAt(history.pushStep(), "http://a.test/new"));
  EXPECT_EQ(nested.entries.size(), 1u);
  EXPECT_EQ(history.length(), 2u);
}

// Chrome keeps 50 entries; the oldest merge into the first that stays, and a list keeps what shows at that step.
TEST(SessionHistoryModel, TheLimitDropsTheOldestSteps) {
  SessionHistory history;
  history.rootList().entries.push_back(entryAt(0, "http://a.test/0"));
  for (int i = 1; i <= 80; ++i) {
    int step = history.pushStep();
    history.rootList().entries.push_back(entryAt(step, ("http://a.test/" + std::to_string(i)).c_str()));
    history.enforceLimit();
  }
  EXPECT_EQ(history.length(), 50u);
  EXPECT_EQ(history.index(), 49u);
  EXPECT_EQ(history.rootList().entries.size(), 50u);
  EXPECT_EQ(history.rootList().entries.front()->url.pathname(), std::string("/31"));
  EXPECT_FALSE(history.stepForDelta(-50).has_value());
  EXPECT_TRUE(history.stepForDelta(-49).has_value());
}

// --- documents by MIME type --------------------------------------------------------------------------------------------------

TEST(DocumentKinds, ChromesChoiceForAResponseType) {
  auto kind = [](const char* m) { return documentKindForMIMEType(m); };
  EXPECT_TRUE(kind("text/html") == DocumentKind::HTML);
  EXPECT_TRUE(kind("") == DocumentKind::HTML);
  for (const char* m : {"text/xml", "application/xml", "application/xhtml+xml", "image/svg+xml", "application/rss+xml"}) EXPECT_TRUE(kind(m) == DocumentKind::XML) << m;
  for (const char* m : {"text/plain", "text/css", "text/javascript", "application/javascript", "text/anything"}) EXPECT_TRUE(kind(m) == DocumentKind::Text) << m;
  for (const char* m : {"application/json", "text/json", "application/ld+json"}) EXPECT_TRUE(kind(m) == DocumentKind::JSON) << m;
  for (const char* m : {"image/png", "image/jpeg", "image/gif", "image/webp", "image/avif"}) EXPECT_TRUE(kind(m) == DocumentKind::Image) << m;
  for (const char* m : {"video/mp4", "audio/mpeg", "video/webm"}) EXPECT_TRUE(kind(m) == DocumentKind::Media) << m;
  for (const char* m : {"application/octet-stream", "application/pdf", "application/zip", "image/tiff", "x/y"}) EXPECT_TRUE(kind(m) == DocumentKind::None) << m;
}

TEST(DocumentKinds, MarkupKeepsTheResponseAndURLInert) {
  EXPECT_EQ(escapeTextForMarkup(u"<b>&amp;").toUtf8(), std::string("&lt;b>&amp;amp;"));
  url::URL hostile = url::URL::parse(std::string_view("http://a.test/x.png?a=1&b=%22"));
  EXPECT_TRUE(imageDocumentMarkup(hostile, true).toUtf8().find("a=1&amp;b=%22") != std::string::npos);
  EXPECT_TRUE(mediaDocumentMarkup(hostile, "video/mp4").toUtf8().find("a=1&amp;b=%22") != std::string::npos);
  EXPECT_EQ(imageDocumentTitle(url::URL::parse(std::string_view("http://a.test/dir/my%20pic.png?q")), 800, 600).toUtf8(), std::string("my pic.png (800\xC3\x97" "600)"));
  EXPECT_EQ(imageDocumentTitle(url::URL::parse(std::string_view("data:image/png,x")), 1, 2).toUtf8(), std::string(" (1\xC3\x97" "2)"));
}

// --- URL rewriting (HTML §7.2.5) -----------------------------------------------------------------------------------------------

TEST(HistoryAPI, CanHaveItsURLRewritten) {
  auto check = [](const char* document, const char* target) {
    RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view(document)));
    return canRewriteURL(*doc, url::URL::parse(std::string_view(target)));
  };
  EXPECT_TRUE(check("http://a.test/x?1#f", "http://a.test/y?2#g"));
  EXPECT_FALSE(check("http://a.test/x", "https://a.test/x"));
  EXPECT_FALSE(check("http://a.test/x", "http://b.test/x"));
  EXPECT_FALSE(check("http://a.test:1/x", "http://a.test:2/x"));
  EXPECT_FALSE(check("http://a.test/x", "http://u@a.test/x"));
  EXPECT_TRUE(check("file:///a/b.html", "file:///a/b.html?q#f"));
  EXPECT_FALSE(check("file:///a/b.html", "file:///a/c.html"));
  EXPECT_TRUE(check("about:srcdoc", "about:srcdoc#f"));
  EXPECT_FALSE(check("about:srcdoc", "about:srcdoc?q"));
  EXPECT_FALSE(check("about:blank", "about:srcdoc"));
  EXPECT_TRUE(check("data:text/html,x", "data:text/html,x#f"));
  EXPECT_FALSE(check("data:text/html,x", "data:text/html,y"));
}

// --- Chrome's allow/deny list and behaviour -----------------------------------------------------------------------------------

// tests/probes/browser-navigation/cross_origin.js: every property of a cross-origin WindowProxy and Location, as Chrome reports them.
// What differs, by owner:
//  js-runtime-gc (src/js/cross_origin.cpp): descriptor-map functions have no `name`; a value coming out of the target that is already
//    a cross-origin object for another realm is not unwrapped, so w.parent === window is false; own property key order; Chrome's `in`
//    throws for names outside the list where the standard's [[HasProperty]] on a null prototype answers; setPrototypeOf and
//    preventExtensions (QuickJS has no exotic hooks for them, documented there).
//  browser-core (src/browser/window.cpp): self.origin in a srcdoc child of a file: page reads "null" where Chrome inherits "file://".
TEST(ChromeProbes, CrossOriginAllowDenyList) {
  useBindings();
  std::optional<JsonValue> chrome = readChrome("cross_origin");
  ASSERT_TRUE(chrome);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load(probeDir() + "cross_origin.html", &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::optional<JsonValue> ours = r.runProbe(probeDir() + "cross_origin.js", &error);
  ASSERT_TRUE(ours) << error;
  expectSameAsChrome(*chrome, *ours,
                     {".identity.closeName", ".identity.focusName", ".identity.hrefSetName", ".identity.locationGetName", ".identity.locationSetName",
                      ".identity.postMessageName", ".identity.replaceName", ".identity.parent", ".identity.top", ".location.then.has",
                      ".window.grandchild.has", ".window.then.has", ".windowOwnNames", ".preventExtensions", ".setPrototypeOf", ".setPrototypeOfNull",
                      ".srcdoc.selfOrigin"});
}

TEST(ChromeProbes, AFileChildIsCrossOrigin) {
  useBindings();
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load(probeDir() + "file_parent.html", &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::optional<JsonValue> result = r.runProbe(probeDir() + "file_cross_origin.js", &error);
  ASSERT_TRUE(result) << error;
  const JsonValue& o = *result;
  EXPECT_TRUE(o["contentDocument"].isNull());
  for (const char* key : {"document", "name", "locationHrefRead"}) EXPECT_EQ(o[key].asString(), std::string("SecurityError")) << key;
  EXPECT_EQ(o["replace"].asString(), std::string("function"));
  EXPECT_EQ(o["postMessage"].asString(), std::string("function"));
  EXPECT_EQ(o["origin"].asString(), std::string("file://"));
  EXPECT_EQ(o["selfOrigin"].asString(), std::string("file://"));
  EXPECT_EQ(o["child"]["origin"].asString(), std::string("file://"));
  EXPECT_EQ(o["child"]["ancestors"].serialize(0), std::string("[\"file://\"]"));
  EXPECT_EQ(o["stale"]["closed"].asBool(), true);  // the documented deviation: contentWindow changes when the child navigates
  EXPECT_EQ(o["stale"]["sameObject"].asBool(), false);
  EXPECT_EQ(o["blankOpen"]["contentDocument"].asBool(), true);
  EXPECT_EQ(o["blankOpen"]["contentWindowDocument"].asBool(), true);
  EXPECT_EQ(o["blankOpen"]["saw"].asString(), std::string("a file: page"));
}

#if CPP_HTML_ENABLE_CURL
// tests/probes/browser-navigation/navigation.js. What differs, by owner:
//  html-parser: document.close() runs "the end" in a task (Impl::theEnd posts finishedParsing) where Chrome is complete inside close(),
//    so the load event and the owner's come right after close() instead of inside it (.frames.openReadyClosed and most of .documentOpen
//    below); "abort a parser" fires readystatechange for "interactive" too, which Chrome skips.
//  browser-core (src/browser/frame.cpp): a removed frame's document hears no pagehide, visibilitychange or unload: frameOwnerRemoved
//    detaches inside the DOM removal, where script may not run.
//    It also leaves .openDuringUnload.removed with nothing to ask.
//  browser-navigation: Blink's FrameLoader::StopAllLoaders ends a document's parser before its unload handlers run, here a commit does
//    not, so a write into a document left open by script goes in (.openDuringUnload.leftOpen).
//  The documented deviation: contentWindow changes when the child navigates.
//  svg-dom (deferred): the root of an SVG document has no wrapper.
TEST(ChromeProbes, NavigationBehaviour) {
  useBindings();
  std::optional<JsonValue> chrome = readChrome("navigation");
  ASSERT_TRUE(chrome);
  ASSERT_TRUE(server().port > 0);
  HeadlessOptions options;
  options.timeoutSeconds = 60;
  HeadlessRenderer r(options);
  std::string error;
  ASSERT_TRUE(r.load(server().url("/nav/top.html"), &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::optional<JsonValue> ours = r.runProbe(probeDir() + "navigation.js", &error);
  ASSERT_TRUE(ours) << error;
  expectSameAsChrome(*chrome, *ours,
                     {".frames.openReadyClosed", ".frames.stop.log", ".removeOrder", ".responses.emptyerrorAfterLoad.sameWindow", ".responses.svg.html",
                      ".documentOpen.closed.ready", ".documentOpen.closed.loads", ".documentOpen.again.ready", ".documentOpen.again.loads", ".documentOpen.onload",
                      ".documentOpen.afterClose.ready", ".documentOpen.afterClose.loads", ".documentOpen.order", ".documentOpen.withImage.ready",
                      ".documentOpen.httpClosed.ready", ".documentOpen.httpLater.closed.ready", ".documentOpen.httpLater.closed.loads",
                      ".documentOpen.httpLater.settled.order", ".documentOpen.srcdocLater.closed.ready", ".documentOpen.srcdocLater.closed.loads",
                      ".documentOpen.srcdocLater.settled.order", ".documentOpen.fromLoad.order", ".documentOpen.srcBlank.loads", ".documentOpen.pending.ready",
                      ".documentOpen.pending.loads", ".documentOpen.sandboxedSameOrigin.loads", ".documentOpen.whileParsing", ".openDuringUnload.removed.seen", ".openDuringUnload.leftOpen.seen"});
}

TEST(ChromeProbes, TopLevelSynthesizedDocuments) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  for (const auto& [path, name] : std::vector<std::pair<const char*, const char*>>{{"/nav/pixel.png", "top_image"}, {"/nav/badpng.png", "top_badimage"}, {"/nav/text.txt", "top_text"}, {"/nav/data.json", "top_json"}}) {
    std::optional<JsonValue> chrome = readChrome(name);
    ASSERT_TRUE(chrome);
    HeadlessRenderer r{HeadlessOptions()};
    std::string error;
    ASSERT_TRUE(r.load(server().url(path), &error)) << error;
    if (!jsAvailable(r.page())) return;
    std::optional<JsonValue> ours = r.runProbe(probeDir() + "top_document.js", &error);
    ASSERT_TRUE(ours) << error;
    expectSameAsChrome(*chrome, *ours, {});
  }
}

// --- the main frame, which a page's own script cannot watch across a navigation -------------------------------------------------

namespace {
// Logs what the current Window hears, in C++: the listeners outlive the script that would otherwise record it.
std::vector<std::string>& watchUnload(HeadlessRenderer& r, std::vector<std::string>& log) {
  Window& window = r.page().mainFrame().window();
  dom::Document* document = r.page().mainFrame().document();
  auto listen = [&](dom::EventTarget& target, const char* type) {
    std::string name = type;
    target.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([&log, name](dom::Event&) { log.push_back(name); }));
  };
  for (const char* type : {"beforeunload", "pagehide", "unload"}) listen(window, type);
  listen(*document, "visibilitychange");
  return log;
}
}  // namespace

TEST(MainFrame, UnloadsTheOldDocumentWhenTheNewOneCommits) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load(server().url("/nav/log.html?first"), &error)) << error;
  std::vector<std::string> log;
  watchUnload(r, log);
  NavigationRequest request;
  request.url = url::URL::parse(std::string_view(server().url("/nav/log.html?second")));
  r.page().mainFrame().loader().navigate(std::move(request));
  EXPECT_TRUE(log.empty());  // nothing happens until a task runs
  ASSERT_TRUE(waitForURL(r, server().url("/nav/log.html?second")));
  EXPECT_EQ(log.size(), 4u);
  std::string joined;
  for (const std::string& s : log) joined += s + " ";
  EXPECT_EQ(joined, std::string("beforeunload pagehide visibilitychange unload "));
}

TEST(MainFrame, BackAndForwardAcrossDocumentsRefetchAndRestoreScroll) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  std::string first = server().url("/nav/tall.html"), second = server().url("/nav/other.html");
  ASSERT_TRUE(r.load(first, &error)) << error;
  if (!jsAvailable(r.page())) return;
  FrameLoader& loader = r.page().mainFrame().loader();
  EXPECT_FALSE(loader.canGoBack());
  EXPECT_EQ(evalString(r, "scrollTo(0, 777); String(history.length)"), std::string("1"));  // the first document replaced the initial entry
  r.page().load(url::URL::parse(std::string_view(second)));
  ASSERT_TRUE(waitForURL(r, second));
  EXPECT_TRUE(loader.canGoBack());
  EXPECT_FALSE(loader.canGoForward());
  EXPECT_EQ(evalString(r, "String(history.length)"), std::string("2"));
  loader.traverseByDelta(-1);
  ASSERT_TRUE(waitForURL(r, first));
  EXPECT_EQ(evalString(r, "String(scrollY)"), std::string("777"));
  EXPECT_TRUE(loader.canGoForward());
  loader.traverseByDelta(1);
  ASSERT_TRUE(waitForURL(r, second));
  EXPECT_EQ(evalString(r, "String(history.length)"), std::string("2"));
}

TEST(MainFrame, HistoryLengthStopsAtFifty) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load(server().url("/nav/blank.html"), &error)) << error;
  if (!jsAvailable(r.page())) return;
  EXPECT_EQ(evalString(r, "for (var i = 0; i < 200; i++) history.pushState(i, '', '?' + i); String(history.length) + ' ' + history.state + ' ' + location.search"),
            std::string("50 199 ?199"));
}

TEST(MainFrame, ADataURLAtTheTopIsForBrowserNavigationsOnly) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  std::string page = server().url("/nav/blank.html");
  ASSERT_TRUE(r.load(page, &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "location.href = 'data:text/html,<p>nope'");
  r.waitUntilSettled();
  EXPECT_EQ(documentURL(r), page);
  std::string data = "data:text/html,<p>yes";
  r.page().load(url::URL::parse(std::string_view(data)));
  r.runUntil([&] { return documentURL(r).rfind("data:", 0) == 0 && r.page().isLoadComplete(); });
  EXPECT_EQ(documentURL(r).rfind("data:", 0), 0u);
}

TEST(MainFrame, AWebPageCannotReachAFile) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, page = server().url("/nav/blank.html");
  ASSERT_TRUE(r.load(page, &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "location.href = 'file:///etc/hosts'");
  r.waitUntilSettled();
  EXPECT_EQ(documentURL(r), page);
}

TEST(MainFrame, ARefusedOrFailedNavigationKeepsTheDocument) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, page = server().url("/nav/blank.html");
  ASSERT_TRUE(r.load(page, &error)) << error;
  FrameLoader& loader = r.page().mainFrame().loader();
  dom::Document* document = r.page().mainFrame().document();
  for (const char* path : {"/nav/nocontent", "/nav/binary", "/nav/attachment"}) {
    r.page().load(url::URL::parse(std::string_view(server().url(path))));
    r.runUntil([&] { return !loader.isLoading(); });
    EXPECT_EQ(r.page().mainFrame().document(), document) << path;
    EXPECT_FALSE(loader.lastNavigationFailed()) << path;
  }
  r.page().load(url::URL::parse(std::string_view("http://127.0.0.1:1/refused")));
  r.runUntil([&] { return !loader.isLoading(); });
  EXPECT_EQ(r.page().mainFrame().document(), document);
  EXPECT_TRUE(loader.lastNavigationFailed());
  EXPECT_TRUE(r.page().isLoadComplete());
}

// Only the embedder's own load can fail the page: a page's navigation that goes nowhere leaves it as it was, Page::load included.
TEST(MainFrame, APageWhoseOwnNavigationGoesNowhereHasNotFailed) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, page = server().url("/nav/blank.html");
  ASSERT_TRUE(r.load(page, &error)) << error;
  if (!jsAvailable(r.page())) return;
  FrameLoader& loader = r.page().mainFrame().loader();
  dom::Document* document = r.page().mainFrame().document();
  for (const char* target : {"mailto:a@b.c", "tel:123", "myapp://x", "http://127.0.0.1:1/refused"}) {
    evalString(r, std::string("location.href = '") + target + "'; ''");
    r.runUntil([&] { return !loader.isLoading(); });
    EXPECT_EQ(r.page().mainFrame().document(), document) << target;
    EXPECT_FALSE(loader.lastNavigationFailed()) << target;
    EXPECT_TRUE(r.page().isLoadComplete()) << target;
  }
  HeadlessRenderer during{HeadlessOptions()};
  ASSERT_TRUE(during.load(server().url("/nav/mailtoload"), &error)) << error;
  EXPECT_EQ(evalString(during, "document.getElementById('kept').textContent"), std::string("kept"));
  // A load that never had a document still fails, and so does the embedder's own from a page that has one.
  HeadlessRenderer refused{HeadlessOptions()};
  EXPECT_FALSE(refused.load("http://127.0.0.1:1/refused", &error));
}

// HTML §8.4.1 at the top level, where no script of the page can watch across it.
TEST(MainFrame, DocumentOpenInTheMainFrame) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, page = server().url("/nav/blank.html#frag");
  ASSERT_TRUE(r.load(page, &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::string origin = r.page().mainFrame().document()->origin();
  // Open with no close(): the page has nothing to wait for.
  evalString(r, "document.open(); document.write('<p id=w>w</p>'); ''");
  r.page().eventLoop().runUntilIdle(0.05);
  EXPECT_TRUE(r.page().isLoadComplete());
  EXPECT_EQ(r.page().mainFrame().document()->origin(), origin);
  EXPECT_EQ(evalString(r, "document.readyState"), std::string("loading"));
  EXPECT_EQ(documentURL(r), page);
  evalString(r, "window.loads = 0; addEventListener('load', () => loads++); document.close(); ''");
  r.runUntil([&] { return evalString(r, "document.readyState") == "complete"; });
  EXPECT_EQ(evalString(r, "String(loads)"), std::string("1"));
  EXPECT_TRUE(r.page().isLoadComplete());
  // An implicit open from a write, and a navigation still works afterwards.
  evalString(r, "document.write('<p>implicit</p>'); document.close(); ''");
  r.runUntil([&] { return evalString(r, "document.readyState") == "complete"; });
  EXPECT_EQ(evalString(r, "document.body.textContent"), std::string("implicit"));
  std::string other = server().url("/nav/other.html");
  r.page().load(url::URL::parse(std::string_view(other)));
  r.runUntil([&] { return documentURL(r) == other && r.page().isLoadComplete(); });
  EXPECT_EQ(documentURL(r), other);
}

// §8.4.1 and §8.4.3: open() and an implicit open from write() do nothing during beforeunload, pagehide and unload, so the document stays
// as it was and the navigation that fired the handler ends in the new document.
TEST(MainFrame, OpeningTheDocumentWhileItUnloadsDoesNothing) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  std::string other = server().url("/nav/other.html");
  for (const char* type : {"beforeunload", "pagehide", "unload"}) {
    for (const char* method : {"open", "write", "writeln"}) {
      std::string name = std::string(type) + " " + method;
      HeadlessRenderer r{HeadlessOptions()};
      std::string error;
      ASSERT_TRUE(r.load(server().url("/nav/unloadopen?event=" + std::string(type) + "&method=" + method), &error)) << error;
      if (!jsAvailable(r.page())) return;
      RefPtr<dom::Document> old = r.page().mainFrame().document();
      std::string during;
      // After the page's own listener, in C++: nothing of the old page's script outlives the navigation.
      r.page().mainFrame().window().addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([&](dom::Event&) {
        during = old->body() ? old->body()->textContent().toUtf8() : std::string("no body");
      }));
      evalString(r, "location.href = '/nav/other.html'; ''");
      EXPECT_TRUE(waitForURL(r, other)) << name << ": still at " << documentURL(r);
      EXPECT_TRUE(r.page().isLoadComplete()) << name;
      EXPECT_EQ(during.rfind("orig", 0), size_t(0)) << name << ": " << during;
    }
  }
}

// A javascript: URL in markup: the parser's navigation looks like a refresh (replacing, no script behind it) but runs. Each owner hears
// `load`, then the parent does; a refresh in a blank frame is still refused when its parent is about:blank too, where the two share a URL.
TEST(MainFrame, JavascriptURLsInMarkupRunAndReleaseTheParentsLoad) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  for (const char* route : {"/nav/jsframes", "/nav/jsframeset"}) {
    HeadlessRenderer r{HeadlessOptions()};
    std::string error;
    ASSERT_TRUE(r.load(server().url(route), &error)) << route << ": " << error;
    if (!jsAvailable(r.page())) return;
    EXPECT_TRUE(r.page().isLoadComplete()) << route;
    EXPECT_EQ(evalString(r, "document.readyState"), std::string("complete")) << route;
    EXPECT_EQ(evalString(r, "seen[seen.length - 1]"), std::string("parent load")) << route;
    EXPECT_EQ(evalString(r, "String(seen.length)"), std::string(route == std::string("/nav/jsframes") ? "6" : "3")) << route;
    EXPECT_EQ(evalString(r, "String(ran)"), std::string("1")) << route;
    EXPECT_EQ(evalString(r, "document.getElementById('e').contentDocument.body.innerHTML"), std::string("<b>hello</b>")) << route;
  }
  url::URL blank = url::URL::parse(std::string_view("about:blank"));
  {
    HeadlessRenderer r{HeadlessOptions()};
    r.page().loadHTML(u"<!DOCTYPE html><script>window.ran = 0; window.loads = 0;</script><iframe src=\"javascript:parent.ran++;'<b>x</b>'\" onload=\"loads++\"></iframe>", blank);
    r.runUntil([&] { return r.page().isLoadComplete(); });
    if (!jsAvailable(r.page())) return;
    EXPECT_TRUE(r.page().isLoadComplete());
    EXPECT_EQ(evalString(r, "ran + ' ' + loads"), std::string("1 1"));
  }
  {
    HeadlessRenderer r{HeadlessOptions()};
    r.page().loadHTML(u"<!DOCTYPE html><iframe></iframe>", blank);
    r.runUntil([&] { return r.page().isLoadComplete(); });
    if (!jsAvailable(r.page())) return;
    evalString(r, "window.ran = 0; var d = document.querySelector('iframe').contentDocument, m = d.createElement('meta'); "
                  "m.httpEquiv = 'refresh'; m.content = '0; url=javascript:parent.ran = 1'; d.head.append(m); ''");
    r.page().eventLoop().runUntilIdle(0.1);
    EXPECT_EQ(evalString(r, "String(ran)"), std::string("0"));
  }
}

TEST(MainFrame, TheSecondNavigationWinsAndTheFirstResponseIsIgnored) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, winner = server().url("/nav/other.html?winner");
  ASSERT_TRUE(r.load(server().url("/nav/blank.html"), &error)) << error;
  r.page().load(url::URL::parse(std::string_view(server().url("/nav/slow.html"))));
  r.page().eventLoop().runOneTask();
  r.page().load(url::URL::parse(std::string_view(winner)));
  ASSERT_TRUE(waitForURL(r, winner));
  r.waitUntilSettled();
  EXPECT_EQ(documentURL(r), winner);
}

// ARCHITECTURE.md §13: a declarative refresh with a delay is ignored headless; one with delay 0 is followed, from the header too.
TEST(MainFrame, RefreshPolicy) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  {
    HeadlessRenderer r{HeadlessOptions()};
    std::string error, target = server().url("/nav/log.html?refreshed");
    ASSERT_TRUE(r.load(server().url("/nav/refresh0"), &error)) << error;
    r.runUntil([&] { return documentURL(r) == target; });
    EXPECT_EQ(documentURL(r), target);
  }
  {
    HeadlessRenderer r{HeadlessOptions()};
    std::string error, target = server().url("/nav/log.html?header");
    ASSERT_TRUE(r.load(server().url("/nav/refreshheader"), &error)) << error;
    r.runUntil([&] { return documentURL(r) == target; });
    EXPECT_EQ(documentURL(r), target);
  }
  // §4.2.5.3: "If urlRecord's scheme is javascript, then return."
  for (const char* route : {"/nav/refreshjs", "/nav/refreshjsheader"}) {
    HeadlessRenderer r{HeadlessOptions()};
    std::string error, page = server().url(route);
    ASSERT_TRUE(r.load(page, &error)) << error;
    if (!jsAvailable(r.page())) return;
    r.page().eventLoop().runUntilIdle(0.1);
    EXPECT_EQ(evalString(r, "String(window.refreshRan)"), std::string("undefined")) << route;
    EXPECT_EQ(documentURL(r), page);
  }
  {
    HeadlessRenderer r{HeadlessOptions()};
    std::string error, page = server().url("/nav/refresh5");
    ASSERT_TRUE(r.load(page, &error)) << error;
    if (!jsAvailable(r.page())) return;
    // Virtual time runs well past the delay.
    bool fired = false;
    r.page().eventLoop().postDelayedTask(TaskSource::Timer, 7, [&] { fired = true; });
    r.runUntil([&] { return fired; });
    EXPECT_TRUE(fired);
    r.page().eventLoop().runUntilIdle(1);
    EXPECT_EQ(documentURL(r), page);
  }
}

TEST(MainFrame, FormPostsAndAReloadRepeatsThem) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, target = server().url("/nav/echo?f");
  ASSERT_TRUE(r.load(server().url("/nav/blank.html"), &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "var f = document.createElement('form'); f.method = 'post'; f.action = '/nav/echo?f'; f.innerHTML = '<input name=a value=1>'; document.documentElement.append(f); f.submit()");
  ASSERT_TRUE(waitForURL(r, target));
  std::string body = evalString(r, "document.getElementById('out').textContent");
  EXPECT_TRUE(body.find("method=POST") != std::string::npos) << body;
  EXPECT_TRUE(body.find("body=a=1") != std::string::npos) << body;
  dom::Document* before = r.page().mainFrame().document();
  r.page().mainFrame().loader().reload();
  r.runUntil([&] { return r.page().mainFrame().document() != before && r.page().isLoadComplete(); });
  std::string again = evalString(r, "document.getElementById('out').textContent");
  EXPECT_TRUE(again.find("method=POST") != std::string::npos) << again;
  EXPECT_TRUE(again.find("body=a=1") != std::string::npos) << again;
}

TEST(MainFrame, WindowStopEndsALoadWithoutALoadEvent) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load(server().url("/nav/blank.html"), &error)) << error;
  // A navigation that has not committed goes away, and the document stays.
  dom::Document* document = r.page().mainFrame().document();
  r.page().load(url::URL::parse(std::string_view(server().url("/nav/slow.html"))));
  r.page().mainFrame().loader().stopAllLoaders();
  EXPECT_FALSE(r.page().mainFrame().loader().isLoading());
  r.waitUntilSettled();
  EXPECT_EQ(r.page().mainFrame().document(), document);
  EXPECT_TRUE(r.page().isLoadComplete());
}

TEST(MainFrame, ReferrerAndFragmentOfANavigatedDocument) {
  useBindings();
  ASSERT_TRUE(server().port > 0);
  HeadlessRenderer r{HeadlessOptions()};
  std::string error, first = server().url("/nav/blank.html?a=1"), second = server().url("/nav/log.html#frag");
  ASSERT_TRUE(r.load(first, &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "location.href = '/nav/log.html#frag'");
  ASSERT_TRUE(waitForURL(r, second));
  EXPECT_EQ(evalString(r, "document.referrer"), first);
  EXPECT_EQ(evalString(r, "location.hash"), std::string("#frag"));
}
#endif  // CPP_HTML_ENABLE_CURL

// What must never crash whatever the page does; the JS part is tests/bindings/navigation/robustness.js.
TEST(Robustness, NavigationsToNonsense) {
  useBindings();
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load("about:blank", &error)) << error;
  FrameLoader& loader = r.page().mainFrame().loader();
  for (const char* u : {"about:srcdoc", "about:nothing", "javascript:", "javascript:1+", "blob:nope", "data:", "data:,", "file:///no/such/file", "http://", "unknown-scheme:x"}) {
    NavigationRequest request;
    request.url = url::URL::parse(std::string_view(u));
    loader.navigate(std::move(request));
    r.page().eventLoop().runUntilIdle(0.2);
  }
  NavigationRequest invalid;
  loader.navigate(std::move(invalid));
  r.page().eventLoop().runUntilIdle(0.2);
  loader.traverseByDelta(-1000);
  loader.traverseByDelta(1000);
  r.page().eventLoop().runUntilIdle(0.2);
  loader.stopAllLoaders();
  loader.stopAllLoaders();
  EXPECT_TRUE(r.page().mainFrame().document() != nullptr);
}

// src/dom/event_dispatch.cpp: removing a once listener can finalize its target's wrapper while the listener list is mid-erase, and
// the finalizer walks that list.
// src/dom/event_dispatch.cpp ends a dispatch by erasing the removed listeners from listeners_. A listener's destructor there can finalize
// the target's own wrapper, whose traceJS then walks the vector in the middle of the erase and crashes (contract request: destroy them
// after the erase). The awaiting function is gone by then, having finished in the microtask checkpoint after the listener.
TEST(Robustness, AOnceListenerDestroyedAfterTheDispatchOutlivesTheElementsWrapper) {
  TEST_SKIP_UNTIL("proto2-followups");
  useBindings();
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load("about:blank", &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "(async function () { var f = document.createElement('iframe'); f.srcdoc = 'x'; "
                "var loaded = new Promise(function (resolve) { f.addEventListener('load', resolve, {once: true}); }); "
                "document.documentElement.appendChild(f); await loaded; f.remove(); })(); ''");
  r.page().eventLoop().runUntilIdle(0.1);
}

TEST(Robustness, AOnceListenerHoldingTheLastReferenceToItsTarget) {
  useBindings();
  HeadlessRenderer r{HeadlessOptions()};
  std::string error;
  ASSERT_TRUE(r.load("about:blank", &error)) << error;
  if (!jsAvailable(r.page())) return;
  evalString(r, "(function () { var e = document.createElement('div'); document.documentElement.append(e); e.addEventListener('x', function () { return e; }, {once: true}); e.dispatchEvent(new Event('x')); })()");
}
