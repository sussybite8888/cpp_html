// dom-event-interfaces: the Event subclasses against Chrome.
//   * every IDL attribute of every listed class after `new X("t")`, compared with
//     tests/probes/dom-event-interfaces/defaults.chrome.json (attributes this engine omits are listed in kNotModelled);
//   * the Document.createEvent table against tests/probes/dom-event-interfaces/createevent.chrome.json;
//   * constructor/init-method semantics captured from Chrome by hand-run probes (values quoted in the assertions).
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>

#include "base/file.h"
#include "base/json.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/create_event.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

// --- "Interface.attr" -> the probe's rendering of the default value ------------------------------------------

std::string B(bool v) { return v ? "boolean:true" : "boolean:false"; }
std::string N(double v) { return "number:" + String::number(v).toUtf8(); }
std::string S(const String& v) { return v.isNull() ? "null" : "string:" + v.toUtf8(); }
std::string O(const void* p, const char* ctor) { return p ? ctor : "null"; }

using Getter = std::function<std::string()>;

AtomicString T("t");

std::map<std::string, Getter> buildTable() {
  std::map<std::string, Getter> m;
  auto ui = UIEvent::create(T);
  auto mouse = MouseEvent::create(T);
  auto ptr = PointerEvent::create(T);
  auto wheel = WheelEvent::create(T);
  auto kb = KeyboardEvent::create(T);
  auto focus = FocusEvent::create(T);
  auto input = InputEvent::create(T);
  auto comp = CompositionEvent::create(T);
  auto prog = ProgressEvent::create(T);
  auto err = ErrorEvent::create(T);
  auto hash = HashChangeEvent::create(T);
  auto pt = PageTransitionEvent::create(T);
  auto reveal = PageRevealEvent::create(T, {});
  auto anim = AnimationEvent::create(T);
  auto trans = TransitionEvent::create(T);
  auto toggle = ToggleEvent::create(T);
  auto submit = SubmitEvent::create(T);
  auto pop = PopStateEvent::create(T);
  auto drag = DragEvent::create(T);
  auto clip = ClipboardEvent::create(T);
  auto touch = TouchEvent::create(T);
  auto close = CloseEvent::create(T);
  auto storage = StorageEvent::create(T);
  auto msg = MessageEvent::create(T);
  auto track = TrackEvent::create(T);
  auto cmd = CommandEvent::create(T);
  auto cv = ContentVisibilityAutoStateChangeEvent::create(T);
  auto csp = SecurityPolicyViolationEvent::create(T);
  auto prom = PromiseRejectionEvent::create(T);
  auto fd = FormDataEvent::create(T);
  auto custom = makeRef<CustomEvent>(T, EventInit{});
  // Every getter captures its event, which keeps it alive for the life of the table.
#define ATTR(Iface, name, var, expr) m[#Iface "." #name] = [var] { return expr; }
  ATTR(UIEvent, view, ui, O(ui->view(), "Window"));
  ATTR(UIEvent, detail, ui, N(ui->detail()));
  ATTR(UIEvent, which, ui, N(ui->which()));
  ATTR(MouseEvent, screenX, mouse, N(mouse->screenX()));
  ATTR(MouseEvent, screenY, mouse, N(mouse->screenY()));
  ATTR(MouseEvent, clientX, mouse, N(mouse->clientX()));
  ATTR(MouseEvent, clientY, mouse, N(mouse->clientY()));
  ATTR(MouseEvent, ctrlKey, mouse, B(mouse->ctrlKey()));
  ATTR(MouseEvent, shiftKey, mouse, B(mouse->shiftKey()));
  ATTR(MouseEvent, altKey, mouse, B(mouse->altKey()));
  ATTR(MouseEvent, metaKey, mouse, B(mouse->metaKey()));
  ATTR(MouseEvent, button, mouse, N(mouse->button()));
  ATTR(MouseEvent, buttons, mouse, N(mouse->buttons()));
  ATTR(MouseEvent, relatedTarget, mouse, O(mouse->relatedTarget(), "x"));
  ATTR(MouseEvent, pageX, mouse, N(mouse->pageX()));
  ATTR(MouseEvent, pageY, mouse, N(mouse->pageY()));
  ATTR(MouseEvent, x, mouse, N(mouse->x()));
  ATTR(MouseEvent, y, mouse, N(mouse->y()));
  ATTR(MouseEvent, offsetX, mouse, N(mouse->offsetX()));
  ATTR(MouseEvent, offsetY, mouse, N(mouse->offsetY()));
  ATTR(MouseEvent, movementX, mouse, N(mouse->movementX()));
  ATTR(MouseEvent, movementY, mouse, N(mouse->movementY()));
  ATTR(MouseEvent, fromElement, mouse, O(mouse->fromElement(), "x"));
  ATTR(MouseEvent, toElement, mouse, O(mouse->toElement(), "x"));
  ATTR(MouseEvent, layerX, mouse, N(mouse->layerX()));
  ATTR(MouseEvent, layerY, mouse, N(mouse->layerY()));
  ATTR(PointerEvent, pointerId, ptr, N(ptr->pointerId()));
  ATTR(PointerEvent, width, ptr, N(ptr->width()));
  ATTR(PointerEvent, height, ptr, N(ptr->height()));
  ATTR(PointerEvent, pressure, ptr, N(ptr->pressure()));
  ATTR(PointerEvent, tiltX, ptr, N(ptr->tiltX()));
  ATTR(PointerEvent, tiltY, ptr, N(ptr->tiltY()));
  ATTR(PointerEvent, azimuthAngle, ptr, N(ptr->azimuthAngle()));
  ATTR(PointerEvent, altitudeAngle, ptr, N(ptr->altitudeAngle()));
  ATTR(PointerEvent, tangentialPressure, ptr, N(ptr->tangentialPressure()));
  ATTR(PointerEvent, twist, ptr, N(ptr->twist()));
  ATTR(PointerEvent, pointerType, ptr, S(ptr->pointerType()));
  ATTR(PointerEvent, isPrimary, ptr, B(ptr->isPrimary()));
  ATTR(PointerEvent, persistentDeviceId, ptr, N(ptr->persistentDeviceId()));
  ATTR(WheelEvent, deltaX, wheel, N(wheel->deltaX()));
  ATTR(WheelEvent, deltaY, wheel, N(wheel->deltaY()));
  ATTR(WheelEvent, deltaZ, wheel, N(wheel->deltaZ()));
  ATTR(WheelEvent, deltaMode, wheel, N(wheel->deltaMode()));
  ATTR(WheelEvent, wheelDeltaX, wheel, N(wheel->wheelDeltaX()));
  ATTR(WheelEvent, wheelDeltaY, wheel, N(wheel->wheelDeltaY()));
  ATTR(WheelEvent, wheelDelta, wheel, N(wheel->wheelDelta()));
  ATTR(KeyboardEvent, key, kb, S(kb->key()));
  ATTR(KeyboardEvent, code, kb, S(kb->code()));
  ATTR(KeyboardEvent, location, kb, N(kb->location()));
  ATTR(KeyboardEvent, ctrlKey, kb, B(kb->ctrlKey()));
  ATTR(KeyboardEvent, shiftKey, kb, B(kb->shiftKey()));
  ATTR(KeyboardEvent, altKey, kb, B(kb->altKey()));
  ATTR(KeyboardEvent, metaKey, kb, B(kb->metaKey()));
  ATTR(KeyboardEvent, repeat, kb, B(kb->repeat()));
  ATTR(KeyboardEvent, isComposing, kb, B(kb->isComposing()));
  ATTR(KeyboardEvent, charCode, kb, N(kb->charCode()));
  ATTR(KeyboardEvent, keyCode, kb, N(kb->keyCode()));
  ATTR(FocusEvent, relatedTarget, focus, O(focus->relatedTarget(), "x"));
  ATTR(InputEvent, data, input, S(input->data()));
  ATTR(InputEvent, isComposing, input, B(input->isComposing()));
  ATTR(InputEvent, inputType, input, S(input->inputType()));
  ATTR(InputEvent, dataTransfer, input, input->dataTransfer().isEmpty() ? std::string("null") : std::string("DataTransfer"));
  ATTR(CompositionEvent, data, comp, S(comp->data()));
  ATTR(ProgressEvent, lengthComputable, prog, B(prog->lengthComputable()));
  ATTR(ProgressEvent, loaded, prog, N(prog->loaded()));
  ATTR(ProgressEvent, total, prog, N(prog->total()));
  ATTR(ErrorEvent, message, err, S(err->message()));
  ATTR(ErrorEvent, filename, err, S(err->filename()));
  ATTR(ErrorEvent, lineno, err, N(err->lineno()));
  ATTR(ErrorEvent, colno, err, N(err->colno()));
  ATTR(ErrorEvent, error, err, err->error().isEmpty() ? std::string("undefined") : std::string("value"));
  ATTR(HashChangeEvent, oldURL, hash, S(hash->oldURL()));
  ATTR(HashChangeEvent, newURL, hash, S(hash->newURL()));
  ATTR(PageTransitionEvent, persisted, pt, B(pt->persisted()));
  ATTR(PageRevealEvent, viewTransition, reveal, O(reveal->viewTransition(), "ViewTransition"));
  ATTR(AnimationEvent, animationName, anim, S(anim->animationName()));
  ATTR(AnimationEvent, elapsedTime, anim, N(anim->elapsedTime()));
  ATTR(AnimationEvent, pseudoElement, anim, S(anim->pseudoElement()));
  ATTR(AnimationEvent, animation, anim, O(anim->animation(), "Animation"));
  ATTR(TransitionEvent, propertyName, trans, S(trans->propertyName()));
  ATTR(TransitionEvent, elapsedTime, trans, N(trans->elapsedTime()));
  ATTR(TransitionEvent, pseudoElement, trans, S(trans->pseudoElement()));
  ATTR(TransitionEvent, animation, trans, O(trans->animation(), "Animation"));
  ATTR(ToggleEvent, oldState, toggle, S(toggle->oldState()));
  ATTR(ToggleEvent, newState, toggle, S(toggle->newState()));
  ATTR(ToggleEvent, source, toggle, O(toggle->source(), "Element"));
  ATTR(SubmitEvent, submitter, submit, O(submit->submitter(), "Element"));
  ATTR(PopStateEvent, state, pop, pop->state().isEmpty() ? std::string("null") : std::string("value"));
  ATTR(PopStateEvent, hasUAVisualTransition, pop, B(pop->hasUAVisualTransition()));
  ATTR(DragEvent, dataTransfer, drag, O(drag->dataTransfer(), "DataTransfer"));
  ATTR(ClipboardEvent, clipboardData, clip, O(clip->clipboardData(), "DataTransfer"));
  ATTR(TouchEvent, touches, touch, "TouchList" + std::to_string(touch->touches()->length()));
  ATTR(TouchEvent, targetTouches, touch, "TouchList" + std::to_string(touch->targetTouches()->length()));
  ATTR(TouchEvent, changedTouches, touch, "TouchList" + std::to_string(touch->changedTouches()->length()));
  ATTR(TouchEvent, altKey, touch, B(touch->altKey()));
  ATTR(TouchEvent, metaKey, touch, B(touch->metaKey()));
  ATTR(TouchEvent, ctrlKey, touch, B(touch->ctrlKey()));
  ATTR(TouchEvent, shiftKey, touch, B(touch->shiftKey()));
  ATTR(CloseEvent, wasClean, close, B(close->wasClean()));
  ATTR(CloseEvent, code, close, N(close->code()));
  ATTR(CloseEvent, reason, close, S(close->reason()));
  ATTR(StorageEvent, key, storage, S(storage->key()));
  ATTR(StorageEvent, oldValue, storage, S(storage->oldValue()));
  ATTR(StorageEvent, newValue, storage, S(storage->newValue()));
  ATTR(StorageEvent, url, storage, S(storage->url()));
  ATTR(StorageEvent, storageArea, storage, O(storage->storageArea(), "Storage"));
  ATTR(MessageEvent, data, msg, msg->data().isEmpty() ? std::string("null") : std::string("value"));
  ATTR(MessageEvent, origin, msg, S(msg->origin()));
  ATTR(MessageEvent, lastEventId, msg, S(msg->lastEventId()));
  ATTR(MessageEvent, source, msg, O(msg->source(), "Window"));
  ATTR(MessageEvent, ports, msg, "array" + std::to_string(msg->ports().size()));
  ATTR(TrackEvent, track, track, O(track->track(), "TextTrack"));
  ATTR(CommandEvent, source, cmd, O(cmd->source(), "Element"));
  ATTR(CommandEvent, command, cmd, S(cmd->command()));
  ATTR(ContentVisibilityAutoStateChangeEvent, skipped, cv, B(cv->skipped()));
  ATTR(SecurityPolicyViolationEvent, documentURI, csp, S(csp->documentURI()));
  ATTR(SecurityPolicyViolationEvent, referrer, csp, S(csp->referrer()));
  ATTR(SecurityPolicyViolationEvent, blockedURI, csp, S(csp->blockedURI()));
  ATTR(SecurityPolicyViolationEvent, violatedDirective, csp, S(csp->violatedDirective()));
  ATTR(SecurityPolicyViolationEvent, effectiveDirective, csp, S(csp->effectiveDirective()));
  ATTR(SecurityPolicyViolationEvent, originalPolicy, csp, S(csp->originalPolicy()));
  ATTR(SecurityPolicyViolationEvent, disposition, csp, S(csp->disposition()));
  ATTR(SecurityPolicyViolationEvent, sourceFile, csp, S(csp->sourceFile()));
  ATTR(SecurityPolicyViolationEvent, statusCode, csp, N(csp->statusCode()));
  ATTR(SecurityPolicyViolationEvent, lineNumber, csp, N(csp->lineNumber()));
  ATTR(SecurityPolicyViolationEvent, columnNumber, csp, N(csp->columnNumber()));
  ATTR(SecurityPolicyViolationEvent, sample, csp, S(csp->sample()));
  ATTR(PromiseRejectionEvent, promise, prom, prom->promise().isEmpty() ? std::string("undefined") : std::string("Promise"));
  ATTR(PromiseRejectionEvent, reason, prom, prom->reason().isEmpty() ? std::string("undefined") : std::string("value"));
  ATTR(FormDataEvent, formData, fd, O(fd->formData(), "FormData"));
  ATTR(CustomEvent, detail, custom, custom->detail().isEmpty() ? std::string("null") : std::string("value"));
  // MouseEvent.which is button + 1; the subclasses inherit it.
  ATTR(MouseEvent, which, mouse, N(mouse->which()));
  ATTR(PointerEvent, which, ptr, N(ptr->which()));
  ATTR(WheelEvent, which, wheel, N(wheel->which()));
  ATTR(DragEvent, which, drag, N(drag->which()));
  ATTR(KeyboardEvent, which, kb, N(kb->which()));
#undef ATTR
  return m;
}

