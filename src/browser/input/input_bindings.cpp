// Element pointer capture members and the cpp_html_test hook (see input_bindings.h).
#include "browser/input/input_bindings.h"

#include <cmath>

#include "base/exception_state.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/input/key_tables.h"
#include "browser/page.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"

#if CPP_HTML_ENABLE_JS
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#endif

namespace web::browser {

namespace {

Frame* frameOf(dom::Document& document) { return dynamic_cast<Frame*>(document.host()); }

}  // namespace

// Pointer Events 3 §10.1: the element's frame handles its pointer (the mouse, pointerId 1, in that frame).
void setPointerCapture(dom::Element& element, int pointerId, ExceptionState& es) {
  Frame* frame = frameOf(element.document());
  if (!frame || frame->isDetached()) {
    if (pointerId != EventHandler::kMousePointerId)
      es.throwDOMException(DOMExceptionCode::NotFoundError, "No active pointer with the given id is found.");
    else if (!element.isConnected())
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "InvalidStateError");
    return;
  }
  frame->eventHandler().setPointerCapture(element, pointerId, es);
}

void releasePointerCapture(dom::Element& element, int pointerId, ExceptionState& es) {
  Frame* frame = frameOf(element.document());
  if (!frame || frame->isDetached()) {
    if (pointerId != EventHandler::kMousePointerId)
      es.throwDOMException(DOMExceptionCode::NotFoundError, "No active pointer with the given id is found.");
    return;
  }
  frame->eventHandler().releasePointerCapture(element, pointerId, es);
}

bool hasPointerCapture(dom::Element& element, int pointerId) {
  Frame* frame = frameOf(element.document());
  return frame && !frame->isDetached() && frame->eventHandler().hasPointerCapture(element, pointerId);
}

#if CPP_HTML_ENABLE_JS

namespace {

// --- Element.prototype members ------------------------------------------------------------------------------------

template <int Which>
JSValue pointerCaptureMember(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  ExceptionState es;
  dom::Element* element = js::fromJS<dom::Element>(ctx, thisValue, es);
  if (es.hadException()) return js::throwException(ctx, es);
  if (argc < 1) {
    es.throwTypeError("1 argument required, but only 0 present.");
    return js::throwException(ctx, es);
  }
  int32_t pointerId = js::toLong(ctx, argv[0], js::IntegerConversion::Normal, es);
  if (es.hadException()) return js::throwException(ctx, es);
  RefPtr<dom::Element> keep(element);
  if (Which == 0) setPointerCapture(*element, pointerId, es);
  if (Which == 1) releasePointerCapture(*element, pointerId, es);
  if (es.hadException()) return js::throwException(ctx, es);
  if (Which == 2) return JS_NewBool(ctx, hasPointerCapture(*element, pointerId));
  return JS_UNDEFINED;
}

void installPointerCapture(JSContext* ctx, JSValueConst global) {
  JSValue elementCtor = JS_GetPropertyStr(ctx, global, "Element");
  JSValue proto = JS_IsObject(elementCtor) ? JS_GetPropertyStr(ctx, elementCtor, "prototype") : JS_UNDEFINED;
  JS_FreeValue(ctx, elementCtor);
  if (!JS_IsObject(proto)) {
    JS_FreeValue(ctx, proto);
    return;
  }
  struct Member {
    const char* name;
    JSCFunction* fn;
  };
  const Member members[] = {{"setPointerCapture", &pointerCaptureMember<0>},
                            {"releasePointerCapture", &pointerCaptureMember<1>},
                            {"hasPointerCapture", &pointerCaptureMember<2>}};
  for (const Member& m : members) {
    JSAtom atom = JS_NewAtom(ctx, m.name);
    int has = JS_HasProperty(ctx, proto, atom);
    if (has == 0)  // a generated binding wins once a manifest claims the members
      JS_DefinePropertyValue(ctx, proto, atom, JS_NewCFunction(ctx, m.fn, m.name, 1), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, atom);
  }
  JS_FreeValue(ctx, proto);
}

// --- DocumentOrShadowRoot.activeElement (HTML §6.6.3) -------------------------------------------------------------

template <bool Shadow>
JSValue activeElementGetter(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*) {
  ExceptionState es;
  dom::TreeScope* scope = nullptr;
  if (Shadow) scope = js::fromJS<dom::ShadowRoot>(ctx, thisValue, es);
  else scope = js::fromJS<dom::Document>(ctx, thisValue, es);
  if (es.hadException()) return js::throwException(ctx, es);
  js::Realm* realm = js::realmFor(ctx);
  dom::Element* active = scope ? scope->activeElementForScope() : nullptr;
  if (!active || !realm) return JS_NULL;
  return js::toJS(*realm, active);
}

void installActiveElement(JSContext* ctx, JSValueConst global, const char* interfaceName, JSCFunction* getter) {
  JSValue ctor = JS_GetPropertyStr(ctx, global, interfaceName);
  JSValue proto = JS_IsObject(ctor) ? JS_GetPropertyStr(ctx, ctor, "prototype") : JS_UNDEFINED;
  JS_FreeValue(ctx, ctor);
  if (JS_IsObject(proto)) {
    JSAtom atom = JS_NewAtom(ctx, "activeElement");
    if (JS_HasProperty(ctx, proto, atom) == 0) {
      JSValue fn = JS_NewCFunction2(ctx, getter, "get activeElement", 0, JS_CFUNC_generic, 0);
      JS_DefineProperty(ctx, proto, atom, JS_UNDEFINED, fn, JS_UNDEFINED,
                        JS_PROP_HAS_GET | JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE |
                            JS_PROP_ENUMERABLE);
      JS_FreeValue(ctx, fn);
    }
    JS_FreeAtom(ctx, atom);
  }
  JS_FreeValue(ctx, proto);
}

// --- cpp_html_test --------------------------------------------------------------------------------------------------

Frame* mainFrameFor(JSContext* ctx) {
  js::Realm* realm = js::realmFor(ctx);
  dom::Document* doc = realm ? realm->document() : nullptr;
  Frame* frame = doc ? frameOf(*doc) : nullptr;
  if (!frame || frame->isDetached() || frame->page().isTornDown()) return nullptr;
  return &frame->page().mainFrame();
}

double numberArg(JSContext* ctx, int argc, JSValueConst* argv, int i, double fallback) {
  if (i >= argc || JS_IsUndefined(argv[i])) return fallback;
  double v = 0;
  if (JS_ToFloat64(ctx, &v, argv[i]) < 0) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return fallback;
  }
  return std::isfinite(v) ? v : fallback;
}

