#include "html/elements/embedded/media_tracks.h"

#include "dom/events/more_events.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/html_media_element.h"

namespace web::html {

const char* textTrackKindName(TextTrackKind kind) {
  switch (kind) {
    case TextTrackKind::Subtitles: return "subtitles";
    case TextTrackKind::Captions: return "captions";
    case TextTrackKind::Descriptions: return "descriptions";
    case TextTrackKind::Chapters: return "chapters";
    case TextTrackKind::Metadata: return "metadata";
  }
  return "subtitles";
}

double TimeRanges::start(uint32_t index, ExceptionState& es) const {
  if (index >= ranges_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index provided (" + String::number(index) + ") is greater than or equal to the maximum bound (" + String::number(length()) + ").");
    return 0;
  }
  return ranges_[index].first;
}

double TimeRanges::end(uint32_t index, ExceptionState& es) const {
  if (index >= ranges_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index provided (" + String::number(index) + ") is greater than or equal to the maximum bound (" + String::number(length()) + ").");
    return 0;
  }
  return ranges_[index].second;
}

dom::EventListener* MediaEventTarget::attributeEventHandler(const AtomicString& type) {
  auto it = handlers_.find(type);
  return it == handlers_.end() ? nullptr : it->second.get();
}

void MediaEventTarget::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (auto it = handlers_.find(type); it != handlers_.end()) removeEventListener(type, *it->second, false);
  if (!listener) {
    handlers_.erase(type);
    return;
  }
  handlers_[type] = listener;
  addEventListener(type, listener, false);
}

// No traceJS override: every handler is also a registered listener, which dom::EventTarget::traceJS reports; reporting
// it a second time double-counts the edge and corrupts QuickJS's trial-deletion GC.

TextTrackCueList* TextTrack::cues() {
  if (mode_ == TextTrackMode::Disabled) return nullptr;
  if (!cues_) cues_ = makeRef<TextTrackCueList>();
  return cues_.get();
}

TextTrackList::TextTrackList(HTMLMediaElement& owner) : owner_(&owner) {}

const ScriptWrappable* TextTrackList::wrapperOwner() const { return owner_; }
const ScriptWrappable* AudioTrackList::wrapperOwner() const { return owner_; }
const ScriptWrappable* VideoTrackList::wrapperOwner() const { return owner_; }

TextTrack* TextTrackList::getTrackById(const String& id) const {
  for (const auto& t : tracks_)
    if (t->id().view() == id.view()) return t.get();
  return nullptr;
}

namespace {
void queueTrackEvent(HTMLMediaElement& owner, TextTrackList& list, const char* type, TextTrack& track) {
  RefPtr<TextTrackList> listRef(&list);
  RefPtr<TextTrack> trackRef(&track);
  embedded::queueElementTask(owner, [listRef, trackRef, type]() {
    dom::TrackEvent::Init init;
    init.track = WrappableRef::of(trackRef.get());
    RefPtr<dom::TrackEvent> event = dom::TrackEvent::create(AtomicString(type), init);
    listRef->dispatchEvent(*event);
  });
}
}  // namespace

// HTML §4.8.11 "Text track model": adding a track queues `addtrack`.
void TextTrackList::add(const RefPtr<TextTrack>& track) {
  for (const auto& t : tracks_)
    if (t == track) return;
  tracks_.push_back(track);
  queueTrackEvent(*owner_, *this, "addtrack", *track);
}

void TextTrackList::remove(TextTrack& track) {
  for (auto it = tracks_.begin(); it != tracks_.end(); ++it)
    if (it->get() == &track) {
      RefPtr<TextTrack> keep = *it;
      tracks_.erase(it);
      queueTrackEvent(*owner_, *this, "removetrack", *keep);
      return;
    }
}

}  // namespace web::html
