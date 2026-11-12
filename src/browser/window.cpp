// Window (docs/design/browser.md §3). Owner after wave 0: browser-core.
#include "browser/window.h"

#include <algorithm>
#include <cmath>

#include "base/base64.h"
#include "browser/bar_prop.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/media_query_list.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/location.h"
#include "browser/page.h"
#include "browser/screen.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/visual_viewport.h"
#include "css/om/css_style_declaration.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/range.h"
#if CPP_HTML_ENABLE_JS
#include "js/callback.h"
#endif
#include "js/realm.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed/computed_style_declaration.h"
#include "style/style_engine.h"
#include "webapi/crypto/crypto.h"
#include "webapi/performance/performance.h"

namespace web::browser {

Window::Window(Frame& frame, dom::Document& document)
    : frame_(&frame), document_(&document), visualViewport_(VisualViewport::create(frame)) {}

namespace {

// DOM §2.10 inner invoke steps 8-10 and 13 (window.event): the Window of a listener's callback realm.
class WindowCurrentEvent final : public dom::Document::CurrentEventHooks {
 public:
  dom::EventTarget* windowForListener(dom::EventListener& listener) override {
#if CPP_HTML_ENABLE_JS
    auto* callback = dynamic_cast<js::JSEventListener*>(&listener);
    js::Realm* realm = callback ? callback->callbackRealm() : nullptr;
    if (!realm || !realm->isAlive() || realm->globalKind() != js::Realm::GlobalKind::Window) return nullptr;
    return dynamic_cast<Window*>(&realm->globalObject());
#else
    (void)listener;
    return nullptr;
#endif
  }
  dom::Event* currentEvent(dom::EventTarget& window) override { return static_cast<Window&>(window).currentEvent(); }
  void setCurrentEvent(dom::EventTarget& window, dom::Event* event) override {
    static_cast<Window&>(window).setCurrentEvent(event);
  }
};

}  // namespace

RefPtr<Window> Window::create(Frame& frame, dom::Document& document) {
  static WindowCurrentEvent hooks;
  dom::Document::setCurrentEventHooks(&hooks);
  return adoptRef(new Window(frame, document));
}

Window::~Window() {
  for (MediaQueryList* list : mediaQueryLists_) list->detachFromWindow();
}

// The window stays usable as an object after its frame goes away (navigation, iframe removal): it behaves as a
// detached window (ARCHITECTURE.md §6.9). An unloaded window gets no more events, so its listeners go too (they would
// keep the old page's closures alive until the frame is destroyed).
void Window::detachFromFrame() {
  frame_ = nullptr;
  if (location_) location_->detach();
  if (history_) history_->detach();
  if (visualViewport_) visualViewport_->detach();
  if (scheduler_) scheduler_->clear();
  animationFrames_.clear();
  idleCallbacks_.clear();
  removeAllEventListeners();
}

void Window::addRealmRoot(ScriptWrappable& object) {
  if (!frame_) return;
  if (js::Realm* realm = frame_->realm(); realm && &realm->globalObject() == this) realm->addRoot(object);
}

Location& Window::location() {
  if (!location_) {
    location_ = Location::create(*this);
    addRealmRoot(*location_);
  }
  return *location_;
}
History& Window::history() {
  if (!history_) {
    history_ = History::create(*this);
    addRealmRoot(*history_);
  }
  return *history_;
}
Navigator& Window::navigator() {
  if (!navigator_) {
    navigator_ = Navigator::create(frame_ ? frame_->userAgent() : Navigator::defaultUserAgent(), activation_);
    addRealmRoot(*navigator_);
  }
  return *navigator_;
}
Screen& Window::screen() {
  if (!screen_) {
    int w = frame_ ? frame_->page().settings().viewportWidth : 1280;
    int h = frame_ ? frame_->page().settings().viewportHeight : 720;
    screen_ = Screen::create(w, h);
    addRealmRoot(*screen_);
  }
  return *screen_;
}
VisualViewport& Window::visualViewport() {
  if (!visualViewportRooted_) {
    visualViewportRooted_ = true;
    addRealmRoot(*visualViewport_);
  }
  return *visualViewport_;
}
BarProp& Window::locationbar() {
  if (!barProp_) {
    barProp_ = BarProp::create();
    addRealmRoot(*barProp_);
  }
  return *barProp_;
}
External& Window::external() {
  if (!external_) {
    external_ = External::create();
    addRealmRoot(*external_);
  }
  return *external_;
}
webapi::Performance& Window::performance() {
  if (!performance_) {
    performance_ = webapi::Performance::create(*document_);
    addRealmRoot(*performance_);
  }
  return *performance_;
}
webapi::Crypto& Window::crypto() {
  if (!crypto_) {
    crypto_ = webapi::Crypto::create(*document_);
    addRealmRoot(*crypto_);
  }
  return *crypto_;
}
Scheduler& Window::scheduler() {
  if (!scheduler_) {
    scheduler_ = makeRef<Scheduler>(*document_);
    if (!frame_) scheduler_->clear();
    addRealmRoot(*scheduler_);
  }
  return *scheduler_;
}

// --- timers (HTML §8.6) over the document's DOMTimerManager ------------------------------------------------

int Window::setTimeout(RefPtr<dom::TimerHandler> handler, int timeout, std::vector<js::ScriptValue>) {
  if (!frame_ || !handler) return 0;
  return document_->timers().setTimeout(std::move(handler), timeout);
}
int Window::setInterval(RefPtr<dom::TimerHandler> handler, int timeout, std::vector<js::ScriptValue>) {
  if (!frame_ || !handler) return 0;
  return document_->timers().setInterval(std::move(handler), timeout);
}
void Window::clearTimeout(int id) { document_->timers().clearTimeout(id); }
void Window::clearInterval(int id) { document_->timers().clearInterval(id); }

// HTML §8.10.1 requestAnimationFrame: append to the map and want a rendering opportunity.
unsigned Window::requestAnimationFrame(RefPtr<FrameRequestCallback> callback) {
  if (!frame_ || !callback) return 0;
  unsigned handle = animationFrames_.add(std::move(callback));
  frame_->scheduleRenderingUpdate();
  return handle;
}
void Window::cancelAnimationFrame(unsigned handle) { animationFrames_.cancel(handle); }

void Window::runAnimationFrameCallbacks(double timestampMs) {
  RefPtr<Window> keep(this);
  animationFrames_.run(timestampMs);
}

unsigned Window::requestIdleCallback(RefPtr<IdleRequestCallback> callback, const IdleRequestOptions& options) {
  if (!frame_ || !callback) return 0;
  return idleCallbacks_.add(std::move(callback), options, frame_->page().eventLoop(), document_->taskGroup(), frame_->page().idlePeriod());
}
void Window::cancelIdleCallback(unsigned handle) { idleCallbacks_.cancel(handle); }

// --- CSSOM -------------------------------------------------------------------------------------------------

// CSSOM §9 as Chrome parses the argument. Chrome also accepts its scrollbar and find-in-page pseudo-elements, which
// the style module's parser leaves out (tests/probes/browser-core/window_values.js "pseudo").
RefPtr<css::CSSStyleDeclaration> Window::getComputedStyle(dom::Element& element, const String& pseudo) {
  static const struct {
    const char16_t* name;
    dom::PseudoId id;
  } kChromeOnly[] = {{u"::-webkit-scrollbar", dom::PseudoId::WebkitScrollbar},
                     {u"::-webkit-scrollbar-thumb", dom::PseudoId::WebkitScrollbarThumb},
                     {u"::-webkit-scrollbar-track", dom::PseudoId::WebkitScrollbarTrack},
                     {u"::-webkit-scrollbar-track-piece", dom::PseudoId::WebkitScrollbarTrackPiece},
                     {u"::-webkit-scrollbar-button", dom::PseudoId::WebkitScrollbarButton},
                     {u"::-webkit-scrollbar-corner", dom::PseudoId::WebkitScrollbarCorner},
                     {u"::-webkit-resizer", dom::PseudoId::WebkitResizer},
                     {u"::search-text", dom::PseudoId::SearchText}};
  for (const auto& entry : kChromeOnly)
    if (pseudo.equalsIgnoringASCIICase(entry.name)) return makeRef<style::ComputedStyleDeclaration>(element, entry.id, AtomicString());
  return style::getComputedStyle(element, pseudo);
}

RefPtr<MediaQueryList> Window::matchMedia(const String& query) {
  // A child frame's viewport is its owner's box, so the ancestors' layout comes first (as MediaQueryList::matches).
  if (frame_ && frame_->parent()) frame_->updateStyleAndLayout();
  css::MediaEnvironment env = frame_ ? frame_->mediaEnvironment() : css::MediaEnvironment();
  return MediaQueryList::create(*this, query, env);
}

void Window::registerMediaQueryList(MediaQueryList* list) { mediaQueryLists_.push_back(list); }
void Window::unregisterMediaQueryList(MediaQueryList* list) {
  mediaQueryLists_.erase(std::remove(mediaQueryLists_.begin(), mediaQueryLists_.end(), list), mediaQueryLists_.end());
}

// CSSOM View §4.2 "evaluate media queries and report changes": changed lists fire `change` in creation order.
void Window::evaluateMediaQueriesAndReportChanges() {
  if (!frame_ || mediaQueryLists_.empty()) return;
  css::MediaEnvironment env = frame_->mediaEnvironment();
  std::vector<RefPtr<MediaQueryList>> changed;
  for (MediaQueryList* list : mediaQueryLists_)
    if (list->evaluate(env)) changed.push_back(list);
  for (auto& list : changed) {
    MediaQueryListEvent::Init init;
    init.media = list->media();
    init.matches = list->matches();
    list->dispatchEvent(*MediaQueryListEvent::create(AtomicString("change"), init));
  }
}

// --- geometry ----------------------------------------------------------------------------------------------

int Window::innerWidth() const {
  if (!frame_) return 0;
  frame_->updateStyleAndLayout();
  return frame_ ? frame_->frameViewportSize().width : 0;
}
int Window::innerHeight() const {
  if (!frame_) return 0;
  frame_->updateStyleAndLayout();
  return frame_ ? frame_->frameViewportSize().height : 0;
}
// Chrome's headless window sits at (22, 22) (tests/probes/browser-core); the interactive window reports no position.
int Window::screenX() const { return frame_ && frame_->page().settings().headless ? 22 : 0; }
double Window::devicePixelRatio() const { return frame_ ? frame_->deviceScaleFactor() : 1; }

double Window::scrollX() const {
  if (!frame_ || !frame_->hasLayoutView()) return 0;
  frame_->updateStyleAndLayout();
  return frame_ && frame_->hasLayoutView() ? frame_->layoutView().viewportScroller().scrollOffset().x : 0;
}
double Window::scrollY() const {
  if (!frame_ || !frame_->hasLayoutView()) return 0;
  frame_->updateStyleAndLayout();
  return frame_ && frame_->hasLayoutView() ? frame_->layoutView().viewportScroller().scrollOffset().y : 0;
}

namespace {
RefPtr<Promise> scrollFinished() {
  JsonValue result = JsonValue::object();
  result.set("interrupted", JsonValue(false));
  return Promise::resolved(PromiseValue(std::move(result)));
}
}  // namespace

// CSSOM View §12.1 scroll(): non-finite values become 0; layout is updated first; `document` scrolls the viewport.
RefPtr<Promise> Window::scrollTo(const ScrollToOptions& options) {
  if (!frame_ || !frame_->hasLayoutView()) return scrollFinished();
  frame_->updateStyleAndLayout();
  if (!frame_ || !frame_->hasLayoutView()) return scrollFinished();
  layout::ScrollableArea& area = frame_->layoutView().viewportScroller();
  auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  float x = options.left ? static_cast<float>(finite(*options.left)) : area.scrollOffset().x;
  float y = options.top ? static_cast<float>(finite(*options.top)) : area.scrollOffset().y;
  frame_->page().scrollManager().scrollTo(area, gfx::Point(x, y), options.behavior);
  frame_->scheduleRenderingUpdate();
  return scrollFinished();
}

// CSSOM View §12.1 scrollBy(): ScrollManager::scrollBy snaps only among the positions past the current one in the
// direction of the delta (CSS Scroll Snap 1 §6.1), which a scrollTo to the sum would not.
RefPtr<Promise> Window::scrollBy(const ScrollToOptions& options) {
  if (!frame_ || !frame_->hasLayoutView()) return scrollFinished();
  frame_->updateStyleAndLayout();
  if (!frame_ || !frame_->hasLayoutView()) return scrollFinished();
  auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  gfx::Point delta(static_cast<float>(options.left ? finite(*options.left) : 0.0),
                   static_cast<float>(options.top ? finite(*options.top) : 0.0));
  frame_->page().scrollManager().scrollBy(frame_->layoutView().viewportScroller(), delta, options.behavior);
  frame_->scheduleRenderingUpdate();
  return scrollFinished();
}

// Selection API §5: the document's selection (null without a browsing context).
dom::Selection* Window::getSelection() { return document_ && frame_ ? document_->getSelection().get() : nullptr; }

// --- messaging (HTML §9.3.3) ---------------------------------------------------------------------------------

void Window::postMessage(const js::ScriptValue& message, const String& targetOrigin, const std::vector<js::ScriptValue>& transfer,
                         ExceptionState& es) {
  WindowPostMessageOptions options;
  options.targetOrigin = targetOrigin;
  options.transfer = transfer;
  postMessage(message, options, es);
}

// The cross-context message port plumbing (MessagePort transfer) is webapi-messaging-workers'; this is the window post
// message steps themselves, which need only structured serialization.
void Window::postMessage(const js::ScriptValue& message, const WindowPostMessageOptions& options, ExceptionState& es) {
  if (!document_) return;
  js::Realm* source = js::Realm::incumbent();
  if (!source) source = js::Realm::current();
  if (!source && frame_) source = frame_->realm();
  if (!source || !source->isAlive()) return;
  // Steps 3-5: targetOrigin "*", "/" (the incumbent origin) or an absolute URL; anything else is a SyntaxError.
  std::optional<std::string> required;
  if (options.targetOrigin == "/") {
    required = source->origin();
  } else if (options.targetOrigin != "*") {
    url::URL parsed = url::URL::parse(options.targetOrigin.view());
    if (!parsed.isValid()) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, "Invalid target origin '" + options.targetOrigin + "' in a call to 'postMessage'.");
      return;
    }
    required = parsed.origin();
  }
  // Step 6: serialize in the incumbent realm; a failure is the caller's exception.
  RefPtr<js::SerializedScriptValue> serialized = js::StructuredSerializer::serialize(*source, message, options.transfer, es);
  if (es.hadException() || !serialized) return;
  // The source window's origin and proxy are taken now (step 7's incumbent settings object).
  dom::Document* sourceDocument = source->document();
  // The serialized origin ("null" for file: documents in Chrome), unlike self.origin's "file://".
  String origin = sourceDocument ? String::fromUtf8(sourceDocument->origin()) : String("null");
  RefPtr<dom::EventTarget> sourceWindow;
  if (source->globalKind() == js::Realm::GlobalKind::Window) sourceWindow = static_cast<Window*>(&source->globalObject());
  RefPtr<Window> keep(this);
  document_->eventLoop().postTask(
      TaskSource::PostedMessage,
      [keep, serialized, required, origin, sourceWindow] {
        Window& self = *keep;
        // Step 7.1: the message is dropped when the target's origin does not match.
        if (!self.frame_ || !self.document_) return;
        if (required && *required != self.document_->origin()) return;
        js::Realm* target = self.frame_->realm();
        if (!target || !target->isAlive()) return;
        ExceptionState deserializeError;
        js::ScriptValue data = js::StructuredSerializer::deserialize(*target, *serialized, deserializeError);
        dom::MessageEvent::Init init;
        init.origin = origin;
        init.source = sourceWindow;
        if (deserializeError.hadException()) {
          // Step 7.7: a deserialization failure fires messageerror (with a null data).
          deserializeError.clear();
          self.dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString("messageerror"), init));
          return;
        }
        init.data = data.slot();
        self.dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString("message"), init));
      },
      &document_->taskGroup());
}

