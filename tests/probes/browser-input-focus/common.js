// Event logger shared by the browser-input-focus probes: every event of the types below (input events are the
// Editor's and html's, browser.md §7, so they are not logged), seen by a capturing Window
// listener, as "target type key code buttons detail button". Elements with data-enter also get their own
// enter/leave listeners (Chrome dispatches enter/leave only to elements with a listener). log.js returns the log.
window.__log = window.__log || [];
(function () {
  const types = ['pointerover', 'pointerout', 'pointerenter', 'pointerleave', 'pointerdown', 'pointerup', 'pointermove',
    'pointercancel', 'gotpointercapture', 'lostpointercapture', 'mouseover', 'mouseout', 'mouseenter', 'mouseleave',
    'mousedown', 'mouseup', 'mousemove', 'click', 'auxclick', 'dblclick', 'contextmenu', 'keydown', 'keypress', 'keyup',
    'focus', 'blur', 'focusin', 'focusout', 'wheel', 'change', 'toggle'];
  const prefix = window.parent !== window ? 'F:' : '';
  const sink = window.parent !== window ? window.parent.__log : window.__log;
  const name = (t) => t === window ? 'window' : t === document ? 'document' : !t ? 'null' :
    (t.id || (t.nodeName ? t.nodeName.toLowerCase() : String(t)));
  window.__rec = (e) => sink.push(prefix + [name(e.target), e.type, e.key ?? '', e.code ?? '', e.buttons ?? '',
    e.detail ?? '', e.button ?? ''].join(' '));
  for (const t of types) addEventListener(t, window.__rec, true);
  const enterLeave = () => {
    for (const el of document.querySelectorAll('[data-enter]'))
      for (const t of ['pointerenter', 'pointerleave', 'mouseenter', 'mouseleave']) el.addEventListener(t, window.__rec);
  };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', enterLeave); else enterLeave();
})();
