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
ninja -C build-web html_web                    # the threaded build
ninja -C build-web html_web_st                 # the single-threaded build (a second configuration in build-web/st)
node tools/web/server.mjs build-web            # prints the address to open (add ?url=<address> to open a page)
node tools/web/test_server.mjs                 # the server and proxy without a browser (ctest html_web_server)
node tools/web/test_web.mjs --build build-web  # headless Chrome (ctest html_web_browser); --threads 0: html_web_st
ninja -C build-web html_web_dist               # build-web/dist: copy to a server, run `node server.mjs` (needs
                                               # -DCPP_HTML_WEB_FONTS=open)
```

**Threads.** cpp_canvas's browser backend draws with the page's own `CanvasRenderingContext2D`: its `EM_JS` side finds the
`<canvas>` with `document.getElementById` and keeps its contexts on the main thread's `Module`, so it works on the page's
main thread only, and has no OffscreenCanvas transfer for a canvas element (a contract change request). The engine
therefore runs on the browser's main thread, driven by `emscripten_set_main_loop` at requestAnimationFrame
(`browser::WebHost::tick`, `src/browser/web/web_host.h`): each frame sends the wheel events coalesced since the last one,
runs engine tasks for at most 10 ms, runs a rendering update when one is due and paints its damage. The network threads
and the worker pool are pthreads, started with the module (`-sPTHREAD_POOL_SIZE=14`: 9 network, the socket bridge's
WebSocket thread (`src/browser/web/web_bridge.cpp`) and up to 4 pool threads), so none waits for the main thread to return to the browser before it can run. The main thread's wasm stack is 64 MB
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
and the calling thread waits for a reply forever; the wrappers always ask with 256 bytes. main.cpp builds the bridge URL from the page's own origin (`wss://<host>/?token=<token>` when
the page came over https, `ws://` otherwise) and the page URL's `token` parameter (`proxy` must be present too), where
`tools/web/server.mjs` answers the upgrade. The bridge's WebSocket lives on a thread of its own (html_web links the
bridge client with `--wrap` for `emscripten_websocket_new`, its onmessage registration and `send_binary`), where the
page's scripts cannot rewrite its URL, so main.cpp builds the URL itself. Without the parameters, or while the bridge is down, http(s) loads fail
with an error page.