// --- other browsing contexts (HTML §7.2) -----------------------------------------------------------------------

Window* Window::open(const String& urlString, const String& target, const String& features, ExceptionState& es) {
  if (!frame_ || !document_) return nullptr;
  // Step 4: the URL parses against the entry settings object.
  js::Realm* entry = js::Realm::entry();
  const url::URL& base = entry ? entry->baseURL() : document_->baseURL();
  url::URL parsed;
  if (!urlString.isEmpty()) {
    parsed = url::URL::parse(urlString.view(), &base);
    if (!parsed.isValid()) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, "Unable to open a window with invalid URL '" + urlString + "'.");
      return nullptr;
    }
  }
  // Step 6 (rules for choosing a navigable); an empty name means "_blank". Features only matter for new windows and
  // noopener, whose result is null either way.
  String name = target.isEmpty() ? String("_blank") : target;
  Frame* chosen = frame_->findFrameForTarget(name);
  if (!chosen) {
    if (parsed.isValid() && frame_->page().client()) frame_->page().client()->openNewWindow(parsed);
    return nullptr;
  }
  if (parsed.isValid()) chosen->navigate(parsed, String("_self"), false);
  std::string lowered = features.toUtf8();
  std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lowered.find("noopener") != std::string::npos || lowered.find("noreferrer") != std::string::npos) return nullptr;
  return chosen->windowIfExists();
}

