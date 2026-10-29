// HTMLMediaElement, HTMLVideoElement, HTMLAudioElement and HTMLTrackElement (HTML §4.8.11 - §4.8.12). This engine has
// no media decoders: the DOM is complete (attributes, networkState/readyState, events, the resource selection
// algorithm over src and <source> children, tracks), but every resource fails the way Chrome fails an unsupported
// one: canPlayType() returns "", play() rejects with NotSupportedError, readyState stays HAVE_NOTHING, and the
// element gets error MEDIA_ERR_SRC_NOT_SUPPORTED (or its <source> children get `error` events).
#pragma once

#include <optional>
#include <vector>

#include "base/promise.h"
#include "gfx/image.h"
#include "html/elements/embedded/media_tracks.h"
#include "html/elements/html_element.h"
#include "loader/image_resource.h"

namespace web::dom {
class ExecutionContext;
}

namespace web::html {

class HTMLSourceElement;
class HTMLTrackElement;
class LoadDelay;

// HTML §4.8.12.? CanPlayTypeResult.
enum class CanPlayTypeResult : uint8_t { Empty, Maybe, Probably };

class HTMLMediaElement : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~HTMLMediaElement() override;

  // --- IDL -----------------------------------------------------------------------------------------------------
  RefPtr<MediaError> error() const { return error_; }
  String src() const;
  void setSrc(const String& value);
  String currentSrc() const { return currentSrc_; }
  String crossOrigin() const;
  void setCrossOrigin(const String& value);
  uint16_t networkState() const { return networkState_; }
  String preload() const;
  void setPreload(const String& value);
  RefPtr<TimeRanges> buffered() const { return makeRef<TimeRanges>(); }
  void load();
  CanPlayTypeResult canPlayType(const String& type) const;
  uint16_t readyState() const { return 0; }  // HAVE_NOTHING
  bool seeking() const { return false; }
  double currentTime() const;
  void setCurrentTime(double value);
  void fastSeek(double value) { setCurrentTime(value); }
  double duration() const;
  bool paused() const { return true; }
  double defaultPlaybackRate() const { return defaultPlaybackRate_; }
  void setDefaultPlaybackRate(double value);
  double playbackRate() const { return playbackRate_; }
  void setPlaybackRate(double value);
  bool preservesPitch() const { return preservesPitch_; }
  void setPreservesPitch(bool value) { preservesPitch_ = value; }
  RefPtr<TimeRanges> played() const { return makeRef<TimeRanges>(); }
  RefPtr<TimeRanges> seekable() const { return makeRef<TimeRanges>(); }
  bool ended() const { return false; }
  RefPtr<Promise> play();
  void pause();
  double volume() const { return volume_; }
  void setVolume(double value, ExceptionState& es);
  bool muted() const { return muted_; }
  void setMuted(bool value) { muted_ = value; }
  String loading() const;
  void setLoading(const String& value);
  AudioTrackList* audioTracks();
  VideoTrackList* videoTracks();
  TextTrackList* textTracks();
  RefPtr<TextTrack> addTextTrack(TextTrackKind kind, const String& label, const String& language);

  // --- element plumbing ------------------------------------------------------------------------------------------
  bool isMediaElement() const override { return true; }
  bool isInteractiveContent() const override { return hasAttribute(dom::QualifiedName::attribute(AtomicString("controls"))); }
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return pendingTasks_ > 0; }
  // <source> and <track> children.
  void sourceChildInserted(HTMLSourceElement& source);
  void trackChildInserted(HTMLTrackElement& track);
  void trackChildRemoved(HTMLTrackElement& track);

 protected:
  HTMLMediaElement(dom::Document& document, const dom::QualifiedName& name);

 private:
  enum NetworkState : uint16_t { kEmpty = 0, kIdle = 1, kLoading = 2, kNoSource = 3 };
  bool canLoad() const;
  void loadAlgorithm();
  void resourceSelection(uint64_t instance);
  void failedWithElement(uint64_t instance, HTMLSourceElement& candidate);
  void failedWithAttribute(uint64_t instance, bool safetyCheck);
  void queueMediaTask(uint64_t instance, std::function<void()> task);
  void queueMediaEvent(uint64_t instance, const char* type);
  void rejectPendingPlayPromises(const String& message);

  RefPtr<MediaError> error_;
  String currentSrc_;
  uint16_t networkState_ = kEmpty;
  uint64_t instance_ = 0;
  double defaultPlaybackRate_ = 1, playbackRate_ = 1, volume_ = 1;
  double initialPlaybackPosition_ = 0;
  bool preservesPitch_ = true, muted_ = false, waitingForSource_ = false;
  uint32_t pendingTasks_ = 0;
  std::vector<RefPtr<Promise>> pendingPlayPromises_;
  RefPtr<AudioTrackList> audioTracks_;
  RefPtr<VideoTrackList> videoTracks_;
  RefPtr<TextTrackList> textTracks_;
};

class HTMLVideoElement final : public HTMLMediaElement, private loader::ImageResourceObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLVideoElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLVideoElement() override;
  uint32_t videoWidth() const { return 0; }
  uint32_t videoHeight() const { return 0; }
  String poster() const;
  void setPoster(const String& value);
  // The loaded poster frame (null while loading or on failure), painted while no video data is available.
  RefPtr<gfx::Image> posterImage() const;
  bool isReplacedElement() const override { return true; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  void imageChanged(loader::ImageResource&) override;
  void imageNotifyFinished(loader::ImageResource&) override;
  void imageLoadFailed(loader::ImageResource&) override;
  void updatePoster();
  RefPtr<loader::ImageResource> posterResource_;
  RefPtr<LoadDelay> posterDelay_;
};

class HTMLAudioElement final : public HTMLMediaElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLAudioElement(dom::Document& document, const dom::QualifiedName& name) : HTMLMediaElement(document, name) {}
  // Legacy factory function `Audio(src)` (HTML §4.8.12.? "new Audio()").
  static RefPtr<HTMLAudioElement> createAudio(dom::ExecutionContext& context, const String& src, ExceptionState& es);
  bool isReplacedElement() const override { return hasAttribute(dom::QualifiedName::attribute(AtomicString("controls"))); }
};

class HTMLTrackElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTrackElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  String kind() const;
  void setKind(const String& value);
  String src() const;
  void setSrc(const String& value);
  uint16_t readyState() const { return 0; }  // NONE: track resources are never loaded
  RefPtr<TextTrack> track();
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  bool mayHavePendingActivity() const override { return false; }

 private:
  void syncTrack();
  RefPtr<TextTrack> track_;
};

}  // namespace web::html
