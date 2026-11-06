// Hand-ported from web-platform-tests/wpt xhr/formdata/ (append, delete, get, getall, has, set, iteration,
// constructor with a form, formdata event) and html/semantics/forms/the-form-element/form-data.
test(function() {
  var fd = new FormData();
  fd.append('a', '1'); fd.append('b', '2'); fd.append('a', '3');
  assert_equals(fd.get('a'), '1');
  assert_equals(fd.get('zz'), null);
  assert_array_equals(fd.getAll('a'), ['1', '3']);
  assert_true(fd.has('b')); assert_false(fd.has('c'));
  fd.set('a', 'X');
  assert_array_equals(Array.from(fd.keys()), ['a', 'b'], 'set keeps the first position and removes the others');
  assert_equals(fd.get('a'), 'X');
  fd.set('new', 'N');
  assert_array_equals(Array.from(fd.keys()), ['a', 'b', 'new']);
  fd.delete('b');
  assert_false(fd.has('b'));
  assert_throws_js(TypeError, function() { fd.append('x'); });
  assert_throws_js(TypeError, function() { FormData(); });
  assert_equals(Object.prototype.toString.call(fd), '[object FormData]');
  fd.append('\uD800', '\uDC00');
  assert_equals(fd.get('�'), '�', 'USVString conversion');
}, 'FormData string entries');

test(function() {
  var fd = new FormData();
  var blob = new Blob(['hello'], {type: 'text/x'});
  fd.append('f', blob);
  var f = fd.get('f');
  assert_true(f instanceof File);
  assert_equals(f.name, 'blob'); assert_equals(f.type, 'text/x'); assert_equals(f.size, 5);
  fd.append('g', blob, 'named.txt');
  assert_equals(fd.get('g').name, 'named.txt');
  var file = new File(['z'], 'orig.txt', {lastModified: 7});
  fd.append('h', file);
  assert_equals(fd.get('h'), file, 'a File without a filename is kept');
  fd.append('i', file, 'other.txt');
  assert_not_equals(fd.get('i'), file);
  assert_equals(fd.get('i').name, 'other.txt'); assert_equals(fd.get('i').lastModified, 7);
  fd.set('f', 'string now');
  assert_equals(fd.get('f'), 'string now');
  fd.set('g', blob, 'again.bin');
  assert_equals(fd.get('g').name, 'again.bin');
  assert_throws_js(TypeError, function() { fd.append('x', {}, 'n'); });
}, 'FormData Blob and File entries');

test(function() {
  var fd = new FormData();
  fd.append('a', '1'); fd.append('b', '2');
  var seen = [];
  for (var e of fd) seen.push(e[0] + e[1]);
  assert_array_equals(seen, ['a1', 'b2']);
  assert_array_equals(Array.from(fd.values()), ['1', '2']);
  var e = [];
  fd.forEach(function(v, k, o) { e.push(k + v); assert_equals(o, fd); });
  assert_array_equals(e, ['a1', 'b2']);
}, 'FormData iteration');

test(function() {
  var form = document.createElement('form');
  form.innerHTML = '<input name=t value=text>' +
    '<input name=c type=checkbox checked value=yes><input name=c2 type=checkbox>' +
    '<input type=radio name=r value=1><input type=radio name=r value=2 checked>' +
    '<select name=s><option value=a>A<option value=b selected>B</select>' +
    '<textarea name=ta>line1\nline2</textarea>' +
    '<input name=dis value=x disabled>' +
    '<input type=submit name=go value=Go><button name=b1 value=B1>b</button><input type=file name=file>';
  document.body.appendChild(form);
  var fd = new FormData(form);
  assert_array_equals(Array.from(fd.keys()), ['t', 'c', 'r', 's', 'ta', 'file']);
  assert_equals(fd.get('t'), 'text'); assert_equals(fd.get('c'), 'yes'); assert_equals(fd.get('r'), '2');
  assert_equals(fd.get('s'), 'b'); assert_true(/^line1\r?\nline2$/.test(fd.get('ta')));
  var f = fd.get('file');
  assert_true(f instanceof File); assert_equals(f.name, ''); assert_equals(f.size, 0);
  assert_equals(f.type, 'application/octet-stream');
  var submit = form.querySelector('[type=submit]');
  assert_equals(new FormData(form, submit).get('go'), 'Go');
  var button = form.querySelector('button');
  assert_equals(new FormData(form, button).get('b1'), 'B1');
  assert_throws_js(TypeError, function() { new FormData(form, form.querySelector('[name=t]')); });
  var other = document.createElement('form');
  other.innerHTML = '<input type=submit>';
  assert_throws_dom('NotFoundError', function() { new FormData(form, other.firstChild); });
  assert_throws_js(TypeError, function() { new FormData({}); });
  assert_throws_js(TypeError, function() { new FormData(null); });
  assert_equals(Array.from(new FormData(undefined).keys()).length, 0);
  document.body.removeChild(form);
}, 'FormData from a form');

test(function() {
  var form = document.createElement('form');
  form.innerHTML = '<input name=a value=1>';
  document.body.appendChild(form);
  var events = [];
  form.addEventListener('formdata', function(e) {
    assert_true(e instanceof FormDataEvent);
    events.push(e.formData.get('a'));
    e.formData.append('added', 'yes');
    e.formData.set('a', 'changed');
    assert_throws_dom('InvalidStateError', function() { new FormData(form); });
  });
  var fd = new FormData(form);
  assert_array_equals(events, ['1']);
  assert_equals(fd.get('a'), 'changed');
  assert_equals(fd.get('added'), 'yes');
  document.body.removeChild(form);
}, 'the formdata event edits the entry list');