// HTML §7.2.2.3 close(): only script-closable contexts close, and no window here was opened by script. Chrome logs a
// warning and does nothing.
void Window::close() {
  if (frame_ && !frame_->page().settings().headless && frame_->page().client())
    frame_->page().client()->consoleMessage(1, "Scripts may close only the windows that were opened by them.");
}

void Window::stop() {
  if (frame_) frame_->loader().stopAllLoaders();
}

// The page has system focus while it runs headless; interactive window focus belongs to the platform window.
// HTML §7.2.2.1 window.focus(): the focusing steps for the window's navigable (its viewport). The headless page has system
// focus; the interactive window's platform focus belongs to the platform window.
void Window::focus() {
  if (frame_ && !frame_->isDetached()) frame_->page().focusController().focusFrame(*frame_);
}
void Window::blur() {}

dom::CustomElementRegistry* Window::customElements() {
  if (!document_) return nullptr;
  if (!document_->customElementRegistry()) {
    document_->setCustomElementRegistry(makeRef<dom::CustomElementRegistry>());
    addRealmRoot(*document_->customElementRegistry());
  }
  return document_->customElementRegistry();
}

// HTML §7.2.2.2 frameElement: null across origins (the check runs against the current realm).
dom::Element* Window::frameElement() const {
  if (!frame_ || !frame_->owner()) return nullptr;
  frame_->markWindowExposed();  // the script can now hand this window's objects to the parent's realm
  Frame* owning = frame_->parent();
  js::Realm* current = js::Realm::current();
  if (owning && current && current->document() && current->document()->host()) {
    auto* accessing = static_cast<Frame*>(current->document()->host());
    if (!accessing->isSameOrigin(*owning)) return nullptr;
  }
  return frame_->owner();
}