String stringArg(JSContext* ctx, int argc, JSValueConst* argv, int i) {
  if (i >= argc || JS_IsUndefined(argv[i])) return String();
  ExceptionState es;
  String s = js::toDOMString(ctx, argv[i], es);
  return es.hadException() ? String() : s;
}

int buttonBit(int button) {
  switch (button) {
    case 0: return 1;
    case 1: return 4;
    case 2: return 2;
    case 3: return 8;
    case 4: return 16;
    default: return 0;
  }
}

struct TestMouse {
  static int& buttons() {
    static int held = 0;
    return held;
  }
};

bool sendMouse(Frame& main, PlatformMouseEvent::Type type, double x, double y, int button, int clickCount, int buttons,
               uint32_t modifiers) {
  PlatformMouseEvent e;
  e.type = type;
  e.position = gfx::Point(static_cast<float>(x), static_cast<float>(y));
  e.button = button;
  e.buttons = buttons;
  e.clickCount = clickCount;
  e.modifiers = modifiers;
  e.timeStamp = main.page().nowMs();
  return main.eventHandler().handleMouse(e);
}

// A key as Chrome's synthetic input builds it: the code from the US layout when not given, the Windows keyCode, the
// location, and the text of a printable key (Enter produces "\r").
PlatformKeyEvent keyEvent(PlatformKeyEvent::Type type, const String& keyIn, const String& codeIn, uint32_t modifiers) {
  PlatformKeyEvent e;
  e.type = type;
  e.key = keyIn.isNull() ? String::emptyString() : keyIn;
  e.code = codeIn;
  bool shifted = false;
  if (e.code.isNull() || e.code.isEmpty()) {
    const keys::KeyInfo* info = keys::infoForKey(e.key, &shifted);
    e.code = info ? String(info->code) : String::emptyString();
  }
  e.legacyKeyCode = keys::legacyKeyCodeFor(e.key, e.code);
  e.location = keys::locationFor(e.code);
  e.modifiers = modifiers;
  if (type == PlatformKeyEvent::Down) {
    if (keys::isPrintableKey(e.key) && !(modifiers & (kModifierControl | kModifierMeta))) e.text = e.key;
    else if (e.key == "Enter") e.text = String(u"\r");
  }
  return e;
}

