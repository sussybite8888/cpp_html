// Window (docs/design/browser.md §3): the C++ object of a Window global, one per Document. It is NOT the wrapper of
// the JS global (ARCHITECTURE.md §6.3: the global is QuickJS's plain object; Window::wrapperObject() is never set
// to it). Timers are thin wrappers over the document's dom::DOMTimerManager (shared with worker globals); timer,
// rAF and rIC callbacks are realm roots held by js::Realm, so Window has no traceJS.
// Owner after wave 0: browser-core.
#pragma once

#include <memory>
#include <vector>

#include "base/promise.h"
#include "browser/animation_frame.h"
#include "browser/scroll/scroll_manager.h"
#include "dom/event_target.h"
#include "dom/timers.h"
#include "js/value.h"

namespace web::css {
class CSSStyleDeclaration;
}
namespace web::dom {
class CustomElementRegistry;
class Document;
class Element;
class Event;
class Selection;
}  // namespace web::dom
namespace web::webapi {
class Crypto;
class Performance;
}  // namespace web::webapi

namespace web::browser {

class BarProp;
class Frame;
class History;
class Location;
class MediaQueryList;
class Navigator;
class Screen;
class VisualViewport;

// scheduler.postTask (Prioritized Task Scheduling §2): priorities map to task order.
enum class TaskPriority : uint8_t { UserBlocking, UserVisible, Background };
struct SchedulerPostTaskOptions {
  TaskPriority priority = TaskPriority::UserVisible;
  double delay = 0;  // ms
};
class SchedulerPostTaskCallback : public RefCounted<SchedulerPostTaskCallback> {
 public:
  ~SchedulerPostTaskCallback() override = default;
  virtual PromiseValue call() = 0;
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

  // HTML §8.6 timers. `args` are bound by the JS-backed TimerHandler (js-runtime-gc); C++ callers pass none.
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

  double innerWidth() const;
  double innerHeight() const;
  double outerWidth() const { return innerWidth(); }
  double outerHeight() const { return innerHeight(); }
  double screenX() const { return 0; }
  double screenY() const { return 0; }
  double scrollX() const;
  double scrollY() const;
  double pageXOffset() const { return scrollX(); }
  double pageYOffset() const { return scrollY(); }
  double devicePixelRatio() const;
  void scrollTo(const ScrollToOptions&);
  void scrollTo(double x, double y) { scrollTo(ScrollToOptions{x, y, ScrollBehavior::Auto}); }
  void scrollBy(const ScrollToOptions&);
  void scroll(const ScrollToOptions& o) { scrollTo(o); }
  dom::Selection* getSelection();

  void postMessage(js::ScriptValue message, const String& targetOrigin, std::vector<js::ScriptValue> transfer,
                   ExceptionState&);
  // Headless behaviour (ARCHITECTURE.md §13): dialogs are no-ops; confirm() is false, prompt() null.
  void alert(const String&) {}
  bool confirm(const String&) { return false; }
  String prompt(const String&, const String&) { return String(); }
  Window* open(const String& url, const String& target, const String& features) { return nullptr; }
  void close() {}
  bool closed() const { return frame_ == nullptr; }
  void stop();
  void focus() {}
  void blur() {}
  void print() {}
  dom::CustomElementRegistry* customElements();
  dom::Element* frameElement() const;
  Window* parent() const;
  Window* top() const;
  Window* opener() const { return nullptr; }
  unsigned length() const;
  Window* frames(unsigned index);  // the index-th child browsing context's Window
  String name() const { return name_; }
  void setName(const String& name) { name_ = name; }
  String origin() const;  // self.origin: "null" for file: (opaque), unlike location.origin
  bool isSecureContext() const;
  bool crossOriginIsolated() const { return false; }

  bool isWindow() const override { return true; }
  dom::Event* event() const;  // window.event: the event being dispatched, or null
  RefPtr<Promise> schedulerPostTask(RefPtr<SchedulerPostTaskCallback>, const SchedulerPostTaskOptions&);
  RefPtr<Promise> schedulerYield();
  String visibilityState() const { return "visible"; }  // the headless page is visible and focused

 private:
  Window(Frame& frame, dom::Document& document);
  Frame* frame_;
  RefPtr<dom::Document> document_;
  String name_ = String::emptyString();
  RefPtr<Location> location_;
  RefPtr<History> history_;
  RefPtr<Navigator> navigator_;
  RefPtr<Screen> screen_;
  RefPtr<VisualViewport> visualViewport_;
  RefPtr<BarProp> barProp_;
  RefPtr<webapi::Performance> performance_;
  RefPtr<webapi::Crypto> crypto_;
  AnimationFrameCallbackList animationFrames_;
  IdleCallbackList idleCallbacks_;
  std::vector<MediaQueryList*> mediaQueryLists_;
};

}  // namespace web::browser