Window* Window::parent() const {
  if (!frame_) return nullptr;
  Frame* p = frame_->parent();
  if (p) frame_->markWindowExposed();  // a child that reaches its parent can store its own objects there
  return p ? p->windowIfExists() : const_cast<Window*>(this);
}

Window* Window::top() const {
  if (!frame_) return nullptr;
  Frame* f = frame_;
  if (f->parent()) f->markWindowExposed();  // as parent(): the child can hand its objects to the top document
  while (f->parent()) f = f->parent();
  return f->windowIfExists();
}

unsigned Window::length() const { return frame_ ? static_cast<unsigned>(frame_->children().size()) : 0; }

Window* Window::frames(unsigned index) {
  if (!frame_ || index >= frame_->children().size()) return nullptr;
  return frame_->children()[index]->windowIfExists();
}

String Window::name() const { return frame_ ? frame_->browsingContextName() : String::emptyString(); }
void Window::setName(const String& name) {
  if (frame_) frame_->setBrowsingContextName(name);
}

String Window::origin() const { return document_ ? browser::origin(*document_) : String("null"); }
bool Window::isSecureContext() const { return document_ && browser::isSecureContext(*document_); }

std::variant<std::monostate, RefPtr<dom::Event>> Window::event() const {
  if (!currentEvent_) return std::monostate{};
  return RefPtr<dom::Event>(currentEvent_);
}

