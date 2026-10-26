// dom-event-interfaces: every attribute of every Event subclass after new X("t", init?) with the defaults, read from the
// whole prototype chain (name:value, instance own getters excluded from Event itself except type/bubbles/cancelable/composed).
const ctors = {
  UIEvent: () => new UIEvent('t'), MouseEvent: () => new MouseEvent('t'), PointerEvent: () => new PointerEvent('t'),
  WheelEvent: () => new WheelEvent('t'), KeyboardEvent: () => new KeyboardEvent('t'), FocusEvent: () => new FocusEvent('t'),
  InputEvent: () => new InputEvent('t'), CompositionEvent: () => new CompositionEvent('t'), ProgressEvent: () => new ProgressEvent('t'),
  ErrorEvent: () => new ErrorEvent('t'), HashChangeEvent: () => new HashChangeEvent('t'), PageTransitionEvent: () => new PageTransitionEvent('t'),
  PageRevealEvent: () => new PageRevealEvent('t'), AnimationEvent: () => new AnimationEvent('t'), TransitionEvent: () => new TransitionEvent('t'),
  ToggleEvent: () => new ToggleEvent('t'), SubmitEvent: () => new SubmitEvent('t'), PopStateEvent: () => new PopStateEvent('t'),
  DragEvent: () => new DragEvent('t'), ClipboardEvent: () => new ClipboardEvent('t'), TouchEvent: () => new TouchEvent('t'),
  FormDataEvent: () => new FormDataEvent('t', {formData: new FormData()}),
  PromiseRejectionEvent: () => new PromiseRejectionEvent('t', {promise: Promise.resolve(), reason: undefined}),
  SecurityPolicyViolationEvent: () => new SecurityPolicyViolationEvent('t'), CloseEvent: () => new CloseEvent('t'),
  StorageEvent: () => new StorageEvent('t'), MessageEvent: () => new MessageEvent('t'), TrackEvent: () => new TrackEvent('t'),
  CommandEvent: () => new CommandEvent('t'), ContentVisibilityAutoStateChangeEvent: () => new ContentVisibilityAutoStateChangeEvent('t'),
  CustomEvent: () => new CustomEvent('t'), Event: () => new Event('t'),
};
const out = {};
for (const [name, make] of Object.entries(ctors)) {
  if (typeof window[name] === 'undefined') { out[name] = null; continue; }
  let e; try { e = make(); } catch (x) { out[name] = 'throws ' + x.name; continue; }
  const rows = [];
  let p = Object.getPrototypeOf(e);
  const chain = [];
  while (p && p !== Object.prototype) {
    chain.push(p.constructor.name);
    for (const k of Object.getOwnPropertyNames(p)) {
      const d = Object.getOwnPropertyDescriptor(p, k);
      if (!d.get) continue;
      let v; try { v = e[k]; } catch (x) { v = 'throws ' + x.name; }
      let s = v === null ? 'null' : v === undefined ? 'undefined' : typeof v === 'object' ? (Array.isArray(v) ? 'array' + v.length : (v.constructor && v.constructor.name) + (typeof v.length === 'number' ? v.length : '')) : typeof v + ':' + String(v);
      rows.push(p.constructor.name + '.' + k + '=' + s);
    }
    p = Object.getPrototypeOf(p);
  }
  const consts = [];
  for (const k of Object.getOwnPropertyNames(window[name])) { if (/^[A-Z_0-9]+$/.test(k)) consts.push(k + '=' + window[name][k]); }
  out[name] = { chain: chain.join('>'), attrs: rows, constants: consts };
}
return out;
