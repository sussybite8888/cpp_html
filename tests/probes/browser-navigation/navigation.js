// Chrome's behaviour for what browser-navigation does, in same-origin http child frames so that the probe survives every
// navigation. Run on http://<test server>/nav/top.html (routes in tests/http_routes/browser-navigation.py); URLs are reported
// without the origin, so the result does not depend on the port.
const out = {};
window.log = [];
out.lengths = [];
const firstLength = history.length;
const origin = location.origin;
// KURL adds a slash to the unparsable URL it reports; that is not behaviour worth matching.
const strip = (s) => String(s).split(origin).join('ORIGIN').split('http://[bad/').join('http://[bad').replace(/:\d+\/nav/, ':PORT/nav');
const wait = (ms = 60) => new Promise((r) => setTimeout(r, ms));
function onceLoad(f, fn) {
  const on = () => { f.removeEventListener('load', on); fn(); };
  f.addEventListener('load', on);
}
function takeLog() {
  const l = window.log.map(strip);
  window.log = [];
  return l;
}
function attempt(fn) {
  try {
    const v = fn();
    return v === undefined ? 'undefined' : strip(typeof v === 'object' && v !== null ? JSON.stringify(v) : v);
  } catch (e) {
    return 'threw ' + e.name + ': ' + strip(e.message);
  }
}
function frame(src, attrs = {}) {
  const f = document.createElement('iframe');
  Object.assign(f, attrs);
  if (src !== null) f.src = src;
  return new Promise((resolve) => {
    onceLoad(f, () => resolve(f));
    document.body.append(f);
  });
}
const loaded = (f) => new Promise((resolve) => onceLoad(f, resolve));
async function navigated(f, fn) {
  const done = loaded(f);
  fn();
  await done;
  await wait();
}
const dom = (f) => { try { return f.contentDocument ? strip(f.contentDocument.documentElement.outerHTML) : 'no document'; } catch (e) { return e.name; } };
const here = (f) => { try { return strip(f.contentWindow.location.href); } catch (e) { return e.name; } };