// Chrome attributes with no counterpart here (and why).
const std::set<std::string> kNotModelled = {
    "UIEvent.sourceCapabilities",   // InputDeviceCapabilities is not implemented
    "UIEvent.pseudoTarget",         // CSSPseudoElement (Chrome 156 experimental surface)
    "AnimationEvent.pseudoTarget",  "TransitionEvent.pseudoTarget",
    "MessageEvent.userActivation",  // UserActivation is a browser-module object
    "WheelEvent.momentum",          // Chrome-internal
    "FormDataEvent.formData",       // required member: the probe passes a FormData, the default object has none
    "PromiseRejectionEvent.promise",
};

std::set<std::string> baseEventAttrs() {
  return {"type", "target", "currentTarget", "eventPhase", "bubbles", "cancelable", "defaultPrevented", "composed",
          "timeStamp", "srcElement", "returnValue", "cancelBubble"};
}

std::string probePath(const char* file) { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/dom-event-interfaces/" + file; }

JsonValue loadProbe(const char* file) {
  auto text = readTextFile(probePath(file));
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  return json ? *json : JsonValue();
}

}  // namespace

TEST(DomEvents, DefaultsMatchChromeForEveryAttribute) {
  JsonValue probe = loadProbe("defaults.chrome.json");
  ASSERT_TRUE(probe.isObject());
  std::map<std::string, Getter> table = buildTable();
  std::set<std::string> base = baseEventAttrs();
  int checked = 0;
  for (const auto& [iface, entry] : probe.asObject()) {
    if (!entry.isObject()) continue;  // not constructible with these arguments in Chrome, or absent
    for (const JsonValue& row : entry.get("attrs").asArray()) {
      std::string line = row.asString();
      size_t eq = line.find('=');
      std::string name = line.substr(0, eq), expected = line.substr(eq + 1);
      size_t dot = name.find('.');
      std::string owner = name.substr(0, dot), attr = name.substr(dot + 1);
      if (owner == "Event" && base.count(attr)) continue;  // Event itself is tested by the dispatch tests
      // An inherited attribute is checked on its declaring interface's entry unless the subclass overrides it.
      std::string key = iface + "." + attr;
      if (kNotModelled.count(owner + "." + attr) || kNotModelled.count(iface + "." + attr)) continue;
      if (!table.count(key) && owner != iface && owner != "Event" && table.count(owner + "." + attr)) continue;
      if (!table.count(key)) {
        EXPECT_TRUE(false);
        printf("  missing attribute model for %s (from %s)\n", name.c_str(), iface.c_str());
        continue;
      }
      EXPECT_EQ(table[key](), expected);
      checked++;
    }
  }
  EXPECT_GE(checked, 130);
}

