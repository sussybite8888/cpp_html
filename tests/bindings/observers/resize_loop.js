// The ResizeObserver loop limit (Resize Observer §3.4): changes that cannot settle within one rendering update are reported
// as an `error` event at the window with Chrome's text. The event is fired outside any script, so the harness's own
// uncaught-error check cannot wait for a later listener's preventDefault(): this file allows uncaught exceptions.
setup({allow_uncaught_exception: true});
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); };
function stage(t, html) {
  const host = document.createElement('div');
  host.style.cssText = 'position:absolute;left:0;top:0';
  host.innerHTML = html;
  t.add_cleanup(() => host.remove());
  document.body.appendChild(host);
  return host;
}

promise_test(async (t) => {
  const host = stage(t, '<div id=a style="width:10px;height:10px"><div id=b style="width:5px;height:5px"></div></div>');
  const a = host.querySelector('#a'), b = host.querySelector('#b');
  const errors = [];
  const onerror = (e) => { errors.push([e.message, e.lineno, e.colno]); e.preventDefault(); };
  window.addEventListener('error', onerror);
  t.add_cleanup(() => window.removeEventListener('error', onerror));
  let n = 0;
  const o = new ResizeObserver(() => {
    n++;
    if (n > 6) return;  // stop feeding the loop eventually
    // The callback resizes the shallow target every time: it is never deeper than what was just delivered.
    a.style.width = (10 + n) + 'px';
    b.style.width = (5 + n) + 'px';
  });
  t.add_cleanup(() => o.disconnect());
  o.observe(a);
  o.observe(b);
  await frames(4);
  assert_true(errors.length >= 1, 'a loop that cannot finish reports an error');
  assert_equals(errors[0][0], 'ResizeObserver loop completed with undelivered notifications.');
  assert_array_equals(errors[0].slice(1), [0, 0]);
  o.disconnect();
  await frames(2);  // the listener stays until the observer is gone
}, 'the loop limit error');

