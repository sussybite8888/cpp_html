// html-interactive-scripting: HTMLDialogElement (HTML §4.11.4) and CloseWatcher (HTML §6.7.1). Page: dialog.html.
var root = document.getElementById('root');

function recorder(target, types) {
  var events = [];
  types.forEach(function (type) {
    target.addEventListener(type, function (e) {
      events.push(type + (e.oldState !== undefined ? '(' + e.oldState + '>' + e.newState + ')' : '') + (e.cancelable ? '!' : ''));
    });
  });
  return events;
}

function nextTask() { return new Promise(function (resolve) { setTimeout(resolve, 0); }); }

promise_test(async function () {
  var d = document.createElement('dialog');
  root.appendChild(d);
  var events = recorder(d, ['beforetoggle', 'toggle', 'close', 'cancel']);
  assert_false(d.open);
  d.show();
  assert_true(d.open);
  assert_equals(d.getAttribute('open'), '');
  assert_array_equals(events, ['beforetoggle(closed>open)!']);
  await nextTask();
  assert_array_equals(events, ['beforetoggle(closed>open)!', 'toggle(closed>open)']);
  assert_throws_dom('InvalidStateError', function () { d.showModal(); });
  d.close('done');
  assert_false(d.open);
  assert_equals(d.returnValue, 'done');
  await nextTask();
  assert_array_equals(events.slice(2), ['beforetoggle(open>closed)', 'toggle(open>closed)', 'close']);
  d.returnValue = 'x';
  d.close();
  assert_equals(d.returnValue, 'x', 'closing a closed dialog does nothing');
}, 'show(), close(), returnValue and the toggle/close events');

promise_test(async function () {
  var d = document.createElement('dialog');
  root.appendChild(d);
  assert_equals(d.closedBy, 'none');
  d.showModal();
  assert_true(d.open);
  assert_equals(d.closedBy, 'closerequest');
  d.showModal();  // already modal: nothing
  var cancels = 0;
  d.addEventListener('cancel', function (e) {
    ++cancels;
    assert_true(e.cancelable);
    e.preventDefault();
  });
  d.requestClose('rv');
  assert_true(d.open, 'a canceled cancel event keeps the dialog open');
  assert_equals(cancels, 1);
  d.closedBy = 'none';
  assert_equals(d.getAttribute('closedby'), 'none');
  d.requestClose('rv');
  assert_true(d.open, 'requestClose() still fires cancel with closedby=none');
  assert_equals(cancels, 2);
  d.closedBy = 'ANY';
  assert_equals(d.closedBy, 'any');
  d.close();
  assert_false(d.open);
  d.closedBy = 'bogus';
  assert_equals(d.closedBy, 'none');
}, 'showModal(), requestClose() and closedBy');

test(function () {
  var d = document.createElement('dialog');
  assert_throws_dom('InvalidStateError', function () { d.showModal(); }, 'not connected');
  d.show();
  assert_true(d.open, 'show() works on a disconnected dialog');
  d.close();
  root.appendChild(d);
  d.showModal();
  d.remove();
  root.appendChild(d);
  d.close();
  d.showModal();
  d.removeAttribute('open');
  assert_false(d.open);
  d.showModal();
  assert_true(d.open, 'can be shown again after the open attribute was removed');
  d.close();
}, 'modal dialogs and removal');

test(function () {
  var d = document.createElement('dialog');
  root.appendChild(d);
  d.addEventListener('beforetoggle', function (e) { if (e.newState === 'open') e.preventDefault(); });
  d.show();
  assert_false(d.open, 'a canceled beforetoggle prevents showing');
  d.showModal();
  assert_false(d.open);
}, 'beforetoggle cancels showing');

promise_test(async function () {
  var w = new CloseWatcher();
  var events = recorder(w, ['cancel', 'close']);
  w.requestClose();
  assert_array_equals(events, ['cancel!', 'close']);
  w.requestClose();
  assert_array_equals(events, ['cancel!', 'close'], 'a closed watcher is inactive');
  var w2 = new CloseWatcher();
  var closed = 0;
  w2.onclose = function () { ++closed; };
  assert_equals(typeof w2.onclose, 'function');
  w2.oncancel = function (e) { e.preventDefault(); };
  w2.requestClose();
  assert_equals(closed, 0, 'cancel prevented the close');
  w2.close();
  assert_equals(closed, 1, 'close() skips the cancel event');
  var w3 = new CloseWatcher();
  w3.onclose = function () { ++closed; };
  w3.destroy();
  w3.close();
  assert_equals(closed, 1, 'destroyed watchers do nothing');
  var controller = new AbortController();
  var w4 = new CloseWatcher({signal: controller.signal});
  w4.onclose = function () { ++closed; };
  controller.abort();
  w4.requestClose();
  assert_equals(closed, 1, 'aborting the signal destroys the watcher');
  var w5 = new CloseWatcher({signal: AbortSignal.abort()});
  w5.onclose = function () { ++closed; };
  w5.close();
  assert_equals(closed, 1);
  assert_true(w5 instanceof EventTarget);
}, 'CloseWatcher');