TEST(DomEvents, ConstantsMatchChrome) {
  EXPECT_EQ(WheelEvent::DOM_DELTA_PIXEL, 0u);
  EXPECT_EQ(WheelEvent::DOM_DELTA_LINE, 1u);
  EXPECT_EQ(WheelEvent::DOM_DELTA_PAGE, 2u);
  EXPECT_EQ(KeyboardEvent::DOM_KEY_LOCATION_STANDARD, 0u);
  EXPECT_EQ(KeyboardEvent::DOM_KEY_LOCATION_LEFT, 1u);
  EXPECT_EQ(KeyboardEvent::DOM_KEY_LOCATION_RIGHT, 2u);
  EXPECT_EQ(KeyboardEvent::DOM_KEY_LOCATION_NUMPAD, 3u);
}

// --- createEvent -----------------------------------------------------------------------------------------

TEST(DomEvents, CreateEventTableMatchesChrome) {
  JsonValue probe = loadProbe("createevent.chrome.json");
  ASSERT_TRUE(probe.isString());
  RefPtr<Document> doc = Document::createHTML();
  int rows = 0, supported = 0;
  std::string text = probe.asString();
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
    std::vector<std::string> cells(1);
    for (char c : line) {
      if (c == '\t') cells.emplace_back();
      else cells.back() += c;
    }
    ASSERT_GE(cells.size(), 2u);
    ExceptionState es;
    RefPtr<Event> e = doc->createEvent(String::fromUtf8(cells[0]), es);
    rows++;
    if (cells[1].rfind("throws ", 0) == 0) {
      EXPECT_TRUE(es.hadException());
      EXPECT_TRUE(e == nullptr);
      es.clear();
      continue;
    }
    ASSERT_TRUE(e != nullptr);
    EXPECT_FALSE(es.hadException());
    supported++;
    ASSERT_GE(cells.size(), 6u);
    EXPECT_EQ(std::string(e->interfaceName()), cells[1]);
    EXPECT_EQ(e->type().toUtf8(), cells[2]);
    EXPECT_EQ(B(e->isTrusted()), "boolean:" + cells[3]);
    EXPECT_EQ(B(e->bubbles()), "boolean:" + cells[4]);
    EXPECT_EQ(B(e->cancelable()), "boolean:" + cells[5]);
  }
  EXPECT_GE(rows, 80);
  EXPECT_GE(supported, 41);
}

