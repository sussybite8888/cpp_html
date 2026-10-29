// Module scripts through dynamic import() from a classic script (HTML §8.1.5; docs/design/js.md §7):
// static graphs with a cycle, re-exports, JSON and CSS module scripts, import.meta, top-level await, and
// the failure modes (fetch failures, SyntaxErrors, module types, import attributes, bare specifiers).
const R = "./resources/";

async function rejection(promise) {
  try { await promise; } catch (e) { return e; }
  return null;
}

promise_test(async () => {
  const a = await import(R + "a.mjs");
  assert_equals(a.a, "ab");
  assert_equals(a.viaCycle(), "ab");
  assert_true(a.default.endsWith("/resources/a.mjs"), a.default);
  const again = await import(R + "./a.mjs");
  assert_equals(again, a, "one module record per URL");
}, "a graph with an import cycle evaluates once");

promise_test(async () => {
  const r = await import(R + "reexport.mjs");
  assert_equals(r.b, "b");
  assert_equals(r.renamedA, "ab");
  assert_equals(r.data.default.answer, 42);
  assert_array_equals(Object.keys(r).sort(), ["b", "data", "getA", "renamedA"]);
}, "export * and export { } from");

promise_test(async () => {
  const json = await import(R + "data.json", { with: { type: "json" } });
  assert_equals(json.default.answer, 42);
  assert_array_equals(json.default.list, [1, 2, 3]);
  assert_array_equals(Object.keys(json), ["default"]);
  const css = await import(R + "style.css", { with: { type: "css" } });
  assert_true(css.default !== undefined);
}, "JSON and CSS module scripts");

promise_test(async () => {
  const m = await import(R + "meta.mjs");
  assert_true(m.url.endsWith("/resources/meta.mjs"), m.url);
  assert_true(m.resolved.endsWith("/resources/sub/x.mjs"), m.resolved);
  assert_equals(m.keys, "resolve,url");
}, "import.meta.url and import.meta.resolve");

promise_test(async () => {
  const t = await import(R + "tla.mjs");
  assert_equals(t.value, 7);
  const d = await import(R + "dynamic.mjs");
  assert_equals(await d.later, "ab");
}, "top-level await and nested dynamic import");

promise_test(async () => {
  assert_true((await rejection(import(R + "missing.mjs"))) instanceof TypeError, "missing");
  assert_true((await rejection(import(R + "imports-missing.mjs"))) instanceof TypeError, "missing dependency");
  assert_true((await rejection(import(R + "not-js.txt"))) instanceof TypeError, "MIME type");
  assert_true((await rejection(import(R + "broken.mjs"))) instanceof SyntaxError, "syntax");
  assert_true((await rejection(import(R + "imports-broken.mjs"))) instanceof SyntaxError, "dependency syntax");
  assert_true((await rejection(import(R + "data.json"))) instanceof TypeError, "JSON without type");
  assert_true((await rejection(import(R + "a.mjs", { with: { type: "javascript" } }))) instanceof TypeError, "type");
  assert_true((await rejection(import(R + "a.mjs", { with: { kind: "x" } }))) instanceof SyntaxError, "attribute key");
  assert_true((await rejection(import("bare-without-map"))) instanceof TypeError, "bare specifier");
  const thrown = await rejection(import(R + "throws.mjs"));
  assert_equals(thrown && thrown.message, "module threw");
  assert_true(globalThis.beforeThrow);
  assert_equals(globalThis.ranImportsMissing, undefined);
}, "failures reject with the right errors");
