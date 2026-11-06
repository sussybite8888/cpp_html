// Event interfaces beyond ui_events.h: DragEvent, ClipboardEvent, TouchEvent with Touch and TouchList, FormDataEvent,
// SecurityPolicyViolationEvent, TrackEvent, CommandEvent, ContentVisibilityAutoStateChangeEvent, PageRevealEvent.
//
// Payloads that belong to other modules (DataTransfer, FormData, TextTrack, ViewTransition) are carried as
// ForeignRef: the dom module does not depend on them, the wrapper stays alive, and the owning module casts back.
#pragma once

#include <optional>
#include <vector>

#include "dom/element.h"
#include "dom/events/event_support.h"
#include "dom/events/ui_events.h"

namespace web::dom {

// Touch Events §4.1 (constructible only: `new Touch(init)` and the lists TouchEvent builds).
class Touch final : public RefCounted<Touch>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init {
    int identifier = 0;               // required
    EventTarget* target = nullptr;    // required
    double clientX = 0, clientY = 0, screenX = 0, screenY = 0, pageX = 0, pageY = 0;
    double radiusX = 0, radiusY = 0;
    float rotationAngle = 0, force = 0;
  };
  explicit Touch(const Init& init);
  static RefPtr<Touch> create(const Init& init) { return makeRef<Touch>(init); }
  int identifier() const { return identifier_; }
  EventTarget* target() const { return target_.get(); }
  double screenX() const { return screenX_; }
  double screenY() const { return screenY_; }
  double clientX() const { return clientX_; }
  double clientY() const { return clientY_; }
  double pageX() const { return pageX_; }
  double pageY() const { return pageY_; }
  double radiusX() const { return radiusX_; }
  double radiusY() const { return radiusY_; }
  float rotationAngle() const { return rotationAngle_; }
  float force() const { return force_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  int identifier_;
  WrapperRef<EventTarget> target_;
  double screenX_, screenY_, clientX_, clientY_, pageX_, pageY_, radiusX_, radiusY_;
  float rotationAngle_, force_;
};

class TouchList final : public RefCounted<TouchList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit TouchList(const std::vector<RefPtr<Touch>>& touches);
  unsigned length() const { return static_cast<unsigned>(touches_.size()); }
  Touch* item(unsigned index) const { return index < touches_.size() ? touches_[index].get() : nullptr; }
  Touch* indexedGetter(unsigned index) const { return item(index); }
  void traceJS(JSTracer& tracer) const override;

 private:
  std::vector<WrapperRef<Touch>> touches_;
};

class TouchEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventModifierInit {
    std::vector<RefPtr<Touch>> touches, targetTouches, changedTouches;
  };
  TouchEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(TouchEvent)
  const char* interfaceName() const override { return "TouchEvent"; }
  TouchList* touches() const { return touches_.get(); }
  TouchList* targetTouches() const { return targetTouches_.get(); }
  TouchList* changedTouches() const { return changedTouches_.get(); }
  bool ctrlKey() const { return mods_.ctrlKey; }
  bool shiftKey() const { return mods_.shiftKey; }
  bool altKey() const { return mods_.altKey; }
  bool metaKey() const { return mods_.metaKey; }
  // touch-events.idl declares `getter boolean getModifierState(DOMString keyArg)` (an IDL quirk: a named getter with
  // no supported names). UI Events key-values §3.7.2 decides the answer.
  bool getModifierState(const String& key) const { return mods_.test(key.view()); }
  std::vector<String> supportedPropertyNames() const { return {}; }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<TouchList> touches_, targetTouches_, changedTouches_;
  ModifierState mods_;
};

// HTML Drag and Drop §6.10.6: the DataTransfer object is owned by the browser module and carried opaquely.
class DragEvent final : public MouseEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : MouseEvent::Init {
    WrappableRef dataTransfer;
  };
  DragEvent(const AtomicString& type, const Init& init) : MouseEvent(type, init), dataTransfer_(init.dataTransfer) {}
  DOM_EVENT_CREATE(DragEvent)
  const char* interfaceName() const override { return "DragEvent"; }
  ScriptWrappable* dataTransfer() const { return dataTransfer_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ForeignRef dataTransfer_;
};

class ClipboardEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    WrappableRef clipboardData;
  };
  ClipboardEvent(const AtomicString& type, const Init& init) : Event(type, init), clipboardData_(init.clipboardData) {}
  DOM_EVENT_CREATE(ClipboardEvent)
  const char* interfaceName() const override { return "ClipboardEvent"; }
  ScriptWrappable* clipboardData() const { return clipboardData_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ForeignRef clipboardData_;
};

// HTML §4.10.21.6 (the entry list is the webapi FormData).
class FormDataEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    WrappableRef formData;  // required
  };
  FormDataEvent(const AtomicString& type, const Init& init) : Event(type, init), formData_(init.formData) {}
  DOM_EVENT_CREATE(FormDataEvent)
  const char* interfaceName() const override { return "FormDataEvent"; }
  ScriptWrappable* formData() const { return formData_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ForeignRef formData_;
};

// CSP 3 §5.1. Per the spec's firing algorithm and Chrome the constructor forces bubbles and composed to true.
class SecurityPolicyViolationEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Disposition { Enforce, Report };
  struct Init : EventInit {
    String documentURI = String::emptyString(), referrer = String::emptyString(), blockedURI = String::emptyString(),
           violatedDirective = String::emptyString(), effectiveDirective = String::emptyString(),
           originalPolicy = String::emptyString(), sourceFile = String::emptyString(), sample = String::emptyString();
    Disposition disposition = Disposition::Enforce;
    unsigned short statusCode = 0;
    unsigned lineNumber = 0, columnNumber = 0;
  };
  SecurityPolicyViolationEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(SecurityPolicyViolationEvent)
  const char* interfaceName() const override { return "SecurityPolicyViolationEvent"; }
  const String& documentURI() const { return init_.documentURI; }
  const String& referrer() const { return init_.referrer; }
  const String& blockedURI() const { return init_.blockedURI; }
  const String& violatedDirective() const { return init_.violatedDirective; }
  const String& effectiveDirective() const { return init_.effectiveDirective; }
  const String& originalPolicy() const { return init_.originalPolicy; }
  const String& sourceFile() const { return init_.sourceFile; }
  const String& sample() const { return init_.sample; }
  Disposition dispositionValue() const { return init_.disposition; }
  String disposition() const { return init_.disposition == Disposition::Report ? "report" : "enforce"; }
  unsigned short statusCode() const { return init_.statusCode; }
  unsigned lineNumber() const { return init_.lineNumber; }
  unsigned columnNumber() const { return init_.columnNumber; }

 private:
  Init init_;
};

class TrackEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    WrappableRef track;  // VideoTrack, AudioTrack, TextTrack or null
  };
  TrackEvent(const AtomicString& type, const Init& init) : Event(type, init), track_(init.track) {}
  DOM_EVENT_CREATE(TrackEvent)
  const char* interfaceName() const override { return "TrackEvent"; }
  ScriptWrappable* track() const { return track_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ForeignRef track_;
};

// HTML §6.12 invoker commands.
class CommandEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    Element* source = nullptr;
    String command = String::emptyString();
  };
  CommandEvent(const AtomicString& type, const Init& init) : Event(type, init), source_(init.source), command_(init.command) {}
  DOM_EVENT_CREATE(CommandEvent)
  const char* interfaceName() const override { return "CommandEvent"; }
  Element* source() const { return source_.get(); }
  const String& command() const { return command_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<Element> source_;
  String command_;
};

// CSS Containment 3 §6.
class ContentVisibilityAutoStateChangeEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    bool skipped = false;
  };
  ContentVisibilityAutoStateChangeEvent(const AtomicString& type, const Init& init) : Event(type, init), skipped_(init.skipped) {}
  DOM_EVENT_CREATE(ContentVisibilityAutoStateChangeEvent)
  const char* interfaceName() const override { return "ContentVisibilityAutoStateChangeEvent"; }
  bool skipped() const { return skipped_; }

 private:
  bool skipped_;
};

// HTML §7.4.2 pagereveal.
class PageRevealEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    WrappableRef viewTransition;
  };
  PageRevealEvent(const AtomicString& type, const Init& init) : Event(type, init), viewTransition_(init.viewTransition) {}
  DOM_EVENT_CREATE(PageRevealEvent)
  const char* interfaceName() const override { return "PageRevealEvent"; }
  ScriptWrappable* viewTransition() const { return viewTransition_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ForeignRef viewTransition_;
};

}  // namespace web::dom