// --- constructor and init-method semantics (values captured from Chrome) -------------------------------

TEST(DomEvents, MouseWhichIsButtonPlusOne) {
  MouseEvent::Init init;
  int expected[] = {1, 2, 3, 4, 0};
  short buttons[] = {0, 1, 2, 3, -1};
  for (int i = 0; i < 5; i++) {
    init.button = buttons[i];
    EXPECT_EQ(MouseEvent::create(T, init)->which(), static_cast<unsigned>(expected[i]));
  }
}

TEST(DomEvents, KeyboardWhichIsKeyCodeAndUIEventKeepsItsOwn) {
  KeyboardEvent::Init k;
  k.keyCode = 7;
  k.charCode = 9;
  auto ke = KeyboardEvent::create(T, k);
  EXPECT_EQ(ke->which(), 7u);
  EXPECT_EQ(ke->charCode(), 9u);
  UIEvent::Init u;
  u.which = 5;
  EXPECT_EQ(UIEvent::create(T, u)->which(), 5u);
}

TEST(DomEvents, ModifierStateNamesAreCaseSensitive) {
  KeyboardEvent::Init k;
  k.modifierCapsLock = true;
  k.ctrlKey = true;
  k.modifierFn = true;
  k.modifierSymbol = true;
  k.modifierScrollLock = true;
  k.modifierOS = true;
  auto e = KeyboardEvent::create(T, k);
  for (const char* on : {"Control", "CapsLock", "Fn", "Symbol", "ScrollLock", "OS"}) EXPECT_TRUE(e->getModifierState(on));
  for (const char* off : {"Shift", "NumLock", "AltGraph", "Hyper", "Super", "FnLock", "SymbolLock", "capslock", "", "x", "Alt", "Meta"})
    EXPECT_FALSE(e->getModifierState(off));
  MouseEvent::Init m;
  m.modifierCapsLock = true;
  m.shiftKey = true;
  auto me = MouseEvent::create(T, m);
  EXPECT_TRUE(me->getModifierState("Shift"));
  EXPECT_TRUE(me->getModifierState("CapsLock"));
  EXPECT_FALSE(me->getModifierState("OS"));
}