JSValue hookMouse(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic) {
  Frame* main = mainFrameFor(ctx);
  if (!main) return JS_FALSE;
  double x = numberArg(ctx, argc, argv, 0, 0), y = numberArg(ctx, argc, argv, 1, 0);
  int& held = TestMouse::buttons();
  bool consumed = false;
  switch (magic) {
    case 0: {  // click(x, y[, button[, clickCount]])
      int button = static_cast<int>(numberArg(ctx, argc, argv, 2, 0));
      int count = static_cast<int>(numberArg(ctx, argc, argv, 3, 1));
      sendMouse(*main, PlatformMouseEvent::Move, x, y, 0, 0, held, 0);
      held |= buttonBit(button);
      consumed |= sendMouse(*main, PlatformMouseEvent::Down, x, y, button, count, held, 0);
      held &= ~buttonBit(button);
      consumed |= sendMouse(*main, PlatformMouseEvent::Up, x, y, button, count, held, 0);
      break;
    }
    case 1: {  // dblclick(x, y)
      sendMouse(*main, PlatformMouseEvent::Move, x, y, 0, 0, held, 0);
      for (int count = 1; count <= 2; ++count) {
        consumed |= sendMouse(*main, PlatformMouseEvent::Down, x, y, 0, count, held | 1, 0);
        consumed |= sendMouse(*main, PlatformMouseEvent::Up, x, y, 0, count, held & ~1, 0);
      }
      break;
    }
    case 2:  // mouseMove(x, y[, buttons])
      if (argc > 2) held = static_cast<int>(numberArg(ctx, argc, argv, 2, held));
      consumed = sendMouse(*main, PlatformMouseEvent::Move, x, y, 0, 0, held, 0);
      break;
    case 3: {  // mouseDown(x, y[, button[, clickCount]])
      int button = static_cast<int>(numberArg(ctx, argc, argv, 2, 0));
      held |= buttonBit(button);
      consumed = sendMouse(*main, PlatformMouseEvent::Down, x, y, button,
                           static_cast<int>(numberArg(ctx, argc, argv, 3, 1)), held, 0);
      break;
    }
    case 4: {  // mouseUp(x, y[, button[, clickCount]])
      int button = static_cast<int>(numberArg(ctx, argc, argv, 2, 0));
      held &= ~buttonBit(button);
      consumed = sendMouse(*main, PlatformMouseEvent::Up, x, y, button,
                           static_cast<int>(numberArg(ctx, argc, argv, 3, 1)), held, 0);
      break;
    }
    case 5:  // mouseLeave()
      held = 0;
      consumed = sendMouse(*main, PlatformMouseEvent::Leave, -1, -1, 0, 0, 0, 0);
      break;
    case 6: {  // wheel(x, y, dx, dy[, precise])
      PlatformWheelEvent w;
      w.position = gfx::Point(static_cast<float>(x), static_cast<float>(y));
      w.deltaX = numberArg(ctx, argc, argv, 2, 0);
      w.deltaY = numberArg(ctx, argc, argv, 3, 0);
      w.precise = argc <= 4 || JS_ToBool(ctx, argv[4]) > 0;
      w.buttons = held;
      consumed = main->eventHandler().handleWheel(w);
      break;
    }
  }
  return JS_NewBool(ctx, consumed);
}

