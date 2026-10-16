# cpp_html status

Snapshot: 2026-10-15, before wave 0. Sources: a read-only survey of the tree (`docs/_inventory.md`), the prior
architect's notes, direct inspection, and the independent review of the handoff, whose reviewers configured and built
a scratch copy of the tree (`docs/review-responses.md`). **Nothing has been configured or built in this tree itself.**
Update this file at the end of every wave (the gate and status packages own it); every update records the commit hash
it measured, the cpp_canvas HEAD and diff hash, and the installed Chrome version.

## Step 0 (orchestrator, 2026-10-15)

- Applied the four compile fixes from R3 (exact edits only) and the `.gitignore` additions; deleted `tools/gen/__pycache__/`.
- Baseline commit on `main` (`git init -b main`); no remote.
- cpp_canvas: HEAD `d7c75eb83e50e8ace29f600d5963a8b797ba894f`, `git diff | shasum` = `177855ac447514a99b7a2c8a436c2f2608028028` (uncommitted user edits to `canvas.cpp`, `svg.h`).
- Chrome: `Google Chrome 155.0.8059.80`. **Auto-update was NOT disabled**: that changes the user's system configuration and stops Chrome security updates, so it needs the user's explicit consent. Until then, record the version at every status update and regenerate references if it drifts (`run_pages` warns on drift).

## Found by the review (reproduced on a scratch copy)

| # | Finding | Handled by |
|---|---|---|
| R1 | `/Users/darren/cpp_html` is not a git repository; no `main`, no remote | WORKPLAN §2 step 0 (`git init -b main`, baseline commit) |
| R2 | Root `CMakeLists.txt` calls `enable_testing()` after the module loop, so no `<module>_unit` test is registered; `ctest -R base_unit` prints "No tests were found" and exits 0 | w0-build (moved above the loop; every acceptance uses `--no-tests=error`) |
| R3 | Compile/link breaks: `html_element.cpp` lacks `dom/character_data.h` and `dom/shadow_root.h`; `ui_events.h` stores `RefPtr<StaticRange>` with only a forward declaration; `node_traversal.h:19` defines `firstWithin` non-inline (duplicate symbol, `test_dom` fails to link) | WORKPLAN §2 step 0 applies the four fixes; w0-existing fixes any others first |
| R4 | `test_codec` crashes (SIGSEGV, exit 139) in `Png.DecodesChromeStylePng`; `test_fonts` fails `FontData.LoadsTimesAndMeasures` (ascent 12 vs 14, the +15% Times rule) | w0-lower-modules (crash fix; `TEST_SKIP_UNTIL("fonts-database")`) |
| R5 | Merging w0-build first would break main: `gen_style_fields` and `src/bindings` registered before their inputs exist | w0-build guards; w0-style and w0-js-bindings register their generators; merge gate in WORKPLAN §2 |
| R6 | `tests/CMakeLists.txt` defines `css_parsing_runner` and `url_runner` directly; a per-suite CMakeLists would define them twice | w0-build (each suite registers itself) |
| R7 | The generated property table gives all 64 webref `legacyAliasOf` names their own PropertyId; 11 get bogus longhands (`-webkit-flex-basis` -> Width) | w0-build (`gen_css_properties.py`) |
| R8 | `css_property_overrides.json` has no `"disabled"` key; webref lists properties Chrome does not ship and lacks Blink-only ones | w0-build (generator), w0-chrome-tools (`probe_properties.mjs`), css-values (commits `chrome_properties.json`) |
| R9 | `third_party/chromium-ua` was fetched from chromium **main**: 86 `@supports blink-feature(X)` gates, `-internal-auto-base()`, `0__qem`, `:-internal-is-html`, `-internal-center` | w0-css re-fetches at the Chrome 155 branch and writes `blink_features.json` |
| R10 | The SDK libcurl (8.7.1) has no `ws`/`wss` protocol | webapi-websocket-eventsource implements RFC 6455 in-tree |
| R11 | Peak RSS per compile: 170-212 MB for dom TUs, 300 MB for `quickjs.c`; object density 90-180 bytes per source line; a late full build directory is estimated at 0.8-1.3 GB; about 6.8 GB of disk is free | builds use `-j2`, at most 4 concurrent builds (3 during Chrome runs), `df` check, `-Wl,-dead_strip`, worktrees removed after merge (WORKPLAN rule 3) |
| R12 | Chrome 155.0.8059.80 is installed with auto-update enabled (`KSUpdateURL` set) | WORKPLAN §2 step 0 disables it; run_pages warns on version drift |
| R13 | `CPP_CANVAS_DIR` defaults to `../cpp_canvas`, which only works for sibling checkouts; cpp_canvas has uncommitted user edits | every build passes `-DCPP_CANVAS_DIR=/Users/darren/cpp_canvas`; its HEAD and diff hash are recorded per status |

