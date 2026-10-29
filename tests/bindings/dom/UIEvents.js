// Hand-ported from web-platform-tests/wpt uievents/mouse/MouseEvent-constructor.html, uievents/keyboard/KeyboardEvent-constructor.html, uievents/UIEvent-constructor (via dom/events/Event-subclasses-constructors.html), pointerevents/pointerevent_constructor.html, uievents/FocusEvent-constructor.html, uievents/CompositionEvent-constructor.html, input-events/InputEvent-constructor.html, uievents/wheel/WheelEvent-constructor.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = new UIEvent('x');
  assert_equals(e.view, null); assert_equals(e.detail, 0); assert_equals(e.which, 0);
  assert_true(e instanceof Event);
  assert_equals(e.sourceCapabilities, null);
  e = new UIEvent('x', {detail: 5, view: window, bubbles: true});
  assert_equals(e.detail, 5); assert_equals(e.view, window); assert_true(e.bubbles);
  assert_throws_js(TypeError, function() { new UIEvent('x', {view: 7}); }, 'view must be a Window');
  assert_throws_js(TypeError, function() { new UIEvent('x', {view: {}}); });
  assert_equals(new UIEvent('x', {view: null}).view, null);
  e.initUIEvent('y', true, true, window, 3);
  assert_equals(e.type, 'y'); assert_equals(e.detail, 3); assert_true(e.cancelable);
  assert_throws_js(TypeError, function() { new UIEvent(); });
}, 'UIEvent');

test(function() {
  var e = new MouseEvent('click');
  ['screenX', 'screenY', 'clientX', 'clientY', 'button', 'buttons', 'movementX', 'movementY'].forEach(function(k) { assert_equals(e[k], 0, k); });
  ['ctrlKey', 'shiftKey', 'altKey', 'metaKey'].forEach(function(k) { assert_false(e[k], k); });
  assert_equals(e.relatedTarget, null);
  e = new MouseEvent('click', {screenX: 1, screenY: 2, clientX: 3, clientY: 4, ctrlKey: true, shiftKey: 1, altKey: 'a', metaKey: {},
                               button: 2, buttons: 5, relatedTarget: new EventTarget(), bubbles: true, detail: 2});
  assert_equals(e.screenX, 1); assert_equals(e.clientY, 4); assert_true(e.ctrlKey); assert_true(e.shiftKey); assert_true(e.altKey); assert_true(e.metaKey);
  assert_equals(e.button, 2); assert_equals(e.buttons, 5); assert_true(e.relatedTarget instanceof EventTarget);
  assert_equals(e.detail, 2); assert_equals(e.which, 3, 'which is button + 1 for mouse events');
  assert_equals(e.x, 3); assert_equals(e.y, 4);
  assert_throws_js(TypeError, function() { new MouseEvent('x', {relatedTarget: 5}); });
  assert_equals(new MouseEvent('x', {clientX: 1.7}).clientX, 1, 'MouseEventInit coordinates are long');
  assert_true(e.getModifierState('Control')); assert_true(e.getModifierState('Shift')); assert_false(e.getModifierState('CapsLock'));
  assert_true(new MouseEvent('x', {modifierCapsLock: true}).getModifierState('CapsLock'));
  assert_false(e.getModifierState('control'), 'case-sensitive');
  assert_throws_js(TypeError, function() { e.getModifierState(); });
  e.initMouseEvent('mouseup', true, true, window, 1, 10, 20, 30, 40, true, false, true, false, 1, null);
  assert_equals(e.type, 'mouseup'); assert_equals(e.screenX, 10); assert_equals(e.clientY, 40); assert_true(e.ctrlKey); assert_false(e.altKey); assert_equals(e.button, 1);
}, 'MouseEvent');

test(function() {
  var e = new KeyboardEvent('keydown');
  assert_equals(e.key, ''); assert_equals(e.code, ''); assert_equals(e.location, 0); assert_false(e.repeat); assert_false(e.isComposing);
  assert_equals(e.keyCode, 0); assert_equals(e.charCode, 0); assert_equals(e.which, 0);
  e = new KeyboardEvent('keydown', {key: 'a', code: 'KeyA', location: KeyboardEvent.DOM_KEY_LOCATION_RIGHT, repeat: true, isComposing: true,
                                    keyCode: 65, charCode: 97, ctrlKey: true});
  assert_equals(e.key, 'a'); assert_equals(e.code, 'KeyA'); assert_equals(e.location, 2); assert_true(e.repeat); assert_true(e.isComposing);
  assert_equals(e.keyCode, 65); assert_equals(e.charCode, 97); assert_equals(e.which, 65); assert_true(e.ctrlKey);
  assert_equals(KeyboardEvent.DOM_KEY_LOCATION_STANDARD, 0); assert_equals(KeyboardEvent.DOM_KEY_LOCATION_LEFT, 1);
  assert_equals(KeyboardEvent.DOM_KEY_LOCATION_NUMPAD, 3);
  assert_true(e.getModifierState('Control'));
  assert_true(new KeyboardEvent('x', {modifierAltGraph: true}).getModifierState('AltGraph'));
}, 'KeyboardEvent');

