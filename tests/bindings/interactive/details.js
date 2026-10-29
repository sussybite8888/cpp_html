// html-interactive-scripting: HTMLDetailsElement (HTML §4.11.1): open/name reflection, the toggle event task with
// its coalescing, the exclusive accordion. Page: details.html.
function nextTask() { return new Promise(function (resolve) { setTimeout(resolve, 0); }); }

promise_test(async function () {
  var d = document.createElement('details');
  document.getElementById('root').appendChild(d);
  var events = [];
  d.addEventListener('toggle', function (e) { events.push(e.oldState + '>' + e.newState); });
  assert_false(d.open);
  d.open = true;
  assert_equals(d.getAttribute('open'), '');
  await nextTask();
  assert_array_equals(events, ['closed>open']);
  d.open = false;
  d.open = true;
  d.open = false;
  await nextTask();
  assert_array_equals(events, ['closed>open', 'open>closed'], 'toggles in one task coalesce');
  d.open = true;
  d.open = false;
  await nextTask();
  assert_array_equals(events, ['closed>open', 'open>closed', 'closed>closed']);
  assert_true(d instanceof HTMLDetailsElement);
}, 'open reflection and toggle events');

test(function () {
  var a = document.getElementById('a'), b = document.getElementById('b'), c = document.getElementById('c');
  assert_equals(a.name, 'g');
  assert_true(a.open);
  b.open = true;
  assert_false(a.open, 'opening a group member closes the open one');
  c.open = true;
  assert_true(b.open, 'other groups are unaffected');
  var late = document.createElement('details');
  late.name = 'g';
  late.open = true;
  document.getElementById('root').appendChild(late);
  assert_false(late.open, 'an inserted open member closes when the group has one');
  c.name = 'g';
  assert_false(c.open, 'joining a group with an open member closes the element');
  assert_true(b.open);
}, 'the exclusive accordion of a details name group');