## Build state

**Unverified - needs a wave-0 build.** The tree is expected NOT to configure today. Specific blockers, in the order a
configure/build would hit them:

1. **Empty modules**: `src/{css,style,layout,paint,webapi,browser,svg,canvas2d}` contain only `CMakeLists.txt` and
   empty subdirectories. `cpp_html_add_module` calls `add_library(web_<name> STATIC ${sources} ${headers})` with an
   empty list, which CMake rejects ("No SOURCES given to target"). `src/js` survives only because `target_sources`
   adds the generated `bindings/registry.cpp`. Fix: wave 0 adds sources to every module and makes the helper emit an
   empty translation unit when a module has no sources.
2. **Missing conformance runners**: `tests/CMakeLists.txt` adds `css_parsing_runner` from
   `tests/conformance/css_parsing/css_parsing_runner.cpp` and `url_runner` from `tests/conformance/url/url_runner.cpp`;
   both directories are empty, so generation fails ("Cannot find source file").
3. **Missing app entry points**: `apps/html_render/main.cpp`, `apps/html_compare/main.cpp`, `apps/html_web/main.cpp`
   do not exist (generation fails for html_render and html_compare natively).
4. **Missing tools**: `tools/loc.py` (the `loc` target; fails only when that target is built) and `tools/run_pages.py`
   (the `reference_pages` CTest; fails at test time). `tools/chrome/` is empty (no Chrome reference tool, no layout
   dump script).
5. **Interrupted edit**: `src/dom/element.h` has the newest mtime in `src/dom` (18:54, after every other dom file at
   18:04-18:30); the previous session was stopped while editing it. It reads as complete (balanced, ends with the
   namespace close; declares `didModifyAttribute`, `ElementRareData`, `PseudoId`, `TextDirection`, focus virtuals that
   `element.cpp` and `html/elements/html_element.h` use), but it has never been compiled together with `element.cpp`,
   `document.cpp` and `html_element.cpp`. Wave 0 must build `web_dom` and `web_html` first and fix any mismatch.
6. **Never-compiled-together code**: the previous session syntax-checked base, gfx, codec, unicode/encoding/url and
   compiled dom with a manual clang invocation, but never ran CMake over the whole tree; include-path and link-order
   issues (generated headers under `${build}/generated/generated/...`, `cpp_canvas` needing SDL2 through pkg-config,
   QuickJS compile flags) are untested.
7. **Generators**: all seven are registered in `cmake/Generators.cmake` and ran successfully by hand in the previous
   session (837 properties, 769 keywords, 146 HTML tags, 458 attributes, 2231 entities, 1366 unique UCD records), but
   their outputs are not consumed yet by `css` and `style` (no `property_registry.cpp`, no `ua_stylesheets.cpp`), and
   `gen_bindings.py` emits only an empty registry. A stray `tools/gen/__pycache__/` exists (delete; `.gitignore` it).
8. **External prerequisites** (expected present, unverified): CMake 3.31.1 and Ninja 1.12.1 are installed; Python 3;
   SDL2 via pkg-config (needed because `cpp_canvas/canvas.cpp` includes `<SDL.h>` unconditionally, capabilities §1.18);
   libcurl (optional); Node 26.8.1 and Google Chrome at `/Applications/Google Chrome.app` (for the reference tool).

