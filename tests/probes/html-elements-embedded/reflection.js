// html-elements-embedded: IDL attribute reflection (HTML 2.6.1) of the embedded-content elements: defaults, the value read back after
// setting each test value, and the content attribute that results (one string per property, to keep the capture small). Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-elements-embedded/reflection.js --out tests/probes/html-elements-embedded/reflection.chrome.json
const kinds = {
  str: ['', 'x', 'Hello World', null, undefined, 5],
  url: ['', 'a.png', ' b.png ', 'http://h.test/p?q#f', 'http://[bad', 'javascript:1'],
  uint: [0, 1, 7, 3.7, -1, 2147483647, 2147483648, 4294967295, '12', 'x', NaN],
  bool: [true, false, 0, 1, '', 'x'],
  enumLoading: ['lazy', 'LAZY', 'eager', 'auto', '', 'bogus', null],
  enumDecoding: ['sync', 'async', 'auto', 'ASYNC', '', 'x'],
  enumPriority: ['high', 'low', 'auto', 'HIGH', 'x'],
  enumReferrer: ['no-referrer', 'origin', 'ORIGIN', 'unsafe-url', 'bogus', '', 'strict-origin-when-cross-origin'],
  cors: ['anonymous', 'use-credentials', 'USE-CREDENTIALS', '', 'x', null],
  preload: ['none', 'metadata', 'auto', '', 'x', 'AUTO'],
  trackKind: ['subtitles', 'captions', 'descriptions', 'chapters', 'metadata', 'CAPTIONS', 'x', ''],
};
const table = {
  img: { alt: 'str', src: 'url', srcset: 'str', sizes: 'str', crossOrigin: 'cors', useMap: 'str', isMap: 'bool', width: 'uint', height: 'uint',
         referrerPolicy: 'enumReferrer', decoding: 'enumDecoding', loading: 'enumLoading', fetchPriority: 'enumPriority', name: 'str', lowsrc: 'url',
         align: 'str', hspace: 'uint', vspace: 'uint', longDesc: 'url', border: 'str' },
  source: { src: 'url', type: 'str', srcset: 'str', sizes: 'str', media: 'str', width: 'uint', height: 'uint' },
  iframe: { src: 'url', name: 'str', allow: 'str', allowFullscreen: 'bool', width: 'str', height: 'str', referrerPolicy: 'enumReferrer', loading: 'enumLoading',
            align: 'str', scrolling: 'str', frameBorder: 'str', longDesc: 'url', marginHeight: 'str', marginWidth: 'str' },
  embed: { src: 'url', type: 'str', width: 'str', height: 'str', align: 'str', name: 'str' },
  object: { data: 'url', type: 'str', name: 'str', width: 'str', height: 'str', align: 'str', archive: 'str', code: 'str', declare: 'bool', hspace: 'uint',
            standby: 'str', vspace: 'uint', codeBase: 'url', codeType: 'str', useMap: 'str', border: 'str' },
  video: { src: 'url', crossOrigin: 'cors', preload: 'preload', autoplay: 'bool', loop: 'bool', controls: 'bool', defaultMuted: 'bool', width: 'uint', height: 'uint',
           poster: 'url', playsInline: 'bool', loading: 'enumLoading' },
  audio: { src: 'url', crossOrigin: 'cors', preload: 'preload', autoplay: 'bool', loop: 'bool', controls: 'bool', defaultMuted: 'bool' },
  track: { kind: 'trackKind', src: 'url', srclang: 'str', label: 'str', default: 'bool' },
  canvas: { width: 'uint', height: 'uint' },
  map: { name: 'str' },
  area: { alt: 'str', coords: 'str', shape: 'str', download: 'str', ping: 'str', rel: 'str', referrerPolicy: 'enumReferrer', noHref: 'bool', href: 'url',
          target: 'str' },  // Chrome has no area.hreflang / area.type (HyperlinkElementUtils members the IDL gives to a only)
};
const out = {};
const dir = document.URL.replace(/[^/]*$/, '');
const show = (v) => (typeof v === 'number' && Number.isNaN(v) ? 'NaN' : v === undefined ? 'undefined' : typeof v === 'string' ? v.split(dir).join('<dir>/') : v);
for (const [tag, props] of Object.entries(table)) {
  out[tag] = {};
  for (const [prop, kind] of Object.entries(props)) {
    const el = document.createElement(tag);
    const sets = [];
    for (const value of kinds[kind]) {
      const e = document.createElement(tag);
      let r;
      try { e[prop] = value; r = show(e[prop]); } catch (err) { r = 'throws:' + err.name; }
      const attrName = [...e.getAttributeNames()][0];
      sets.push(JSON.stringify([show(value), r, attrName === undefined ? null : e.getAttribute(attrName)]));
    }
    // One line per property: the default, then for each test value [value, value read back, content attribute].
    out[tag][prop] = JSON.stringify(show(el[prop])) + ' ' + sets.join(' ');
  }
}
return out;