**The single-threaded build (html_web_st).** SharedArrayBuffer, and so any pthread, exists only on a cross-origin
isolated page, and COOP/COEP isolate a page only in a secure context (HTTPS, or localhost). Served over plain HTTP to
another machine (`http://203.0.113.5:8000/`, `http://browser.example.com/`), the threaded module cannot start. So the
same sources are built a second time without `-pthread` (`__EMSCRIPTEN_PTHREADS__` undefined; a second configuration of
the tree in `<build>/st` with `CPP_HTML_WEB_SINGLE_THREAD=ON`, an ExternalProject of `apps/html_web/CMakeLists.txt` built
after html_web, whose `html_web_st.{js,wasm}` are copied next to html_web's) and shell.html loads `html_web_st.js` when
`crossOriginIsolated` is false (or with `?threads=0`); a small label in the bar says which build runs and, in its
tooltip, why. It links the same `--preload-file` options, so its package is byte for byte `html_web.data`
(`cmake/web/copy_st.cmake` checks it) and the page's `locateFile` loads that one: the 23 MB of fonts and certificates are
shipped once. It uses plain ArrayBuffer memory growth (no `GROWABLE_ARRAYBUFFERS`), `-sENVIRONMENT=web`.
- What threads did, the main thread does without blocking. The engine already ran there. The worker pool has no
  threads (src/base/worker_pool.cpp), and an item posted with a reply loop runs as a task of its own on that loop,
  work and reply together, so the caller's task stays short and WebHost::tick's budget is checked between them
  (the only user is the JPEG decoder; `waitForIdle()` has nothing to wait for). Synchronous http(s) loads fail on the
  main thread as in the threaded build.
- The network (`src/loader/http/network_thread_web_st.cpp`) is the native design: one curl_multi (priority, 6 per
  host, 32 at once; the multi handle shares connections, DNS and TLS sessions, so keep-alive works across all
  transfers, unlike the threaded build's per-thread caches), run by `curl_multi_perform` from browser tasks: when a
  relay message arrives (coalesced through a MessageChannel), when a transfer is submitted or cancelled, and when
  curl's timer is due (setTimeout). A pump stops handing bytes to curl after 6 ms and asks for another, so TLS and the
  sinks never hold the main thread long; the sinks only post to the engine's loop, which WebHost::tick runs within its
  frame budget. cancel() removes the transfer from the multi handle at once (no sink call follows); timeouts are
  curl's `CURLOPT_TIMEOUT_MS` (CURLE_OPERATION_TIMEDOUT), redirects stay the loader's, errors are curl's codes and texts.
- curl's sockets are streams of the server's relay. html_web_st links `--wrap` for connect, send, recv, poll and
  getsockopt: the opensocket callback takes a descriptor of Emscripten's socket emulation that is never connected (it
  only provides the number) and records the transfer's URL host (curl follows no redirects and uses no proxy, so the
  connection a transfer opens is to its own host; the address getaddrinfo gave curl is Emscripten's placeholder);
  connect sends OPEN and returns EINPROGRESS; poll reports the stream readable (bytes, the end or an error), writable
  (connected, upload window open) or in error; getsockopt(SO_ERROR) gives the server's errno, so connection failures,
  egress refusals (EACCES) and the server's connect timeout reach curl as CURLE_COULDNT_CONNECT, and a name the server
  could not resolve is reported as CURLE_COULDNT_RESOLVE_HOST, as the threaded build reports both; recv and send move
  bytes between curl and the stream's queues in JavaScript (Module.htmlWebRelay), which hold at most the 1 MB window
  per stream; closesocket sends CLOSE. HTTP/2 is not built here either (nghttp2 would now be possible: one multi
  handle drives every connection). The relay's WebSocket goes to the page's own origin (`ws://<host>/relay?token=`,
  `wss://` over https); if it closes (the server restarted, an idle session was evicted) the next request opens it
  again (at most every 3 s), unlike the threaded bridge, which cannot reconnect.

**The server and the proxy.** `tools/web/server.mjs` (Node 20 or later, Node's built-in modules only, so a dist folder
runs without `npm install`) serves the page and its files and, on WebSocket upgrades on the same port, is the proxy.
`websocket.mjs` is the part of RFC 6455 it needs (handshake, masking required, fragmentation with control frames between
fragments, ping/pong and a 30 s keep-alive ping, the closing handshake, a per-message size limit checked on frame headers
before any payload is buffered and at most 1,024 fragments per message, UTF-8 checks; protocol errors close with 1002,
oversize messages with 1009). Frames are read only while less than 1 MB waits to go to the client, so a client that
sends pings or calls without reading the answers stops being read.
`socket_proxy.mjs` implements Emscripten 6.0.13's `websocket_to_posix_proxy` protocol, read from its sources
(`tools/websocket_to_posix_proxy/src` and the client `system/lib/websocket/websocket_to_posix_socket.c`): one binary
message `{callId, function, arguments}` per call in the client's ABI (wasm32 musl: little-endian ints, Linux numbering
of families, flags, socket options and errno, a 16-bit family at the front of sockaddr), one reply `{callId, ret, errno,
results}`. Served: socket (AF_INET/AF_INET6 stream only, judged on the client's musl constants before anything else;
`SOCK_CLOEXEC`/`SOCK_NONBLOCK` accepted and ignored), connect, send, recv (MSG_PEEK, MSG_DONTWAIT, MSG_WAITALL; at most
1 MB per reply), shutdown (SHUT_RDWR is the client's close: the socket number becomes free and the connection is closed, as the C
proxy's close(fd); one with unsent bytes lingers until they are out or 10 s pass, whatever the peer does, still counted
in every socket limit and the total unsent bytes), getsockname, getpeername,
getsockopt (SO_ERROR, SO_TYPE, SO_DOMAIN, SO_PROTOCOL, SO_KEEPALIVE, SO_SNDBUF/RCVBUF, TCP_NODELAY), setsockopt
(SO_KEEPALIVE, TCP_NODELAY, TCP_KEEPIDLE, SO_RCVTIMEO honoured; SO_REUSEADDR, buffers, linger, timeouts and keep-alive
tuning accepted without effect) and getaddrinfo (the server's resolver, `dns.lookup`, with the musl hint flags, numeric
and named services, stream and datagram entries when no type is asked for). Refused with EACCES: socketpair, bind, listen,
accept, sendto, recvfrom, sendmsg, recvmsg, getnameinfo and unknown calls. The client drops a reply shorter than its
result structure and its thread then waits forever, so every reply, error replies included, is at least that long.

