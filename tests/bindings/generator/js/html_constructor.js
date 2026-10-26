// [HTMLConstructor] (HTML section 3.2.3) generated for HTMLElement, with custom element definitions made by
// TestGlobal.defineElement (CustomElementRegistry.define): construction with `new`, the construction stack
// during upgrades, the "already constructed" marker and the prototype switch of an existing wrapper.

test(() => {
  class MyElement extends HTMLElement {
    constructor() {
      super();
      this.constructedCount = (this.constructedCount || 0) + 1;
    }
  }
  defineElement('my-element', MyElement);
  const e = new MyElement();
  assert_equals(e.localName, 'my-element');
  assert_equals(Object.getPrototypeOf(e), MyElement.prototype);
  assert_true(e instanceof HTMLElement);
  assert_true(e instanceof Element);
  assert_true(e instanceof Node);
  assert_equals(e.constructedCount, 1);
  assert_equals(e.parentNode, null, 'a new element is not connected');
}, 'an autonomous custom element constructed with new');

test(() => {
  assert_throws_js(TypeError, () => new HTMLElement(), 'NewTarget is the active function object');
  class NotDefined extends HTMLElement {}
  assert_throws_js(TypeError, () => new NotDefined(), 'no definition for NewTarget');
  assert_throws_js(TypeError, () => HTMLElement(), 'needs new');
  assert_equals(HTMLElement.length, 0);
}, 'invalid HTMLElement constructions');

test(() => {
  const early = makeElement('late-element');
  assert_equals(Object.getPrototypeOf(early), Element.prototype, 'before definition: the element interface');
  early.expando = 'kept';
  let seenThis = null;
  class LateElement extends HTMLElement {
    constructor() {
      const self = super();
      seenThis = self;
      this.upgraded = true;
    }
  }
  defineElement('late-element', LateElement);
  assert_equals(seenThis, early, 'super() returns the element being upgraded (the construction stack)');
  assert_equals(Object.getPrototypeOf(early), LateElement.prototype, 'the existing wrapper gets the new prototype');
  assert_true(early.upgraded);
  assert_equals(early.expando, 'kept', 'same wrapper, expandos kept');
  const fresh = makeElement('late-element');
  assert_equals(Object.getPrototypeOf(fresh), LateElement.prototype, 'a defined element is created with the prototype');
}, 'upgrade of an existing element');

test(() => {
  const el = makeElement('twice-element');
  class TwiceElement extends HTMLElement {
    constructor() {
      super();
      try {
        Reflect.construct(HTMLElement, [], TwiceElement);
      } catch (e) {
        this.secondError = e.constructor.name;
      }
    }
  }
  defineElement('twice-element', TwiceElement);
  assert_equals(el.secondError, 'TypeError', 'the "already constructed" marker makes a second construction throw');
  assert_equals(Object.getPrototypeOf(el), TwiceElement.prototype);
}, 'the already constructed marker');

test(() => {
  const el = makeElement('failing-element');
  class FailingElement extends HTMLElement {
    constructor() {
      super();
      throw new RangeError('constructor failed');
    }
  }
  defineElement('failing-element', FailingElement);
  takeReportedErrors();  // reporting the upgrade exception is dom's "invoke custom element reactions"
  assert_equals(Object.getPrototypeOf(el), FailingElement.prototype, 'the prototype was switched before the throw');
  assert_throws_js(RangeError, () => new FailingElement(), 'a direct construction rethrows');
}, 'a throwing constructor');
