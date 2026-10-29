#include "html/elements/embedded/html_media_element.h"

#include <cmath>
#include <limits>

#include "base/string_utils.h"
#include "dom/execution_context.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/html_picture_source.h"

namespace web::html {

using namespace embedded;
using dom::QualifiedName;

namespace {
bool isTag(const dom::Node* n, const char* local) {
  return n && n->isElementNode() && static_cast<const dom::Element*>(n)->isHTMLElement() &&
         static_cast<const dom::Element*>(n)->localName() == AtomicString(local);
}
}  // namespace

HTMLMediaElement::HTMLMediaElement(dom::Document& document, const QualifiedName& name) : HTMLElement(document, name) {}
HTMLMediaElement::~HTMLMediaElement() = default;

String HTMLMediaElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLMediaElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }

String HTMLMediaElement::crossOrigin() const {
  const AtomicString& v = getAttribute(crossoriginAttr());
  if (v.isNull()) return String();
  return v.equalsIgnoringASCIICase(u"use-credentials") ? String("use-credentials") : String("anonymous");
}
void HTMLMediaElement::setCrossOrigin(const String& value) {
  if (value.isNull()) removeAttribute(crossoriginAttr());
  else setAttribute(crossoriginAttr(), AtomicString(value));
}

// HTML §4.8.11.? preload: none | metadata | auto; the empty string is auto; Chrome's missing/invalid default is metadata.
String HTMLMediaElement::preload() const {
  const AtomicString& v = getAttribute(preloadAttr());
  if (v.isNull()) return "metadata";
  if (v.isEmpty()) return "auto";
  return enumeratedValue(v, {"none", "metadata", "auto"}, "metadata", "metadata");
}
void HTMLMediaElement::setPreload(const String& value) { setAttribute(preloadAttr(), AtomicString(value)); }

String HTMLMediaElement::loading() const { return enumeratedValue(getAttribute(loadingAttr()), {"eager", "lazy"}, "eager", "eager"); }
void HTMLMediaElement::setLoading(const String& value) { setAttribute(loadingAttr(), AtomicString(value)); }

// HTML §4.8.11.? "canPlayType": every type is unknown to this engine, so the answer is always "".
CanPlayTypeResult HTMLMediaElement::canPlayType(const String&) const { return CanPlayTypeResult::Empty; }

// "official playback position": the default playback start position while readyState is HAVE_NOTHING.
double HTMLMediaElement::currentTime() const { return initialPlaybackPosition_; }
void HTMLMediaElement::setCurrentTime(double value) { initialPlaybackPosition_ = value; }
double HTMLMediaElement::duration() const { return std::numeric_limits<double>::quiet_NaN(); }

void HTMLMediaElement::setDefaultPlaybackRate(double value) {
  defaultPlaybackRate_ = value;
  queueMediaEvent(instance_, "ratechange");
}
void HTMLMediaElement::setPlaybackRate(double value) {
  playbackRate_ = value;
  queueMediaEvent(instance_, "ratechange");
}

// HTML §4.8.11.? volume: a value outside [0, 1] throws IndexSizeError; a change queues `volumechange`.
void HTMLMediaElement::setVolume(double value, ExceptionState& es) {
  if (!(value >= 0 && value <= 1)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The volume provided (" + String::number(value) + ") is outside the range [0, 1].");
    return;
  }
  if (volume_ != value) {
    volume_ = value;
    queueMediaEvent(instance_, "volumechange");
  }
}

AudioTrackList* HTMLMediaElement::audioTracks() {
  if (!audioTracks_) audioTracks_ = makeRef<AudioTrackList>(*this);
  return audioTracks_.get();
}
VideoTrackList* HTMLMediaElement::videoTracks() {
  if (!videoTracks_) videoTracks_ = makeRef<VideoTrackList>(*this);
  return videoTracks_.get();
}
TextTrackList* HTMLMediaElement::textTracks() {
  if (!textTracks_) {
    textTracks_ = makeRef<TextTrackList>(*this);
    for (dom::Node* child = firstChild(); child; child = child->nextSibling())
      if (isTag(child, "track")) textTracks_->add(static_cast<HTMLTrackElement*>(child)->track());
  }
  return textTracks_.get();
}

