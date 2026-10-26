// UI event classes (UI Events, Pointer Events 3, HTML) and the simple data events of ui_events.h.
// Owner: dom-event-interfaces.
#include "dom/events/ui_events.h"

#include <cmath>
#include <limits>

namespace web::dom {

namespace {
MouseEvent::OffsetResolver g_offsetResolver = nullptr;

constexpr double kPi = 3.14159265358979323846;

// IDL `long` from a double the way the legacy wheel members need it: saturating, NaN to 0.
int saturatingInt(double v) {
  if (!(v == v)) return 0;
  if (v >= std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
  if (v <= std::numeric_limits<int>::min()) return std::numeric_limits<int>::min();
  return static_cast<int>(v);
}
}  // namespace

// --- modifiers -------------------------------------------------------------------------------------------

// UI Events key-values §3.7.2 getModifierState(): the argument is compared case-sensitively with the modifier key
// values; everything else (including an unknown or empty name) is false.
bool ModifierState::test(StringView key) const {
  struct Entry {
    const char16_t* name;
    bool ModifierState::*flag;
  };
  static const Entry kTable[] = {
      {u"Control", &ModifierState::ctrlKey},        {u"Shift", &ModifierState::shiftKey},
      {u"Alt", &ModifierState::altKey},             {u"Meta", &ModifierState::metaKey},
      {u"AltGraph", &ModifierState::modifierAltGraph}, {u"CapsLock", &ModifierState::modifierCapsLock},
      {u"Fn", &ModifierState::modifierFn},          {u"FnLock", &ModifierState::modifierFnLock},
      {u"Hyper", &ModifierState::modifierHyper},    {u"NumLock", &ModifierState::modifierNumLock},
      {u"OS", &ModifierState::modifierOS},          {u"ScrollLock", &ModifierState::modifierScrollLock},
      {u"Super", &ModifierState::modifierSuper},    {u"Symbol", &ModifierState::modifierSymbol},
      {u"SymbolLock", &ModifierState::modifierSymbolLock},
  };
  for (const Entry& e : kTable)
    if (key == e.name) return this->*e.flag;
  return false;
}

// --- UIEvent ---------------------------------------------------------------------------------------------

void UIEvent::initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail) {
  if (dispatchFlag()) return;
  initEvent(type, bubbles, cancelable);
  view_ = view;
  detail_ = detail;
}

void UIEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(view_);
}

// --- MouseEvent ------------------------------------------------------------------------------------------

MouseEvent::MouseEvent(const AtomicString& type, const Init& init)
    : UIEvent(type, init), screenX_(init.screenX), screenY_(init.screenY), clientX_(init.clientX), clientY_(init.clientY),
      movementX_(init.movementX), movementY_(init.movementY), mods_(init), button_(init.button), buttons_(init.buttons),
      relatedTarget_(init.relatedTarget) {}

double MouseEvent::pageX() const { return clientX_ + pageOffsetX_; }
double MouseEvent::pageY() const { return clientY_ + pageOffsetY_; }
double MouseEvent::offsetX() const { return g_offsetResolver ? g_offsetResolver(*this).first : pageX(); }
double MouseEvent::offsetY() const { return g_offsetResolver ? g_offsetResolver(*this).second : pageY(); }
void MouseEvent::setOffsetResolver(OffsetResolver r) { g_offsetResolver = r; }

EventTarget* MouseEvent::fromElement() const {
  StringView t = type().view();
  return (t == u"mouseover" || t == u"mouseenter") ? relatedTarget() : target();
}

EventTarget* MouseEvent::toElement() const {
  StringView t = type().view();
  return (t == u"mouseout" || t == u"mouseleave") ? relatedTarget() : target();
}

void MouseEvent::initMouseEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail, double sx, double sy,
                                double cx, double cy, bool ctrl, bool alt, bool shift, bool meta, short button, EventTarget* related) {
  if (dispatchFlag()) return;
  initUIEvent(type, bubbles, cancelable, view, detail);
  screenX_ = sx;
  screenY_ = sy;
  clientX_ = cx;
  clientY_ = cy;
  mods_.ctrlKey = ctrl;
  mods_.altKey = alt;
  mods_.shiftKey = shift;
  mods_.metaKey = meta;
  button_ = button;
  relatedTarget_ = related;
}

