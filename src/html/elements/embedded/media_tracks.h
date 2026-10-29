// Media element helper objects (HTML §4.8.11): MediaError, TimeRanges, and the track objects and lists (TextTrack,
// TextTrackList, AudioTrackList, VideoTrackList). No media can be decoded here, so the ranges are always empty and the
// audio/video lists never gain tracks; text tracks come from <track> children and addTextTrack().
#pragma once

#include <map>
#include <vector>

#include "base/script_wrappable.h"
#include "dom/event_target.h"

namespace web::html {

class HTMLMediaElement;

// HTML §4.8.11.? MediaError.
class MediaError final : public RefCounted<MediaError>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum : uint16_t { kAborted = 1, kNetwork = 2, kDecode = 3, kSrcNotSupported = 4 };
  MediaError(uint16_t code, const String& message) : code_(code), message_(message) {}
  uint16_t code() const { return code_; }
  String message() const { return message_; }

 private:
  uint16_t code_;
  String message_;
};

// HTML §4.8.11.? TimeRanges (normalized ranges; empty for every attribute of this engine's media elements).
class TimeRanges final : public RefCounted<TimeRanges>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TimeRanges() = default;
  uint32_t length() const { return static_cast<uint32_t>(ranges_.size()); }
  double start(uint32_t index, ExceptionState& es) const;
  double end(uint32_t index, ExceptionState& es) const;

 private:
  std::vector<std::pair<double, double>> ranges_;
};

// An EventTarget whose `on<type>` event handler IDL attributes are stored like HTMLElement's (a listener registered
// when set), shared by the track objects.
class MediaEventTarget : public dom::EventTarget {
 public:
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  void traceJS(JSTracer& tracer) const override;

 private:
  std::map<AtomicString, RefPtr<dom::EventListener>> handlers_;
};

class TextTrack;

// HTML §4.8.11.? TextTrackCue / TextTrackCueList. Cues are created by VTTCue (WebVTT), which this engine does not
// have, so no cue ever exists and every list is empty.
class TextTrackCue : public MediaEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TextTrack* track() const { return nullptr; }
  String id() const { return String::emptyString(); }
  void setId(const String&) {}
  double startTime() const { return 0; }
  void setStartTime(double) {}
  double endTime() const { return 0; }
  void setEndTime(double) {}
  bool pauseOnExit() const { return false; }
  void setPauseOnExit(bool) {}
  dom::EventListener* onenter() { return attributeEventHandler(AtomicString("enter")); }
  void setOnenter(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("enter"), std::move(l)); }
  dom::EventListener* onexit() { return attributeEventHandler(AtomicString("exit")); }
  void setOnexit(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("exit"), std::move(l)); }
};

class TextTrackCueList final : public RefCounted<TextTrackCueList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  uint32_t length() const { return 0; }
  TextTrackCue* item(uint32_t) const { return nullptr; }
  TextTrackCue* getCueById(const String&) const { return nullptr; }
};

enum class TextTrackKind : uint8_t { Subtitles, Captions, Descriptions, Chapters, Metadata };
enum class TextTrackMode : uint8_t { Disabled, Hidden, Showing };
const char* textTrackKindName(TextTrackKind kind);

// HTML §4.8.11.? TextTrack.
class TextTrack final : public MediaEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TextTrack> create(TextTrackKind kind, const String& label, const String& language) {
    return adoptRef(new TextTrack(kind, label, language));
  }
  TextTrackKind kind() const { return kind_; }
  String label() const { return label_; }
  String language() const { return language_; }
  String id() const { return id_.isNull() ? String::emptyString() : id_; }
  String inBandMetadataTrackDispatchType() const { return String::emptyString(); }
  TextTrackMode mode() const { return mode_; }
  void setMode(TextTrackMode mode) { mode_ = mode; }
  // HTML "text track cues": null while the mode is "disabled", an (always empty) list otherwise.
  TextTrackCueList* cues();
  TextTrackCueList* activeCues() { return cues(); }
  void addCue(TextTrackCue&) {}
  void removeCue(TextTrackCue&) {}
  dom::EventListener* oncuechange() { return attributeEventHandler(AtomicString("cuechange")); }
  void setOncuechange(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("cuechange"), std::move(l)); }
  // Used by <track>: the element's attributes feed the track.
  void update(TextTrackKind kind, const String& label, const String& language) {
    kind_ = kind;
    label_ = label;
    language_ = language;
  }
  
 private:
  TextTrack(TextTrackKind kind, const String& label, const String& language) : kind_(kind), label_(label), language_(language) {}
  TextTrackKind kind_;
  String label_, language_, id_;
  TextTrackMode mode_ = TextTrackMode::Disabled;
  RefPtr<TextTrackCueList> cues_;
};

