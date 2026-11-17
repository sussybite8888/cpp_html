# browser module design

Namespace `web::browser`, library `web_browser`, depends on every module except bindings. Implements the HTML
browsing model: Page, browsing contexts (Frame), Window and its members, navigation and session history, document
loading, the event loop driver and "update the rendering", timers and animation frames, input to DOM events, focus,
selection and editing, scrolling, headless rendering, the interactive window and the emscripten entry point. Main
thread only (the network thread lives in loader).

## 1. Files

```
src/browser/
  engine.h/.cpp             initializeEngine(): well-known names, case mappers, element factories (html, svg, mathml),
                            canvas context factories, SVG image factory, foreign layout/paint registrations
  page.h/.cpp               Page, PageSettings, PageClient
  frame.h/.cpp              Frame (dom::DocumentHost), DocumentLifecycle, FrameOwnerHost implementation
  window.h/.cpp             Window (global): timers (through dom::DOMTimerManager, dom/timers.h), rAF, rIC,
                            getComputedStyle, matchMedia, scroll API, alert..., scheduler.postTask/yield, window.event
  animation_frame.h/.cpp    FrameRequestCallback list, idle callbacks
  rendering.h/.cpp          RenderingScheduler + update-the-rendering steps
  view_transition_hooks.h   ViewTransitionHooks + setViewTransitionHooks (stub body owned by view-transitions)
  script_test.cpp           HeadlessRenderer::runScriptTest (real in wave 0)
  media_query_list.h/.cpp   MediaQueryList (EventTarget)
  navigator.h/.cpp, screen.h/.cpp, visual_viewport.h/.cpp, bar_prop.h/.cpp
  headless.h/.cpp           HeadlessRenderer (html_render)
  navigation/*              FrameLoader, NavigationRequest, Location, History, session history, document creation
  input/*                   EventHandler, platform InputEvent types, key tables, click/drag state machines
  focus/*                   FocusController, sequential navigation, autofocus, :focus-visible
  editing/*                 Editor, caret/selection movement, typing commands, execCommand, clipboard
  scroll/*                  ScrollManager, smooth scroll animations, snap, anchoring, scroll events
  interactive/*             InteractiveWindow (SDL2 presenter, HiDPI, damage repaint)
  web/*                     emscripten main loop glue
  manifests/*.json          window.json (seeded in wave 0), location, history, navigator, screen, visual_viewport,
                            media_query_list, bar_prop
```

## 2. Page, settings, frames

```cpp
struct PageSettings {
  int viewportWidth = 1280, viewportHeight = 720; float deviceScaleFactor = 1;
  bool scriptingEnabled = true; double scriptTimeLimitSeconds = 10;
  css::MediaEnvironment::ColorScheme colorScheme = css::MediaEnvironment::ColorScheme::Light;
  bool reducedMotion = false; bool virtualTime = true; bool freezeAnimations = false;
  bool headless = true;                   // zero-thickness hidden scrollbars, page has system focus
  std::string userAgent;                  // empty = Chrome macOS string (ARCHITECTURE.md §15)
  double settleMs = 500; double timeoutSeconds = 10;
};
class PageClient {                         // implemented by HeadlessRenderer / InteractiveWindow / web glue
 public:
  virtual ~PageClient() = default;
  virtual void scheduleFrame() {}          // a rendering opportunity is wanted
  virtual void setCursor(const String& cssCursor) {}
  virtual void titleChanged(const String&) {}
  virtual void consoleMessage(int level, const String& text) {}
};
class Page {
 public:
  Page(const PageSettings&, PageClient* client);
  ~Page();   // teardown order below
  webapi::StorageNamespace& storage();                   // localStorage/sessionStorage areas, per storage key
  EventLoop& eventLoop(); loader::ResourceFetcher& fetcher(); js::Runtime* jsRuntime();   // null when JS disabled
  Frame& mainFrame(); FocusController& focusController(); const PageSettings& settings() const;
  void load(const url::URL&);                          // top-level navigation
  void loadHTML(const String& html, const url::URL& baseURL);
  void setViewportSize(int w, int h); void setDeviceScaleFactor(float);
  void updateRendering(double frameTimeMs);            // runs ARCHITECTURE.md §8.4 for every frame
  bool isRenderingNeeded() const;
  bool isLoadComplete() const;                         // top document load event fired
  bool isNetworkIdle() const;
};
enum class LifecycleTarget : uint8_t { Style, LayoutTree, Layout, PrePaint, Paint };
class Frame final : public dom::DocumentHost {
 public:
  Page& page(); Frame* parent(); const std::vector<std::unique_ptr<Frame>>& children();
  html::HTMLFrameOwnerElement* owner() const;          // null for the main frame
  dom::Document* document() const; Window& window(); js::Realm* realm();
  style::StyleEngine& styleEngine(); layout::LayoutView& layoutView(); FrameLoader& loader();
  void updateLifecycle(LifecycleTarget);               // style -> layout tree -> layout -> pre-paint -> paint
  void detach();                                       // clears Document::host_ and every raw back-pointer
  RefPtr<const paint::DisplayList> displayList() const;  // after Paint
  // dom::DocumentHost
  EventLoop& eventLoop() override; loader::ResourceFetcher& fetcher() override;
  dom::EventTarget* windowEventTarget() override; gfx::IntSize viewportSize() const override;
  float deviceScaleFactor() const override; bool isTopLevel() const override; bool hasFocus() const override;
  void scheduleRenderingUpdate() override; void updateStyleAndLayout() override;
  void navigate(const url::URL&, const String& target, bool replace) override; String userAgent() const override;
  void didChangeTitle(const String&) override; void didFinishParsing() override; void didFireLoadEvent() override;
  void setCursor(const String&) override; void requestFocusChange(dom::Element*) override;
};
```