The C proxy runs recv, connect and accept on a thread each and every other call synchronously in the WebSocket's reader
thread. Node answers from its event loop instead, with the same per-thread semantics (each client thread waits only for
its own callId): non-blocking calls at once in arrival order; connect when the connection is made, refused or times out
(30 s); recv when bytes, the end of the stream or an error arrive, recvs on one socket in order, so a blocked recv never
holds up other calls; getaddrinfo when the lookup ends (10 s, at most 16 at once per session and 3 in all, below);
send at once unless more than 1 MB waits for the peer, then when it drained, as a blocking send. As the C proxy's blocking send stops its session's
reader thread, a waiting send (or more than 2 MB of the session waiting for its peers) pauses reading the session's
WebSocket until the bytes drained or the connection failed; unsent bytes of all sessions together are capped at 64 MB
(ENOBUFS beyond). Received bytes are held up to 1 MB per socket and 8 MB per session, then reading from those peers
pauses, except for a socket a recv waits on while the client reads its replies. Deliberate differences from the C proxy: socket numbers are the session's own (the
lowest free from 64), not the server's descriptors; a shutdown during a connect aborts it (ECONNABORTED), so cancelled
transfers stop at once; getsockopt's value follows the reply header, where the bridge client reads it (the C proxy puts an
`option_len` field there, which the client then reads as the value).

**The relay.** `tools/web/relay.mjs` serves html_web_st on the WebSocket path `/relay`, after the same checks as the
proxy (token, Origin, Host, access key, sessions per address and in all). One WebSocket per page carries every TCP
connection as a stream; binary messages are a type byte, the stream id (uint32 LE) and fields. Client to server: OPEN
(port, host name or address literal), DATA (at most 256 KB), CLOSE, CREDIT (bytes consumed). Server to client: OPENED
(the address connected to), DATA (64 KB pieces), END (0: the peer finished; an errno in musl numbering; a negative EAI_*
code: the name did not resolve), ACK (bytes written to the peer). Flow control is by credit both ways: the server
sends at most 1 MB per stream beyond the client's credits and stops reading that peer until more come; the client
sends at most 1 MB per stream not yet acknowledged (more is a protocol violation), so no stream holds up another and
neither side buffers without bound; the server also stops reading peers while more than 4 MB wait to go to the
client. The server resolves names itself (`dns.lookup`, 10 s, at most 16 at once per session, more wait), applies the
egress policy to every address the name resolved to, and connects to an allowed one as a literal (IPv4 first, the
next on failure; 30 s for lookup and connect together). Limits are the proxy's and shared with it (`Accounting`):
name lookups at once in all, proxy and relay together (the libuv thread pool's size less one, so 3 by default:
getaddrinfo runs on that pool, which also reads the static files, and a lookup's timeout does not stop its thread, so a
lookup keeps its place until getaddrinfo returns; the rest wait in order), streams per session (64), per client
address (128) and in all (1024), a closed stream's unsent bytes get 10 s, idle connections close after 300 s (END ETIMEDOUT), unsent bytes in all 64 MB (END ENOBUFS); a closed WebSocket closes
every connection of its session. An unknown message type, a reused stream id, a short message, too much
unacknowledged data or a text message closes the session with 1008.

**Security.** On a server, the proxy is a TCP relay from the server's own network for whoever can use the page, so
server.mjs is safe by default, locally and deployed (the relay of html_web_st has every protection listed here):
- It listens on 127.0.0.1. Any other address must be asked for (`--host`) and then needs an access key
  (`CPP_HTML_ACCESS_KEY`, `--access-key-file`, or `--access-key`, at least 16 characters) or an explicit `--public`, which
  prints a warning; otherwise it does not start. The same holds for a loopback server that names public host names for
  a reverse proxy (`--allowed-host`).
