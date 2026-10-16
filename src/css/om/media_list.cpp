// MediaList (CSSOM §4.2): mediaText, item(), appendMedium(), deleteMedium().
#include "css/om/media_list.h"

namespace web::css {

void MediaList::detach() {
  get_ = [] { return MediaQuerySet::create({}); };
  set_ = [](RefPtr<const MediaQuerySet>) {};
  owner_ = nullptr;
}

void MediaList::setMediaText(const String& text) { set_(MediaQuerySet::parse(text.view())); }

String MediaList::item(unsigned i) const {
  const auto& q = get_()->queries();
  if (i >= q.size()) return String();
  return MediaQuerySet::create({q[i]})->serialize();
}

// CSSOM §4.2 "append a medium": parse one query; if it is already present (by serialization), do nothing.
void MediaList::appendMedium(const String& medium) {
  RefPtr<const MediaQuerySet> m = MediaQuerySet::parse(medium.view());
  if (m->queries().size() != 1) return;
  std::vector<MediaQuerySet::Query> queries = get_()->queries();
  String text = m->serialize();
  for (const auto& q : queries)
    if (MediaQuerySet::create({q})->serialize() == text) return;
  queries.push_back(m->queries()[0]);
  set_(MediaQuerySet::create(std::move(queries)));
}

void MediaList::deleteMedium(const String& medium, ExceptionState& es) {
  RefPtr<const MediaQuerySet> m = MediaQuerySet::parse(medium.view());
  if (m->queries().size() != 1) return;
  String text = m->serialize();
  std::vector<MediaQuerySet::Query> kept;
  for (const auto& q : get_()->queries())
    if (MediaQuerySet::create({q})->serialize() != text) kept.push_back(q);
  if (kept.size() == get_()->queries().size()) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The medium was not in the list.");
    return;
  }
  set_(MediaQuerySet::create(std::move(kept)));
}

}  // namespace web::css
