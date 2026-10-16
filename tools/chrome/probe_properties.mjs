#!/usr/bin/env node
// probe_properties.mjs: records which CSS properties Chrome ships (ARCHITECTURE.md section 7).
//
//   node tools/chrome/probe_properties.mjs --out src/css/properties/chrome_properties.json
//
// Property names come from every getComputedStyle(document.body) entry and from every property in
// third_party/webref/css/*.json (names only, aliases included). For each name the file records:
//   supported  CSS.supports(name, "initial")                       (does Chrome parse the property at all)
//   computed   the name is enumerated by getComputedStyle(document.body)
//   webref     the name is in the vendored webref data
//   initial    computed value on an element with `all: initial` (only for names that getComputedStyle lists)
//   expands    the longhands left in el.style after el.style.setProperty(name, "initial"), when that list is not
//              just [name] (shorthands, and aliases which expand to their target)
// Output is JSON with one property per line, sorted by name; css-values commits it in wave 2 and the
// gen_css_properties.py generator treats `supported` as PropertyMeta::enabled.

import { mkdirSync, readFileSync, readdirSync, writeFileSync, existsSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { launchChrome } from './cdp.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));

function webrefNames() {
  const dir = resolve(HERE, '..', '..', 'third_party', 'webref', 'css');
  const names = new Set();
  if (!existsSync(dir)) return names;
  for (const f of readdirSync(dir).filter((n) => n.endsWith('.json'))) {
    let j;
    try { j = JSON.parse(readFileSync(join(dir, f), 'utf8')); } catch { continue; }
    for (const p of j.properties || []) if (p.name) names.add(p.name);
  }
  return names;
}

// Runs inside the page; `webref` is the list of names from webref.
function probe(webref) {
  const cs = getComputedStyle(document.body);
  const computed = new Set();
  for (let i = 0; i < cs.length; i++) computed.add(cs[i]);
  const all = new Set([...computed, ...webref]);
  const web = new Set(webref);

  const el = document.createElement('div');
  el.style.cssText = 'all: initial';
  document.body.appendChild(el);
  const initialStyle = getComputedStyle(el);
  const scratch = document.createElement('div');

  const rows = [];
  for (const name of [...all].sort()) {
    if (name.startsWith('--')) continue;
    const row = { name, supported: CSS.supports(name, 'initial'), computed: computed.has(name), webref: web.has(name) };
    if (row.computed) row.initial = initialStyle.getPropertyValue(name);
    if (row.supported) {
      scratch.style.cssText = '';
      scratch.style.setProperty(name, 'initial');
      const items = [];
      for (let i = 0; i < scratch.style.length; i++) items.push(scratch.style.item(i));
      if (!(items.length === 1 && items[0] === name)) row.expands = items;
    }
    rows.push(row);
  }
  el.remove();
  return rows;
}

async function main() {
  const argv = process.argv.slice(2);
  let out = null;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === '--out' && i + 1 < argv.length) out = argv[++i];
    else {
      process.stderr.write('usage: node tools/chrome/probe_properties.mjs --out <result.json>\n');
      return 2;
    }
  }
  if (!out) {
    process.stderr.write('usage: node tools/chrome/probe_properties.mjs --out <result.json>\n');
    return 2;
  }
  const chrome = await launchChrome({});
  try {
    const page = await chrome.newPage();
    await page.send('Runtime.enable');
    const names = [...webrefNames()];
    const r = await page.send('Runtime.evaluate', {
      expression: `(${probe.toString()})(${JSON.stringify(names)})`, returnByValue: true,
    });
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    const rows = r.result.value;
    const head = { format: 'cpp_html-chrome-properties', version: 1, generator: `chrome ${chrome.version}`, count: rows.length,
      supportedCount: rows.filter((p) => p.supported).length };
    const body = JSON.stringify(head).slice(0, -1) + ',"properties":[\n' + rows.map((p) => JSON.stringify(p)).join(',\n') + '\n]}\n';
    mkdirSync(dirname(resolve(out)), { recursive: true });
    writeFileSync(out, body);
    process.stdout.write(`${rows.length} properties (${head.supportedCount} supported) -> ${out}\n`);
    return 0;
  } catch (e) {
    process.stderr.write(`probe_properties: ${e.message}\n`);
    return 1;
  } finally {
    await chrome.close();
  }
}

main().then((c) => process.exit(c));
