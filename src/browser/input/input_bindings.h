// Script-facing pieces of browser-input-focus, installed in each new Window realm by Frame::installDocument:
//
//   * Pointer Events 3 §10.1 Element.setPointerCapture / releasePointerCapture / hasPointerCapture (the free functions
//     below; the realm gets them on Element.prototype until a bindings manifest under src/browser/manifests claims the
//     partial interface, see the report's contract change request).
//   * HTML §6.6.3 DocumentOrShadowRoot.activeElement on Document and ShadowRoot (unclaimed by every manifest so far).
//   * cpp_html_test, the JS test hook of html_render --script-test (tests/bindings/input): synthetic user input at
//     viewport coordinates, dispatched synchronously through the main frame's EventHandler, like Chrome's eventSender.
//     It answers only while the script-test harness (__cppHtmlHarness) is loaded, so probes and pages never see it.
//       click(x, y[, button[, clickCount]]), dblclick(x, y), mouseMove(x, y[, buttons]), mouseDown(x, y[, button[,
//       clickCount]]), mouseUp(x, y[, button[, clickCount]]), mouseLeave(), wheel(x, y, dx, dy[, precise]),
//       keyDown(key[, code[, modifiers]]), keyUp(key[, code[, modifiers]]), press(key[, modifiers]), type(text),
//       compositionStart(), compositionUpdate(data), compositionEnd(data)
//     Modifiers are the Modifier bits of event_handler.h (Shift 1, Control 2, Alt 4, Meta 8).
#pragma once

namespace web {
class ExceptionState;
}
namespace web::dom {
class Element;
}

namespace web::browser {

class Frame;

void setPointerCapture(dom::Element& element, int pointerId, ExceptionState& es);
void releasePointerCapture(dom::Element& element, int pointerId, ExceptionState& es);
bool hasPointerCapture(dom::Element& element, int pointerId);

void installInputBindings(Frame& frame);

}  // namespace web::browser