TEST(DomEvents, PointerOrientationEncodingsAreDerivedFromEachOther) {
  PointerEvent::Init a;
  a.tiltX = 45;
  a.tiltY = 0;
  auto p = PointerEvent::create(T, a);
  EXPECT_NEAR(p->altitudeAngle(), 0.7853981633974483, 1e-12);
  EXPECT_NEAR(p->azimuthAngle(), 0.0, 1e-12);
  EXPECT_EQ(p->tiltX(), 45);
  PointerEvent::Init b;
  b.altitudeAngle = 0.5;
  b.azimuthAngle = 1;
  auto q = PointerEvent::create(T, b);
  EXPECT_EQ(q->tiltX(), 45);
  EXPECT_EQ(q->tiltY(), 57);
  EXPECT_EQ(q->altitudeAngle(), 0.5);
  // Flat on the surface and straight up.
  int tx, ty;
  PointerEvent::sphericalToTilt(0, 0, tx, ty);
  EXPECT_EQ(tx, 90);
  EXPECT_EQ(ty, 0);
  PointerEvent::sphericalToTilt(1.5707963267948966, 3, tx, ty);
  EXPECT_EQ(tx, 0);
  EXPECT_EQ(ty, 0);
  double alt, az;
  PointerEvent::tiltToSpherical(0, -90, alt, az);
  EXPECT_EQ(alt, 0.0);
  EXPECT_NEAR(az, 4.71238898038469, 1e-12);
  // Hostile values never crash.
  PointerEvent::Init c;
  c.altitudeAngle = std::nan("");
  c.azimuthAngle = INFINITY;
  auto r = PointerEvent::create(T, c);
  EXPECT_EQ(r->tiltX(), 0);
  PointerEvent::tiltToSpherical(100000, -100000, alt, az);
  EXPECT_EQ(alt, 0.0);
}