JSValue hookKey(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int magic) {
  Frame* main = mainFrameFor(ctx);
  if (!main) return JS_FALSE;
  EventHandler& handler = main->eventHandler();
  bool consumed = false;
  switch (magic) {
    case 0:    // keyDown(key[, code[, modifiers]])
    case 1: {  // keyUp(key[, code[, modifiers]])
      uint32_t modifiers = static_cast<uint32_t>(numberArg(ctx, argc, argv, 2, 0));
      consumed = handler.handleKey(keyEvent(magic == 0 ? PlatformKeyEvent::Down : PlatformKeyEvent::Up,
                                            stringArg(ctx, argc, argv, 0), stringArg(ctx, argc, argv, 1), modifiers));
      break;
    }
    case 2: {  // press(key[, modifiers])
      String key = stringArg(ctx, argc, argv, 0);
      uint32_t modifiers = static_cast<uint32_t>(numberArg(ctx, argc, argv, 1, 0));
      consumed = handler.handleKey(keyEvent(PlatformKeyEvent::Down, key, String(), modifiers));
      consumed |= handler.handleKey(keyEvent(PlatformKeyEvent::Up, key, String(), modifiers));
      break;
    }
    case 3: {  // type(text): each UTF-16 unit (surrogate pairs together) as a key press
      String text = stringArg(ctx, argc, argv, 0);
      for (size_t i = 0; i < text.length() && i < 4096; ++i) {
        size_t n = (text[i] >= 0xD800 && text[i] <= 0xDBFF && i + 1 < text.length()) ? 2 : 1;
        String ch = text.substring(i, n);
        i += n - 1;
        bool shifted = false;
        const keys::KeyInfo* info = keys::infoForKey(ch, &shifted);
        uint32_t modifiers = shifted ? kModifierShift : 0;
        String code = info ? String(info->code) : String::emptyString();
        consumed |= handler.handleKey(keyEvent(PlatformKeyEvent::Down, ch, code, modifiers));
        consumed |= handler.handleKey(keyEvent(PlatformKeyEvent::Up, ch, code, modifiers));
      }
      break;
    }
    case 4:  // compositionStart()
    case 5:  // compositionUpdate(data)
    case 6: {  // compositionEnd(data)
      PlatformCompositionEvent c;
      c.type = magic == 4 ? PlatformCompositionEvent::Start
               : magic == 5 ? PlatformCompositionEvent::Update
                            : PlatformCompositionEvent::End;
      c.data = stringArg(ctx, argc, argv, 0);
      if (c.data.isNull()) c.data = String::emptyString();
      consumed = handler.handleComposition(c);
      break;
    }
  }
  return JS_NewBool(ctx, consumed);
}

JSValue harnessGate(JSContext* ctx, JSValueConst, int, JSValueConst*, int, JSValue* data) {
  // The hook object exists only while the script-test harness is loaded (html_render --script-test).
  JSValue global = JS_GetGlobalObject(ctx);
  JSAtom atom = JS_NewAtom(ctx, "__cppHtmlHarness");
  int loaded = JS_HasProperty(ctx, global, atom);
  JS_FreeAtom(ctx, atom);
  JS_FreeValue(ctx, global);
  return loaded > 0 ? JS_DupValue(ctx, data[0]) : JS_UNDEFINED;
}

void installTestHook(JSContext* ctx, JSValueConst global) {
  JSValue hooks = JS_NewObject(ctx);
  struct Fn {
    const char* name;
    int length;
    JSCFunctionMagic* fn;
    int magic;
  };
  const Fn fns[] = {{"click", 2, &hookMouse, 0},        {"dblclick", 2, &hookMouse, 1},
                    {"mouseMove", 2, &hookMouse, 2},    {"mouseDown", 2, &hookMouse, 3},
                    {"mouseUp", 2, &hookMouse, 4},      {"mouseLeave", 0, &hookMouse, 5},
                    {"wheel", 4, &hookMouse, 6},        {"keyDown", 1, &hookKey, 0},
                    {"keyUp", 1, &hookKey, 1},          {"press", 1, &hookKey, 2},
                    {"type", 1, &hookKey, 3},           {"compositionStart", 0, &hookKey, 4},
                    {"compositionUpdate", 1, &hookKey, 5}, {"compositionEnd", 1, &hookKey, 6}};
  for (const Fn& f : fns)
    JS_SetPropertyStr(ctx, hooks, f.name, JS_NewCFunctionMagic(ctx, f.fn, f.name, f.length, JS_CFUNC_generic_magic, f.magic));
  JSValue getter = JS_NewCFunctionData(ctx, &harnessGate, 0, 0, 1, &hooks);
  JS_FreeValue(ctx, hooks);
  JSAtom atom = JS_NewAtom(ctx, "cpp_html_test");
  JS_DefineProperty(ctx, global, atom, JS_UNDEFINED, getter, JS_UNDEFINED, JS_PROP_CONFIGURABLE | JS_PROP_HAS_GET | JS_PROP_HAS_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
  JS_FreeValue(ctx, getter);
}

}  // namespace

void installInputBindings(Frame& frame) {
  js::Realm* realm = frame.realm();
  if (!realm || !realm->isAlive()) return;
  JSContext* ctx = js::context(*realm);
  JSValueConst global = js::global(*realm);
  installPointerCapture(ctx, global);
  installActiveElement(ctx, global, "Document", &activeElementGetter<false>);
  installActiveElement(ctx, global, "ShadowRoot", &activeElementGetter<true>);
  if (!frame.parent() && frame.page().settings().headless) installTestHook(ctx, global);
}

#else

void installInputBindings(Frame&) {}

#endif

}  // namespace web::browser
