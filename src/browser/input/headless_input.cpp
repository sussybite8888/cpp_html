// HeadlessRenderer::dispatchInput (html_render --input): the JSON array chrome_ref.mjs sends to Chrome over CDP
// (Input.dispatchMouseEvent and Input.dispatchKeyEvent parameters, plus {"type": "wait", "ms": N}), mapped to the
// platform events of the main frame's EventHandler.
//
//   mouseMoved / mousePressed / mouseReleased  x, y (CSS px), button ("none", "left", "middle", "right", "back",
//                                              "forward"), buttons (bit set; tracked from the presses when absent),
//                                              clickCount (default 0: no click), modifiers
//   mouseWheel                                 x, y, deltaX, deltaY (pixels), modifiers
//   keyDown / rawKeyDown / keyUp / char        key, code, text, windowsVirtualKeyCode, location, autoRepeat, modifiers
//                                              (keyDown with text is keydown + keypress; rawKeyDown never presses)
//   wait                                       ms: the settle rule for that long (virtual time), as chrome_ref.mjs does
// CDP modifier bits are Alt 1, Control 2, Meta 4, Shift 8. Between events the tasks that are ready run (Chrome
// acknowledges each event before the next is sent). An unknown type or a malformed event is an error (exit 2), as it
// is for chrome_ref.mjs.
#include <algorithm>
#include <cmath>

#include "base/event_loop.h"
#include "base/time.h"
#include "browser/frame.h"
#include "browser/headless.h"
#include "browser/input/event_handler.h"
#include "browser/page.h"

namespace web::browser {

namespace {

uint32_t modifiersFromCDP(int cdp) {
  uint32_t m = 0;
  if (cdp & 1) m |= kModifierAlt;
  if (cdp & 2) m |= kModifierControl;
  if (cdp & 4) m |= kModifierMeta;
  if (cdp & 8) m |= kModifierShift;
  return m;
}

bool buttonFromCDP(const std::string& name, int& button, int& bit) {
  static const struct {
    const char* name;
    int button, bit;
  } kButtons[] = {{"none", 0, 0}, {"left", 0, 1}, {"middle", 1, 4}, {"right", 2, 2}, {"back", 3, 8}, {"forward", 4, 16}};
  for (const auto& b : kButtons)
    if (name == b.name) {
      button = b.button;
      bit = b.bit;
      return true;
    }
  return false;
}

double number(const JsonValue& ev, const char* key, double fallback) {
  const JsonValue& v = ev[key];
  if (!v.isNumber()) return fallback;
  double d = v.asNumber();
  return std::isfinite(d) ? d : fallback;
}

String string(const JsonValue& ev, const char* key) {
  const JsonValue& v = ev[key];
  return v.isString() ? String::fromUtf8(v.asString()) : String::emptyString();
}

}  // namespace

bool HeadlessRenderer::dispatchInput(const JsonValue& events, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error) *error = "--input: " + message;
    return false;
  };
  if (!events.isArray()) return fail("the events must be a JSON array");
  if (!loaded_) {
    std::string ignored;
    load("about:blank", &ignored);
  }
  deadline_ = monotonicNow() + options_.timeoutSeconds;
  EventLoop& loop = page_->eventLoop();
  auto drain = [&] {
    for (int n = 0; n < 100000 && loop.hasReadyTasks() && monotonicNow() <= deadline_; ++n) loop.runOneTask();
  };
  int held = 0;  // the buttons the presses so far hold, for events without "buttons"
  size_t index = 0;
  for (const JsonValue& ev : events.asArray()) {
    ++index;
    if (page_->isTornDown()) break;
    if (!ev.isObject() || !ev["type"].isString()) return fail("event " + std::to_string(index) + " has no type");
    const std::string type = ev["type"].asString();
    Frame& main = page_->mainFrame();
    const uint32_t modifiers = modifiersFromCDP(static_cast<int>(number(ev, "modifiers", 0)));
    if (type == "wait") {
      double ms = std::max(0.0, std::min(number(ev, "ms", 0), 600000.0));
      double saved = options_.settleMs;
      options_.settleMs = ms;
      waitUntilSettled();
      options_.settleMs = saved;
      deadline_ = monotonicNow() + options_.timeoutSeconds;
      continue;
    }
    if (type == "mouseMoved" || type == "mousePressed" || type == "mouseReleased" || type == "mouseWheel") {
      if (!ev["x"].isNumber() || !ev["y"].isNumber()) return fail(type + " needs numeric x and y");
      gfx::Point position(static_cast<float>(number(ev, "x", 0)), static_cast<float>(number(ev, "y", 0)));
      int button = 0, bit = 0;
      std::string buttonName = ev["button"].isString() ? ev["button"].asString() : "none";
      if (!buttonFromCDP(buttonName, button, bit)) return fail("unknown button \"" + buttonName + "\"");
      if (type == "mouseWheel") {
        PlatformWheelEvent w;
        w.position = position;
        w.deltaX = number(ev, "deltaX", 0);
        w.deltaY = number(ev, "deltaY", 0);
        w.precise = true;  // CDP deltas are pixels, applied at once
        w.modifiers = modifiers;
        w.buttons = held;
        main.eventHandler().handleWheel(w);
      } else {
        PlatformMouseEvent m;
        m.type = type == "mouseMoved" ? PlatformMouseEvent::Move
                 : type == "mousePressed" ? PlatformMouseEvent::Down
                                          : PlatformMouseEvent::Up;
        if (m.type == PlatformMouseEvent::Down) held |= bit;
        if (m.type == PlatformMouseEvent::Up) held &= ~bit;
        m.position = position;
        m.button = m.type == PlatformMouseEvent::Move ? 0 : button;
        m.buttons = ev["buttons"].isNumber() ? static_cast<int>(number(ev, "buttons", 0)) & 31 : held;
        if (ev["buttons"].isNumber()) held = m.buttons;
        m.clickCount = std::max(0, std::min(static_cast<int>(number(ev, "clickCount", 0)), 1000));
        m.modifiers = modifiers;
        m.timeStamp = page_->nowMs();
        main.eventHandler().handleMouse(m);
      }
    } else if (type == "keyDown" || type == "rawKeyDown" || type == "keyUp" || type == "char") {
      PlatformKeyEvent k;
      k.type = type == "keyDown" ? PlatformKeyEvent::Down
               : type == "rawKeyDown" ? PlatformKeyEvent::RawDown
               : type == "keyUp" ? PlatformKeyEvent::Up
                                 : PlatformKeyEvent::Char;
      k.key = string(ev, "key");
      k.code = string(ev, "code");
      k.text = string(ev, "text");
      k.legacyKeyCode = static_cast<int>(number(ev, "windowsVirtualKeyCode", 0));
      k.location = static_cast<unsigned>(std::max(0.0, std::min(number(ev, "location", 0), 3.0)));
      k.repeat = ev["autoRepeat"].isBool() && ev["autoRepeat"].asBool();
      k.modifiers = modifiers;
      if (k.type == PlatformKeyEvent::Char && k.key.isEmpty()) k.key = k.text;
      main.eventHandler().handleKey(k);
    } else {
      return fail("unsupported event type \"" + type + "\"");
    }
    loop.performMicrotaskCheckpoint();
    drain();
  }
  return true;
}

}  // namespace web::browser