TEST(DomEvents, WheelLegacyDeltasAreConsistent) {
  WheelEvent::Init a;
  a.deltaX = 3;
  a.deltaY = 4;
  a.deltaMode = 1;
  auto w = WheelEvent::create(T, a);
  EXPECT_EQ(w->wheelDeltaX(), 3);
  EXPECT_EQ(w->wheelDeltaY(), 4);
  EXPECT_EQ(w->wheelDelta(), 4);
  EXPECT_EQ(w->deltaMode(), 1u);
  WheelEvent::Init b;
  b.wheelDeltaY = 240;
  auto v = WheelEvent::create(T, b);
  EXPECT_EQ(v->wheelDeltaX(), 0);
  EXPECT_EQ(v->wheelDeltaY(), 240);
  EXPECT_EQ(v->deltaY(), -240.0);
  WheelEvent::Init c;
  c.deltaY = 1e300;
  EXPECT_EQ(WheelEvent::create(T, c)->wheelDeltaY(), 2147483647);
  c.deltaY = std::nan("");
  EXPECT_EQ(WheelEvent::create(T, c)->wheelDeltaY(), 0);
}

TEST(DomEvents, LegacyInitMethodsMatchChrome) {
  RefPtr<Document> doc = Document::createHTML();
  ExceptionState es;
  auto mouse = doc->createEvent("MouseEvent", es);
  ASSERT_TRUE(mouse != nullptr);
  auto* m = static_cast<MouseEvent*>(mouse.get());
  m->initMouseEvent("m", true, true, nullptr, 3, 1, 2, 3, 4, true, false, true, false, 2, nullptr);
  EXPECT_EQ(m->type().toUtf8(), "m");
  EXPECT_TRUE(m->bubbles());
  EXPECT_EQ(m->detail(), 3);
  EXPECT_EQ(m->screenX(), 1.0);
  EXPECT_EQ(m->clientY(), 4.0);
  EXPECT_TRUE(m->ctrlKey());
  EXPECT_TRUE(m->shiftKey());
  EXPECT_FALSE(m->altKey());
  EXPECT_EQ(m->button(), 2);
  EXPECT_EQ(m->buttons(), 0);

  auto kb = doc->createEvent("KeyboardEvent", es);
  auto* k = static_cast<KeyboardEvent*>(kb.get());
  k->initKeyboardEvent("k", true, true, nullptr, "a", 2, true, false, true, false);
  EXPECT_EQ(k->key().toUtf8(), "");  // Chrome keeps key empty: the argument is the obsolete keyIdentifier
  EXPECT_EQ(k->location(), 2u);
  EXPECT_TRUE(k->ctrlKey());

  auto ce = doc->createEvent("CompositionEvent", es);
  static_cast<CompositionEvent*>(ce.get())->initCompositionEvent("c", true, true, nullptr, "dd");
  EXPECT_EQ(static_cast<CompositionEvent*>(ce.get())->data().toUtf8(), "dd");
  auto te = doc->createEvent("TextEvent", es);
  static_cast<TextEvent*>(te.get())->initTextEvent("c", true, true, nullptr, "dd");
  EXPECT_EQ(static_cast<TextEvent*>(te.get())->data().toUtf8(), "dd");

  auto se = doc->createEvent("StorageEvent", es);
  auto* s = static_cast<StorageEvent*>(se.get());
  s->initStorageEvent("s", true, true, "k", "o", "n", "u");
  EXPECT_EQ(s->key().toUtf8(), "k");
  EXPECT_EQ(s->newValue().toUtf8(), "n");
  EXPECT_EQ(s->url().toUtf8(), "u");

  auto me = doc->createEvent("MessageEvent", es);
  auto* msg = static_cast<MessageEvent*>(me.get());
  msg->initMessageEvent("m", true, false, JSValueSlot(), "o", "l", nullptr, {});
  EXPECT_EQ(msg->origin().toUtf8(), "o");
  EXPECT_EQ(msg->lastEventId().toUtf8(), "l");

  auto ue = doc->createEvent("UIEvent", es);
  auto* u = static_cast<UIEvent*>(ue.get());
  u->initUIEvent("u", false, true, nullptr, 4);
  EXPECT_EQ(u->detail(), 4);
  EXPECT_TRUE(u->cancelable());
}