`Frame` creates, per document: the `StyleEngine` (installed as the document's RenderingHost and SelectorEngine), the
`LayoutView` (which installs layout's ResolvedValueProvider and ScrollTimelineSource), the `Window` and the realm; it
implements `html::FrameOwnerHost` for child frames (`frameOwnerInserted`, `frameOwnerRemoved`, `navigateFrameOwner`,
`contentDocument`, `contentWindow`; cross-origin access returns js's `CrossOriginWindowProxy`).

`Page` installs `EventLoop::setVirtualTimePauser([this]{ return fetcher().inFlightCount() > 0 ||
pendingDecodes() > 0; })` in headless mode (ARCHITECTURE.md §8.3) and every Document's `TaskGroup` on the loop.

**Teardown** (`Page::~Page`, ARCHITECTURE.md §6.9): (1) `fetcher().cancelAll()`; (2) bottom-up over the frame tree:
`ScriptHost::documentDetached(doc)`, then `Frame::detach()`; (3) `eventLoop().clear()`; (4) `jsRuntime()->shutdown()`
(release realm roots, active lists and owned sets; free and empty every live JSValueSlot; JS_FreeContext; JS_RunGC;
check zero live wrappers and objects; JS_FreeRuntime); (5) destroy frames, then the loop.

## 3. Window

```cpp
class Window final : public dom::EventTarget {        // the global's C++ object (one per Document); NOT a wrapper of
 public:                                               // the JS global (ARCHITECTURE.md §6.3)
  DEFINE_WRAPPERTYPEINFO();
  dom::Document* document() const; Location& location(); History& history(); Navigator& navigator(); Screen& screen();
  VisualViewport& visualViewport(); webapi::Performance& performance(); webapi::Crypto& crypto();
  // timers: thin wrappers over document()->timers() (dom::DOMTimerManager, shared with worker globals); callbacks are
  // realm roots held by js::Realm, released in documentDetached
  int setTimeout(RefPtr<dom::TimerHandler>, int timeout, std::vector<js::ScriptValue> args);
  int setInterval(RefPtr<dom::TimerHandler>, int timeout, std::vector<js::ScriptValue> args);
  void clearTimeout(int); void clearInterval(int);
  unsigned requestAnimationFrame(RefPtr<FrameRequestCallback>); void cancelAnimationFrame(unsigned);
  unsigned requestIdleCallback(RefPtr<IdleRequestCallback>, const IdleRequestOptions&); void cancelIdleCallback(unsigned);
  RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element&, const String& pseudo);
  RefPtr<MediaQueryList> matchMedia(const String& query);
  double innerWidth() const; double innerHeight() const; double outerWidth() const; double outerHeight() const;
  double scrollX() const; double scrollY() const; double devicePixelRatio() const;
  void scrollTo(const ScrollToOptions&); void scrollBy(const ScrollToOptions&);
  dom::Selection* getSelection();
  void postMessage(js::ScriptValue message, const String& targetOrigin, std::vector<js::ScriptValue> transfer, ExceptionState&);
  void alert(const String&); bool confirm(const String&); String prompt(const String&, const String&);  // headless: no-ops
  Window* open(const String& url, const String& target, const String& features);   // headless: null
  void close(); void focus(); void blur(); void print();   // print: no-op
  dom::CustomElementRegistry* customElements(); dom::Element* frameElement() const;
  Window* parent() const; Window* top() const; unsigned length() const; Window* frames(unsigned index);
  String name() const; void setName(const String&);
  bool isWindow() const override;            // no traceJS: timer/rAF/rIC callbacks are unreported realm roots
  dom::Event* event() const;                 // window.event (current event while dispatching, undefined otherwise)
  RefPtr<Promise> schedulerPostTask(RefPtr<SchedulerPostTaskCallback>, const SchedulerPostTaskOptions&);
  RefPtr<Promise> schedulerYield();          // scheduler.postTask / scheduler.yield (priorities map to task order)
  String visibilityState() const;            // "visible" (headless page is visible and focused)
};
```

Timers: `dom::DOMTimerManager` (dom/timers.h, shared with worker globals): HTML §8.6 with Chrome's clamping (4 ms
after nesting level 5; no 1 ms minimum), string handlers compiled through ScriptHost, run as `TaskSource::Timer`
tasks in the document's TaskGroup; with virtual time the loop jumps to the next deadline unless fetches or decodes
are in flight (§2).

## 4. Navigation and loading (`navigation/`)

```cpp
struct NavigationRequest { url::URL url; std::string method = "GET"; RefPtr<SharedBuffer> body; std::string contentType;
  loader::ReferrerPolicy referrerPolicy{}; url::URL referrer; bool replace = false; String target;
  enum class Kind : uint8_t { Normal, Reload, BackForward, FormSubmission, Fragment, JavascriptURL, Srcdoc } kind{}; };
class FrameLoader {
 public:
  explicit FrameLoader(Frame&);
  void navigate(NavigationRequest);       // HTML §7.4 navigate, including fragment navigations and javascript:
                                          // (as built: every document gets a new Window and Realm; HTML §7.4's reuse of the
                                          // initial about:blank Window is not implemented)
  void loadInitialEmptyDocument();        // about:blank initial document
  void stopAllLoaders(); bool isLoading() const;
  void submitForm(html::FormSubmission);  // from html forms (built by html::HTMLFormElement::submit)
};
class History;    // length, scrollRestoration, state, go/back/forward, pushState/replaceState (structured clone)
class Location;   // href/origin/protocol/host/hostname/port/pathname/search/hash/assign/replace/reload/ancestorOrigins
```

Response handling: HTML (streamed into `HTMLDocumentParser` chunk by chunk as data arrives; parser tasks yield every
~10 ms), XML/XHTML/SVG (`html::XMLDocumentParser`), `text/plain` (synthesized `<pre>`), images (synthesized document
with a centered `<img>` like Chrome), other types ignored with a console message. Document events in order:
`readystatechange` (interactive), deferred scripts, `DOMContentLoaded`, async/delayed loads, `readystatechange`
(complete), `load`, `pageshow`. Fragment scrolling: on load and on fragment navigation, scroll the target into view
(`scrollIntoView` start alignment), set `:target`, fire `hashchange` for same-document changes.

## 5. Rendering scheduler

`RenderingScheduler` owns rendering opportunities: interactive mode asks the PageClient for vsync callbacks; headless
mode posts a frame task every 16.667 ms of (virtual) time while rendering is needed. `Page::updateRendering(t)`
performs the steps of ARCHITECTURE.md §8.4 in order for every fully active document in frame tree order (including
"reveal the document" with `pagereveal`, the scroll-timeline snapshot re-run, and the view-transition hooks), then
paints dirty frames (child frames first) and hands the main frame's display list to the client (headless rasterizes
at the end; interactive rasterizes damage and presents).

```cpp
// view_transition_hooks.h (declared in wave 0 by w0-webapi-browser; the body file is owned by view-transitions)
struct ViewTransitionHooks {
  std::function<void(dom::Document&)> performPendingOperations;   // §8.4 step 12
  std::function<void(dom::Document&)> captureState;               // §8.4 step 16 (old/new snapshots, before paint)
  std::function<bool(const dom::Document&)> isRenderingSuppressed; // during the update callback
};
void setViewTransitionHooks(ViewTransitionHooks);
const ViewTransitionHooks& viewTransitionHooks();
```

## 6. Headless

```cpp
struct HeadlessOptions : PageSettings { bool fullPage = false; layout::LayoutJsonOptions layoutJson; };
class HeadlessRenderer final : public PageClient {
 public:
  explicit HeadlessRenderer(const HeadlessOptions&);
  bool load(const std::string& urlOrPath, std::string* error);   // resolves relative file paths against the cwd
  bool waitUntilSettled();                                       // ARCHITECTURE.md §8.5; false on timeout
  RefPtr<gfx::Bitmap> renderBitmap();                            // viewport (or full page) x DSF
  bool writePNG(const std::string& path);
  JsonValue layoutJson();                                        // layout::dumpLayoutJson for the main frame
  // Real in wave 0: load the page (default about:blank), inject tests/bindings/harness.js, run the file after the
  // load event, drain microtasks and virtual timers, collect PASS/FAIL lines; false on any FAIL or zero tests.
  bool runScriptTest(const std::string& jsPath, std::string& output);
  // --probe: evaluate a function body after settle (awaiting a returned Promise) and return its JSON result
  std::optional<JsonValue> runProbe(const std::string& jsPath, std::string* error);
  // --input: dispatch synthetic pointer/key events (the JSON format chrome_ref.mjs uses), before the probe or dump
  bool dispatchInput(const JsonValue& events, std::string* error);
  Page& page();
};
```

`apps/html_render/main.cpp` parses the CLI (ARCHITECTURE.md §14.3), runs the renderer on a thread with a 64 MB stack,
writes outputs and maps failures to exit codes; an unknown or not-yet-implemented option exits 2 (never silently
ignored). Full-page mode resizes the viewport height to the document height
after settling (as Chrome's `captureBeyondViewport`) and lays out again.

## 7. Input, focus, editing, scrolling

```cpp
struct PlatformMouseEvent { enum Type : uint8_t { Move, Down, Up, Enter, Leave } type; gfx::Point position;
  int button; int buttons; int clickCount; uint32_t modifiers; double timeStamp; };
struct PlatformWheelEvent { gfx::Point position; double deltaX, deltaY; bool precise; uint32_t modifiers; };
struct PlatformKeyEvent { enum Type : uint8_t { Down, Up, Char } type; String key; String code; int legacyKeyCode;
  String text; bool repeat; bool isComposing; uint32_t modifiers; };
struct PlatformCompositionEvent { enum Type : uint8_t { Start, Update, End } type; String data; };
class EventHandler {
 public:
  explicit EventHandler(Frame&);
  bool handleMouse(const PlatformMouseEvent&); bool handleWheel(const PlatformWheelEvent&);
  bool handleKey(const PlatformKeyEvent&); bool handleComposition(const PlatformCompositionEvent&);
  void updateHoverAfterLayout();      // hover state after layout/scroll changes (fake mouse move)
};
class FocusController {
 public:
  void setFocusedElement(dom::Element*, FocusType, FocusOptions); dom::Element* focusedElement() const;
  bool advanceFocus(FocusDirection);  // Tab / Shift+Tab sequential navigation incl. shadow scopes and iframes
  void setActive(bool); void setFocused(bool); bool isFocused() const;
  bool shouldMatchFocusVisible(const dom::Element&) const;
};
class Editor {
 public:
  explicit Editor(Frame&);
  bool insertText(const String&); bool deleteBackward(TextGranularity); bool deleteForward(TextGranularity);
  bool insertLineBreak(); bool insertParagraph(); bool execCommand(const String& command, bool showUI, const String& value);
  bool queryCommandEnabled/State/Supported(const String&); String queryCommandValue(const String&);
  void moveSelection(SelectionDirection, TextGranularity, bool extend);   // caret by grapheme/word/line/paragraph
  void selectAll(); String selectedText() const; void copy(); void cut(); void paste();
  CaretRect caretRect() const;        // for painting (layout positions via OffsetMapping)
};
class ScrollManager {
 public:
  void scrollTo(layout::ScrollableArea&, gfx::Point, ScrollBehavior); void scrollBy(...);
  void scrollIntoView(dom::Element&, const ScrollIntoViewOptions&);
  void runScrollSteps(dom::Document&);   // pending scroll/scrollend events in update the rendering
  void tickAnimations(double timeMs);    // smooth scrolling
  void applySnap(layout::ScrollableArea&); void applyScrollAnchoring(layout::ScrollableArea&);
};
```

Dispatch rules: Pointer Events 3 (pointer ids, primary mouse pointer, `pointerdown`/`up` before mouse events,
implicit capture none for mouse, `setPointerCapture`), UI Events (key/code from the platform tables, `keypress` only
for character keys, `beforeinput`/`input` from the Editor), click synthesis on the nearest common inclusive ancestor of
press/release targets, `dblclick` on click count 2, `contextmenu` on secondary button, `auxclick`; hover/active chains
via `Document::setHoverElement`/`setActiveHoverElement` (which invalidate `:hover`/`:active`); default actions (link
navigation with `target`, form submission and reset, label activation, checkbox/radio toggle, select popup (rendered
inline listbox in interactive mode), details toggle, focus on mousedown, text selection by drag/double/triple click,
caret navigation, Tab focus, Space/Enter activation, arrow/page/home/end scrolling).

## 8. Interactive window and web target

`InteractiveWindow` (`apps/html_view`) opens its own SDL2 window with `SDL_WINDOW_ALLOW_HIGHDPI`, sets DSF = output
width / window width, maps SDL events to the Platform*Event structs (all keys from SDL scancodes/keycodes, text input and
editing for IME, horizontal and precise wheel, enter/leave, window focus), sets cursors with `SDL_CreateSystemCursor`,
supports the clipboard via `SDL_SetClipboardText`, and handles resize by relayout without content loss. The window runs
the page on an engine thread and composites on the UI thread (docs/design/compositor.md): the main frame is recorded for
an interest rect around the viewport, split into layers, rasterized in tiles that are kept as textures, and the
compositor scrolls the root by itself; a page it cannot layer is repainted in damaged rects into one texture (the
previous display list is diffed, docs/design/compositor.md §3 lists the reasons). `apps/html_web` is the same browser
compiled to WebAssembly (§8.1).

### 8.1 html_web: the browser in WebAssembly

`apps/html_web` (emscripten only) is the whole engine, JavaScript included, compiled with emcc and running in a browser
tab: it loads real http(s) sites with its own network stack, through Emscripten's WebSocket-to-POSIX socket proxy. Only
the JS `WebAssembly` object stays unexposed inside the engine (QuickJS has none).

```
emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DCPP_HTML_BUILD_TESTS=OFF \
      -DCPP_CANVAS_DIR=$PWD/third_party/cpp_canvas
ninja -C build-web html_web
python3 tools/web/serve.py build-web           # prints the URL to open (with ?url=<address> to open a page)
node tools/web/test_web.mjs --build build-web  # headless Chrome; also ctest --test-dir build-web -R html_web_browser
```

**Threads.** cpp_canvas's browser backend draws with the page's own `CanvasRenderingContext2D`: its `EM_JS` side finds the
`<canvas>` with `document.getElementById` and keeps its contexts on the main thread's `Module`, so it works on the page's
main thread only, and has no OffscreenCanvas transfer for a canvas element (a contract change request). The engine
therefore runs on the browser's main thread, driven by `emscripten_set_main_loop` at requestAnimationFrame
(`browser::WebHost::tick`, `src/browser/web/web_host.h`): each frame sends the wheel events coalesced since the last one,
runs engine tasks for at most 10 ms, runs a rendering update when one is due and paints its damage. The network threads
and the worker pool are pthreads, started with the module (`-sPTHREAD_POOL_SIZE=13`: 9 network, up to 4 pool threads), so
none waits for the main thread to return to the browser before it can run. The main thread's wasm stack is 64 MB
(`-sSTACK_SIZE`, the engine thread's native size), but recursion is bounded earlier by V8's own stack for the main thread,
which a page cannot raise: test_web.mjs renders 1,000 nested elements; at 2,000 a rendering update throws a RangeError
(maximum call stack size) out of the frame callback and the module stays alive (Chrome itself renders far deeper). Memory
grows from 256 MB up to 2 GB.

**Painting.** html_view's flat damage path (`browser/interactive/damage.h`) on the `<canvas>` itself: each rendering
update's display list is diffed with the previous one, a scroll moves the pixels already on the canvas (copied through a
scratch OffscreenCanvas and drawn back at whole device pixels) and only the damaged device rectangles are rasterized
again; paint covers the viewport only. With `reference=1` the page runs with html_render's headless settings, whose
rendering updates stop at pre-paint, so WebHost paints the main frame itself after each update, as `HeadlessRenderer` does. html_view's compositor (layers, tiles, a UI thread) is not used: its presenters
are SDL's. The canvas follows its CSS box at `devicePixelRatio`; a resize relayouts and repaints.

**Input.** `apps/html_web/shell.html` forwards the host page's DOM events to exports of `apps/html_web/main.cpp`, which hand
them to the main frame's `EventHandler` as html_view does: mouse events (the press continues outside the canvas),
wheel events (`deltaMode` 0 as precise pixels, 1 as lines; preventDefault), and a hidden `<textarea>` that holds the
focus for the page, so keydown/keyup carry `key`, `code`, `repeat` and `location` (a printable key without Ctrl/Meta is a
keydown with text, Enter a keydown with "\r"), composition events reach `handleComposition`, and text that comes without
a key (dictation, the emoji picker) is a Char event. Browser shortcuts (Cmd/Ctrl+L, R, T, W, N, Q, F5, F11, F12) stay
the browser's. Copy and cut publish the Editor's clipboard with `navigator.clipboard.writeText`; paste takes the text of
the host page's `paste` event (a page cannot read the clipboard on a keystroke). The cursor is the CSS cursor keyword
(`auto` resolved by hit testing, as html_view does). Window focus and the canvas's focus map to
`FocusController::setActive/setFocused`. The toolbar has back, forward, reload/stop and an address field (a URL, or
host[:port][/path]: https, http for loopback); a failed navigation shows html_view's error page.

**Network.** libcurl 8.23.0 and mbedTLS 3.6.7 (LTS) are not vendored: `cmake/WebDependencies.cmake` downloads the release
archives at configure time into `CPP_HTML_WEB_DEPS_CACHE` (default `~/.cache/cpp_html/web-deps`, outside the repository),
checks the SHA256 the projects publish, and builds them for wasm32 with the engine's flags (mbedTLS with
`MBEDTLS_THREADING_C`; curl for http and https only, no zlib, brotli, HTTP/2, cookies, proxies or HSTS, which are the
engine's or absent). mbedTLS was chosen over OpenSSL and wolfSSL for its plain CMake cross-build, small size, TLS 1.3 and
long-term support line. html_web links `-pthread -sPROXY_POSIX_SOCKETS=1 -lwebsocket.js`: socket(), connect(), send(),
recv() and getaddrinfo() become messages over one WebSocket to a native proxy that makes the real connections and DNS
lookups, so the engine's own loader (redirects, cookies, CORS, the HTTP cache, gzip/brotli decoding) runs unchanged and
without CORS limits of the host page. The CA bundle `CPP_HTML_WEB_CA_BUNDLE` (default `/etc/ssl/cert.pem`) is preloaded
as `/etc/ssl/cert.pem`.

Each proxied socket call is a round trip that blocks until the proxy answers; the proxy has no poll() and no
non-blocking mode. Emscripten's bridge client keeps its WebSocket on the main thread (libwebsocket.js proxies every
call there), so sends and replies waited for the engine's tasks and frames; html_web links the client with `--wrap` for
its three WebSocket calls and `src/browser/web/web_bridge.cpp` keeps the WebSocket in a 14th pthread that does
nothing else (sends are proxied to it, replies arrive in its event loop and wake the transfer thread; github.com loads about 10%
faster, perf-load). HTTP/2 is not built: the transfer threads cannot share one connection, so nghttp2 would only add
framing (a multiplexing design needs curl_multi over non-blocking proxied sockets). So the main thread must never wait on the
network (a synchronous http(s) load, sync XHR or importScripts, fails there), and `network_thread_web.cpp` replaces the
native single curl_multi thread with a network thread that schedules (priority, 6 per host, host affinity), enforces
timeouts and stops cancelled transfers by shutting their sockets down, plus 8 transfer threads that each run
curl_easy_perform for one transfer at a time and keep their idle connections (HTTP/1.1 keep-alive; curl does not support
sharing a connection cache across threads, so only DNS and TLS sessions are shared). curl sees the proxied sockets
through shims: socket and a blocking connect in its opensocket callback (curl is told the socket is connected), fcntl
accepted and ignored, poll reporting a proxied socket writable and readable only while bytes are buffered (curl reads
whenever it expects bytes, and the read blocks until they come; an idle kept-alive connection polls quiet), recv with a
64 KB read-ahead so TLS's small reads cost no round trip, and a closesocket callback that closes in the proxy (`--wrap`
of poll, recv and fcntl at link time). curl asks for `SOCK_STREAM | SOCK_CLOEXEC`, which the callback accepts as a stream.
getsockname and getpeername are wrapped too, around a bug of Emscripten 6.0.13's bridge client: it sends their messages as
`sizeof(d) + *address_len - 256` bytes, which wraps for curl's 128-byte `sockaddr_storage`, so the message never leaves
and the calling thread waits for a reply forever; the wrappers always ask with 256 bytes. The bridge URL is `ws://127.0.0.1:<port>/?token=<token>` from the page URL's
`proxy` and `token` parameters; without them, or while the bridge is down, http(s) loads fail with an error page.