void MouseEvent::traceJS(JSTracer& tracer) const {
  UIEvent::traceJS(tracer);
  tracer.trace(relatedTarget_);
}

// --- PointerEvent ----------------------------------------------------------------------------------------

// Pointer Events 3 Appendix "Converting between tiltX/tiltY and altitudeAngle/azimuthAngle".
void PointerEvent::tiltToSpherical(int tiltX, int tiltY, double& altitude, double& azimuth) {
  if (tiltX == 0 && tiltY == 0) {
    altitude = kPi / 2;
    azimuth = 0;
    return;
  }
  if (std::abs(tiltX) >= 90 || std::abs(tiltY) >= 90) {  // tan() is undefined: the pen lies flat on the surface
    altitude = 0;
    azimuth = std::atan2(static_cast<double>(tiltY), static_cast<double>(tiltX));
    if (azimuth < 0) azimuth += 2 * kPi;
    return;
  }
  double tanX = std::tan(tiltX * kPi / 180), tanY = std::tan(tiltY * kPi / 180);
  azimuth = std::atan2(tanY, tanX);
  if (azimuth < 0) azimuth += 2 * kPi;
  altitude = std::atan2(1.0, std::sqrt(tanX * tanX + tanY * tanY));
}

void PointerEvent::sphericalToTilt(double altitude, double azimuth, int& tiltX, int& tiltY) {
  if (!std::isfinite(altitude) || !std::isfinite(azimuth)) {
    tiltX = tiltY = 0;
    return;
  }
  double c = std::cos(azimuth), s = std::sin(azimuth);
  if (altitude < 1e-9) {  // flat on the surface
    tiltX = std::abs(c) < 1e-9 ? 0 : (c > 0 ? 90 : -90);
    tiltY = std::abs(s) < 1e-9 ? 0 : (s > 0 ? 90 : -90);
    return;
  }
  double t = std::tan(altitude);
  tiltX = static_cast<int>(std::lround(std::atan(c / t) * 180 / kPi));
  tiltY = static_cast<int>(std::lround(std::atan(s / t) * 180 / kPi));
}

PointerEvent::PointerEvent(const AtomicString& type, const Init& init)
    : MouseEvent(type, init), pointerId_(init.pointerId), twist_(init.twist), persistentDeviceId_(init.persistentDeviceId),
      width_(init.width), height_(init.height), pressure_(init.pressure), tangentialPressure_(init.tangentialPressure),
      pointerType_(init.pointerType), isPrimary_(init.isPrimary), coalesced_(init.coalescedEvents), predicted_(init.predictedEvents) {
  // The constructor derives whichever orientation encoding the dictionary left out.
  bool haveTilt = init.tiltX || init.tiltY, haveAngles = init.altitudeAngle || init.azimuthAngle;
  if (haveTilt) {
    tiltX_ = init.tiltX.value_or(0);
    tiltY_ = init.tiltY.value_or(0);
  }
  if (haveAngles) {
    altitudeAngle_ = init.altitudeAngle.value_or(kPi / 2);
    azimuthAngle_ = init.azimuthAngle.value_or(0);
  }
  if (haveTilt && !haveAngles) tiltToSpherical(tiltX_, tiltY_, altitudeAngle_, azimuthAngle_);
  else if (haveAngles && !haveTilt) sphericalToTilt(altitudeAngle_, azimuthAngle_, tiltX_, tiltY_);
}

// --- WheelEvent ------------------------------------------------------------------------------------------

