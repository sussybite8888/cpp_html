// layout_dump.js: the in-page half of the Chrome layout-JSON producer (ARCHITECTURE.md sections 14.1-14.2).
//
// chrome_ref.mjs evaluates this file as ONE EXPRESSION through CDP Runtime.evaluate (no page globals are created) and
// calls the returned object's methods with Runtime.callFunctionOn:
//
//   dump(opts)                         -> {document, styleProperties, nodes}   (one entry per element)
//   probeOffsets(index, child, boxes)  -> [[start, end] | null, ...]           (Range probe, see "Text offsets")
//   rangeText(index)                   -> [{child, length, fragments}]         (per-grapheme Range fallback)
//   element(index)                     -> the Element (as a CDP object reference)
//   locate(nodes)                      -> [[elementIndex, childIndex, dataLength] | null, ...]
//                                         maps DOM nodes (given as CDP object references, resolved from DOMSnapshot
//                                         backendNodeIds) to the dump: an Element gives [its index, -1, 0]; a Text node
//                                         gives [index of its parent element, position in parent.childNodes, data.length];
//                                         a Text node directly under a ShadowRoot gives [host index, -2, length];
//                                         null when the (parent) element is not part of the last dump().
//
// `opts`: {styleProps: string[], noStyle: bool, shadow: bool, rangeText: bool}.
//
// Everything geometric is document coordinates (client rects + scroll), rounded to the nearest 1/64 px with
// Math.round (ties toward +infinity) and serialised by JSON.stringify, i.e. Number.prototype.toString.
//
// ---------------------------------------------------------------------------------------------------------------
// Text offsets (verified once against Chrome 155.0.8059.80 with DOMSnapshot.captureSnapshot, recorded here).
//
// DOMSnapshot `textBoxes.start/length` are offsets into the LayoutText's text, NOT into the white-space-collapsed
// text and not always into Text.data:
//   * ordinary text (also with white-space:normal/pre/pre-wrap, tabs, newlines, surrogate pairs, soft hyphens):
//     LayoutText text === Text.data, so start/length are DOM offsets. Collapsed white space is skipped between
//     boxes ("  Hello   wide" gives starts 2, 10) and a box covers the single space that remains after a word.
//   * text-transform: the LayoutText text is the transformed string ("straße" -> "STRASSE"). Offsets refer to the
//     transformed string. Same length: identical to DOM offsets; different length: mapped with probeOffsets().
//   * ::first-letter: the pseudo element owns a LayoutText holding the first letter(s) (a prefix of Text.data of the
//     next sibling Text node) and the Text node's own LayoutText holds the remainder (a suffix of Text.data). Its
//     offsets are therefore shifted by (data.length - layoutText.length). Text boxes of the pseudo are attributed to
//     the Text node (like Range.getClientRects would), so a ::first-letter pseudo entry has `text: []`.
//   * text boxes whose layout node is an element (<br>) are not Text nodes and are dropped.
//   * ::before/::after/::marker/... own their generated text; it becomes `pseudo[].text` rects.
// probeOffsets() maps a fragment rectangle to DOM offsets by assigning every grapheme (Intl.Segmenter) whose Range
// rect centre lies inside the rectangle; [start, end) spans the assigned graphemes.
// ---------------------------------------------------------------------------------------------------------------
(() => {
  'use strict';

  const SVG_NS = 'http://www.w3.org/2000/svg';
  const MATH_NS = 'http://www.w3.org/1998/Math/MathML';
  const HTML_NS = 'http://www.w3.org/1999/xhtml';
  const NON_CONTAINER_DISPLAY = new Set(['inline', 'contents', 'none', 'table-row', 'table-row-group',
    'table-header-group', 'table-footer-group', 'table-column', 'table-column-group']);

  const r64 = (v) => Math.round(v * 64) / 64;
  const rectArr = (r, sx, sy) => [r64(r.x + sx), r64(r.y + sy), r64(r.width), r64(r.height)];

  function nsKey(el) {
    const ns = el.namespaceURI;
    if (ns === HTML_NS || ns === null) return '';
    if (ns === SVG_NS) return 'svg:';
    if (ns === MATH_NS) return 'math:';
    return '';
  }
  function nsName(el) {
    const ns = el.namespaceURI;
    if (ns === HTML_NS || ns === null) return undefined;
    if (ns === SVG_NS) return 'svg';
    if (ns === MATH_NS) return 'math';
    return 'other';
  }

  // Children with their path segments: `name[k]`, k = 1-based among same namespace + localName siblings.
  function elementChildren(parentPath, list) {
    const counts = new Map();
    const out = [];
    for (const el of list) {
      const key = el.namespaceURI + '|' + el.localName;
      const k = (counts.get(key) || 0) + 1;
      counts.set(key, k);
      out.push({ el, path: `${parentPath}/${nsKey(el)}${el.localName}[${k}]` });
    }
    return out;
  }

  let elements = []; // index -> Element of the last dump()
  let elementIndex = new Map(); // Element -> index

  function graphemeRects(node) {
    const data = node.data;
    const seg = typeof Intl !== 'undefined' && Intl.Segmenter
      ? Array.from(new Intl.Segmenter('en', { granularity: 'grapheme' }).segment(data), (s) => [s.index, s.segment.length])
      : Array.from(data, (ch, i) => [i, 1]);
    const range = document.createRange();
    const sx = window.scrollX, sy = window.scrollY;
    const out = [];
    for (const [index, len] of seg) {
      range.setStart(node, index);
      range.setEnd(node, index + len);
      const rs = range.getClientRects();
      let rect = null;
      for (const r of rs) if (r.width > 0 || r.height > 0) { rect = r; break; }
      if (!rect && rs.length) rect = rs[0];
      out.push({ index, end: index + len, rect: rect ? { x: rect.x + sx, y: rect.y + sy, w: rect.width, h: rect.height } : null });
    }
    return out;
  }

  // Per-grapheme Range fallback (ARCHITECTURE.md 14.2): consecutive graphemes on one line become one fragment.
  function rangeText(index) {
    const el = elements[index];
    const out = [];
    el.childNodes.forEach((node, child) => {
      if (node.nodeType !== 3) return;
      const frags = [];
      let cur = null;
      for (const g of graphemeRects(node)) {
        if (!g.rect || (g.rect.w === 0 && g.rect.h === 0)) continue;
        const r = g.rect;
        if (cur && Math.abs(cur.y - r.y) < 0.5 && Math.abs(cur.h - r.h) < 0.5 && r.x >= cur.x - 0.5
            && r.x <= cur.x + cur.w + 0.5) {
          cur.w = Math.max(cur.x + cur.w, r.x + r.w) - cur.x;
          cur.end = g.end;
        } else {
          if (cur) frags.push(cur);
          cur = { x: r.x, y: r.y, w: r.w, h: r.h, start: g.index, end: g.end };
        }
      }
      if (cur) frags.push(cur);
      if (frags.length) {
        out.push({ child, length: node.data.length,
          fragments: frags.map((f) => [r64(f.x), r64(f.y), r64(f.w), r64(f.h), f.start, f.end]) });
      }
    });
    return out;
  }

  // Maps document-space rectangles ([x, y, w, h]) of one Text node to DOM offset ranges.
  function probeOffsets(index, child, boxes) {
    const node = elements[index].childNodes[child];
    if (!node || node.nodeType !== 3) return boxes.map(() => null);
    const graphemes = graphemeRects(node).filter((g) => g.rect);
    const taken = new Set();
    return boxes.map(([x, y, w, h]) => {
      let lo = Infinity, hi = -1;
      graphemes.forEach((g, i) => {
        if (taken.has(i)) return;
        const cx = g.rect.x + g.rect.w / 2, cy = g.rect.y + g.rect.h / 2;
        if (cx >= x - 0.5 && cx <= x + w + 0.5 && cy >= y - 0.5 && cy <= y + h + 0.5) {
          taken.add(i);
          lo = Math.min(lo, g.index);
          hi = Math.max(hi, g.end);
        }
      });
      return hi < 0 ? null : [lo, hi];
    });
  }

  function locate(nodes) {
    return nodes.map((node) => {
      if (!node) return null;
      if (node.nodeType === 1) {
        const i = elementIndex.get(node);
        return i === undefined ? null : [i, -1, 0];
      }
      if (node.nodeType !== 3) return null;
      const parent = node.parentNode;
      if (parent && parent.nodeType === 11 && parent.host) { // direct child of a shadow root: no owner in the format
        const h = elementIndex.get(parent.host);
        return h === undefined ? null : [h, -2, node.data.length];
      }
      const i = parent ? elementIndex.get(parent) : undefined;
      if (i === undefined) return null;
      let pos = 0;
      for (let c = parent.firstChild; c && c !== node; c = c.nextSibling) pos++;
      return [i, pos, node.data.length];
    });
  }

  function dump(opts) {
    const props = opts.styleProps || [];
    const withStyle = !opts.noStyle && props.length > 0;
    const sx = window.scrollX, sy = window.scrollY;
    const root = document.documentElement;
    const se = document.scrollingElement;
    const result = {
      document: {
        scrollWidth: se ? se.scrollWidth : 0, scrollHeight: se ? se.scrollHeight : 0,
        scrollX: r64(sx), scrollY: r64(sy), compatMode: document.compatMode, title: document.title,
      },
      styleProperties: withStyle ? props : [],
      nodes: [],
    };
    elements = [];
    elementIndex = new Map();
    if (!root) return result;

    const stack = [{ el: root, parent: -1, path: '/' + nsKey(root) + root.localName + '[1]' }];
    while (stack.length) {
      const { el, parent, path } = stack.pop();
      const index = result.nodes.length;
      elements.push(el);
      elementIndex.set(el, index);
      const cs = getComputedStyle(el);
      const node = { index, parent, path, tag: el.localName };
      const ns = nsName(el);
      if (ns) node.ns = ns;
      if (el.hasAttribute('id')) node.id = el.getAttribute('id');
      if (el.hasAttribute('class')) node.class = el.getAttribute('class');

      const clientRects = el.getClientRects();
      let box = null;
      if (clientRects.length > 0) {
        box = rectArr(el.getBoundingClientRect(), sx, sy);
        const rects = Array.from(clientRects, (r) => rectArr(r, sx, sy));
        node.box = box;
        if (!(rects.length === 1 && rects[0].every((v, i) => v === box[i]))) node.rects = rects;
      } else {
        node.box = null;
      }

      // Scroll containers: computed overflow-x or overflow-y in auto|scroll|hidden on an element that has a box
      // and to which overflow applies (not inline, contents, none or the internal table boxes).
      if (box && !NON_CONTAINER_DISPLAY.has(cs.display)) {
        const scrolls = (v) => v === 'auto' || v === 'scroll' || v === 'hidden';
        if (scrolls(cs.overflowX) || scrolls(cs.overflowY)) {
          node.scroll = [r64(el.scrollLeft), r64(el.scrollTop), el.scrollWidth, el.scrollHeight, el.clientWidth, el.clientHeight];
        }
      }
      if (withStyle) node.style = props.map((p) => cs.getPropertyValue(p));
      if (opts.rangeText) {
        elements[index] = el;
        const text = rangeText(index);
        if (text.length) node.text = text;
      }
      result.nodes.push(node);

      let kids = elementChildren(path, el.children);
      if (opts.shadow && el.shadowRoot) {
        kids = kids.concat(elementChildren(path + '/#shadow-root', el.shadowRoot.children));
      }
      for (let i = kids.length - 1; i >= 0; i--) stack.push({ el: kids[i].el, parent: index, path: kids[i].path });
    }
    return result;
  }

  return { dump, probeOffsets, rangeText, locate, element: (i) => elements[i] };
})()
