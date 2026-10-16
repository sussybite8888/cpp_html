// MediaQueryList (CSSOM View §4.2): matchMedia() results, re-evaluated in "update the rendering" step 6 with a
// `change` event (MediaQueryListEvent) when the result flips. Owner after wave 0: browser-core.
#pragma once

#include "css/conditional/media_query.h"
#include "dom/event_target.h"

namespace web::browser {

class Window;

class MediaQueryList final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<MediaQueryList> create(Window& window, const String& query, const css::MediaEnvironment& env);
  ~MediaQueryList() override;
  String media() const;  // the serialized query
  bool matches() const { return matches_; }
  // Legacy addListener/removeListener alias addEventListener("change") (CSSOM View §4.2).
  void addListener(RefPtr<dom::EventListener> listener);
  void removeListener(const dom::EventListener& listener);
  // Re-evaluates against `env`; returns true when `matches` changed.
  bool evaluate(const css::MediaEnvironment& env);
  void detachFromWindow() { window_ = nullptr; }

 private:
  MediaQueryList(Window& window, RefPtr<const css::MediaQuerySet> queries) : window_(&window), queries_(std::move(queries)) {}
  Window* window_;
  RefPtr<const css::MediaQuerySet> queries_;
  bool matches_ = false;
};

}  // namespace web::browser
