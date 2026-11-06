// MediaQueryList (CSSOM View §4.2): matchMedia() results, re-evaluated in "update the rendering" step 6 with a
// `change` event (MediaQueryListEvent) when the result flips. A list with `change` listeners stays alive while its
// Window does, however unreachable from script (§4.2 "garbage collection"). Owner after wave 0: browser-core.
#pragma once

#include "css/conditional/media_query.h"
#include "dom/event.h"
#include "dom/event_target.h"
#include "html/event_handlers.h"

namespace web::browser {

class Window;

class MediaQueryList final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<MediaQueryList> create(Window& window, const String& query, const css::MediaEnvironment& env);
  ~MediaQueryList() override;
  String media() const;  // the serialized query
  bool matches() const;  // the query against the current environment (live, without changing the reported state)
  // Legacy addListener/removeListener alias addEventListener("change") (CSSOM View §4.2).
  void addListener(RefPtr<dom::EventListener> listener);
  void removeListener(dom::EventListener* listener);
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(change)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  // §4.2 "evaluate media queries and report changes" step 1: true when the result differs from the last evaluation.
  bool evaluate(const css::MediaEnvironment& env);
  void detachFromWindow() { window_ = nullptr; }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return window_ && hasAnyEventListeners(); }

 private:
  MediaQueryList(Window& window, RefPtr<const css::MediaQuerySet> queries) : window_(&window), queries_(std::move(queries)) {}
  Window* window_;
  RefPtr<const css::MediaQuerySet> queries_;
  bool matches_ = false;
  html::EventHandlerMap handlers_;
};

// CSSOM View §4.2 MediaQueryListEvent.
class MediaQueryListEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : dom::EventInit {
    String media = String::emptyString();
    bool matches = false;
  };
  MediaQueryListEvent(const AtomicString& type, const Init& init) : Event(type, init), media_(init.media), matches_(init.matches) {}
  static RefPtr<MediaQueryListEvent> create(const AtomicString& type, const Init& init) {
    return makeRef<MediaQueryListEvent>(type, init);
  }
  const char* interfaceName() const override { return "MediaQueryListEvent"; }
  const String& media() const { return media_; }
  bool matches() const { return matches_; }

 private:
  String media_;
  bool matches_;
};

}  // namespace web::browser
