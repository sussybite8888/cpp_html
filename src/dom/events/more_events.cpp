// Touch, TouchList, TouchEvent and the foreign-payload events of more_events.h. Owner: dom-event-interfaces.
#include "dom/events/more_events.h"

namespace web::dom {

Touch::Touch(const Init& init)
    : identifier_(init.identifier), target_(init.target), screenX_(init.screenX), screenY_(init.screenY), clientX_(init.clientX),
      clientY_(init.clientY), pageX_(init.pageX), pageY_(init.pageY), radiusX_(init.radiusX), radiusY_(init.radiusY),
      rotationAngle_(init.rotationAngle), force_(init.force) {}

void Touch::traceJS(JSTracer& tracer) const { tracer.trace(target_); }

TouchList::TouchList(const std::vector<RefPtr<Touch>>& touches) {
  for (const RefPtr<Touch>& t : touches)
    if (t) touches_.emplace_back(t);
}

void TouchList::traceJS(JSTracer& tracer) const {
  for (const auto& t : touches_) tracer.trace(t);
}

// Touch Events §5.4: a TouchEvent is never cancelable by default and builds one TouchList per sequence.
TouchEvent::TouchEvent(const AtomicString& type, const Init& init)
    : UIEvent(type, init), touches_(makeRef<TouchList>(init.touches)), targetTouches_(makeRef<TouchList>(init.targetTouches)),
      changedTouches_(makeRef<TouchList>(init.changedTouches)), mods_(init) {}

void TouchEvent::traceJS(JSTracer& tracer) const {
  UIEvent::traceJS(tracer);
  tracer.trace(touches_);
  tracer.trace(targetTouches_);
  tracer.trace(changedTouches_);
}

SecurityPolicyViolationEvent::SecurityPolicyViolationEvent(const AtomicString& type, const Init& init)
    : Event(type, [&] {
        EventInit e = init;
        e.bubbles = e.composed = true;  // CSP 3 §5.1 "report a violation" fires the event bubbling and composed
        return e;
      }()),
      init_(init) {}

void DragEvent::traceJS(JSTracer& tracer) const {
  MouseEvent::traceJS(tracer);
  tracer.trace(dataTransfer_);
}
void ClipboardEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(clipboardData_);
}
void FormDataEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(formData_);
}
void TrackEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(track_);
}
void CommandEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(source_);
}
void PageRevealEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(viewTransition_);
}

}  // namespace web::dom