- Host names: every request and upgrade must name localhost, an IP literal or an `--allowed-host` name, so a DNS
  rebinding page (its own name, resolving to this server) gets 403 and cannot read the token.
- The WebSocket needs this run's random 192-bit token (`?token=`, compared in constant time; the page gets it from the
  `/` redirect) and an Origin equal to this server as the browser sees it: scheme (https over TLS or a trusted
  X-Forwarded-Proto), host and port (defaults filled in) of the request; anything else gets 403. The token is never
  logged (the printed address is `/`, which redirects to the page with it), and `Referrer-Policy: no-referrer` keeps it
  out of Referer headers.
- With an access key, every file and the WebSocket need the cookie a small login page sets once (HttpOnly, SameSite=Strict,
  Secure over TLS, 30 days; its value is an HMAC of the key, never the key); ten wrong keys from one address lock it out
  for ten minutes.
- Egress filter, always on, applied by connect to the address it is about to connect to (getaddrinfo answers names as
  usual; the client connects to an address, which is checked, so DNS rebinding cannot get around it; `net.connect` gets the
  literal and never resolves): ports 80 and 443 only (`--allow-ports`), and never IPv4 0.0.0.0/8, 10.0.0.0/8,
  100.64.0.0/10 (CGNAT), 127.0.0.0/8, 169.254.0.0/16 (link-local, with the cloud metadata address 169.254.169.254),
  172.16.0.0/12, 192.0.0.0/24, 192.0.2.0/24, 192.88.99.0/24, 192.168.0.0/16, 198.18.0.0/15, 198.51.100.0/24,
  203.0.113.0/24, 224.0.0.0/4 (multicast), 240.0.0.0/4 (with 255.255.255.255); IPv6 outside 2000::/3 (::, ::1,
  fc00::/7, fe80::/10, fec0::/10, ff00::/8, 100::/64, 64:ff9b:1::/48), 2001::/32 (Teredo), 2001:10::/28, 2001:20::/28,
  2001:db8::/32, 3fff::/20; and the IPv4 inside ::ffff:0:0/96, ::ffff:0:0:0/96, ::/96, 64:ff9b::/96 and 2002::/16 is
  judged as IPv4. `--allow-private` lifts the address part (test_web.mjs uses it for its loopback test pages).
- Limits, per client address (IPv4, or an IPv6 /64): 32 connections at once (more are dropped before any parsing), 128
  sockets, 8 sessions; per session 64 sockets, 512 calls waiting for replies (more closes the session with 1008); in all
  1024 sockets and 64 sessions. At a session limit, a session with no sockets and no calls for 60 s
  (`--session-evict-idle`) is closed (1001) to make room; otherwise idle sessions stay, because html_web cannot reopen
  its bridge. 4 MB per message; a connection idle for 300 s is closed (ETIMEDOUT to its waiting recv); 30 s connect
  timeout; once 4 MB of replies wait for a client that does not read, its session stops answering recvs, and past 1 MB
  stops reading calls, until the WebSocket drains. HTTP headers must arrive within 10 s and whole requests within 15 s
  (checked every second); a client that does not read the error answer is cut off a second later. Ten wrong access keys
  lock an address out for ten minutes (the oldest of more than 10,000 such records are dropped first).