// HTML §4.8.11.? TextTrackList.
class TextTrackList final : public MediaEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit TextTrackList(HTMLMediaElement& owner);
  uint32_t length() const { return static_cast<uint32_t>(tracks_.size()); }
  TextTrack* item(uint32_t index) const { return index < tracks_.size() ? tracks_[index].get() : nullptr; }
  TextTrack* getTrackById(const String& id) const;
  // HTML "add a text track" / "remove a text track": queue addtrack/removetrack TrackEvents.
  void add(const RefPtr<TextTrack>& track);
  void remove(TextTrack& track);
  dom::EventListener* onchange() { return attributeEventHandler(AtomicString("change")); }
  void setOnchange(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("change"), std::move(l)); }
  dom::EventListener* onaddtrack() { return attributeEventHandler(AtomicString("addtrack")); }
  void setOnaddtrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("addtrack"), std::move(l)); }
  dom::EventListener* onremovetrack() { return attributeEventHandler(AtomicString("removetrack")); }
  void setOnremovetrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("removetrack"), std::move(l)); }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  HTMLMediaElement* owner_;
  std::vector<RefPtr<TextTrack>> tracks_;
};

// AudioTrack / VideoTrack: part of the IDL surface only; no media is ever loaded, so none is ever created.
class AudioTrack final : public RefCounted<AudioTrack>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String id() const { return String::emptyString(); }
  String kind() const { return String::emptyString(); }
  String label() const { return String::emptyString(); }
  String language() const { return String::emptyString(); }
  bool enabled() const { return enabled_; }
  void setEnabled(bool v) { enabled_ = v; }

 private:
  bool enabled_ = false;
};

class VideoTrack final : public RefCounted<VideoTrack>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String id() const { return String::emptyString(); }
  String kind() const { return String::emptyString(); }
  String label() const { return String::emptyString(); }
  String language() const { return String::emptyString(); }
  bool selected() const { return selected_; }
  void setSelected(bool v) { selected_ = v; }

 private:
  bool selected_ = false;
};

// AudioTrackList / VideoTrackList: always empty (no media is ever loaded).
class AudioTrackList final : public MediaEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit AudioTrackList(HTMLMediaElement& owner) : owner_(&owner) {}
  uint32_t length() const { return 0; }
  AudioTrack* item(uint32_t) const { return nullptr; }
  AudioTrack* getTrackById(const String&) const { return nullptr; }
  dom::EventListener* onchange() { return attributeEventHandler(AtomicString("change")); }
  void setOnchange(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("change"), std::move(l)); }
  dom::EventListener* onaddtrack() { return attributeEventHandler(AtomicString("addtrack")); }
  void setOnaddtrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("addtrack"), std::move(l)); }
  dom::EventListener* onremovetrack() { return attributeEventHandler(AtomicString("removetrack")); }
  void setOnremovetrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("removetrack"), std::move(l)); }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  HTMLMediaElement* owner_;
};

class VideoTrackList final : public MediaEventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit VideoTrackList(HTMLMediaElement& owner) : owner_(&owner) {}
  uint32_t length() const { return 0; }
  VideoTrack* item(uint32_t) const { return nullptr; }
  VideoTrack* getTrackById(const String&) const { return nullptr; }
  int32_t selectedIndex() const { return -1; }
  dom::EventListener* onchange() { return attributeEventHandler(AtomicString("change")); }
  void setOnchange(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("change"), std::move(l)); }
  dom::EventListener* onaddtrack() { return attributeEventHandler(AtomicString("addtrack")); }
  void setOnaddtrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("addtrack"), std::move(l)); }
  dom::EventListener* onremovetrack() { return attributeEventHandler(AtomicString("removetrack")); }
  void setOnremovetrack(RefPtr<dom::EventListener> l) { setAttributeEventHandler(AtomicString("removetrack"), std::move(l)); }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  HTMLMediaElement* owner_;
};

}  // namespace web::html
