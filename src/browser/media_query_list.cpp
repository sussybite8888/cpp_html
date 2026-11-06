// MediaQueryList (CSSOM View §4.2). Owner after wave 0: browser-core.
#include "browser/media_query_list.h"

#include "browser/frame.h"
#include "browser/window.h"

namespace web::browser {

RefPtr<MediaQueryList> MediaQueryList::create(Window& window, const String& query, const css::MediaEnvironment& env) {
  RefPtr<MediaQueryList> list = adoptRef(new MediaQueryList(window, css::MediaQuerySet::parse(query.view())));
  list->matches_ = list->queries_ && list->queries_->evaluate(env);
  window.registerMediaQueryList(list.get());
  return list;
}

MediaQueryList::~MediaQueryList() {
  if (window_) window_->unregisterMediaQueryList(this);
}

String MediaQueryList::media() const { return queries_ ? queries_->serialize() : String::emptyString(); }

bool MediaQueryList::matches() const {
  if (!window_ || !window_->frame() || !queries_) return matches_;
  // A child frame's viewport is its owner's box, so the ancestors' layout comes first. matches_ stays: it is the value the
  // next "evaluate media queries and report changes" compares with, so a read does not swallow the `change` event.
  if (window_->frame()->parent()) window_->frame()->updateStyleAndLayout();
  if (!window_ || !window_->frame()) return matches_;
  return queries_->evaluate(window_->frame()->mediaEnvironment());
}

// §4.2 addListener(callback): "if callback is null, return"; an event listener for `change`, capture false.
void MediaQueryList::addListener(RefPtr<dom::EventListener> listener) {
  if (listener) addEventListener(AtomicString("change"), std::move(listener), false);
}

void MediaQueryList::removeListener(dom::EventListener* listener) {
  if (listener) removeEventListener(AtomicString("change"), *listener, false);
}

bool MediaQueryList::evaluate(const css::MediaEnvironment& env) {
  bool now = queries_ && queries_->evaluate(env);
  if (now == matches_) return false;
  matches_ = now;
  return true;
}

}  // namespace web::browser