- Static files: a fixed list (`/`, `/html_web.html` or `/index.html`, `/html_web.{js,wasm,data}`, `/html_web_st.{js,wasm}`
  when present, and `/pages/` with
  `--pages` for tests); `/pages/` paths are decoded one segment at a time and refused when a segment is empty, `.`, `..`,
  hidden or holds `/`, `\`, NUL or `:`, and the real path must stay inside the directory. Responses carry COOP same-origin,
  COEP require-corp, CORP same-origin, nosniff and no-referrer; `.gz` copies are served to browsers that accept gzip.
- Plain HTTP to other machines (no `--cert`, no `--trust-proxy`) is allowed with the same key-or-`--public` rule, and
  prints a warning: the access key (when it is typed in), the login cookie and the session token cross the network
  unencrypted, so anyone on the path can take them and use the relay as the visitor could, and sees the names of the
  sites opened and the contents of plain-http sites. html_web's own TLS keeps https sites encrypted between the page and
  the site against eavesdroppers, and the server never sees their contents either way; an attacker who can modify the
  traffic can replace the page or the module and with it see everything (adversary 5 below). The warning, README.md and
  dist's README.txt say so.
- HTTPS: SharedArrayBuffer needs a secure context, which on anything but localhost means HTTPS: `--cert`/`--key` serve
  HTTPS and the WebSocket as wss on the same port; behind a TLS reverse proxy, `--trust-proxy` takes the client address and
  scheme from X-Forwarded-For/-Proto (from loopback peers only) and needs an access key or `--public`. A server started
  without `--trust-proxy` and without an access key refuses (403, with a log line) requests from loopback peers that carry
  X-Forwarded-For, X-Real-IP or Forwarded, so a reverse proxy put in front of it by mistake does not become a public relay.
  The dist README has nginx and Caddy examples.

Threat model. Assets: the server's network position (its LAN, loopback services, cloud metadata) and its bandwidth and
resources. Adversaries: (1) other web pages in the user's browser (cross-site WebSocket use: stopped by the token and the
Origin check; DNS rebinding: the Host check); (2) other machines reaching the port (nothing listens beyond loopback unless
asked, and then the access key); (3) users of the page itself, who may be anyone with `--public` (the egress filter keeps
them to ports 80/443 of public addresses; they still get a relay from the server's address to the public web, which is the
point of the service and what `--public`'s warning says; limits keep one client from exhausting sockets, memory or
descriptors, and buffers stay bounded when a client or a peer stops reading); (4) hostile servers the page connects to
(bytes are relayed, never parsed; read buffers are bounded). Behind `--trust-proxy` the connection limit is the reverse
proxy's job (all its connections come from loopback).
Plain HTTP adds (5) anyone on the network path between a visitor and the server: they can read the key, cookie and
token and so act as that visitor (use the relay within its egress policy and limits; not reach anything a visitor
cannot), see which names are opened, and read or alter plain-http traffic and the page and module themselves (a
modified page could, for example, show a fake site; https sites opened inside html_web keep their end-to-end TLS, but a
tampered module could defeat it). Over HTTPS (or a TLS reverse proxy) none of this applies, which is why the dist README
recommends it; the relay's server-side protections are the same in both cases.
Not covered: TLS is html_web's own, end to end, so the server sees destinations but not https contents; there is no
per-user accounting or rate limiting of bandwidth; local users of the server machine can reach the loopback port (the
token keeps their browser pages out, not their own programs).

**Serving.** `node tools/web/server.mjs <build-dir>` serves the module from `<build-dir>/apps/html_web`, `node server.mjs`
in a dist folder serves that folder; both print the address to open and never open a browser. `/` redirects to the page
with the session's `proxy` and `token` parameters (other parameters are kept). Page URL parameters: `proxy`, `token`, `url`
(open a page), `viewport=<w>x<h>` (fixed canvas size), `chrome=0` (no toolbar), `reference=1` (html_render's settings:
hidden scrollbars, seeded randomness), `log=info`. `ninja html_web_dist` writes `<build>/dist`: `index.html` (the shell),
`html_web.{js,wasm,data}` and `html_web_st.{js,wasm}` with `.gz` copies, `server.mjs` and its four modules, `README.txt` (the commands, the security
flags, reverse-proxy examples) and `licenses/` (the fonts, curl, mbedTLS, QuickJS, brotli, the Chromium user-agent
stylesheet, Unicode, WHATWG and webref). It runs from any directory on Linux or macOS with Node 20 or later.

**Fonts.** The module has no system fonts; `cmake/WebFonts.cmake` preloads a set chosen with `CPP_HTML_WEB_FONTS`:
- `system` (the default, for local development): the build machine's font files listed in `CPP_HTML_WEB_FONTS_LIST`
  (default `tools/web/fonts.txt`: Times, Helvetica, Menlo, Courier, SF (system-ui), Lucida Grande, Apple Symbols,
  LastResort, Arial, Georgia, Times New Roman, Courier New, Verdana and Hiragino Sans W3), preloaded at their own paths so
  `FontDatabase` scans them where it looks natively. html_web.data then holds the machine's fonts, which must never be
  committed or redistributed: `html_web_dist` refuses this set unless
  `-DCPP_HTML_WEB_DIST_WITH_SYSTEM_FONTS_NOT_FOR_REDISTRIBUTION=ON`, and then marks the dist's README as for that machine
  only.
- `open`: openly licensed fonts fetched at configure time into `CPP_HTML_WEB_FONTS_CACHE` (default
  `<CPP_HTML_WEB_DEPS_CACHE>/fonts`, outside the repository), pinned by version and SHA256, never committed, preloaded
  under `/fonts` with their licences: Liberation Serif, Sans and Mono 2.1.5 (OFL 1.1; Times New Roman, Arial and Courier New
  metrics), DejaVu Sans Mono and DejaVu Sans 2.37 (Bitstream Vera and Arev licences; Menlo derives from DejaVu Sans Mono),
  Inter 4.1 (InterVariable.ttf, OFL 1.1, for system-ui), Noto Sans JP 2.004 (the Japanese subset of Noto Sans CJK, OFL 1.1)
  and Noto Color Emoji 2.047 (CBDT, OFL 1.1; emoji render, which the system set lacks). html_web.data is 23.4 MB with
  this set (37.1 MB with the system set). The engine's generic families name macOS fonts (Times, Helvetica, Menlo, SF),
  so until `FontDatabase` reads the alias table the set ships (`/fonts/aliases.txt`: serif -> Liberation Serif,
  sans-serif -> Liberation Sans, monospace -> DejaVu Sans Mono, system-ui -> Inter Variable, Arial -> Liberation Sans and
  so on), text whose family does not name an installed font is drawn with the built-in last-resort font's metrics and
  per-character fallback; pages that name Liberation, DejaVu, Inter or Noto families directly get them.

A directory `CPP_HTML_WEB_FONTS_DIR` is preloaded under `/fonts` too (system set only). Web fonts load over the network as
usual.

**Testing.** `tools/web/test_server.mjs` (ctest `html_web_server`, a few seconds, loopback only, no build) tests the server
in-process with a raw HTTP client and a WebSocket client that speaks the bridge protocol as html_web does: framing errors
and limits, path traversal (plain, encoded, double-encoded, backslash, NUL, hidden files), Host, token, Origin and access
key checks, the startup policy, every proxy call against a local echo server, every refused address range on a live
connect (and a name resolving to 127.0.0.1), blocked ports, socket, session and connection limits, waiting-call limits,
the idle timeout, idle-session eviction, sends to a peer that never reads, pings from a client that never reads, a flood
of empty fragments, forwarded requests without `--trust-proxy`, a client reset, HTTPS with a self-signed certificate, and that the token and key never reach the log;
and the relay: its token, Origin, Host and access key checks, OPEN/DATA/ACK/CREDIT/CLOSE against an echo server, names
resolved by the server, unknown names, refused connections, the peer's end, every refused range (also `localhost`) and
port, streams per session, per address and in all, the idle timeout, oversize messages, the download window (a peer
sending 16 MB stops at the window until a credit), the upload window, CLOSE and a closed WebSocket closing the TCP
connections, and protocol violations.
`tools/web/test_web.mjs` builds nothing: it starts server.mjs, drives Chrome with `--headless=new` over CDP and
reads back canvas pixels and the engine's state through the exports `cpp_html_state`, `cpp_html_eval` and
`cpp_html_frames`. It checks the proxy refusals, text on hello.html, scripts on tests/pages/js pages, nested pages,
https://example.com and the Wikipedia article on SVG with wheel scrolling, and reports pixel differences of a sample of
reference pages from the native html_render PNGs, sizes, load times and scroll frame times. It is the ctest
`html_web_browser`; both are registered only in an emscripten configuration. `--dist DIR` runs a dist folder's own
server.mjs from that folder with its default egress policy (the proxy, example.com and Wikipedia checks), `--https` with a
self-signed certificate made for the run, `--access-key KEY` through the login page, `--host-name NAME` as NAME (Chrome
maps it to 127.0.0.1): without `--https` that is plain HTTP under a name that is not localhost, where the page must run
html_web_st through the relay (the `build` check: the threaded build on localhost and over HTTPS, the single-threaded
one there or with `--threads 0`), and the proxy check covers `/relay` as well.
