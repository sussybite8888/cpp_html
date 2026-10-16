// Window (docs/design/browser.md §3). Owner after wave 0: browser-core.
#include "browser/window.h"

#include <algorithm>
#include <cmath>

#include "browser/bar_prop.h"
#include "browser/frame.h"
#include "browser/media_query_list.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/location.h"
#include "browser/navigator.h"
#include "browser/page.h"
#include "browser/screen.h"
#include "browser/visual_viewport.h"
#include "css/om/css_style_declaration.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/range.h"
#include "js/realm.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed/computed_style_declaration.h"
#include "style/style_engine.h"
#include "webapi/crypto/crypto.h"
#include "webapi/messaging/messaging.h"
#include "webapi/performance/performance.h"

namespace web::browser {

Window::Window(Frame& frame, dom::Document& document)
    : frame_(&frame), document_(&document), visualViewport_(VisualViewport::create(frame)) {}

RefPtr<Window> Window::create(Frame& frame, dom::Document& document) { return adoptRef(new Window(frame, document)); }

Window::~Window() {
  for (MediaQueryList* list : mediaQueryLists_) list->detachFromWindow();
}

// The window stays usable as an object after its frame goes away (navigation, iframe removal): it behaves as a
// detached window (ARCHITECTURE.md §6.9).
void Window::detachFromFrame() {
  frame_ = nullptr;
  if (location_) location_->detach();
  if (history_) history_->detach();
  if (visualViewport_) visualViewport_->detach();
  animationFrames_.clear();
  idleCallbacks_.clear();
}

Location& Window::location() {
  if (!location_) location_ = Location::create(*this);
  return *location_;
}
History& Window::history() {
  if (!history_) history_ = History::create(*this);
  return *history_;
}
Navigator& Window::navigator() {
  if (!navigator_) navigator_ = Navigator::create(frame_ ? frame_->userAgent() : Navigator::defaultUserAgent());
  return *navigator_;
}
Screen& Window::screen() {
  if (!screen_) {
    int w = frame_ ? frame_->page().settings().viewportWidth : 1280;
    int h = frame_ ? frame_->page().settings().viewportHeight : 720;
    screen_ = Screen::create(w, h);
  }
  return *screen_;
}
VisualViewport& Window::visualViewport() { return *visualViewport_; }
BarProp& Window::locationbar() {
  if (!barProp_) barProp_ = BarProp::create();
  return *barProp_;
}
webapi::Performance& Window::performance() {
  if (!performance_) performance_ = webapi::Performance::create(*document_);
  return *performance_;
}
webapi::Crypto& Window::crypto() {
  if (!crypto_) crypto_ = webapi::Crypto::create(*document_);
  return *crypto_;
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
  Page* page = &frame_->page();
  double origin = frame_->timeOriginMs();
  return idleCallbacks_.add(std::move(callback), options, page->eventLoop(), document_->taskGroup(),
                            [page, origin] { return page->nowMs() - origin; });
}
void Window::cancelIdleCallback(unsigned handle) { idleCallbacks_.cancel(handle); }

// --- CSSOM -------------------------------------------------------------------------------------------------

RefPtr<css::CSSStyleDeclaration> Window::getComputedStyle(dom::Element& element, const String& pseudo) {
  return style::getComputedStyle(element, pseudo);
}

RefPtr<MediaQueryList> Window::matchMedia(const String& query) {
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
  for (auto& list : changed) list->dispatchSimpleEvent(AtomicString("change"));
}

// --- geometry ----------------------------------------------------------------------------------------------

double Window::innerWidth() const { return frame_ ? frame_->frameViewportSize().width : 0; }
double Window::innerHeight() const { return frame_ ? frame_->frameViewportSize().height : 0; }
double Window::devicePixelRatio() const { return frame_ ? frame_->deviceScaleFactor() : 1; }

double Window::scrollX() const {
  if (!frame_ || !frame_->hasLayoutView()) return 0;
  return frame_->layoutView().viewportScroller().scrollOffset().x;
}
double Window::scrollY() const {
  if (!frame_ || !frame_->hasLayoutView()) return 0;
  return frame_->layoutView().viewportScroller().scrollOffset().y;
}

// CSSOM View §12.1 scroll(): non-finite values become 0; layout is updated first.
void Window::scrollTo(const ScrollToOptions& options) {
  if (!frame_ || !frame_->hasLayoutView()) return;
  frame_->updateLifecycle(LifecycleTarget::Layout);
  layout::ScrollableArea& area = frame_->layoutView().viewportScroller();
  auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  float x = options.left ? static_cast<float>(finite(*options.left)) : area.scrollOffset().x;
  float y = options.top ? static_cast<float>(finite(*options.top)) : area.scrollOffset().y;
  frame_->page().scrollManager().scrollTo(area, gfx::Point(x, y), options.behavior);
}

void Window::scrollBy(const ScrollToOptions& options) {
  ScrollToOptions absolute = options;
  absolute.left = scrollX() + (options.left ? *options.left : 0);
  absolute.top = scrollY() + (options.top ? *options.top : 0);
  scrollTo(absolute);
}

dom::Selection* Window::getSelection() { return nullptr; }  // dom-ranges-selection supplies the document Selection

void Window::postMessage(js::ScriptValue message, const String& targetOrigin, std::vector<js::ScriptValue> transfer,
                         ExceptionState& es) {
  if (!document_) return;
  webapi::postMessageToWindow(*this, *document_, js::Realm::entry(), message, targetOrigin, transfer, this, es);
}

void Window::stop() {
  if (frame_) frame_->loader().stopAllLoaders();
}

dom::CustomElementRegistry* Window::customElements() { return document_ ? document_->customElementRegistry() : nullptr; }

dom::Element* Window::frameElement() const { return frame_ ? frame_->owner() : nullptr; }

Window* Window::parent() const {
  if (!frame_) return nullptr;
  Frame* p = frame_->parent();
  return p ? p->windowIfExists() : const_cast<Window*>(this);
}

Window* Window::top() const {
  if (!frame_) return nullptr;
  Frame* f = frame_;
  while (f->parent()) f = f->parent();
  return f->windowIfExists();
}

unsigned Window::length() const { return frame_ ? static_cast<unsigned>(frame_->children().size()) : 0; }

Window* Window::frames(unsigned index) {
  if (!frame_ || index >= frame_->children().size()) return nullptr;
  return frame_->children()[index]->windowIfExists();
}

String Window::origin() const { return document_ ? String::fromUtf8(document_->origin()) : String("null"); }
bool Window::isSecureContext() const { return document_ && document_->isSecureContext(); }

dom::Event* Window::event() const { return nullptr; }  // browser-core tracks the current event during dispatch

// Prioritized Task Scheduling §2.3 postTask: the callback runs as a task after `delay`; its return value settles
// the promise. Priorities map to task order only (user-blocking tasks use the UserInteraction source).
RefPtr<Promise> Window::schedulerPostTask(RefPtr<SchedulerPostTaskCallback> callback,
                                          const SchedulerPostTaskOptions& options) {
  RefPtr<Promise> promise = Promise::create();
  if (!frame_ || !callback) {
    promise->rejectWithDOMException(DOMExceptionCode::NotSupportedError, "The window is detached.");
    return promise;
  }
  TaskSource source = options.priority == TaskPriority::UserBlocking ? TaskSource::UserInteraction
                                                                     : TaskSource::DOMManipulation;
  auto run = [promise, callback] { promise->resolve(callback->call()); };
  if (options.delay > 0)
    document_->eventLoop().postDelayedTask(source, options.delay / 1000.0, run, &document_->taskGroup());
  else
    document_->eventLoop().postTask(source, run, &document_->taskGroup());
  return promise;
}

RefPtr<Promise> Window::schedulerYield() {
  RefPtr<Promise> promise = Promise::create();
  if (!document_) return Promise::resolved(PromiseValue());
  document_->eventLoop().postTask(TaskSource::DOMManipulation, [promise] { promise->resolve(PromiseValue()); },
                                  &document_->taskGroup());
  return promise;
}

}  // namespace web::browser