// HTML §4.8.11.? addTextTrack(): a new "disabled"-mode track that scripts own; Chrome starts it "hidden".
RefPtr<TextTrack> HTMLMediaElement::addTextTrack(TextTrackKind kind, const String& label, const String& language) {
  RefPtr<TextTrack> track = TextTrack::create(kind, label, language);
  track->setMode(TextTrackMode::Hidden);
  textTracks()->add(track);
  return track;
}

// --- event/task helpers -----------------------------------------------------------------------------------------

void HTMLMediaElement::queueMediaTask(uint64_t instance, std::function<void()> task) {
  RefPtr<HTMLMediaElement> self(this);
  ++pendingTasks_;
  document().eventLoop().postTask(
      TaskSource::Media,
      [self, instance, task = std::move(task)]() {
        --self->pendingTasks_;
        // The load algorithm aborts pending tasks of an earlier instance (HTML "media element load algorithm" step 2).
        if (instance == self->instance_ || instance == ~0ull) task();
        notifyPendingActivity(*self);
      },
      &document().taskGroup());
}

void HTMLMediaElement::queueMediaEvent(uint64_t instance, const char* type) {
  if (!document().hasHost()) return;
  RefPtr<HTMLMediaElement> self(this);
  queueMediaTask(instance, [self, type]() { fireSimpleEvent(*self, type); });
}

void HTMLMediaElement::rejectPendingPlayPromises(const String& message) {
  std::vector<RefPtr<Promise>> promises;
  promises.swap(pendingPlayPromises_);
  for (auto& p : promises) p->rejectWithDOMException(DOMExceptionCode::NotSupportedError, message);
}

// --- play()/pause() (HTML §4.8.12.? "play()") -----------------------------------------------------------------------

RefPtr<Promise> HTMLMediaElement::play() {
  RefPtr<Promise> promise = Promise::create();
  // Step 1-2 (error MEDIA_ERR_SRC_NOT_SUPPORTED) and Chrome: an element with nothing playable rejects at once.
  const bool hasSource = hasAttribute(srcAttr()) || [&] {
    for (dom::Node* c = firstChild(); c; c = c->nextSibling())
      if (isTag(c, "source")) return true;
    return false;
  }();
  if (error_ || !hasSource || networkState_ == kNoSource) {
    String message = networkState_ == kNoSource && !error_ ? String("Failed to load because no supported source was found.")
                                                           : String("The element has no supported sources.");
    RefPtr<HTMLMediaElement> self(this);
    document().eventLoop().queueMicrotask([promise, message]() { promise->rejectWithDOMException(DOMExceptionCode::NotSupportedError, message); });
    return promise;
  }
  // The resource selection algorithm is still running: the promise settles when it fails.
  pendingPlayPromises_.push_back(promise);
  return promise;
}

void HTMLMediaElement::pause() {}

// --- load algorithm (HTML §4.8.12.5 "media element load algorithm") ----------------------------------------------------

bool HTMLMediaElement::canLoad() const { return document().hasHost() && !document().isContextDestroyed() && isConnected(); }

void HTMLMediaElement::load() { loadAlgorithm(); }

void HTMLMediaElement::loadAlgorithm() {
  // Step 1-2: abort any running instance and its pending tasks.
  const uint64_t instance = ++instance_;
  // Steps 3-6: a media element that was loading or had loaded queues abort/emptied.
  if (networkState_ == kLoading || networkState_ == kIdle) queueMediaEvent(instance, "abort");
  if (networkState_ != kEmpty) {
    queueMediaEvent(instance, "emptied");
    networkState_ = kEmpty;
    rejectPendingPlayPromises("The play() request was interrupted by a new load request.");
  }
  // Step 7-9.
  playbackRate_ = defaultPlaybackRate_;
  error_ = nullptr;
  initialPlaybackPosition_ = 0;
  currentSrc_ = String::emptyString();
  waitingForSource_ = false;
  // Step 10: invoke the resource selection algorithm.
  networkState_ = kLoading;
  RefPtr<HTMLMediaElement> self(this);
  queueMediaTask(instance, [self, instance]() { self->resourceSelection(instance); });
}

