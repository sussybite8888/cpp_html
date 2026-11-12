// browser-input-focus: focus (HTML §6.6) from script, mouse and keyboard; activeElement; :focus-visible; window.event.
function setup(html) {
  document.body.innerHTML = html;
  document.body.offsetTop;
  if (document.activeElement && document.activeElement !== document.body) document.activeElement.blur();
}
function rec(types) {
  const log = [];
  const fn = (e) => log.push((e.target === window ? 'window' : e.target.id || e.target.nodeName.toLowerCase()) + ' ' + e.type +
    (e.relatedTarget ? '>' + (e.relatedTarget.id || e.relatedTarget.nodeName) : ''));
  for (const t of types) addEventListener(t, fn, true);
  log.stop = () => { for (const t of types) removeEventListener(t, fn, true); };
  return log;
}

test(() => {
  setup('<button id=x>x</button><button id=y>y</button>');
  const log = rec(['focus', 'blur', 'focusin', 'focusout']);
  x.focus();
  y.focus();
  y.blur();
  log.stop();
  assert_equals(log.join(','), 'x focus,x focusin,x blur>y,x focusout>y,y focus>x,y focusin>x,y blur,y focusout');
  assert_equals(document.activeElement, document.body);
}, 'focus update steps: blur, focusout, focus, focusin with related targets');

test(() => {
  setup('<button id=x>x</button>');
  let ev;
  x.addEventListener('focus', (e) => { ev = e; }, {once: true});
  x.focus();
  assert_true(ev instanceof FocusEvent);
  assert_false(ev.bubbles);
  assert_true(ev.composed);
  assert_equals(ev.view, window);
  assert_equals(document.activeElement, x);
  assert_true(document.hasFocus());
}, 'focus event attributes and activeElement');

test(() => {
  setup('<div id=host></div>');
  const root = host.attachShadow({mode: 'open'});
  root.innerHTML = '<button id=inner>in</button>';
  root.getElementById('inner').focus();
  assert_equals(document.activeElement, host, 'retargeted to the host');
  assert_equals(root.activeElement, root.getElementById('inner'));
  root.getElementById('inner').blur();
  assert_equals(root.activeElement, null);
}, 'activeElement on Document and ShadowRoot');

test(() => {
  setup('<button id=a1>1</button><div id=gap>gap</div><button id=a2>2</button><button id=a3 tabindex=-1>3</button>');
  cpp_html_test.press('Tab');
  assert_equals(document.activeElement, a1);
  cpp_html_test.press('Tab');
  assert_equals(document.activeElement, a2);
  cpp_html_test.press('Tab', 1);  // Shift
  assert_equals(document.activeElement, a1);
}, 'Tab and Shift+Tab');

test(() => {
  setup('<button id=a1>1</button><input id=t>');
  a1.focus();
  assert_true(a1.matches(':focus-visible'), 'script focus without a mouse focus before');
  const r = a1.getBoundingClientRect();
  cpp_html_test.click(r.left + 2, r.top + 2);
  assert_equals(document.activeElement, a1);
  assert_false(a1.matches(':focus-visible'), 'a button focused by the mouse');
  const tr = t.getBoundingClientRect();
  cpp_html_test.click(tr.left + 2, tr.top + 2);
  assert_true(t.matches(':focus-visible'), 'a text field focused by the mouse');
  cpp_html_test.click(r.left + 2, r.top + 2);
  cpp_html_test.press('Shift');
  assert_false(a1.matches(':focus-visible'), 'a modifier alone is no keyboard interaction');
  cpp_html_test.press('x');
  assert_true(a1.matches(':focus-visible'), 'a key press shows the focus');
}, ':focus-visible heuristics');

promise_test(async () => {
  setup('<button id=x>x</button>');
  const log = rec(['blur']);
  x.focus();
  x.style.display = 'none';
  await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
  log.stop();
  assert_equals(log.join(','), 'x blur');
  assert_equals(document.activeElement, document.body);
}, 'focus fixup: an element that stops being rendered loses focus');

promise_test(async () => {
  setup('<button id=x>x</button>');
  const log = [];
  x.addEventListener('blur', () => log.push('blur'));
  x.focus();
  x.remove();
  log.push('removed');
  assert_equals(document.activeElement, document.body);
  await Promise.resolve();
  assert_equals(log.join(','), 'removed,blur');
}, 'removing the focused element blurs it (Chrome)');

test(() => {
  let seen = null, inner = null;
  addEventListener('x', function (e) {
    seen = window.event;
    dispatchEvent(new Event('y'));
    inner = window.event;
  }, {once: true});
  let nested = null;
  addEventListener('y', (e) => { nested = window.event; }, {once: true});
  const ev = new Event('x');
  dispatchEvent(ev);
  assert_equals(seen, ev);
  assert_equals(nested && nested.type, 'y');
  assert_equals(inner, ev, 'restored after a nested dispatch');
  assert_equals(window.event, undefined);
}, 'window.event during a dispatch (DOM §2.10)');

test(() => {
  setup('<div id=host></div>');
  const root = host.attachShadow({mode: 'open'});
  root.innerHTML = '<span id=s></span>';
  const s = root.getElementById('s');
  let atShadow = 'unset', atHost = 'unset';
  s.addEventListener('z', () => { atShadow = window.event; });
  host.addEventListener('z', () => { atHost = window.event; });
  const ev = new Event('z', {composed: true, bubbles: true});
  s.dispatchEvent(ev);
  assert_equals(atShadow, undefined, 'a listener in a shadow tree does not see the event');
  assert_equals(atHost, ev);
}, 'window.event is not exposed to shadow-tree listeners');

test(() => {
  setup('<form id=f action="#"><input id=q name=q><button id=go>go</button></form>');
  let submitted = 0;
  f.addEventListener('submit', (e) => { e.preventDefault(); submitted++; });
  q.focus();
  cpp_html_test.press('Enter');
  assert_equals(submitted, 1, 'Enter in a text field submits the form implicitly');
  go.focus();
  cpp_html_test.press(' ');
  assert_equals(submitted, 2, 'Space on a submit button');
}, 'keyboard activation and implicit submission');

test(() => {
  setup('<input type=checkbox id=cb>');
  const log = [];
  for (const t of ['keydown', 'keypress', 'keyup', 'click', 'change'])
    cb.addEventListener(t, (e) => log.push(e.type + (e.key !== undefined ? ':' + e.key + ':' + e.keyCode + ':' + e.charCode : '')));
  cb.focus();
  cpp_html_test.press(' ');
  assert_true(cb.checked);
  assert_equals(log.join(','), 'keydown: :32:0,keypress: :32:32,keyup: :32:0,click,change');
}, 'Space toggles a checkbox on keyup');