// --- user activation (HTML §6.4.3) ---------------------------------------------------------------------------

// "Activation notification": the window, its ancestors, and the same-origin windows below them get the timestamp.
void Window::notifyUserActivation() {
  if (!frame_) return;
  double now = frame_->page().eventLoop().now();
  std::function<void(Frame&, Frame&)> descend = [&](Frame& f, Frame& origin) {
    if (Window* w = f.windowIfExists(); w && f.isSameOrigin(origin)) w->activation_->lastActivation = now;
    for (const auto& child : f.children()) descend(*child, origin);
  };
  for (Frame* f = frame_; f; f = f->parent())
    if (Window* w = f->windowIfExists()) w->activation_->lastActivation = now;
  descend(*frame_, *frame_);
}

// "Consume history-action user activation": every window of the top-level traversable.
void Window::consumeHistoryActionActivation() {
  if (!frame_) return;
  Frame* top = frame_;
  while (top->parent()) top = top->parent();
  std::function<void(Frame&)> visit = [&](Frame& f) {
    if (Window* w = f.windowIfExists()) w->activation_->lastHistoryAction = w->activation_->lastActivation;
    for (const auto& child : f.children()) visit(*child);
  };
  visit(*top);
}

// --- event handlers (HTML §8.1.8.2) ----------------------------------------------------------------------------