// HTML §4.8.12.? "resource selection algorithm", with every fetch failing as an unsupported resource. The algorithm
// settles networkState and error synchronously and queues the events behind it (Blink schedules them), so a handler
// always observes the final state.
void HTMLMediaElement::resourceSelection(uint64_t instance) {
  const AtomicString& srcAttrValue = getAttribute(srcAttr());
  if (!srcAttrValue.isNull()) {
    // "attribute" mode.
    queueMediaEvent(instance, "loadstart");
    bool safetyCheck = false;
    if (!srcAttrValue.isEmpty()) {
      url::URL url = parseAttributeURL(document(), srcAttrValue.string());
      // Chrome rejects an unparsable URL and a file: media URL requested by a file: page before currentSrc is set
      // ("URL safety check").
      safetyCheck = !url.isValid() || (url.isFileURL() && document().url().isFileURL());
      if (!safetyCheck) currentSrc_ = url.toString();
    }
    failedWithAttribute(instance, safetyCheck);
    return;
  }
  // "children" mode: the first source child that is not rejected before fetching.
  std::vector<RefPtr<HTMLSourceElement>> candidates;
  for (dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (isTag(c, "source")) candidates.push_back(static_cast<HTMLSourceElement*>(c));
  if (candidates.empty()) {
    networkState_ = kEmpty;
    return;
  }
  queueMediaEvent(instance, "loadstart");
  for (const RefPtr<HTMLSourceElement>& candidate : candidates) {
    // The URL (when valid) becomes currentSrc before the fetch; unsupported types fail without one.
    const AtomicString& candidateSrc = candidate->getAttribute(srcAttr());
    if (!candidateSrc.isNull() && !candidateSrc.isEmpty()) {
      url::URL url = parseAttributeURL(document(), candidateSrc.string());
      if (url.isValid() && candidate->getAttribute(typeAttr()).isEmpty() && !(url.isFileURL() && document().url().isFileURL()))
        currentSrc_ = url.toString();
    }
    failedWithElement(instance, *candidate);
  }
  // "Waiting": no candidate is left; a later <source> insertion resumes the algorithm.
  networkState_ = kNoSource;
  waitingForSource_ = true;
  rejectPendingPlayPromises("Failed to load because no supported source was found.");
}

void HTMLMediaElement::failedWithElement(uint64_t instance, HTMLSourceElement& candidate) {
  RefPtr<HTMLSourceElement> source(&candidate);
  queueMediaTask(instance, [source]() { fireSimpleEvent(*source, "error"); });
}

// HTML "dedicated media source failure steps" for MEDIA_ERR_SRC_NOT_SUPPORTED (Chrome: the element's own error).
void HTMLMediaElement::failedWithAttribute(uint64_t instance, bool safetyCheck) {
  error_ = makeRef<MediaError>(MediaError::kSrcNotSupported, safetyCheck ? "MEDIA_ELEMENT_ERROR: Media load rejected by URL safety check"
                                                                          : "MEDIA_ELEMENT_ERROR: Format error");
  networkState_ = kNoSource;
  rejectPendingPlayPromises("The element has no supported sources.");
  queueMediaEvent(instance, "error");
}

void HTMLMediaElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  // HTML §4.8.12.? "If a src attribute of a media element is set or changed, the user agent must invoke the media
  // element load algorithm" (removal does not).
  if (mod.name.localName() == "src" && !mod.newValue.isNull() && canLoad()) loadAlgorithm();
}

void HTMLMediaElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (&insertionPoint == this) return;
  if (!isConnected() || networkState_ != kEmpty || !canLoad()) return;
  // Blink InsertedInto: an element with a src (or <source> children) and no resource starts the selection.
  bool has = hasAttribute(srcAttr());
  for (dom::Node* c = firstChild(); c && !has; c = c->nextSibling()) has = isTag(c, "source");
  if (has) loadAlgorithm();
}

void HTMLMediaElement::removedFrom(dom::ContainerNode& insertionPoint) { HTMLElement::removedFrom(insertionPoint); }

// HTML §4.8.12.? "If a source element is inserted as a child of a media element that has no src attribute and
// whose networkState has the value NETWORK_EMPTY, the user agent must invoke the media element's resource
// selection algorithm"; a waiting algorithm processes the new candidate.
void HTMLMediaElement::sourceChildInserted(HTMLSourceElement& source) {
  if (hasAttribute(srcAttr()) || !canLoad()) return;
  if (networkState_ == kEmpty) {
    loadAlgorithm();
    return;
  }
  if (networkState_ == kNoSource && waitingForSource_) {
    RefPtr<HTMLSourceElement> candidate(&source);
    RefPtr<HTMLMediaElement> self(this);
    const uint64_t instance = instance_;
    queueMediaTask(instance, [self, candidate, instance]() { self->failedWithElement(instance, *candidate); });
  }
}

void HTMLMediaElement::trackChildInserted(HTMLTrackElement& track) {
  if (textTracks_) textTracks_->add(track.track());
}
void HTMLMediaElement::trackChildRemoved(HTMLTrackElement& track) {
  if (textTracks_) textTracks_->remove(*track.track());
}

// --- HTMLVideoElement -----------------------------------------------------------------------------------------------------

HTMLVideoElement::HTMLVideoElement(dom::Document& document, const QualifiedName& name) : HTMLMediaElement(document, name) {}

HTMLVideoElement::~HTMLVideoElement() {
  if (posterResource_) posterResource_->removeObserver(this);
}

String HTMLVideoElement::poster() const { return reflectedURL(*this, posterAttr()); }
void HTMLVideoElement::setPoster(const String& value) { setAttribute(posterAttr(), AtomicString(value)); }

RefPtr<gfx::Image> HTMLVideoElement::posterImage() const {
  return posterResource_ && posterResource_->isLoaded() ? posterResource_->image() : nullptr;
}

// HTML §4.8.12.? "poster frame": fetched when the poster attribute is set to a non-empty URL.
void HTMLVideoElement::updatePoster() {
  if (posterResource_) {
    posterResource_->removeObserver(this);
    if (posterResource_->isLoading()) posterResource_->cancel();
    posterResource_ = nullptr;
    posterDelay_ = nullptr;
  }
  const AtomicString& value = getAttribute(posterAttr());
  if (value.isNull() || value.isEmpty() || !document().hasHost() || document().isContextDestroyed()) return;
  url::URL url = parseAttributeURL(document(), value.string());
  if (!url.isValid()) return;
  loader::ResourceRequest rr;
  rr.url = url;
  rr.type = loader::ResourceType::Image;
  rr.origin = document().origin();
  rr.referrer = document().url();
  rr.referrerPolicy = referrerPolicyOf(getAttribute(referrerpolicyAttr()));
  posterDelay_ = makeRef<LoadDelay>(document());
  posterResource_ = loader::ImageResource::fetch(document().fetcher(), rr, 1.0f);
  posterResource_->addObserver(this);
}

void HTMLVideoElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLMediaElement::attributeChanged(mod);
  if (mod.name.namespaceURI().isNull() && mod.name.localName() == "poster") {
    if (mod.reason == dom::AttributeModification::Reason::Directly) updatePoster();
  }
}

void HTMLVideoElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLMediaElement::insertedInto(insertionPoint);
  if (&insertionPoint != this && !posterResource_ && hasAttribute(posterAttr())) updatePoster();
}

bool HTMLVideoElement::isPresentationAttribute(const QualifiedName& name) const {
  return name.localName() == "width" || name.localName() == "height";
}

void HTMLVideoElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLMediaElement::collectPresentationalHints(out);
  const AtomicString& width = getAttribute(widthAttr());
  const AtomicString& height = getAttribute(heightAttr());
  if (!width.isNull()) out.addDimension("width", width);
  if (!height.isNull()) out.addDimension("height", height);
}

void HTMLVideoElement::imageChanged(loader::ImageResource&) {
  setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  document().setNeedsLayout();
  if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
}
void HTMLVideoElement::imageNotifyFinished(loader::ImageResource& r) {
  posterDelay_ = nullptr;
  imageChanged(r);
}
void HTMLVideoElement::imageLoadFailed(loader::ImageResource&) { posterDelay_ = nullptr; }

// --- HTMLAudioElement -------------------------------------------------------------------------------------------------------

// HTML §4.8.12.? "new Audio(src)": an audio element with preload=auto and the src attribute when given.
RefPtr<HTMLAudioElement> HTMLAudioElement::createAudio(dom::ExecutionContext& context, const String& src, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  if (!document) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document is not available.");
    return nullptr;
  }
  RefPtr<dom::Element> element = document->createElement(QualifiedName::html(AtomicString("audio")), false);
  auto* audio = static_cast<HTMLAudioElement*>(element.get());
  audio->setAttribute(preloadAttr(), AtomicString("auto"));
  if (!src.isNull()) audio->setAttribute(srcAttr(), AtomicString(src));
  return RefPtr<HTMLAudioElement>(audio);
}

// --- HTMLTrackElement ---------------------------------------------------------------------------------------------------------

// HTML §4.8.11.? kind: subtitles (missing default), captions, descriptions, chapters, metadata (invalid default).
String HTMLTrackElement::kind() const { return enumeratedValue(getAttribute(kindAttr()), {"subtitles", "captions", "descriptions", "chapters", "metadata"}, "subtitles", "metadata"); }
void HTMLTrackElement::setKind(const String& value) { setAttribute(kindAttr(), AtomicString(value)); }
String HTMLTrackElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLTrackElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }

namespace {
TextTrackKind kindFromString(const String& kind) {
  if (kind == "captions") return TextTrackKind::Captions;
  if (kind == "descriptions") return TextTrackKind::Descriptions;
  if (kind == "chapters") return TextTrackKind::Chapters;
  if (kind == "metadata") return TextTrackKind::Metadata;
  return TextTrackKind::Subtitles;
}
}  // namespace

RefPtr<TextTrack> HTMLTrackElement::track() {
  if (!track_) {
    track_ = TextTrack::create(kindFromString(kind()), getAttribute(labelAttr()).string().isNull() ? String::emptyString() : getAttribute(labelAttr()).string(),
                               getAttribute(srclangAttr()).string().isNull() ? String::emptyString() : getAttribute(srclangAttr()).string());
  }
  return track_;
}

void HTMLTrackElement::syncTrack() {
  if (!track_) return;
  const String label = getAttribute(labelAttr()).isNull() ? String::emptyString() : getAttribute(labelAttr()).string();
  const String lang = getAttribute(srclangAttr()).isNull() ? String::emptyString() : getAttribute(srclangAttr()).string();
  track_->update(kindFromString(kind()), label, lang);
}

void HTMLTrackElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (mod.name.namespaceURI().isNull()) syncTrack();
}

void HTMLTrackElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  dom::Element* parent = parentElement();
  if (parent && &insertionPoint == parent && parent->isHTMLElement() && static_cast<HTMLElement*>(parent)->isMediaElement())
    static_cast<HTMLMediaElement*>(parent)->trackChildInserted(*this);
}

void HTMLTrackElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (insertionPoint.isElementNode() && static_cast<dom::Element&>(insertionPoint).isHTMLElement() &&
      static_cast<HTMLElement&>(insertionPoint).isMediaElement() && !parentElement())
    static_cast<HTMLMediaElement&>(insertionPoint).trackChildRemoved(*this);
}

}  // namespace web::html
