// MediaQueryList (CSSOM View §4.2). Owner after wave 0: browser-core.
#include "browser/media_query_list.h"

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

void MediaQueryList::addListener(RefPtr<dom::EventListener> listener) {
  if (listener) addEventListener(AtomicString("change"), std::move(listener), false);
}

void MediaQueryList::removeListener(const dom::EventListener& listener) {
  removeEventListener(AtomicString("change"), listener, false);
}

bool MediaQueryList::evaluate(const css::MediaEnvironment& env) {
  bool now = queries_ && queries_->evaluate(env);
  if (now == matches_) return false;
  matches_ = now;
  return true;
}

}  // namespace web::browser