**The proxy and its security.** Emscripten's stock `websocket_to_posix_proxy` listens on every interface and relays for
any WebSocket client: any page open in the user's browser could use it as a TCP relay into the LAN. `tools/web/serve.py`
therefore runs a patched copy that `tools/web/build_proxy.py` builds from Emscripten's sources (never edited) into
`<build>/web-proxy`: it listens on 127.0.0.1 only; it accepts a WebSocket only when the upgrade request carries the
session's random token (`CPP_HTML_PROXY_TOKEN`, not on the command line) and an Origin header equal to the static
server's origin, answering anything else 403; it allows outgoing TCP only (socket for TCP over IPv4/IPv6, connect, send,
recv, shutdown, socket options, getsockname, getpeername, getaddrinfo; bind, listen, accept, UDP and the rest are refused);
it translates the client's (musl) socket addresses, families, flags and error numbers to and from the host's, which the
stock proxy passes through unchanged (wrong on macOS); connects give up after 30 s. Each patch must match the stock source
exactly once, so a changed Emscripten fails the build instead of yielding an unguarded proxy. Destinations are not
restricted (the engine is a browser and loads localhost pages too): the token and the Origin check are what keep other
pages and other machines out. test_web.mjs shows a wrong token, no token, a wrong or missing Origin and the machine's
non-loopback address refused.