// Chrome's constructor keeps the legacy wheelDelta* and the delta* members consistent: a missing one is derived from
// the other (wheelDelta is the opposite sign of delta).
WheelEvent::WheelEvent(const AtomicString& type, const Init& init)
    : MouseEvent(type, init), deltaX_(init.deltaX), deltaY_(init.deltaY), deltaZ_(init.deltaZ), deltaMode_(init.deltaMode),
      wheelDeltaX_(init.wheelDeltaX), wheelDeltaY_(init.wheelDeltaY) {
  if (deltaX_ == 0 && wheelDeltaX_ != 0) deltaX_ = -static_cast<double>(wheelDeltaX_);
  if (deltaY_ == 0 && wheelDeltaY_ != 0) deltaY_ = -static_cast<double>(wheelDeltaY_);
  if (wheelDeltaX_ == 0) wheelDeltaX_ = saturatingInt(init.deltaX);
  if (wheelDeltaY_ == 0) wheelDeltaY_ = saturatingInt(init.deltaY);
}

// --- KeyboardEvent ---------------------------------------------------------------------------------------

KeyboardEvent::KeyboardEvent(const AtomicString& type, const Init& init)
    : UIEvent(type, init), key_(init.key), code_(init.code), location_(init.location), charCode_(init.charCode),
      keyCode_(init.keyCode), repeat_(init.repeat), isComposing_(init.isComposing), mods_(init) {}

void KeyboardEvent::initKeyboardEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String&,
                                      unsigned location, bool ctrl, bool alt, bool shift, bool meta) {
  if (dispatchFlag()) return;
  initUIEvent(type, bubbles, cancelable, view, 0);
  location_ = location;
  mods_.ctrlKey = ctrl;
  mods_.altKey = alt;
  mods_.shiftKey = shift;
  mods_.metaKey = meta;
}

// --- Focus, input, composition, text ---------------------------------------------------------------------

void FocusEvent::traceJS(JSTracer& tracer) const {
  UIEvent::traceJS(tracer);
  tracer.trace(relatedTarget_);
}

void InputEvent::traceJS(JSTracer& tracer) const {
  UIEvent::traceJS(tracer);
  tracer.trace(init_.dataTransfer);
}

void CompositionEvent::initCompositionEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view,
                                            const String& data) {
  if (dispatchFlag()) return;
  initUIEvent(type, bubbles, cancelable, view, 0);
  data_ = data;
}

void TextEvent::initTextEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& data) {
  if (dispatchFlag()) return;
  initUIEvent(type, bubbles, cancelable, view, 0);
  data_ = data;
}

// --- Events carrying JS values or foreign objects --------------------------------------------------------

void ErrorEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(init_.error);
}

void AnimationEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(animation_);
}

void TransitionEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(animation_);
}

void ToggleEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(source_);
}

void SubmitEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(submitter_);
}

void PopStateEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(state_);
}

MessageEvent::MessageEvent(const AtomicString& type, const Init& init)
    : Event(type, init), data_(init.data), origin_(init.origin), lastEventId_(init.lastEventId), source_(init.source) {
  for (const auto& port : init.ports) ports_.emplace_back(port);
}

std::vector<EventTarget*> MessageEvent::ports() const {
  std::vector<EventTarget*> out;
  for (const auto& port : ports_) out.push_back(port.get());
  return out;
}

void MessageEvent::initMessageEvent(const AtomicString& type, bool bubbles, bool cancelable, JSValueSlot data, const String& origin,
                                    const String& lastEventId, EventTarget* source, std::vector<RefPtr<EventTarget>> ports) {
  if (dispatchFlag()) return;
  initEvent(type, bubbles, cancelable);
  data_ = std::move(data);
  origin_ = origin;
  lastEventId_ = lastEventId;
  source_ = source;
  ports_.clear();
  for (auto& port : ports) ports_.emplace_back(std::move(port));
}

void MessageEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(data_);
  tracer.trace(source_);
  for (const auto& port : ports_) tracer.trace(port);
}

void StorageEvent::initStorageEvent(const AtomicString& type, bool bubbles, bool cancelable, const String& key, const String& oldValue,
                                    const String& newValue, const String& url, WrappableRef storageArea) {
  if (dispatchFlag()) return;
  initEvent(type, bubbles, cancelable);
  key_ = key;
  oldValue_ = oldValue;
  newValue_ = newValue;
  url_ = url;
  storageArea_.set(storageArea);
}

void StorageEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(storageArea_);
}

void PromiseRejectionEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(promise_);
  tracer.trace(reason_);
}

}  // namespace web::dom