test(function() {
  var f = new FocusEvent('focus');
  assert_equals(f.relatedTarget, null);
  var t = new EventTarget();
  assert_equals(new FocusEvent('blur', {relatedTarget: t}).relatedTarget, t);
  assert_throws_js(TypeError, function() { new FocusEvent('blur', {relatedTarget: 1}); });
  assert_true(f instanceof UIEvent);
  var c = new CompositionEvent('compositionstart');
  assert_equals(c.data, '');
  assert_equals(new CompositionEvent('x', {data: 'ni'}).data, 'ni');
  c.initCompositionEvent('compositionend', true, false, window, 'done');
  assert_equals(c.type, 'compositionend'); assert_equals(c.data, 'done');
  var ie = new InputEvent('input', {data: 'x', isComposing: true, inputType: 'insertText'});
  assert_equals(ie.data, 'x'); assert_true(ie.isComposing); assert_equals(ie.inputType, 'insertText');
  assert_equals(new InputEvent('input').data, null); assert_equals(new InputEvent('input').inputType, '');
  assert_equals(new InputEvent('input').dataTransfer, null);
  assert_array_equals(new InputEvent('input').getTargetRanges(), []);
}, 'FocusEvent, CompositionEvent and InputEvent');

test(function() {
  var w = new WheelEvent('wheel', {deltaX: 1, deltaY: 2, deltaZ: 3, deltaMode: WheelEvent.DOM_DELTA_LINE, clientX: 5});
  assert_equals(w.deltaX, 1); assert_equals(w.deltaY, 2); assert_equals(w.deltaZ, 3); assert_equals(w.deltaMode, 1); assert_equals(w.clientX, 5);
  assert_true(w instanceof MouseEvent);
  assert_equals(WheelEvent.DOM_DELTA_PIXEL, 0); assert_equals(WheelEvent.DOM_DELTA_PAGE, 2);
  assert_equals(new WheelEvent('wheel').deltaY, 0);
  assert_false(new WheelEvent('wheel', {momentum: true}).hasOwnProperty('momentum'));
}, 'WheelEvent');

test(function() {
  var p = new PointerEvent('pointerdown');
  assert_equals(p.pointerId, 0); assert_equals(p.width, 1); assert_equals(p.height, 1); assert_equals(p.pressure, 0);
  assert_equals(p.tangentialPressure, 0); assert_equals(p.tiltX, 0); assert_equals(p.tiltY, 0); assert_equals(p.twist, 0);
  assert_equals(p.pointerType, ''); assert_false(p.isPrimary);
  assert_true(p instanceof MouseEvent);
  p = new PointerEvent('pointermove', {pointerId: 7, width: 3, height: 4, pressure: 0.5, tiltX: 10, tiltY: -20, twist: 90,
                                       pointerType: 'pen', isPrimary: true, clientX: 8});
  assert_equals(p.pointerId, 7); assert_equals(p.width, 3); assert_equals(p.height, 4); assert_equals(p.pressure, 0.5);
  assert_equals(p.tiltX, 10); assert_equals(p.tiltY, -20); assert_equals(p.twist, 90); assert_equals(p.pointerType, 'pen');
  assert_true(p.isPrimary); assert_equals(p.clientX, 8);
  assert_true(Math.abs(p.altitudeAngle - (Math.PI / 2 - 0)) > 0, 'altitude derives from the tilt');
  assert_array_equals(p.getCoalescedEvents(), []); assert_array_equals(p.getPredictedEvents(), []);
  var inner = new PointerEvent('pointermove');
  var outer = new PointerEvent('pointermove', {coalescedEvents: [inner]});
  assert_equals(outer.getCoalescedEvents()[0], inner);
  assert_throws_js(TypeError, function() { new PointerEvent('x', {coalescedEvents: [1]}); });
}, 'PointerEvent');

// touch-events.idl TouchEvent is not claimed yet: the IDL declares `getter boolean getModifierState(DOMString)`, which
// the generator binds as a named getter calling getModifierState / supportedPropertyNames on dom::TouchEvent, and
// dom::TouchEvent has neither (contract change request in the bindings-dom report; the owner is followups-w3).
test_skip_until('followups-w3', function() {
  var t = new Touch({identifier: 7, target: document, clientX: 3});
  var e = new TouchEvent('touchmove', {touches: [t], changedTouches: [t], ctrlKey: true, bubbles: true});
  assert_true(e instanceof UIEvent);
  assert_true(e.ctrlKey); assert_true(e.bubbles);
  assert_true(e.touches instanceof TouchList);
  assert_equals(e.touches[0], t);
  assert_equals(e.touches.item(0).identifier, 7);
  assert_array_equals([...e.changedTouches], [t]);
  assert_equals(e.targetTouches.length, 0);
  assert_throws_js(TypeError, function() { new TouchEvent(); });
}, 'TouchEvent constructor and TouchList');