## Per-directory inventory

Counts exclude `test/` directories (test lines listed separately). "Real" = implemented to the header's contract;
"partial" = real core with stubbed parts; "stub" = compiles to the contract but does little; "empty" = no files.

| Directory | Headers (lines) | Sources (lines) | Tests | State |
|---|---|---|---|---|
| `src/base` | 18 (1474) | 12 (1701) | 220 | **Real**: String/StringBuilder/AtomicString, utf, string_utils, RefPtr/WeakPtr, bytes, JSON, EventLoop (tasks, timers, virtual time, cross-thread), ExceptionState, ScriptWrappable/JSTracer (contract only), file, time, log, base64, numeric. Missing for later waves: `promise.h`, wrapper-owner hook (wave 0). |
| `src/unicode` | 6 (272) | 2 (329) | 60 | **Partial**: `properties.cpp` real over generated tables; `unicode_stubs.cpp` stubs bidi (LTR only), line breaking, normalization (identity), segmentation, IDNA (ASCII only). Empty dir `tables/`. |
| `src/encoding` | 1 (83) | 1 (229) | 43 | **Partial**: labels, BOM sniffing, UTF-8 and single-byte decoders real; UTF-16LE/BE, the multi-byte legacy decoders (Big5, EUC-JP, ISO-2022-JP, Shift_JIS, EUC-KR, GBK, gb18030) and legacy encoders are not implemented (decoding falls back to windows-1252). |
| `src/url` | 1 (138) | 1 (607) | 53 | **Real** WHATWG URL parser/serializer/setters, origins, data: URLs, form-urlencoded; IDNA depends on the unicode stub (ASCII hosts only). Conformance never measured (runner missing). |
| `src/gfx` | 10 (1064) | 9 (1390) | 99 | **Partial**: geometry, LayoutUnit, color (named/system), matrix (2D and 4x4 with decomposition), path building, bitmap, image, solid-paint `ExtCanvas` over cpp_canvas real; `gradient.cpp` (conic stub), `path.cpp` SVG path parsing rejects input, ExtCanvas gradients/images/effects/layers/glyph batching stubbed in `canvas_ext.cpp` (368 lines). |
| `src/codec` | 8 (201) | 5 (1077) | 97 | **Partial**: inflate/deflate, gzip/zlib, PNG decode/encode, brotli wrapper, sniffing/dispatch real; `decoders_stub.cpp` returns null for JPEG, GIF, WebP, BMP. Empty dirs `webp/ png/ jpeg/ gif/`. |
| `src/fonts` | 4 (489) | 1 (821) | 65 | **Stub**: `fonts_stub.cpp` parses TrueType glyf/cmap 4,12/hmtx, basic database; no CFF/CFF2, variations, color, WOFF/WOFF2, OS/2-based matching, shaping (shape() is cmap+advance). Empty dirs `opentype/ shaping/`. |
| `src/loader` | 4 (305) | 1 (319) | 66 | **Partial**: file/data/about/blob fetching real in `loader_stub.cpp`; http(s) returns NetworkError; cookie jar, memory cache, MIME sniffing minimal. No `image_resource.h` yet. |
| `src/dom` | 19 (2571) | 10 (4297) | 199 | **Partial**: node tree and mutation algorithms, element/attributes, document (factory registry, host interfaces), character data, collections, tree scope, traversal helpers, event dispatch real; `dom_stubs.cpp` (1281 lines) has minimal Range/Selection (`surroundContents` throws NotSupported), MutationObserver, NodeIterator/TreeWalker, custom elements, AbortSignal, shadow slot assignment, attr/doctype bits, UI events. No `dom/geometry/` or `dom/xpath/` yet. `element.h` see blocker 5. |
| `src/html` | 5 (543) | 2 (1451) | 60 | **Partial**: `HTMLElement` base with reflected globals and registration hooks real; `parser_stub.cpp` (1146 lines) contains a small tokenizer, a minimal tree builder (no adoption agency, foster parenting, foreign content, templates), the parser driver, encoding prescan and a basic serializer. No element subclasses, no XML parser. |
| `src/css` | 0 | 0 | 0 | **Empty** (dirs `om/ values/ parser/ test/`). |
| `src/style` | 0 | 0 | 0 | **Empty** (dirs `animation/ test/`). |
| `src/layout` | 0 | 0 | 0 | **Empty** (dirs `inline/ table/ flex/ block/ grid/ test/`). |
| `src/paint` | 0 | 0 | 0 | **Empty** (dir `test/`). |
| `src/js` | 0 | 0 | 0 | **Empty** (dirs `bindings/ manifests/ test/`); CMake adds generated `registry.cpp`. |
| `src/webapi` | 0 | 0 | 0 | **Empty** (dir `test/`). |
| `src/canvas2d` | 0 | 0 | 0 | **Empty** (dir `test/`). |
| `src/svg` | 0 | 0 | 0 | **Empty** (dir `test/`). |
| `src/browser` | 0 | 0 | 0 | **Empty** (dirs `input/ test/`). |
| `apps/` | - | - | - | CMakeLists only; `html_web/shell.html` (31 lines). No `main.cpp` anywhere. No `html_view`. |
| `tools/gen/` | - | 7 generators + genlib (~1260 lines) | - | Real except `gen_bindings.py` (registry-only skeleton). No `gen_style_fields.py`. |
| `tools/chrome/` | - | - | - | **Empty**. |
| `tools/` (scripts) | - | - | - | `loc.py`, `run_pages.py`, `fetch_test_data.py`, `http_test_server.py` missing. |
| `cmake/` | - | 2 files (137 lines) | - | Real (module helper, generators); needs the empty-module fallback and new generator registrations. |
| `tests/framework` | - | 3 files (336 lines) | - | **Real**: TEST/EXPECT/ASSERT macros, registry, filter, main. |
| `tests/conformance/html5lib` | - | runner (342 lines) | - | **Real** runner (tokenizer and tree modes); pass rates never measured. |
| `tests/conformance/css_parsing`, `url` | - | - | - | **Empty** (referenced by CMake). |
| `tests/pages/` | - | `basic/blank.html` | - | `css/ forms/ layout/ text/` empty; no Chrome references. |
| `third_party/` | - | - | - | Vendored and complete: quickjs v0.17.0 (82.9k lines), brotli decoder (15.8k), webref curated (122 CSS JSON, 338 IDL, element JSON), unicode 18 data (103.7k), whatwg (entities, encodings, indexes, URL tests, IDNA tests), chromium-ua (7 sheets, 3.5k); `third_party/cmake/CMakeLists.txt` compiles cpp_canvas, quickjs, brotlidec into the build tree. |
| `tests/data/` | - | - | - | Vendored: html5lib-tests (tokenizer, serializer, encoding from master; 53 tree-construction files from `newtests`), css-parsing-tests (22 JSON suites). UCD algorithm tests are not vendored (budget). |

## Line counts (start of wave 0)

Engine (src, apps, tools, cmake, tests excl. data): 23,337. Vendored (third_party + tests/data): 410,201. Total
433,538. Planned work: 537,400 lines in 119 packages; projected total 970,938 (ARCHITECTURE.md §18; cumulative gate
980,000, WORKPLAN rule 7).

## To be recorded by w1-gate

Per-realm creation cost with eager interface installation (js.md §2), cpp_canvas HEAD and diff hash, installed
Chrome version, `ctest -N` count of `_unit` tests, conformance rates, and the first `tools/loc.py --projection`.

## Conformance and fidelity (not yet measured)

| Suite | Current | Target |
|---|---|---|
| html5lib tokenizer | unknown (stub tokenizer) | >= 99% |
| html5lib tree construction | unknown, expected low | >= 99% |
| css-parsing-tests | no runner | >= 99% |
| WHATWG URL | no runner; parser believed complete except IDNA | >= 99% |
| Reference pages | no references | per-area thresholds |