TEST(DomEvents, InitMethodsAreIgnoredWhileDispatching) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<MouseEvent> e = MouseEvent::create(T);
  std::string seenType;
  double seenX = -1;
  doc->addEventListener(AtomicString("t"), makeRef<NativeEventListener>([&](Event& ev) {
                          auto& me = static_cast<MouseEvent&>(ev);
                          me.initMouseEvent("zz", true, true, nullptr, 0, 9, 9, 0, 0, false, false, false, false, 0, nullptr);
                          seenType = me.type().toUtf8();
                          seenX = me.screenX();
                        }));
  ExceptionState es;
  doc->dispatchEvent(*e);
  EXPECT_EQ(seenType, "t");
  EXPECT_EQ(seenX, 0.0);
}

TEST(DomEvents, RelatedTargetAndLegacyAliases) {
  RefPtr<Document> doc = Document::createHTML();
  IgnoredExceptionState ig;
  RefPtr<Element> a = doc->createElement(AtomicString("div"), ig);
  RefPtr<Element> b = doc->createElement(AtomicString("span"), ig);
  MouseEvent::Init init;
  init.relatedTarget = b.get();
  auto over = MouseEvent::create(AtomicString("mouseover"), init);
  over->setTarget(a.get());
  EXPECT_EQ(over->relatedTarget(), static_cast<EventTarget*>(b.get()));
  EXPECT_EQ(over->fromElement(), static_cast<EventTarget*>(b.get()));
  EXPECT_EQ(over->toElement(), static_cast<EventTarget*>(a.get()));
  auto out = MouseEvent::create(AtomicString("mouseout"), init);
  out->setTarget(a.get());
  EXPECT_EQ(out->fromElement(), static_cast<EventTarget*>(a.get()));
  EXPECT_EQ(out->toElement(), static_cast<EventTarget*>(b.get()));
  FocusEvent::Init f;
  f.relatedTarget = b.get();
  EXPECT_EQ(FocusEvent::create(T, f)->relatedTarget(), static_cast<EventTarget*>(b.get()));
  // Offsets come from the installed resolver, with pageX as the fallback.
  MouseEvent::Init p;
  p.clientX = 5;
  auto pe = MouseEvent::create(T, p);
  pe->setPageOffset(10, 20);
  EXPECT_EQ(pe->pageX(), 15.0);
  EXPECT_EQ(pe->offsetX(), 15.0);
  MouseEvent::setOffsetResolver([](const MouseEvent& ev) { return std::make_pair(ev.clientX() + 1, 7.0); });
  EXPECT_EQ(pe->offsetX(), 6.0);
  EXPECT_EQ(pe->offsetY(), 7.0);
  MouseEvent::setOffsetResolver(nullptr);
}

TEST(DomEvents, InputEventDataNullVersusEmpty) {
  InputEvent::Init i;
  EXPECT_TRUE(InputEvent::create(T, i)->data().isNull());
  i.data = String::emptyString();
  auto e = InputEvent::create(T, i);
  EXPECT_FALSE(e->data().isNull());
  EXPECT_TRUE(e->getTargetRanges().empty());
  EXPECT_TRUE(e->dataTransfer().isEmpty());
}

TEST(DomEvents, TouchEventBuildsListsFromTouches) {
  RefPtr<Document> doc = Document::createHTML();
  IgnoredExceptionState ig;
  RefPtr<Element> body = doc->createElement(AtomicString("body"), ig);
  Touch::Init ti;
  ti.identifier = 1;
  ti.target = body.get();
  ti.clientX = 5;
  ti.pageY = 7;
  RefPtr<Touch> touch = Touch::create(ti);
  TouchEvent::Init init;
  init.touches = {touch, nullptr};  // a null entry is skipped, not dereferenced
  init.ctrlKey = true;
  auto e = TouchEvent::create(T, init);
  ASSERT_EQ(e->touches()->length(), 1u);
  EXPECT_EQ(e->touches()->item(0), touch.get());
  EXPECT_TRUE(e->touches()->item(1) == nullptr);
  EXPECT_TRUE(e->touches()->item(4000000000u) == nullptr);
  EXPECT_EQ(e->targetTouches()->length(), 0u);
  EXPECT_EQ(touch->identifier(), 1);
  EXPECT_EQ(touch->clientX(), 5.0);
  EXPECT_EQ(touch->pageY(), 7.0);
  EXPECT_EQ(touch->screenX(), 0.0);
  EXPECT_EQ(touch->target(), static_cast<EventTarget*>(body.get()));
  EXPECT_TRUE(e->ctrlKey());
  EXPECT_FALSE(e->cancelable());
}

