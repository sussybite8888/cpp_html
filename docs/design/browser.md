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
previous display list is diffed, docs/design/compositor.md §3 lists the reasons). `apps/html_web` (emscripten) exports `cpp_html_load_html(const char*)`, drives the loop with
`emscripten_set_main_loop`, paints into `<canvas id=canvas>` through cpp_canvas's browser backend, forwards DOM input
events of the host page as Platform*Events, and loads fonts preloaded under `/fonts`.
