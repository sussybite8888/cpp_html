// style-selectors-invalidation: what Chrome 156 shows after targeted mutations, for the sequences in invalidation_test.cpp
// (InvalidationCounts.SpellingsThatDifferOnlyInCaseKeepTheirDependencies, FormAndFieldsetValidityFollowTheirControls,
// HasFeaturesAwayFromTheWalkUp). Each row lists the computed `order` values at one checkpoint. Deliberate deviation:
// 'editable child' is 0 here because Chrome restyles only the subtree of an element whose contenteditable changed, and so
// leaves the anchor stale (any later restyle of it gives 1); the engine updates the anchor at once. Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/style-selectors-invalidation/invalidation.js --out tests/probes/style-selectors-invalidation/invalidation.chrome.json
const open = async (html) => {
  const f = document.createElement('iframe');
  f.srcdoc = html;
  document.body.append(f);
  await new Promise((r) => { f.onload = r; });
  return f.contentDocument;
};
// A written about:blank document takes its mode from the markup; a srcdoc document is never in quirks mode.
const openQuirks = async (html) => {
  const f = document.createElement('iframe');
  document.body.append(f);
  const d = f.contentDocument;
  d.open();
  d.write(html);
  d.close();
  return d;
};
const results = {};
const row = (doc, name, ...ids) => {
  results[name] = ids.map((id) => id + '=' + doc.defaultView.getComputedStyle(doc.getElementById(id)).order).join(' ');
};