TEST(DomEvents, SecurityPolicyViolationEventForcesBubblesAndComposed) {
  SecurityPolicyViolationEvent::Init i;
  i.disposition = SecurityPolicyViolationEvent::Disposition::Report;
  i.statusCode = 1;
  i.lineNumber = 3;
  i.sample = "s";
  auto e = SecurityPolicyViolationEvent::create(T, i);
  EXPECT_EQ(e->disposition().toUtf8(), "report");
  EXPECT_TRUE(e->bubbles());
  EXPECT_TRUE(e->composed());
  EXPECT_FALSE(e->cancelable());
  EXPECT_EQ(e->sample().toUtf8(), "s");
}

TEST(DomEvents, BeforeUnloadReturnValueDrivesThePrompt) {
  auto e = makeRef<BeforeUnloadEvent>(AtomicString("beforeunload"));
  EXPECT_TRUE(e->cancelable());
  EXPECT_FALSE(e->shouldPrompt());
  EXPECT_FALSE(e->returnValueString().isNull());
  e->setReturnValueString("x");
  EXPECT_TRUE(e->shouldPrompt());
  e->setReturnValueString("");
  e->preventDefault();
  EXPECT_TRUE(e->shouldPrompt());
}

TEST(DomEvents, PayloadEventsRoundTripTheirInit) {
  ErrorEvent::Init er;
  er.message = "m";
  er.lineno = 4294967295u;
  auto ee = ErrorEvent::create(T, er);
  EXPECT_EQ(ee->message().toUtf8(), "m");
  EXPECT_EQ(ee->lineno(), 4294967295u);
  CloseEvent::Init ci;
  ci.code = 1006;
  ci.wasClean = true;
  ci.reason = "bye";
  auto ce = CloseEvent::create(T, ci);
  EXPECT_EQ(ce->code(), 1006);
  EXPECT_TRUE(ce->wasClean());
  ToggleEvent::Init ti;
  ti.oldState = "closed";
  ti.newState = "open";
  EXPECT_EQ(ToggleEvent::create(T, ti)->newState().toUtf8(), "open");
  ProgressEvent::Init pi;
  pi.loaded = 5;
  pi.total = -1;
  pi.lengthComputable = true;
  auto pe = ProgressEvent::create(T, pi);
  EXPECT_EQ(pe->loaded(), 5.0);
  EXPECT_EQ(pe->total(), -1.0);
  EXPECT_TRUE(pe->lengthComputable());
  HashChangeEvent::Init hi;
  hi.oldURL = "a";
  EXPECT_EQ(HashChangeEvent::create(T, hi)->oldURL().toUtf8(), "a");
  EXPECT_EQ(HashChangeEvent::create(T, hi)->newURL().toUtf8(), "");
  CommandEvent::Init ci2;
  ci2.command = "show-popover";
  EXPECT_EQ(CommandEvent::create(T, ci2)->command().toUtf8(), "show-popover");
  ContentVisibilityAutoStateChangeEvent::Init cv;
  cv.skipped = true;
  EXPECT_TRUE(ContentVisibilityAutoStateChangeEvent::create(T, cv)->skipped());
  // The positional constructors the other modules already use still work.
  EXPECT_EQ(makeRef<AnimationEvent>(T, "a", 2.0, "::before")->pseudoElement().toUtf8(), "::before");
  EXPECT_EQ(makeRef<PageTransitionEvent>(T, true)->persisted(), true);
}

TEST(DomEvents, CreateEventAliasesAreCaseInsensitiveAndRegistrable) {
  EXPECT_TRUE(createEventForInterface(u"MOUSEEVENTS") != nullptr);
  EXPECT_TRUE(createEventForInterface(u"") == nullptr);
  EXPECT_TRUE(createEventForInterface(u" Event") == nullptr);
  EXPECT_TRUE(createEventForInterface(u"KeyEvents") == nullptr);
  EXPECT_TRUE(createEventForInterface(u"PointerEvent") == nullptr);
  EXPECT_EQ(std::string(createEventForInterface(u"DeviceMotionEvent")->interfaceName()), "DeviceMotionEvent");
  EXPECT_TRUE(createEventForInterface(u"x-registered") == nullptr);
  registerCreateEventInterface("x-registered", [] { return RefPtr<Event>(WheelEvent::create(AtomicString(""))); });
  EXPECT_EQ(std::string(createEventForInterface(u"X-Registered")->interfaceName()), "WheelEvent");
}