dom::EventListener* Window::attributeEventHandler(const AtomicString& type) {
  return document_ ? html::windowEventHandlers(*document_).get(type) : nullptr;
}

void Window::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (document_) html::windowEventHandlers(*document_).set(this, type, std::move(listener));
}

// --- WindowOrWorkerGlobalScope ---------------------------------------------------------------------------------

namespace {
Window* windowOf(dom::ExecutionContext& context) {
  js::Realm* realm = js::Realm::forExecutionContext(context);
  return realm && realm->globalKind() == js::Realm::GlobalKind::Window ? static_cast<Window*>(&realm->globalObject()) : nullptr;
}
}  // namespace

Window* defaultView(dom::Document& document) {
  dom::EventTarget* target = document.windowEventTarget();
  return target && target->isWindow() ? static_cast<Window*>(target) : nullptr;
}

// Chrome reports "file://" for the documents whose location.origin is "file://", although their origin is opaque for
// every same-origin check (tests/probes/browser-core/ua_data.chrome.json).
String origin(dom::ExecutionContext& context) {
  if (context.url().isFileURL()) return "file://";
  return String::fromUtf8(context.origin());
}
// Secure Contexts §3.1: a top-level about:blank document has an opaque origin, so it is not secure (dom assumes every
// about: document inherited a secure context, true for child frames only).
bool isSecureContext(dom::ExecutionContext& context) {
  if (context.url().scheme() == "about" && context.origin() == "null") {
    Window* window = windowOf(context);
    if (window && window->frame() && !window->frame()->parent()) return false;
  }
  return context.isSecureContext();
}
bool crossOriginIsolated(dom::ExecutionContext&) { return false; }

// HTML §8.3 btoa(): every code unit must fit a byte.
String btoa(dom::ExecutionContext&, const String& data, ExceptionState& es) {
  Bytes bytes;
  bytes.reserve(data.length());
  for (size_t i = 0; i < data.length(); ++i) {
    char16_t c = data[i];
    if (c > 0xFF) {
      es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The string to be encoded contains characters outside of the Latin1 range.");
      return String();
    }
    bytes.push_back(static_cast<uint8_t>(c));
  }
  return String::fromUtf8(base64Encode(bytes));
}

// HTML §8.3 atob(): forgiving-base64 decode (Infra §4.5).
std::string atob(dom::ExecutionContext&, const String& data, ExceptionState& es) {
  std::string text;
  bool valid = true;
  text.reserve(data.length());
  for (size_t i = 0; i < data.length(); ++i) {
    if (data[i] > 0x7F) valid = false;
    else text.push_back(static_cast<char>(data[i]));
  }
  std::optional<Bytes> decoded = valid ? forgivingBase64Decode(text) : std::nullopt;
  if (!decoded) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The string to be decoded is not correctly encoded.");
    return std::string();
  }
  return std::string(decoded->begin(), decoded->end());
}

void clearTimeout(dom::ExecutionContext& context, int id) {
  if (id > 0) context.timers().clearTimer(id);
}
void clearInterval(dom::ExecutionContext& context, int id) {
  if (id > 0) context.timers().clearTimer(id);
}

webapi::Performance* performance(dom::ExecutionContext& context) {
  Window* window = windowOf(context);
  return window ? &window->performance() : nullptr;
}
webapi::Crypto* crypto(dom::ExecutionContext& context) {
  Window* window = windowOf(context);
  return window ? &window->crypto() : nullptr;
}
Scheduler* scheduler(dom::ExecutionContext& context) {
  Window* window = windowOf(context);
  return window ? &window->scheduler() : nullptr;
}

}  // namespace web::browser