// --- document load order and unload order ---------------------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/log.html?a');
  await wait();
  out.loadOrder = takeLog();
  await navigated(f, () => { f.contentWindow.location.href = '/nav/log.html?b'; });
  out.unloadOrder = takeLog();
  f.remove();
  out.removeOrder = takeLog();
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- nested: which document hears what first ---------------------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/parent.html');
  await wait();
  out.nestedLoad = takeLog();
  await navigated(f, () => { f.contentWindow.location.href = '/nav/log.html?after'; });
  out.nestedUnload = takeLog();
  f.remove();
  takeLog();
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- history: length, push, replace, traversal, popstate -------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/log.html');
  const w = f.contentWindow;
  await wait();
  takeLog();
  const r = {};
  const len0 = history.length;
  r.frameInsertAddsNothing = w.history.length === len0;
  r.statePre = attempt(() => w.history.state);
  w.history.pushState({a: 1}, '', '?pushed');
  r.afterPush = [w.history.length - len0, here(f), attempt(() => w.history.state)];
  r.stateIdentity = w.history.state === w.history.state;
  const original = {deep: {v: 1}};
  w.history.replaceState(original, '', '#replaced');
  r.stateIsClone = w.history.state !== original && w.history.state.deep.v === 1;
  r.afterReplace = [w.history.length - len0, here(f), attempt(() => w.history.state)];
  r.pushLog = takeLog();
  w.history.pushState(1, '', '?third');
  w.history.back();
  r.syncAfterBack = here(f);
  await wait();
  r.afterBack = [here(f), attempt(() => w.history.state), takeLog()];
  w.history.back();
  await wait();
  r.afterBack2 = [here(f), attempt(() => w.history.state), takeLog()];
  w.history.go(2);
  await wait();
  r.afterGo2 = [here(f), attempt(() => w.history.state), takeLog()];
  w.history.forward();
  await wait();
  r.forwardAtEnd = [here(f), takeLog()];
  w.history.go(-100);
  await wait();
  r.farBack = [here(f), takeLog()];
  w.location.hash = 'one';
  r.hashSync = here(f);
  r.hashLogSync = takeLog();
  await wait();
  r.hashLog = [takeLog(), w.history.length - len0];
  w.location.hash = 'one';
  await wait();
  r.sameHash = [takeLog(), w.history.length - len0];
  w.location.hash = '';
  await wait();
  r.emptyHash = [here(f), takeLog(), w.history.length - len0];
  w.location.href = w.location.href;
  await wait();
  r.sameURLWithFragment = [here(f), takeLog(), w.history.length - len0];
  await navigated(f, () => { w.location.href = '/nav/log.html'; });
  r.newDocument = [here(f), f.contentWindow.history.length - len0];
  takeLog();
  await navigated(f, () => { f.contentWindow.location.href = f.contentWindow.location.href; });
  r.sameURLNoFragment = [here(f), f.contentWindow.history.length - len0];
  takeLog();
  await navigated(f, () => { f.contentWindow.history.back(); });
  r.crossDocumentBack = [here(f), attempt(() => f.contentWindow.history.state), takeLog(), f.contentWindow.history.length - len0];
  await navigated(f, () => { f.contentWindow.location.reload(); });
  r.reload = [here(f), attempt(() => f.contentWindow.history.state), f.contentWindow.history.length - len0];
  takeLog();
  await navigated(f, () => { f.contentWindow.history.go(0); });
  r.goZero = [here(f), f.contentWindow.history.length - len0];
  takeLog();
  out.history = r;
  f.remove();
  await wait();
  out.lengthAfterRemoval = history.length - len0;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- pushState rules -----------------------------------------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/blank.html');
  const h = f.contentWindow.history;
  const len = h.length;
  const r = {};
  r.crossOrigin = attempt(() => h.pushState(null, '', 'http://other.invalid/'));
  r.otherPort = attempt(() => h.pushState(null, '', origin.replace(/:\d+$/, ':1') + '/'));
  r.badURL = attempt(() => h.pushState(null, '', 'http://[bad'));
  r.fn = attempt(() => h.pushState(function() {}, '')).split(':')[0];
  r.symbol = attempt(() => h.pushState(Symbol('x'), '')).split(':')[0];
  r.noArgs = attempt(() => h.pushState());
  r.oneArg = attempt(() => h.pushState(1));
  r.unusedNull = attempt(() => h.pushState(1, null));
  r.lengthUnchangedByErrors = h.length - len;
  r.nullURL = attempt(() => h.replaceState('n', '', null));
  r.undefinedURL = attempt(() => h.replaceState('u', '', undefined));
  r.afterNull = here(f);
  r.emptyURL = attempt(() => h.replaceState('e', '', ''));
  r.afterEmpty = here(f);
  r.scrollRestorationDefault = h.scrollRestoration;
  h.scrollRestoration = 'manual';
  r.scrollRestorationSet = h.scrollRestoration;
  h.scrollRestoration = 'bogus';
  r.scrollRestorationBogus = h.scrollRestoration;
  h.scrollRestoration = 'auto';
  r.scrollRestorationInherited = (() => {
    h.scrollRestoration = 'manual';
    h.pushState(null, '', '?sr');
    const v = h.scrollRestoration;
    h.scrollRestoration = 'auto';
    return v;
  })();
  r.goNaN = attempt(() => h.go(NaN));
  await wait(100);
  r.goNaNReloaded = f.contentWindow.history !== h;
  const stale = f.contentWindow;
  const staleHistory = stale.history;
  const staleLocation = stale.location;
  f.remove();
  r.detached = {
    length: attempt(() => staleHistory.length),
    state: attempt(() => staleHistory.state),
    push: attempt(() => staleHistory.pushState(null, '')),
    go: attempt(() => staleHistory.go(-1)),
    back: attempt(() => staleHistory.back()),
    sr: attempt(() => staleHistory.scrollRestoration),
    href: attempt(() => staleLocation.href),
    origin: attempt(() => staleLocation.origin),
    pathname: attempt(() => staleLocation.pathname),
    hash: attempt(() => staleLocation.hash),
    ancestors: attempt(() => staleLocation.ancestorOrigins.length),
    setHref: attempt(() => { staleLocation.href = '/nav/log.html'; return 'ok'; }),
    assign: attempt(() => staleLocation.assign('/nav/log.html')),
    reload: attempt(() => staleLocation.reload()),
  };
  out.pushStateRules = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- location setters ----------------------------------------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/blank.html?q#h');
  const w = f.contentWindow;
  const l = w.location;
  const r = {};
  r.members = {href: strip(l.href), origin: strip(l.origin), protocol: l.protocol, host: strip(l.host).replace(/:\d+/, ':PORT').replace(/^127.0.0.1|localhost/, 'HOST'), pathname: l.pathname, search: l.search, hash: l.hash, str: strip(String(l)), json: strip(JSON.stringify(l)).length > 0};
  r.ancestors = [l.ancestorOrigins.length, strip(l.ancestorOrigins[0]), l.ancestorOrigins.contains(origin), strip(l.ancestorOrigins.item(0)), l.ancestorOrigins.item(5), l.ancestorOrigins === l.ancestorOrigins, Object.prototype.toString.call(l.ancestorOrigins)];
  r.protocolBad = attempt(() => { l.protocol = '1bad'; return 'ok'; });
  r.protocolEmpty = attempt(() => { l.protocol = ''; return 'ok'; });
  r.protocolNonHttp = attempt(() => { l.protocol = 'ftp'; return here(f); });
  await wait();
  r.afterNonHttp = here(f);
  r.hostEmpty = attempt(() => { l.host = ''; return 'ok'; });
  r.portBad = attempt(() => { l.port = 'abc'; return 'ok'; });
  await wait();
  r.afterBad = here(f);
  r.hrefBad = attempt(() => { l.href = 'http://[bad'; return 'ok'; });
  r.assignBad = attempt(() => l.assign('http://[bad'));
  r.replaceBad = attempt(() => l.replace('http://[bad'));
  r.locationBad = attempt(() => { w.location = 'http://[bad'; return 'ok'; });
  const len = w.history.length;
  w.location.hash = '#x y';
  r.hashEncoded = [here(f), l.hash];
  w.location.hash = '#';
  r.hashOnlyMark = [here(f), l.hash];
  r.searchChange = await (async () => {
    await navigated(f, () => { f.contentWindow.location.search = '?new'; });
    return here(f);
  })();
  r.searchEmpty = await (async () => {
    await navigated(f, () => { f.contentWindow.location.search = ''; });
    return here(f);
  })();
  r.pathname = await (async () => {
    await navigated(f, () => { f.contentWindow.location.pathname = '/nav/other.html'; });
    return here(f);
  })();
  takeLog();
  r.assign = await (async () => {
    await navigated(f, () => { f.contentWindow.location.assign('blank.html?assigned'); });
    return here(f);
  })();
  r.replace = await (async () => {
    const before = f.contentWindow.history.length;
    await navigated(f, () => { f.contentWindow.location.replace('blank.html?replaced'); });
    return [here(f), f.contentWindow.history.length - before];
  })();
  r.windowLocationString = await (async () => {
    await navigated(f, () => { f.contentWindow.location = '/nav/blank.html?viaWindow'; });
    return here(f);
  })();
  // The URL is parsed against the entry settings object: this file's document, not the frame's.
  r.entryBase = await (async () => {
    await navigated(f, () => { f.contentWindow.location.href = '/nav/other.html'; });
    takeLog();
    await navigated(f, () => { f.contentWindow.location.href = '?entry'; });
    return here(f);
  })();
  out.locationSetters = r;
  f.remove();
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- response types ------------------------------------------------------------------------------------------------
await (async () => {
  const r = {};
  for (const [name, path] of [['text', 'text.txt'], ['json', 'data.json'], ['css', 'style.css'], ['js', 'app.js'], ['image', 'pixel.png'], ['xml', 'doc.xml'], ['xhtml', 'doc.xhtml'], ['svg', 'doc.svg'], ['notfound', 'notfound']]) {
    const f = await frame('/nav/' + path);
    await wait();
    const doc = f.contentDocument;
    r[name] = {type: doc && doc.contentType, title: doc && doc.title, cs: doc && doc.characterSet, html: dom(f), url: here(f), readyState: doc && doc.readyState};
    f.remove();
  }
  for (const [name, path] of [['binary', 'binary'], ['attachment', 'attachment'], ['nocontent', 'nocontent'], ['reset', 'reset'], ['emptyerror', 'emptyerror']]) {
    const f = await frame('/nav/blank.html');
    const w = f.contentWindow;
    let loads = 0;
    f.addEventListener('load', () => { loads++; });
    w.location.href = '/nav/' + path;
    await wait(150);
    r[name + 'AfterLoad'] = {url: here(f), sameWindow: f.contentWindow === w, loads};
    f.remove();
    const g = document.createElement('iframe');
    let initialLoads = 0;
    g.addEventListener('load', () => { initialLoads++; });
    g.src = '/nav/' + path;
    document.body.append(g);
    await wait(150);
    r[name + 'Initial'] = {url: here(g), loads: initialLoads};
    g.remove();
  }
  out.responses = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- redirect, fragment, streaming ---------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const f = await frame('/nav/redirect');
  r.redirect = here(f);
  await navigated(f, () => { f.contentWindow.location.href = '/nav/redirect#keep'; });
  r.redirectKeepsFragment = here(f);
  await navigated(f, () => { f.contentWindow.location.href = '/nav/redirect?f=own#keep'; });
  r.redirectOwnFragment = here(f);
  f.remove();
  takeLog();
  window.partial = '';
  const s = await frame('/nav/slow.html');
  r.streamed = window.partial;
  s.remove();
  out.misc = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- fragments and scrolling ---------------------------------------------------------------------------------------
await (async () => {
  const f = await frame('/nav/tall.html#target');
  const w = f.contentWindow;
  await wait();
  const r = {};
  r.onLoad = {scrollY: w.scrollY, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').id};
  w.location.hash = '#mid';
  r.mid = {scrollY: w.scrollY, matches: f.contentDocument.querySelector(':target').id};
  w.location.hash = '#top';
  r.top = {scrollY: w.scrollY, matches: f.contentDocument.querySelector(':target')};
  w.location.hash = '#named';
  r.named = {scrollY: w.scrollY > 0, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').localName};
  w.location.hash = '#nothing';
  r.nothing = {scrollY: w.scrollY > 0, matches: f.contentDocument.querySelector(':target')};
  w.location.hash = '#sp%20ace';
  r.percent = {scrollY: w.scrollY > 0, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').id, hash: w.location.hash};
  w.location.hash = '';
  r.empty = {scrollY: w.scrollY, matches: f.contentDocument.querySelector(':target')};
  await wait();
  // pushState does not scroll or change :target; traversal restores scroll
  w.location.hash = '#target';
  const atTarget = w.scrollY;
  w.history.pushState(null, '', '#mid');
  r.pushNoScroll = {same: w.scrollY === atTarget, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').id};
  w.scrollTo(0, 123);
  w.history.back();
  await wait();
  r.backRestores = {same: w.scrollY === atTarget, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').id, hash: w.location.hash};
  w.history.forward();
  await wait();
  r.forwardRestores = {scrollY: w.scrollY, matches: f.contentDocument.querySelector(':target') && f.contentDocument.querySelector(':target').id};
  w.history.scrollRestoration = 'manual';
  w.scrollTo(0, 50);
  w.history.back();
  await wait();
  r.manualKeeps = {scrollY: w.scrollY, restoration: w.history.scrollRestoration};
  w.history.scrollRestoration = 'auto';
  await navigated(f, () => { w.location.href = '/nav/log.html'; });
  await navigated(f, () => { f.contentWindow.history.back(); });
  r.crossDocumentBack = {scrollY: f.contentWindow.scrollY > 0};
  out.fragments = r;
  f.remove();
  takeLog();
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- javascript: URLs ---------------------------------------------------------------------------------------------
await (async () => {
  const r = {};
  window.jsRan = [];
  const f = await frame("javascript:'<p id=fromjs>hello</p>'");
  await wait();
  r.stringResult = {html: dom(f), url: here(f)};
  f.remove();
  let loads = 0;
  const g = document.createElement('iframe');
  g.addEventListener('load', () => { loads++; });
  g.src = "javascript:parent.jsRan.push('void');void 0";
  document.body.append(g);
  r.syncRan = window.jsRan.length;
  await wait();
  r.voidResult = {ran: window.jsRan.slice(), loads, url: here(g), html: dom(g)};
  g.remove();
  const b = await frame('/nav/log.html?js');
  const before = b.contentWindow;
  takeLog();
  b.contentWindow.location.href = "javascript:parent.jsRan.push('here:' + location.search);1+1";
  r.hrefSync = window.jsRan.length;
  await wait();
  r.hrefNoString = {ran: window.jsRan.slice(), same: b.contentWindow === before, log: takeLog(), url: here(b)};
  const len = b.contentWindow.history.length;
  await navigated(b, () => { b.contentWindow.location.href = "javascript:'<p>replaced</p>'"; });
  r.hrefString = {html: dom(b), url: here(b), lenDelta: b.contentWindow.history.length - len, log: takeLog()};
  b.remove();
  const c = await frame('/nav/blank.html');
  c.contentWindow.location.href = "javascript:syntax error here";
  await wait();
  r.syntaxError = here(c);
  c.contentWindow.location.href = 'javascript:%27%3Cp%3Eencoded%3C%2Fp%3E%27';
  await wait();
  r.percentDecoded = dom(c);
  c.remove();
  out.javascriptURLs = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- frames: srcdoc, about:blank, removal, late navigation, stop, document.open -----------------------------------------------
await (async () => {
  const r = {};
  const s = await frame(null, {srcdoc: '<p id=x>s</p><script>parent.srcdocBase = document.baseURI; parent.srcdocURL = location.href; parent.srcdocOrigin = self.origin;<\/script>'});
  r.srcdoc = {base: strip(window.srcdocBase), url: window.srcdocURL, origin: strip(window.srcdocOrigin), sameDoc: !!s.contentDocument};
  await navigated(s, () => { s.srcdoc = '<p>second'; });
  r.srcdocAgain = {html: dom(s), url: here(s)};
  s.remove();
  const a = document.createElement('iframe');
  document.body.append(a);
  r.initial = {url: here(a), html: dom(a), ready: a.contentDocument.readyState, title: a.contentDocument.title, base: strip(a.contentDocument.baseURI), origin: strip(a.contentWindow.origin)};
  let loads = 0;
  a.addEventListener('load', () => { loads++; });
  a.src = 'about:blank';
  r.aboutBlankSync = loads;
  await wait();
  r.aboutBlankLoads = loads;
  a.src = '/nav/blank.html';
  await wait();
  a.src = '';
  await wait();
  r.emptySrc = here(a);
  a.removeAttribute('src');
  await wait();
  r.removedSrc = here(a);
  a.remove();
  // A frame navigated after the parent's load event fires load at its owner again.
  const late = await frame('/nav/blank.html');
  loads = 0;
  late.addEventListener('load', () => { loads++; });
  await navigated(late, () => { late.contentWindow.location.href = '/nav/blank.html?2'; });
  r.lateLoads = loads;
  // document.open on a frame.
  const o = await frame('/nav/blank.html?open');
  loads = 0;
  o.addEventListener('load', () => { loads++; });
  const doc = o.contentDocument;
  const before = o.contentWindow;
  const beforeLen = before.history.length;
  doc.open();
  r.openReady = doc.readyState;
  doc.write('<p id=written>w</p>');
  doc.close();
  r.openSameDocument = o.contentDocument === doc;
  r.openReadyClosed = doc.readyState;
  await wait();
  r.openDone = {loads, ready: doc.readyState, url: here(o), html: dom(o), sameWindow: o.contentWindow === before, len: before.history.length - beforeLen};
  o.remove();
  // window.stop in a frame during parsing.
  const st = document.createElement('iframe');
  loads = 0;
  st.addEventListener('load', () => { loads++; });
  st.srcdoc = '<script>parent.stopLog = [];document.addEventListener("DOMContentLoaded",()=>parent.stopLog.push("dcl"));addEventListener("load",()=>parent.stopLog.push("load"));document.addEventListener("readystatechange",()=>parent.stopLog.push(document.readyState));stop();parent.stopLog.push("after stop " + document.readyState);<\/script><p>dropped</p>';
  document.body.append(st);
  await wait(100);
  r.stop = {log: window.stopLog, loads, html: dom(st), ready: st.contentDocument.readyState};
  st.remove();
  // Navigating cancels: a second navigation before the first response wins; an entry is added only for the winner.
  const race = await frame('/nav/blank.html?r0');
  await wait();
  const raceLen = race.contentWindow.history.length;
  race.contentWindow.location.href = '/nav/blank.html?r1';
  race.contentWindow.location.href = '/nav/blank.html?r2';
  await loaded(race);
  await wait();
  r.race = [here(race), race.contentWindow.history.length - raceLen];
  race.remove();
  // Navigation during unload is ignored; beforeunload's cancel in a page without user activation is ignored too.
  const u = await frame('/nav/blank.html?u0');
  u.contentWindow.addEventListener('beforeunload', (e) => { e.preventDefault(); e.returnValue = 'stay'; });
  u.contentWindow.addEventListener('unload', () => { u.contentWindow.location.href = '/nav/blank.html?fromUnload'; });
  await navigated(u, () => { u.contentWindow.location.href = '/nav/blank.html?u1'; });
  r.unloadNavigation = here(u);
  u.remove();
  out.frames = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- forms ------------------------------------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const sink = await frame('/nav/blank.html', {name: 'sink'});
  const form = document.createElement('form');
  form.target = 'sink';
  form.action = '/nav/echo?initial=1';
  form.innerHTML = '<input name=a value="x y"><input name=b value="é&amp;">';
  document.body.append(form);
  const text = () => sink.contentDocument.getElementById('out').textContent;
  await navigated(sink, () => form.submit());
  r.get = strip(text());
  r.getURL = here(sink);
  form.method = 'post';
  await navigated(sink, () => form.submit());
  r.post = strip(text());
  r.postURL = here(sink);
  form.enctype = 'text/plain';
  await navigated(sink, () => form.submit());
  r.postPlain = strip(text());
  form.enctype = 'multipart/form-data';
  await navigated(sink, () => form.submit());
  r.postMultipart = strip(text()).replace(/-{4,}[A-Za-z0-9]+/g, 'BOUNDARY').replace(/boundary=\S+/, 'boundary=B');
  form.enctype = 'application/x-www-form-urlencoded';
  // Two submissions in one task: only the last navigates.
  form.action = '/nav/echo?first';
  form.submit();
  form.action = '/nav/echo?second';
  await navigated(sink, () => form.submit());
  r.lastSubmissionWins = here(sink);
  // A later location change in the same task loses to the planned submission.
  form.action = '/nav/echo?submitted';
  form.submit();
  await navigated(sink, () => { sink.contentWindow.location.href = '/nav/blank.html?locationAfterSubmit'; });
  r.submitThenLocation = here(sink);
  await wait(100);
  r.submitThenLocationFinal = here(sink);
  // POST and history: back to the POST result re-posts.
  form.action = '/nav/echo?posted';
  await navigated(sink, () => form.submit());
  await navigated(sink, () => { sink.contentWindow.location.href = '/nav/blank.html?afterPost'; });
  await navigated(sink, () => { sink.contentWindow.history.back(); });
  r.backToPost = strip(text());
  // A form without a target in a frame, a form with an unknown target, _self/_parent/_top names.
  form.remove();
  const inner = await frame(null, {srcdoc: '<form id=f action="/nav/echo?srcdoc" method=get><input name=q value=1></form>'});
  await navigated(inner, () => inner.contentDocument.getElementById('f').submit());
  r.fromSrcdoc = here(inner);
  inner.remove();
  sink.remove();
  takeLog();
  out.forms = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- meta refresh ----------------------------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const f = await frame('/nav/refresh0');
  const len = f.contentWindow.history.length;
  await loaded(f);
  r.zero = [here(f), f.contentWindow.history.length - len];
  f.remove();
  takeLog();
  const h = await frame('/nav/refreshheader');
  await loaded(h);
  r.header = here(h);
  h.remove();
  takeLog();
  out.refresh = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- joint session history across frames ------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const len0 = history.length;
  const a = await frame('/nav/blank.html?a0');
  const b = await frame('/nav/blank.html?b0');
  await navigated(a, () => { a.contentWindow.location.href = '/nav/blank.html?a1'; });
  await navigated(b, () => { b.contentWindow.location.href = '/nav/blank.html?b1'; });
  history.pushState('top', '', '?topPushed');
  r.length = history.length - len0;
  r.childSeesLength = a.contentWindow.history.length - len0;
  const popped = [];
  const onpop = (e) => popped.push(['top', e.state]);
  window.addEventListener('popstate', onpop);
  history.back();
  await wait(100);
  r.back1 = {a: here(a), b: here(b), top: strip(location.href).replace(/.*\/nav/, '/nav'), state: history.state, popped: popped.slice()};
  await navigated(b, () => { history.back(); });
  r.back2 = {a: here(a), b: here(b), top: strip(location.href).replace(/.*\/nav/, '/nav')};
  await navigated(a, () => { a.contentWindow.history.back(); });
  r.back3 = {a: here(a), b: here(b)};
  await navigated(b, () => { history.go(2); });
  r.forward2 = {a: here(a), b: here(b)};
  await wait(100);
  r.forward2Later = {a: here(a), b: here(b)};
  history.forward();
  await wait(100);
  r.forward3 = {top: strip(location.href).replace(/.*\/nav/, '/nav'), state: history.state, popped: popped.slice()};
  window.removeEventListener('popstate', onpop);
  a.remove();
  b.remove();
  history.replaceState(null, '', location.pathname);
  // Traversal restores a child frame's navigated URL when its parent reloads from history.
  const p = await frame('/nav/parent.html');
  const lenP = history.length;
  const kid = p.contentDocument.querySelector('iframe');
  await navigated(kid, () => { kid.contentWindow.location.href = '/nav/log.html?kid2'; });
  await navigated(p, () => { p.contentWindow.location.href = '/nav/log.html?away'; });
  await navigated(p, () => { history.back(); });
  await wait(100);
  const kidNow = p.contentDocument.querySelector('iframe');
  r.restoredChild = {parent: here(p), child: here(kidNow), delta: history.length - lenP};
  await navigated(p, () => { p.contentWindow.location.reload(); });
  await wait(100);
  r.childAfterReload = here(p.contentDocument.querySelector('iframe'));
  p.remove();
  takeLog();
  out.joint = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- cross-origin navigation permissions -------------------------------------------------------------------------------
await (async () => {
  const r = {};
  // A data: child (opaque origin) trying to navigate others; it reports through postMessage.
  const source = (body) => 'data:text/html,' + encodeURIComponent('<!DOCTYPE html><script>' + body + '<\/script>');
  const run = async (body) => {
    const got = new Promise((resolve) => {
      const on = (e) => { window.removeEventListener('message', on); resolve(e.data); };
      window.addEventListener('message', on);
    });
    const f = document.createElement('iframe');
    f.name = 'runner';
    f.src = source(body);
    document.body.append(f);
    const value = await got;
    await wait();
    f.remove();
    return strip(value);
  };
  const attemptIn = (expr) => `var r; try { ${expr}; r = "ok"; } catch (e) { r = e.name; } parent.postMessage(r, "*");`;
  const top1 = location.href;
  r.topLocationSet = await run(attemptIn('parent.location.href = "about:blank#blocked"'));
  r.topLocationAssignProperty = await run(attemptIn('parent.location = "about:blank#blocked"'));
  r.topReplace = await run(attemptIn('parent.location.replace("about:blank#blocked")'));
  r.topStayed = location.href === top1;
  const sib = await frame('/nav/blank.html', {name: 'sibling'});
  r.siblingByIndex = await run(attemptIn('parent[0].location.href = "/nav/blank.html?x"'));
  await wait();
  r.sibling = here(sib);
  sib.remove();
  // A same-origin parent navigating a cross-origin child, and the child navigating itself and its own child.
  const data = await frame(source('document.title="d"'));
  await navigated(data, () => { data.contentWindow.location.href = location.origin + '/nav/blank.html?fromParent'; });
  r.parentNavigatesChild = here(data);
  await navigated(data, () => { data.src = source('document.title="d"'); });
  r.dataFromParentDoc = (() => { try { return data.contentDocument === null; } catch (e) { return e.name; } })();
  data.remove();
  const sandboxed = await frame(null, {srcdoc: "<script>let r; try { parent.document; r = 'same'; } catch (e) { r = e.name; } parent.postMessage(r, '*');<\/script>", sandbox: 'allow-scripts'});
  await wait();
  r.sandboxOrigin = sandboxed.contentDocument === null;
  sandboxed.remove();
  const noScripts = await frame(null, {srcdoc: "<script>parent.noScriptsRan = true;<\/script><p>x", sandbox: 'allow-same-origin'});
  r.sandboxNoScripts = [window.noScriptsRan === true, noScripts.contentDocument.body.textContent];
  noScripts.remove();
  const noForms = await frame(null, {srcdoc: '<form id=f action="/nav/echo?blocked"></form>', sandbox: 'allow-same-origin'});
  noForms.contentDocument.getElementById('f').submit();
  await wait(100);
  r.sandboxNoForms = here(noForms);
  noForms.remove();
  // Frame-busting from a sandboxed child (no allow-top-navigation).
  const busted = await frame(null, {srcdoc: "<script>try { parent.location.href = '/nav/blank.html?busted'; parent.postMessage('ok', '*'); } catch (e) { parent.postMessage(e.name, '*'); }<\/script>", sandbox: 'allow-scripts'});
  await wait();
  r.sandboxTopStayed = location.href === top1;
  busted.remove();
  out.permissions = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- a declarative refresh never runs a javascript: URL --------------------------------------------------------------------
await (async () => {
  const r = {};
  window.refreshRan = 0;
  for (const route of ['refreshjs', 'refreshjsheader']) {
    const f = await frame('/nav/' + route);
    await wait(150);
    r[route] = {ran: window.refreshRan, url: here(f), stayed: !!f.contentDocument.getElementById('stayed')};
    f.remove();
  }
  // The element written into a blank frame by script, where the refresh is still no script of ours.
  const b = await frame(null);
  const written = b.contentDocument;
  written.open();
  written.write("<meta http-equiv=refresh content='0; url=javascript:parent.refreshRan=2'><p id=stayed>w</p>");
  written.close();
  await wait(150);
  r.written = {ran: window.refreshRan, stayed: !!written.getElementById('stayed')};
  b.remove();
  // The element appended to a blank frame's own document: no script is running when it fires, and it is no owner's navigation.
  const c = await frame(null);
  const meta = c.contentDocument.createElement('meta');
  meta.httpEquiv = 'refresh';
  meta.content = '0; url=javascript:parent.refreshRan=3';
  c.contentDocument.head.append(meta);
  await wait(150);
  r.appended = {ran: window.refreshRan, url: here(c)};
  c.remove();
  out.refreshJavascript = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- location.hash with nothing to change --------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const f = await frame('/nav/log.html?hash');
  await wait();
  takeLog();
  const w = f.contentWindow;
  const len = w.history.length;
  const step = async (value) => {
    w.location.hash = value;
    await wait();
    return {url: here(f), len: w.history.length - len, hash: w.location.hash, log: takeLog()};
  };
  r.emptyOnNone = await step('');
  r.markOnNone = await step('#');
  r.toX = await step('#x');
  r.xAgain = await step('x');
  r.emptyOnX = await step('');
  r.emptyOnEmpty = await step('');
  r.markOnEmpty = await step('#');
  f.remove();
  takeLog();
  out.hashNoChange = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- document.open on a blank frame ---------------------------------------------------------------------------------------
await (async () => {
  const r = {};
  const blank = (attrs) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs || {});
    document.body.append(f);
    f.loads = 0;
    f.addEventListener('load', () => { f.loads++; });
    return f;
  };
  // The written document stays same-origin with its parent, and takes the opener's URL.
  {
    const f = blank();
    const d = f.contentDocument;
    r.initial = {url: d.URL, location: d.location.href, referrer: strip(d.referrer), origin: strip(f.contentWindow.origin), compat: d.compatMode};
    window.writtenSaw = 'nothing';
    d.open();
    r.opened = {url: strip(d.URL), base: strip(d.baseURI), location: strip(f.contentWindow.location.href), origin: strip(f.contentWindow.origin), ready: d.readyState,
                contentDocument: f.contentDocument === d, contentWindowDocument: f.contentWindow.document === d, referrer: strip(d.referrer), compat: d.compatMode};
    d.write("<script>try { parent.writtenSaw = [parent.document.title, parent.location.pathname, window.origin === parent.origin, document === parent.document.querySelector('iframe:last-of-type').contentDocument]; } catch (e) { parent.writtenSaw = e.name; }<\/script><p id=w>w</p>");
    r.writtenScript = window.writtenSaw;
    d.close();
    r.closed = {ready: d.readyState, loads: f.loads, contentDocument: f.contentDocument === d, contentWindowDocument: f.contentWindow.document === d, html: strip(d.documentElement.outerHTML), url: strip(d.URL)};
    await wait();
    r.settled = {ready: d.readyState, loads: f.loads, url: strip(d.URL), contentDocument: f.contentDocument === d};
    // Again, on the document that was written.
    d.open();
    d.write('<p>again</p>');
    d.close();
    r.again = {ready: d.readyState, loads: f.loads};
    await wait();
    r.againSettled = f.loads;
    // A navigation afterwards works, and fires `load` as usual.
    await navigated(f, () => { f.contentWindow.location.href = '/nav/blank.html?afterOpen'; });
    r.navigatedAfter = {url: here(f), loads: f.loads};
    f.remove();
  }
  // onload set first, and the handler's readyState.
  {
    const f = blank();
    const d = f.contentDocument;
    let ran = 'no';
    f.onload = () => { ran = d.readyState; };
    d.open();
    d.write('<p>x</p>');
    d.close();
    r.onload = ran;
    await wait();
    r.onloadLater = ran;
    f.remove();
  }
  // write followed by a later close; nothing without close.
  {
    const f = blank();
    const d = f.contentDocument;
    d.write('<p>implicit</p>');
    r.implicitOpen = {url: strip(d.URL), ready: d.readyState, loads: f.loads, contentDocument: f.contentDocument === d};
    await wait();
    r.beforeClose = {ready: d.readyState, loads: f.loads};
    d.close();
    r.afterClose = {ready: d.readyState, loads: f.loads};
    await wait();
    r.afterCloseSettled = {ready: d.readyState, loads: f.loads};
    f.remove();
  }
  // The written window's own load event, and the order against the owner's.
  {
    const f = blank();
    const d = f.contentDocument;
    window.openOrder = [];
    f.addEventListener('load', () => { window.openOrder.push('owner'); });
    d.open();
    d.write("<body onload=\"parent.openOrder.push('body')\"><script>addEventListener('load', () => parent.openOrder.push('window ' + document.readyState)); addEventListener('pageshow', () => parent.openOrder.push('pageshow'));document.addEventListener('DOMContentLoaded', () => parent.openOrder.push('dcl'));<\/script>");
    d.close();
    window.openOrder.push('closed');
    await wait();
    r.order = window.openOrder;
    f.remove();
  }
  // A written image delays the load event.
  {
    const f = blank();
    const d = f.contentDocument;
    d.open();
    d.write('<img src="/nav/pixel.png?delay">');
    d.close();
    r.withImage = {ready: d.readyState, loads: f.loads};
    await wait(150);
    r.withImageLater = {ready: d.readyState, loads: f.loads};
    f.remove();
  }
  // A frame loaded over http takes no owner load from document.open; its window hears one.
  {
    const f = await frame('/nav/blank.html?httpOpen');
    f.loads = 0;
    f.addEventListener('load', () => { f.loads++; });
    const d = f.contentDocument;
    window.openOrder = [];
    d.open();
    d.write("<script>addEventListener('load', () => parent.openOrder.push('window ' + document.readyState));<\/script>");
    d.close();
    r.httpClosed = {ready: d.readyState, loads: f.loads, order: window.openOrder.slice()};
    await wait();
    r.httpSettled = {ready: d.readyState, loads: f.loads, order: window.openOrder.slice(), url: here(f)};
    f.remove();
  }
  // The same with the frame's load event over, which the continuation above still runs inside of.
  for (const [name, src, attrs] of [['httpLater', '/nav/blank.html?httpLater', {}], ['srcdocLater', null, {srcdoc: '<p>s</p>'}], ['dataLater', 'data:text/html,<p>d</p>', {}]]) {
    const f = await frame(src, attrs);
    await wait();
    f.loads = 0;
    f.addEventListener('load', () => { f.loads++; window.openOrder.push('owner'); });
    let d, entry = {};
    try {
      d = f.contentDocument;
      window.openOrder = [];
      d.open();
      entry.opened = {url: strip(d.URL), origin: strip(f.contentWindow.origin)};
      d.write("<body onload=\"parent.openOrder.push('body')\"><script>addEventListener('load', () => parent.openOrder.push('window ' + document.readyState)); addEventListener('pageshow', () => parent.openOrder.push('pageshow'));<\/script>");
      d.close();
      window.openOrder.push('closed');
      entry.closed = {ready: d.readyState, loads: f.loads};
      await wait();
      entry.settled = {ready: d.readyState, loads: f.loads, order: window.openOrder.slice()};
    } catch (e) { entry = e.name; }
    r[name] = d ? entry : 'no document';
    f.remove();
  }
  // A document.close() called from the frame's own load handler.
  {
    const f = await frame('/nav/blank.html?fromLoad');
    await wait();
    window.openOrder = [];
    let nested = 0;
    const d = f.contentDocument;
    f.addEventListener('load', () => {
      window.openOrder.push('owner ' + nested);
      if (nested++ === 0) { d.open(); d.write('<p>inner</p>'); d.close(); window.openOrder.push('inner closed ' + d.readyState); }
    });
    d.open();
    d.write('<p>outer</p>');
    d.close();
    await wait();
    r.fromLoad = {order: window.openOrder.slice(), html: dom(f)};
    f.remove();
  }
  // about:blank asked for by src, and srcdoc.
  {
    const f = await frame('about:blank');
    f.loads = 0;
    f.addEventListener('load', () => { f.loads++; });
    const d = f.contentDocument;
    d.open();
    d.write('<p>x</p>');
    d.close();
    r.srcBlank = {loads: f.loads, same: f.contentDocument === d, url: strip(d.URL)};
    await wait();
    r.srcBlankSettled = f.loads;
    f.remove();
    const s = await frame(null, {srcdoc: '<p>s</p>'});
    s.loads = 0;
    s.addEventListener('load', () => { s.loads++; });
    const sd = s.contentDocument;
    sd.open();
    sd.write('<p>x</p>');
    sd.close();
    r.srcdoc = {loads: s.loads, same: s.contentDocument === sd, url: strip(sd.URL), origin: strip(s.contentWindow.origin)};
    await wait();
    r.srcdocSettled = s.loads;
    s.remove();
  }
  // Opening a frame with a navigation under way.
  {
    const f = document.createElement('iframe');
    f.src = '/nav/slow.html?pending';
    document.body.append(f);
    f.loads = 0;
    f.addEventListener('load', () => { f.loads++; });
    const d = f.contentDocument;
    d.open();
    d.write('<p id=mine>mine</p>');
    d.close();
    r.pending = {ready: d.readyState, loads: f.loads, same: f.contentDocument === d};
    await wait(400);
    r.pendingLater = {url: here(f), loads: f.loads, mine: !!(f.contentDocument && f.contentDocument.getElementById('mine'))};
    f.remove();
  }
  // A sandboxed blank frame without allow-same-origin keeps its opaque origin.
  {
    const f = blank({sandbox: 'allow-scripts'});
    r.sandboxedOpaque = f.contentDocument === null;
    f.remove();
    const g = blank({sandbox: 'allow-same-origin'});
    const d = g.contentDocument;
    d.open();
    d.write('<p>x</p>');
    d.close();
    r.sandboxedSameOrigin = {same: g.contentDocument === d, loads: g.loads};
    g.remove();
  }
  // While the parent parses.
  {
    const f = await frame('/nav/openparsing');
    await wait();
    r.whileParsing = f.contentWindow.seen;
    f.remove();
  }
  out.documentOpen = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- a javascript: URL in markup runs, and the parent's load comes after every frame's -------------------------------------
await (async () => {
  const r = {};
  for (const route of ['jsframes', 'jsframeset']) {
    const f = await frame('/nav/' + route);
    await wait();
    const w = f.contentWindow;
    const kids = [...f.contentDocument.querySelectorAll('iframe, frame')];
    r[route] = {
      seen: w.seen.slice().sort(), parentLast: w.seen[w.seen.length - 1], ran: w.ran, ready: f.contentDocument.readyState,
      kids: kids.map((k) => [k.id, k.contentDocument.readyState, k.contentDocument.documentElement.outerHTML, here(k)]),
    };
    f.remove();
  }
  out.markupJavascript = r;
  takeLog();
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
// --- document.open and document.write while the document unloads ------------------------------------------------------------
await (async () => {
  const r = {};
  const types = ['beforeunload', 'pagehide', 'unload'];
  // The document's own handler: nothing opens, and the navigation that fired it goes on.
  for (const type of types) {
    for (const method of ['open', 'write', 'writeln']) {
      window.unloadSeen = [];
      const f = await frame('/nav/unloadopen?event=' + type + '&method=' + method);
      await navigated(f, () => { f.contentWindow.location.replace('/nav/log.html?afteropen'); });
      await wait(20);
      r[type + ' ' + method] = {seen: window.unloadSeen, url: here(f), ready: f.contentDocument.readyState};
      f.remove();
    }
  }
  takeLog();
  const body = (d) => d.body ? d.body.textContent.trim() : null;
  const opened = (d, method) => {
    try {
      const v = d[method]('<p>x</p>');
      return method + ' ' + (v === d ? 'document' : String(v)) + ' ' + d.readyState + ' ' + body(d);
    } catch (e) {
      return method + ' threw ' + e.name;
    }
  };
  // A frame inside a document being unloaded, and the document around it, each opening the other.
  const nested = async (type, who, method) => {
    const seen = [];
    const f = await frame('/nav/parent.html');
    await wait(20);
    const inner = f.contentDocument.querySelector('iframe');
    const outerDoc = f.contentDocument, innerDoc = inner.contentDocument;
    if (who === 'kid opens parent') inner.contentWindow.addEventListener(type, () => seen.push(opened(outerDoc, method)));
    else f.contentWindow.addEventListener(type, () => seen.push(opened(innerDoc, method)));
    await navigated(f, () => { f.contentWindow.location.replace('/nav/log.html?afteropen'); });
    await wait(20);
    const result = {seen, url: here(f), ready: f.contentDocument.readyState};
    f.remove();
    return result;
  };
  for (const type of types) {
    for (const who of ['kid opens parent', 'parent opens kid']) {
      for (const method of ['open', 'write']) r[type + ' ' + who + ' ' + method] = await nested(type, who, method);
    }
  }
  takeLog();
  // A frame inside asks the document going away to go somewhere else: the navigation under way goes on.
  for (const type of types) {
    const f = await frame('/nav/parent.html');
    await wait(20);
    const outer = f.contentWindow;
    outer.document.querySelector('iframe').contentWindow.addEventListener(type, () => { outer.location.replace('/nav/log.html?redirected'); });
    await navigated(f, () => { outer.location.replace('/nav/log.html?afteropen'); });
    await wait(100);
    r[type + ' kid redirects parent'] = {url: here(f)};
    f.remove();
  }
  takeLog();
  // Only the frame inside navigates: the document around it is not unloading.
  for (const type of types) {
    const seen = [];
    const f = await frame('/nav/parent.html');
    await wait(20);
    const inner = f.contentDocument.querySelector('iframe');
    const outerDoc = f.contentDocument;
    inner.contentWindow.addEventListener(type, () => seen.push(opened(outerDoc, 'open')));
    inner.contentWindow.location.replace('/nav/log.html?kidgoes');
    await wait(150);
    r[type + ' kid alone'] = {seen, parentBody: body(outerDoc), kidConnected: inner.isConnected, parentReady: outerDoc.readyState, same: f.contentDocument === outerDoc};
    f.remove();
  }
  takeLog();
  // A frame that is removed.
  {
    const seen = [];
    const f = await frame('/nav/log.html?removed');
    await wait(20);
    const d = f.contentDocument;
    f.contentWindow.addEventListener('unload', () => seen.push(opened(d, 'open')));
    f.contentWindow.addEventListener('pagehide', () => seen.push(opened(d, 'write')));
    f.remove();
    r.removed = {seen, after: body(d)};
  }
  takeLog();
  // A document left open by script still has its insertion point: the write goes in, and the navigation goes on.
  {
    const seen = [];
    const f = await frame(null);
    const d = f.contentDocument;
    d.open();
    d.write('<p>first</p>');
    f.contentWindow.addEventListener('unload', () => { seen.push(opened(d, 'write')); seen.push(opened(d, 'open')); });
    await navigated(f, () => { f.contentWindow.location.replace('/nav/log.html?afteropen'); });
    await wait(20);
    r.leftOpen = {seen, url: here(f), ready: f.contentDocument.readyState};
    f.remove();
  }
  takeLog();
  delete window.unloadSeen;
  out.openDuringUnload = r;
})().catch((e) => { out.errors = (out.errors || []).concat(strip(e.name + ': ' + e.message + (e.stack || ''))); }).finally(() => out.lengths.push(history.length - firstLength));
return out;
