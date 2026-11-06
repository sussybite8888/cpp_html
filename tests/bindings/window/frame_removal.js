// A frame's listeners can remove the frame in the middle of a rendering step (HTML §8.1.7.3 re-checks every document); the
// Window goes at once, the step goes on. The test is that the process survives and the page still renders.
const frames = () => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(() => setTimeout(r, 50))));

// A child that removes itself when `code` runs; `f.gone` resolves with its removal.
function child(code, style) {
  const f = document.createElement('iframe');
  f.style.width = style || '100px';
  f.srcdoc = '<!doctype html><body><img id=i srcset="data:image/gif;base64,R0lGODlhAQABAAAAACw= 1x"><script>' + code + '<\/script>';
  document.documentElement.appendChild(f);
  return f;
}

function removedBy(name, code, poke) {
  promise_test(async function() {
    const f = child(code);
    await new Promise((r) => { f.onload = r; });
    await frames();
    if (f.isConnected && poke) { poke(f); await frames(); }
    assert_false(f.isConnected, 'the listener ran');
    await frames();
  }, name);
}

const widen = (f) => { f.style.width = '140px'; };
removedBy('window resize listener removes the frame', 'onresize = function () { frameElement.remove(); };', widen);
removedBy('visual viewport resize listener removes the frame', 'visualViewport.onresize = function () { frameElement.remove(); };', widen);
removedBy('media query change listener removes the frame',
          'matchMedia("(min-width: 120px)").onchange = function () { frameElement.remove(); };', widen);
removedBy('animation frame callback removes the frame', 'requestAnimationFrame(function () { frameElement.remove(); });');
removedBy('pagereveal listener removes the frame', 'onpagereveal = function () { frameElement.remove(); };');
for (const name of ['ResizeObserver', 'IntersectionObserver']) {
  const code = 'new ' + name + '(function () { frameElement.remove(); }).observe(document.documentElement);';
  if (name in window) removedBy(name + ' callback removes the frame', code);
  else test_skip_until('webapi-observers-perf', name + ' callback removes the frame', function() {});
}
removedBy('scroll listener removes the frame',
          'document.body.style.height = "5000px"; onscroll = function () { frameElement.remove(); }; addEventListener("load", function () { scrollTo(0, 50); });');

// The owner's document.open() removes every child frame from inside the child's own listener.
promise_test(async function() {
  const outer = document.createElement('iframe');
  document.documentElement.appendChild(outer);
  const doc = outer.contentDocument;
  doc.open();
  doc.write('<!doctype html><iframe id=c style="width:100px"></iframe>');
  doc.close();
  const inner = doc.getElementById('c');
  inner.contentWindow.onresize = function() { doc.open(); doc.write('<p id=p>replaced</p>'); doc.close(); };
  await frames();
  inner.style.width = '140px';
  await frames();
  assert_true(!!doc.getElementById('p'), 'the listener ran');
  assert_false(inner.isConnected);
  await frames();
  outer.remove();
}, "the owner's document.open() from a child's resize listener");

// Both listeners on the same step: the second finds the frame gone.
promise_test(async function() {
  const f = child('');
  await new Promise((r) => { f.onload = r; });
  await frames();
  const w = f.contentWindow;
  let viewportResize = 0;
  w.visualViewport.onresize = () => ++viewportResize;
  w.onresize = () => f.remove();
  f.style.width = '140px';
  await frames();
  assert_false(f.isConnected);
  assert_equals(viewportResize, 0, 'a removed frame gets no more events');
}, 'a removed frame skips the rest of its resize step');