const spelling = '<style>.foo .x { order: 1 } .FOO .y { order: 2 } .Foo .z { order: 3 } #Bar .x { order: 4 } #bar .y { order: 5 } .foo + .x { order: 6 } .FOO + * + .y { order: 7 }</style>' +
  '<div id=a><i id=x class=x></i><i id=y class=y></i><i id=z class=z></i></div><b id=s></b><i id=sx class=x></i><i id=sy class=y></i>';
{
  const d = await open('<!DOCTYPE html>' + spelling);
  const a = d.getElementById('a'), s = d.getElementById('s');
  row(d, 'std start', 'x', 'y', 'z');
  a.className = 'foo'; row(d, 'std .foo', 'x', 'y', 'z');
  a.className = 'FOO'; row(d, 'std .FOO', 'x', 'y', 'z');
  a.className = 'Foo'; row(d, 'std .Foo', 'x', 'y', 'z');
  a.className = ''; a.id = 'bar'; row(d, 'std #bar', 'x', 'y');
  a.id = 'Bar'; row(d, 'std #Bar', 'x', 'y');
  s.className = 'foo'; row(d, 'std .foo +', 'sx', 'sy');
  s.className = 'FOO'; row(d, 'std .FOO +', 'sx', 'sy');
}
{
  const d = await openQuirks(spelling);
  results['quirks mode'] = d.compatMode;
  const a = d.getElementById('a'), s = d.getElementById('s');
  a.className = 'fOO'; row(d, 'quirks .fOO', 'x', 'y', 'z');
  a.className = ''; row(d, 'quirks none', 'x', 'y', 'z');
  a.id = 'BAR'; row(d, 'quirks #BAR', 'x', 'y');
  s.className = 'foo'; row(d, 'quirks .foo +', 'sx', 'sy');
}
{
  const d = await open('<!DOCTYPE html><style>form:invalid .x { order: 1 } form:valid .y { order: 2 } fieldset:invalid .z { order: 3 } fieldset:valid .w { order: 4 } .h:has(form:invalid) { order: 5 }</style>' +
    '<div id=h class=h><form id=f><fieldset id=fs><fieldset id=inner><input id=in required></fieldset><i id=z class=z></i><i id=w class=w></i></fieldset><i id=x class=x></i><i id=y class=y></i></form></div>' +
    '<form id=f2><i id=x2 class=x></i><i id=y2 class=y></i></form><form id=f3><i id=x3 class=x></i><i id=y3 class=y></i></form><input id=a2 required form=f2><b id=other></b>');
  const main = ['x', 'y', 'z', 'w', 'h'];
  const el = (id) => d.getElementById(id);
  const input = () => { const i = d.createElement('input'); i.required = true; return i; };
  row(d, 'form start', ...main);
  el('in').value = 'v'; row(d, 'form typed', ...main);
  el('in').value = ''; row(d, 'form cleared', ...main);
  el('in').disabled = true; row(d, 'form disabled', ...main);
  el('in').disabled = false; row(d, 'form enabled', ...main);
  row(d, 'attr start', 'x2', 'y2');
  el('a2').value = 'v'; row(d, 'attr typed', 'x2', 'y2');
  el('a2').value = ''; row(d, 'attr cleared', 'x2', 'y2', 'x3', 'y3');
  el('a2').setAttribute('form', 'f3'); row(d, 'attr moved', 'x2', 'y2', 'x3', 'y3');
  const f3 = el('f3');
  f3.id = 'f4'; row(d, 'form renamed', 'x3', 'y3');
  f3.id = 'f3'; row(d, 'form renamed back', 'x3', 'y3');
  el('a2').removeAttribute('form'); row(d, 'attr removed', 'x3', 'y3');
  el('in').value = 'v'; row(d, 'valid again', ...main);
  const added = input();
  el('inner').append(added); row(d, 'inserted', ...main);
  added.remove(); row(d, 'removed', ...main);
  const wrapper = d.createElement('div');
  wrapper.append(input());
  el('f').append(wrapper); row(d, 'subtree inserted', ...main);
  wrapper.remove(); row(d, 'subtree removed', ...main);
  const remote = input();
  remote.setAttribute('form', 'f');
  d.body.append(remote); row(d, 'remote inserted', ...main);
  remote.remove(); row(d, 'remote removed', ...main);
}
{
  const d = await open('<!DOCTYPE html><style>.a:has(> :read-write) { order: 1 } .l:has(> :any-link) { order: 2 } .d:has(:dir(rtl)) { order: 3 } .g:has(:lang(de)) { order: 4 }</style>' +
    '<div id=a1 class=a><i id=c1></i></div><div id=a2 class=a><i id=c2></i></div><div id=top><div id=a3 class=a><i id=c3></i></div></div>' +
    '<div id=l class=l><a id=link></a></div><div id=dt><div id=d class=d><i></i></div></div><div id=gt><div id=g class=g><i></i></div></div>');
  const el = (id) => d.getElementById(id);
  el('c1').setAttribute('contenteditable', 'true'); row(d, 'editable child', 'a1');
  el('c1').removeAttribute('contenteditable'); row(d, 'editable child off', 'a1');
  el('a2').setAttribute('contenteditable', 'true'); row(d, 'editable anchor', 'a2');
  el('top').setAttribute('contenteditable', 'true'); row(d, 'editable above', 'a3');
  el('top').removeAttribute('contenteditable'); row(d, 'editable above off', 'a3');
  el('link').setAttribute('href', '#x'); row(d, 'href', 'l');
  el('dt').setAttribute('dir', 'rtl'); row(d, 'dir above', 'd');
  el('gt').setAttribute('lang', 'de'); row(d, 'lang above', 'g');
}
{
  const d = await open('<!DOCTYPE html><style>.x:has(:is(.q + .x .y)) { order: 1 } .xs:has(:is(.q ~ * > .y)) { order: 2 } .xn:has(+ .y:is(.q ~ *)) { order: 3 } .xa:has(:is(.q + * .y)) { order: 4 }</style>' +
    '<div><i id=q1></i><div id=x1 class=x><i class=y></i></div></div>' +
    '<div><i id=q2></i><i></i><div id=x2 class=xs><i class=y></i></div></div>' +
    '<div><i id=q3></i><i id=x3 class=xn></i><i class=y></i></div>' +
    '<div><i id=q4></i><div id=up><div id=x4 class=xa><i class=y></i></div></div></div>' +
    '<div id=ins><div id=x6 class=x><i class=y></i></div></div>');
  const el = (id) => d.getElementById(id);
  el('q1').className = 'q'; row(d, 'left of anchor', 'x1');
  el('q2').className = 'q'; row(d, 'further left of anchor', 'x2');
  el('q3').className = 'q'; row(d, 'left of anchor, argument right of it', 'x3');
  el('q4').className = 'q'; row(d, 'left of an ancestor', 'x4');
  const left = d.createElement('i');
  left.className = 'q';
  el('ins').insertBefore(left, el('x6')); row(d, 'left compound arrives', 'x6');
  left.remove(); row(d, 'left compound leaves', 'x6');
}
{
  const d = await open('<!DOCTYPE html><style>.a:has(:is(.u .v)) .c { order: 1 }</style><div id=a class=a><i class=v></i><i id=c class=c></i></div>');
  d.getElementById('a').classList.add('u'); row(d, 'on the anchor', 'c');
}
return { rows: results };
