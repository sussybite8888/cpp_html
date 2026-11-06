// Window (docs/design/browser.md §3): the C++ object of a Window global, one per Document. It is NOT the wrapper of
// the JS global (ARCHITECTURE.md §6.3: the global is QuickJS's plain object; Window::wrapperObject() is never set
// to it). Timers are thin wrappers over the document's dom::DOMTimerManager (shared with worker globals); timer,
// rAF and rIC callbacks and the listeners on the Window are realm roots (ARCHITECTURE.md §6.3), so Window has no traceJS.
// Owner after wave 0: browser-core.
#pragma once

#include <memory>
#include <variant>
#include <vector>

#include "base/promise.h"
#include "browser/animation_frame.h"
#include "browser/navigator.h"
#include "browser/scroll/scroll_manager.h"
#include "dom/event_target.h"
#include "dom/timers.h"
#include "html/event_handlers.h"
#include "js/structured_clone.h"
#include "js/value.h"

namespace web::css {
class CSSStyleDeclaration;
}
namespace web::dom {
class CustomElementRegistry;
class Document;
class Element;
class Event;
class ExecutionContext;
class Selection;
}  // namespace web::dom
namespace web::webapi {
class Crypto;
class Performance;
}  // namespace web::webapi

namespace web::browser {

class BarProp;
class External;
class Frame;
class History;
class Location;
class MediaQueryList;
class Screen;
class VisualViewport;

// HTML §9.3.2 WindowPostMessageOptions.
struct WindowPostMessageOptions : js::StructuredSerializeOptions {
  String targetOrigin = "/";
};

class Window final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Window> create(Frame& frame, dom::Document& document);
  ~Window() override;

  dom::Document* document() const { return document_.get(); }
  Frame* frame() const { return frame_; }  // null once detached
  void detachFromFrame();
  Location& location();
  History& history();
  Navigator& navigator();
  Screen& screen();
  VisualViewport& visualViewport();
  BarProp& locationbar();
  webapi::Performance& performance();
  webapi::Crypto& crypto();
  Window& window() { return *this; }
  Window& self() { return *this; }
  External& external();

  // HTML §8.6 timers. `args` are bound by the JS-backed TimerHandler (src/bindings/custom/browser); C++ callers pass none.
  int setTimeout(RefPtr<dom::TimerHandler>, int timeout, std::vector<js::ScriptValue> args);
  int setInterval(RefPtr<dom::TimerHandler>, int timeout, std::vector<js::ScriptValue> args);
  void clearTimeout(int);
  void clearInterval(int);
  unsigned requestAnimationFrame(RefPtr<FrameRequestCallback>);
  void cancelAnimationFrame(unsigned);
  unsigned requestIdleCallback(RefPtr<IdleRequestCallback>, const IdleRequestOptions&);
  void cancelIdleCallback(unsigned);
  AnimationFrameCallbackList& animationFrameCallbacks() { return animationFrames_; }
  // HTML §8.1.7.3 step 13 for this window.
  void runAnimationFrameCallbacks(double timestampMs);

  RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element&, const String& pseudo);
  RefPtr<MediaQueryList> matchMedia(const String& query);
  // MediaQueryLists created by matchMedia (raw, removed by the list's destructor); §8.4 step 6.
  void evaluateMediaQueriesAndReportChanges();
  void registerMediaQueryList(MediaQueryList*);
  void unregisterMediaQueryList(MediaQueryList*);

  // CSSOM View §12.1. Reading the metrics forces layout, as in Blink: a child frame's size comes from its owner's box.
  int innerWidth() const;
  int innerHeight() const;
  int outerWidth() const { return innerWidth(); }
  int outerHeight() const { return innerHeight(); }
  int screenX() const;
  int screenY() const { return screenX(); }
  int screenLeft() const { return screenX(); }
  int screenTop() const { return screenX(); }
  double scrollX() const;
  double scrollY() const;
  double pageXOffset() const { return scrollX(); }
  double pageYOffset() const { return scrollY(); }
  double devicePixelRatio() const;
  // Each returns a promise settled with a ScrollResult when the scroll ends (immediately until smooth scrolling lands).
  RefPtr<Promise> scrollTo(const ScrollToOptions&);
  RefPtr<Promise> scrollTo(double x, double y) { return scrollTo(ScrollToOptions{x, y, ScrollBehavior::Auto}); }
  RefPtr<Promise> scrollBy(const ScrollToOptions&);
  RefPtr<Promise> scrollBy(double x, double y) { return scrollBy(ScrollToOptions{x, y, ScrollBehavior::Auto}); }
  RefPtr<Promise> scroll(const ScrollToOptions& o) { return scrollTo(o); }
  RefPtr<Promise> scroll(double x, double y) { return scrollTo(x, y); }
  void moveTo(int, int) {}  // CSSOM View §12.1: only auxiliary browsing contexts move; every window here is not one
  void moveBy(int, int) {}
  void resizeTo(int, int) {}
  void resizeBy(int, int) {}
  dom::Selection* getSelection();

  // HTML §9.3.3 "window post message steps".
  void postMessage(const js::ScriptValue& message, const String& targetOrigin, const std::vector<js::ScriptValue>& transfer,
                   ExceptionState&);
  void postMessage(const js::ScriptValue& message, const WindowPostMessageOptions& options, ExceptionState&);
  // Headless behaviour (ARCHITECTURE.md §13): dialogs are no-ops; confirm() is false, prompt() null.
  void alert() {}
  void alert(const String&) {}
  bool confirm(const String&) { return false; }
  String prompt(const String&, const String&) { return String(); }
  void print() {}
  // HTML §7.2.2.1 "window open steps": an existing navigable named by `target` is navigated and returned; no new
  // top-level window is ever created in headless mode (ARCHITECTURE.md §13), so otherwise the result is null.
  Window* open(const String& url, const String& target, const String& features, ExceptionState&);
  void close();
  bool closed() const { return frame_ == nullptr; }
  void stop();
  void focus();
  void blur();
  dom::CustomElementRegistry* customElements();
  dom::Element* frameElement() const;
  Window* parent() const;
  Window* top() const;
  unsigned length() const;
  Window* frames(unsigned index);  // the index-th child browsing context's Window
  String name() const;
  void setName(const String& name);
  String status() const { return status_; }
  void setStatus(const String& status) { status_ = status; }
  bool originAgentCluster() const { return true; }
  String origin() const;  // self.origin; "file://" for file: documents, as Chrome reports it
  bool isSecureContext() const;
  bool crossOriginIsolated() const { return false; }
  void captureEvents() {}  // HTML §16.1.2 obsolete: no-ops
  void releaseEvents() {}

  // DOM §2.10 "inner invoke": the event being dispatched (window.event); event_dispatch.cpp has no hook calling
  // setCurrentEvent yet (contract request), so the attribute stays undefined until it has.
  std::variant<std::monostate, RefPtr<dom::Event>> event() const;
  void setCurrentEvent(dom::Event* event) { currentEvent_ = event; }
  dom::Event* currentEvent() const { return currentEvent_; }

  // HTML §6.4.3 user activation, per Window; browser-input-focus calls notifyUserActivation on a user gesture.
  void notifyUserActivation();
  bool hasStickyActivation() const { return activation_->hasBeenActive(); }
  bool hasTransientActivation() const { return activation_->isActive(); }
  bool hasHistoryActionActivation() const { return activation_->hasHistoryActionActivation(); }
  void consumeHistoryActionActivation();

  // WICG Prioritized Task Scheduling: window.scheduler.
  Scheduler& scheduler();
  String visibilityState() const { return "visible"; }  // the headless page is visible and focused

  // Event handler IDL attributes: the map shared with the body and frameset elements (HTML §8.1.8.2).
#define WINDOW_EVENT_HANDLER(name) HTML_DECLARE_EVENT_HANDLER_ACCESSOR(name)
  HTML_GLOBAL_EVENT_HANDLERS(WINDOW_EVENT_HANDLER)
  HTML_WINDOW_EVENT_HANDLERS(WINDOW_EVENT_HANDLER)
  HTML_EXTRA_GLOBAL_EVENT_HANDLERS(WINDOW_EVENT_HANDLER)
#undef WINDOW_EVENT_HANDLER
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);

  bool isWindow() const override { return true; }

 private:
  Window(Frame& frame, dom::Document& document);
  Frame* frame_;
  RefPtr<dom::Document> document_;
  // Realm roots (ARCHITECTURE.md §6.3) once created through their getters.
  void addRealmRoot(ScriptWrappable& object);
  RefPtr<Location> location_;
  RefPtr<History> history_;
  RefPtr<Navigator> navigator_;
  RefPtr<Screen> screen_;
  RefPtr<VisualViewport> visualViewport_;
  bool visualViewportRooted_ = false;
  RefPtr<BarProp> barProp_;
  RefPtr<External> external_;
  RefPtr<webapi::Performance> performance_;
  RefPtr<webapi::Crypto> crypto_;
  RefPtr<Scheduler> scheduler_;
  AnimationFrameCallbackList animationFrames_;
  IdleCallbackList idleCallbacks_;
  std::vector<MediaQueryList*> mediaQueryLists_;
  std::shared_ptr<UserActivationState> activation_ = std::make_shared<UserActivationState>();
  dom::Event* currentEvent_ = nullptr;  // raw: valid during its dispatch only
  String status_ = String::emptyString();
};

// WindowOrWorkerGlobalScope members on the global's settings object (docs/design/js.md §6), for window.json's claim of
// the mixin. origin and the two boolean flags follow HTML §8.1.3.5; btoa and atob are HTML §8.3.
Window* defaultView(dom::Document&);  // HTML §3.1.3 document.defaultView: the Window of a fully active document, or null
String origin(dom::ExecutionContext&);
bool isSecureContext(dom::ExecutionContext&);
bool crossOriginIsolated(dom::ExecutionContext&);
String btoa(dom::ExecutionContext&, const String& data, ExceptionState&);
std::string atob(dom::ExecutionContext&, const String& data, ExceptionState&);  // a ByteString
void clearTimeout(dom::ExecutionContext&, int id);
void clearInterval(dom::ExecutionContext&, int id);
webapi::Performance* performance(dom::ExecutionContext&);
webapi::Crypto* crypto(dom::ExecutionContext&);
Scheduler* scheduler(dom::ExecutionContext&);

}  // namespace web::browser