**Serving.** `tools/web/serve.py <build>` serves `html_web.{html,js,wasm,data}` from 127.0.0.1 only, with
`Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp` (SharedArrayBuffer, which
pthreads need, requires cross-origin isolation), starts the proxy on a free loopback port with a fresh token for this
origin, prints the URL to open and stops the proxy when interrupted. It never opens a browser. Page URL parameters:
`proxy`, `token`, `url` (open a page), `viewport=<w>x<h>` (fixed canvas size), `chrome=0` (no toolbar), `reference=1`
(html_render's settings: hidden scrollbars, seeded randomness), `log=info`.

**Fonts.** The module has no system fonts. The build machine's font files listed in `CPP_HTML_WEB_FONTS_LIST` (default
`tools/web/fonts.txt`: Times, Helvetica, Menlo, Courier, SF (system-ui), Lucida Grande, Apple Symbols, LastResort, Arial,
Georgia, Times New Roman, Courier New, Verdana and Hiragino Sans W3 for Japanese) are preloaded at their own paths, so
`FontDatabase` scans them where it looks natively, and a directory `CPP_HTML_WEB_FONTS_DIR` under `/fonts`. Apple Color
Emoji (189 MB) is left out, so emoji show as missing glyphs. The generated `html_web.data` therefore contains the build
machine's fonts: it is for that machine only and must never be committed or redistributed. Web fonts load over the
network as usual.

**Testing.** `tools/web/test_web.mjs` builds nothing: it starts serve.py, drives Chrome with `--headless=new` over CDP and
reads back canvas pixels and the engine's state through the exports `cpp_html_state`, `cpp_html_eval` and
`cpp_html_frames`. It checks the proxy refusals, text on hello.html, scripts on tests/pages/js pages, nested pages,
https://example.com and the Wikipedia article on SVG with wheel scrolling, and reports pixel differences of a sample of
reference pages from the native html_render PNGs, sizes, load times and scroll frame times. It is the ctest
`html_web_browser`, registered only in an emscripten configuration.
