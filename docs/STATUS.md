# cpp_html status

Snapshot: 2026-10-16, **w1-gate** (wave 1, whole-tree green build), after all eleven wave-0 packages merged.
Measured tree: `main` at `6e358e7` plus the w1-gate commit. After the fast-forward merge, `main` is the commit that
adds this text (`git log -1 --format=%H -- docs/STATUS.md`). Sources: real builds and runs of that tree (JS on, JS off,
emscripten) and the wave-0 record (implementer, merge, verifier, fix and re-verify reports of every package).
Update this file at the end of every wave (the gate and status packages own it); every update records the commit hash
it measured, the cpp_canvas HEAD and diff hash, and the installed Chrome version.

## Environment (w1-gate, 2026-10-16)

- cpp_canvas: HEAD `d7c75eb83e50e8ace29f600d5963a8b797ba894f`, `git diff | shasum` =
  `177855ac447514a99b7a2c8a436c2f2608028028`. Both are unchanged since step 0. The uncommitted user edits to
  `canvas.cpp` and `svg.h` are still present and untouched.
- Chrome: `Google Chrome 155.0.8059.80`, the same version as at step 0, so the references have not drifted.
  Auto-update is still enabled; disabling it needs the user's consent (see step 0).
- Toolchain: CMake 3.31.1, Ninja 1.12.1, Apple clang 17.0.0 (clang-1700.6.3.2), Python 3.11.9, Node 26.8.1,
  SDL2 2.32.4 (pkg-config), emscripten 6.0.9-git. libcurl was found, so `CPP_HTML_ENABLE_CURL=ON` natively.
- Disk: 27 GB free. A full Release build directory with `-g0` and dead-strip is small: 60 MB (JS on), 53 MB (JS off)
  and 33 MB (emscripten, html_web only). The review's 0.8-1.3 GB estimate (R11) is for late waves.

## Build state (w1-gate)

| Check | Result |
|---|---|
| No shims | No `_w0_shim.cpp` and no placeholder `main.cpp` anywhere. Every module has real sources, so the empty-TU fallback in `cmake/CppHtmlModule.cmake` is unused (it stays as w0-build designed it). The `src/*/_w0_shim.cpp` ignore rule is removed from `.gitignore`, so a stray shim now shows up in `git status`. |
| JS on: configure + `ninja -j2 -k 0` | Clean in 448 steps, 0 failures. The only warnings: `-Wunused-private-field` on `framesetOk_`/`fosterParenting_` (`html/parser/tree_builder.h`, html-parser), `-Wunused-function` on `parseDatFile` (html5lib runner), and ld "ignoring duplicate libraries". |
| JS off (`-DCPP_HTML_ENABLE_JS=OFF`): configure + `ninja -j2 -k 0` | Clean in 439 steps, 0 failures, with the same warnings. |
| `ctest -j2 --no-tests=error` | JS on: **27/27 pass** (19 `*_unit`, gen selftest, css_parsing, 2 html5lib, url, bindings_smoke, reference_pages, html_compare_selftest). JS off: **26/26 pass** (no bindings_smoke). |
| `ctest -N \| grep -c '_unit$'` | **19**, one per module: base, unicode, encoding, url, gfx, codec, fonts, loader, dom, css, html, style, layout, paint, js, webapi, canvas2d, svg, browser. |
| Skips | 4 `TEST_SKIP_UNTIL`, all documented: `FontData.LoadsTimesAndMeasures` (fonts-database), `StyleEngine.OpacityAndColorFunctions` (css-values), `Canvas2D.Path2DFromSvgPathData` and `SvgParsing.PathData` (gfx-raster-core). A fifth, conditional skip, `PaintDocument.TextGlyphRuns` (fonts-database), applies only when no system font resolves; it did not trigger here. |
| html_render on `tests/pages/basic/*.html` | All 4 pages (blank, boxes, hello, inline) exit 0, JS on and JS off. Each writes a valid 1280x720 PNG, checked by an independent decoder (Python zlib plus chunk CRCs), and a layout JSON that validates against ARCHITECTURE.md §14.1: keys and types, 1/64 px quantisation, parent/index order, one node per line, and the same `styleProperties` as the Chrome reference. The JS-on and JS-off PNGs are byte-identical. |
| `tools/run_pages.py` (all thresholds 0) | Passes, exit 0, JS on and JS off; see "Reference pages" below. |
| Chrome tool + html_compare | `node tools/chrome/chrome_ref.mjs tests/pages/basic/hello.html` reproduces the committed reference exactly: layout PASS (7/7 nodes, 2/2 text, 100% style) and image 0 of 921,600 pixels different. `node tools/chrome/selfcheck.mjs`: 10/10 ok, covering the probe-overshoot and pre-load fixes in `6e358e7` that w0-chrome-tools' last re-verify asked for. |
| Emscripten (report only) | `emcmake cmake ... -DCPP_HTML_BUILD_TESTS=OFF` then `ninja html_web`: clean, 387 steps, 0 failures, 8 `-Wunused-private-field` warnings. Output: `html_web.wasm` 2.73 MB, `html_web.js` 75 KB. Smoke test in headless Chrome over a local HTTP server: after `cpp_html_load_html('<div style="margin:10px;width:100px;height:50px;background:#00f">')`, the canvas shows exactly 5,000 blue pixels at [10,10,110,60]. Text is not drawn, because no fonts are preloaded (`CPP_HTML_WEB_FONTS_DIR` is unset). |
| Cost | html_render on `inline.html` takes about 1.15 s wall time (0.92 s of it sys) and reaches **417 MB peak RSS**. That is high for a 22-element page and needs investigation (font database loading or bitmap allocation) by fonts-database, browser-core or paint-core. |

### Fixes applied by w1-gate

1. **Invalid PNGs from html_render** (`src/codec/inflate.cpp`, `buildLengths`). Every page with text produced an IDAT
   stream that zlib, and therefore Chrome, rejects: Python zlib reported "invalid code lengths set" on hello and
   inline. The length-limited Huffman fix-up could leave a code over-subscribed or incomplete, and a single used
   symbol got a lone 1-bit code. The in-tree inflater accepts incomplete codes, so every round-trip test passed. The
   encoder now produces complete codes: integer Kraft accounting, lengthen and then fill (RFC 1951 §3.2.2), and a
   second code for a single used symbol, as zlib's trees.c does. Regression test:
   `Inflate.DynamicBlocksUseCompletePrefixCodes` (src/codec/test/codec_test.cpp). It parses the dynamic block
   header and requires Kraft sum = 1 for all three codes. It fails on the old encoder.
2. **Cancelled loads held virtual time forever** (`src/loader/fetcher.cpp`). `ResourceFetcher::inFlightCount()`
   counted cancelled loads, which contradicts its header comment (w0-lower-modules verifier). Integration made this
   live: `browser::Page` now installs the virtual-time pauser `!isNetworkIdle()`, so one cancelled navigation
   (`FrameLoader::stopAllLoaders`) or image load would freeze virtual time, and with it the headless settle. The count
   now excludes cancelled entries. Their posted task still returns before touching the fetcher, which is why the
   verifier's "move the erase first" suggestion was not used: it would be a use-after-free once the fetcher is
   destroyed. Test: `ImageResource.CancelStopsDelivery` asserts `inFlightCount() == 0` after `cancel()`.
3. `html_compare selftest` is registered as CTest `html_compare_selftest`, as w0-chrome-tools asked w1-gate to do.
4. `tools/run_pages.py`: html_compare output that lacks `documentPass` no longer counts as a layout pass and is
   reported as an error (w0-build verifier).
5. `.gitignore`: the shim rule is removed (see above).

## Contract changes

**Made by w1-gate:** none to any public header. Two behaviour fixes bring the code in line with existing contracts:
`ResourceFetcher::inFlightCount()` now matches its documented "cancelled loads excluded", and `deflateRaw/Zlib/Gzip`
now emit streams that zlib accepts.

**Made in wave 0** (as built; the tree compiles and passes against these). The design docs still describe the older
form. status-w3 aligns the docs; otherwise the named owner does it:

| Module | Contract as built | Doc to align |
|---|---|---|
| dom (w0-existing) | `Document::eventLoop()`/`fetcher()` return references. RenderingHost gains pure virtuals `nodeWillBeRemoved`, `childrenChanged`, `idChanged`; `pseudoStateChanged(Element&, PseudoState)`. Element pseudo accessors take `PseudoKey`. `Element::TextDirection` is `gfx::TextDirection`. ScriptHost gains `fetchModuleGraph`/`evaluateModuleScript`/`registerImportMap`; `runClassicScript` takes `startLine`. `scriptBlockingStyleSheetCount`/`renderBlockingResourceCount` replace `pendingStylesheetCount`/`haveRenderBlockingResourcesLoaded`. `AbortSignal`/`AbortController::create(ExecutionContext&)`. Event JS values are `JSValueSlot`. `JSTracer` has no `traceWrapper`. `wrapperTypeKey()` is pure virtual, so every concrete wrapper needs `DEFINE_WRAPPERTYPEINFO`. | ARCHITECTURE.md §3, dom contracts |
| dom / js | `dom::ModuleScript::errorValue()` returns `const JSValueSlot&`; `hasParseError()` is pure virtual. js.md §7 says `ScriptValue error()`. | js.md §7 |
| js (w0-js-bindings) | `js::setHandle(ValueHandle&, ScriptWrappable&, JSContext*, JSValueConst)` is a free function, not `ValueHandle::set`. `Realm::current()` returns the top of the host execution-context stack, not the realm of the running C function, so it is null inside microtasks. | js.md §2, §3 |
| css (w0-css) | `ColorResolveContext` gains a system-color lookup (`std::function`). Deliberate Chrome deviations: selector arguments nested deeper than 64 drop the rule, and media/supports/container conditions nested deeper than 256 are general-enclosed. Chrome 155 has no such limit (`tests/probes/w0-css/deep_nesting.chrome.json`). `css::TokenizedText` is the tokenizer type; no `CSSTokenizer` exists. The `src/css/manifests/*.json` files arrive with bindings-cssom. | ARCHITECTURE.md §2.4 and the module table (~line 459), css.md §1, §5.5 |
| style (w0-style) | `css::StyleSheetList` is built with `makeRef<StyleSheetList>()` + `setSheets(...)` (no `create()`). CalcNode factories `CalcNode::leaf(value, unit)` and `CalcNode::create(op, children, rounding, extra)`. `MatchedDeclarations::importantPriority`. `MatchResult::addMatched(set, origin, treeContextOrder, isInline, layerOrder, scopeDistance, linkMatchType, isTryStyle, isTryTacticsStyle)`. Field schema: converters `integerOrAuto`, `value`; keys `virtual`, `customInherit`, `equality:false`, `range`, `externalType`. | css.md §5.3, §7; style.md §13 |
| layout (w0-layout) | `BlockNode::layout/computeMinMaxSizes/simplifiedLayout` are `const`. Extra `LayoutView(dom::Document&)` constructor, `documentRectPhysical()`, `treeBuilder()`. `layout::WritingDirectionMode` (mode/direction) is separate from `style::WritingDirectionMode`, with an implicit bridge. `layout::ScrollSnapAlign/ScrollSnapType` are stand-ins until style declares them. | layout.md §4, §6.1, §7 |
| paint (w0-paint) | Default blend `gfx::BlendMode::Normal` (gfx has no `SrcOver`). `TransformNode::origin` is `gfx::Point`, plus `TransformNode::spaceOrigin`, `PropertyTrees::propertiesFor`, `BoxPaintProperties`. Display-list root space is viewport space, and `cullRect`/`LayerParams::bounds` are in that space. | paint.md §2, §3.2 |
| svg / canvas2d | Entry points `svg::registerSVGModule()` (`svg/registration.h`) and `canvas2d::registerCanvasContexts()` (`canvas2d/registration.h`), both called by `browser::initializeEngine`. `CanvasRenderingContext2D::create` takes an optional `gfx::IntSize` (default 300x150). `LayoutSVGRoot` stays `FormattingContextKind::Replaced`. The SVG layout factory returns null for every SVG element except an outermost `<svg>`. | svg.md, canvas2d.md |
| browser (w0-webapi-browser) | `PageSettings::deterministic`. A new Window and Realm for every document (HTML §7.4 reuses the initial about:blank Window). | browser.md §2 |
| layout JSON (w0-chrome-tools) | `--fonts` follows Chrome's `CSS.getPlatformFontsForNode`, which covers the element's whole flat subtree including pseudo text. `::first-letter` fragments sit under the Text node's entry, and the pseudo entry has `text: []`. Frame documents use top-document coordinates. `scroll` is emitted only for boxed elements that are not inline/contents/none or internal table boxes. Coordinates are rounded with `Math.round(v*64)/64`. Text directly inside a shadow root has no owner (warned and dropped). | ARCHITECTURE.md §14.1-§14.2 |

## Open requests and issues (queued, not needed for a green tree)

Every `contract_change_request` and every open issue from the wave-0 record that w1-gate did not apply. Blockers and
majors: all were fixed in the fix rounds and re-verified. That covers the w0-css `}` hang and recursion caps, the
w0-webapi-browser emscripten constructor, and the w0-chrome-tools shadow-DOM alignment and probe virtual time; the
last w0-chrome-tools issues are covered by `6e358e7` and selfcheck 10/10. No blocker or major issue is open.

| Owner | Item |
|---|---|
| orchestrator | **Line budget**: the projection margin is 72 lines (see "Line counts"). The w0-css record asks to set w0-css est_loc to about 10,050 and to lower css-selectors (4,000) and css-cssom-conditional (6,500) by the same total, because the selector parser and media/supports/container queries already exist. w0-webapi-browser (137%), w0-existing (141%), w0-style (136%), w0-layout (122%) and w0-svg-canvas2d (168%) overruns need "accept, or charge to later estimates". Not applied: that is a scope decision. |
| orchestrator | `_tools/buildslot.sh`: the watchdog's `sleep` survives `kill $watchdog` and holds the caller's stdout open, so `buildslot.sh ... \| tail` hangs for up to 540 s. Fix: `exec sleep` in the watchdog, or `pkill -P $watchdog`. Until then, redirect to a file. |
| orchestrator / user | Chrome auto-update is still enabled (R12); it needs the user's consent. |
| status-w3 (docs) | Align the docs listed under "Contract changes". Also the WORKPLAN w0-css acceptance note: "60% overall" means the css-parsing `syntax` aggregate (99.34%), because the color suites are 8,061 of the 8,366 cases and belong to css-color. |
| status-w3 (infra) | `cmake/RunScriptTests.cmake` matches `"^${TEST_DIR}/"` as a regex; a checkout path containing `+()[]` breaks it (use `string(FIND)`). `tools/fetch_test_data.py` fetches UCD `latest`; read the version from `third_party/unicode/VERSION`. `tools/loc.py --diff` cannot tell moved code from new code. `tools/loc.py --projection` without `--merged` counts merged packages twice (the gate passes `--merged`, see below). |
| status-w3 / codec | `src/codec/inflate.cpp` decoder accepts incomplete Huffman codes; zlib rejects them (Chrome parity), except a single length-1 lit/dist code. That leniency hid fix 1. |
| css-values / w0-build generator (`tools/gen/css_property_overrides.json`) | Add Blink internal properties used by the UA sheets: `-internal-forced-{background,border,outline}-color`, `-internal-unbounded`, `-internal-overscroll-{container,position}`. Make `vertical-align` and `text-align` longhands, as in Chrome; `getComputedStyle` returns "" for both today. |
| css-values | `stubValue` leaves `<opacity-value>` and multi-token functions (`rgb()`) unparsed, and named colours come out as `CSSKeywordValue`, which style's `convertColor` rejects (see `StyleEngine.OpacityAndColorFunctions`). |
| css (bindings-cssom) | Add `css::CSSStyleSheet::createUserAgent(...)`; ua_stylesheets.cpp uses `createInline` on a process-wide inert Document. |
| css-color | color_* suites (stub: named and hex only); `color_hexadecimal_4` expects an alpha serialization that differs from Chrome's. |
| encoding-legacy | UTF-16LE/BE TextDecoder paths, which cause the 2 `stylesheet_bytes` failures. |
| html-parser | Raise the html5lib tree floor 34.78 to 35.78 (574/1604 measured; w0-existing request). The stub tree builder has **no template support**: `<template>` content is parsed as ordinary children, a `<body>` is created inside the template and swallows later content, and scripts inside it run. It also has no foreign content and no 512 depth cap (10,000 nested divs overflow layout's stack). |
| dom-core-shadow-custom | Inert documents' `Document::eventLoop()` fallback loop becomes `EventLoop::current()` when created (the base constructor pushes it); return `*EventLoop::current()` when one exists. `Document::createEvent` needs callers to include `dom/event.h`. `dom/events/ui_events.h` needs `dom/element.h` (js includes it first as a workaround). |
| dom-geometry / props-effects-animation / browser-core | `dom::setTransformListParser` is never installed (no css transform-list parser exists yet), so `DOMMatrix(string)` throws SyntaxError. The owner of transform parsing provides it, and `initializeEngine` installs it. |
| dom-event-interfaces | `createEvent` for MessageEvent, StorageEvent, TextEvent, DragEvent, TouchEvent and the rest of DOM §4.5. |
| js-runtime-gc | Class ids are cached process-wide, so a second Runtime collides (`classIdFor` returns 0). `JSValueSlot::clear()` during GC leaves a dangling link (w0-existing base file; always call `freeSlot` or add an unlink hook). The microtask checkpoint ignores the execution time limit: `function f(){Promise.resolve().then(f)} f()` never returns, and html_render's watchdog bounds it only after max(30 s, --timeout). Add a `ClassicScriptResult::interrupted` flag. JS-off `no_js.cpp` lacks definitions for `rawRuntime`, `utilityContext`, `registerContext`, `linkSlot`, `unlinkSlot`, `adjustWrapperCount`, `setInGC`, `scriptStarted`, `shouldInterrupt`, `enqueueCppMicrotask`, `runCppMicrotask`, `setLastRealmCreationSeconds` and `fromRaw`, and `Realm::globalType()` CHECK-fails for untyped realms. Manifest targets `structuredClone`, `queueMicrotask` and `reportError` are not declared. Provide a public, QuickJS-free console-sink hook. Expose quickjs's include dir as `INTERFACE SYSTEM AFTER` in `third_party/cmake` (`third_party/quickjs/VERSION` shadows `<version>`; js works around it). |
| base (frozen; status-w3) | `JsonValue::asInt` casts without a range check (UB on 1e300 or NaN); html_compare already uses a checked helper. |
| loader-core | Cancelled resources stay in the fetcher's list (and keep a reference) until their task runs. The count is now correct; consider unlinking on `cancel()`. |
| fonts-database | `FontList::primaryFont()` CHECK-fails on an empty list (no system fonts). Should `size-adjust` scale the ascent/descent/line-gap overrides (CSS Fonts 5)? The verifier says yes. |
| gfx-raster-core | `Path::parseSvgPathData`/`toSvgPathData` (2 skips). `ExtCanvas::writePixels` honours the clip, but putImageData must not. `ExtCanvas` needs a setter for `RasterOptions::textContrastBoost`/`exactCoverage`. |
| canvas2d | `createImageBitmap` has no output-size cap (160 GB allocation or `std::length_error` on huge crops). Replace the fake `HTMLCanvasElement` in the tests once html-elements-embedded exists. |
| svg-dom / svg-layout-paint | `rotate()` with 2 arguments must invalidate the transform list. `SVGTransformList` items keep their type and angle. Natural size of a viewBox-only `<svg>`: aspect ratio only, as in Chrome. |
| paint-core / paint-hit-test | `PaintLayerTree::root()` on an empty tree. Top-layer boxes under a non-root stacking context are painted twice. Hit testing should test the top layer first. Snap in device pixels (paint.md §4). Skip items outside the damage rect. `hit_test.h` should include `caret_position.h`. Effects other than opacity once style has the fields. |
| layout-* | Use ceil for line widths (`LineBreaker::nextLine`, matching Blink's `SnappedWidth`). calc() in transform arguments is treated as 0. Deep trees recurse once per level. `AnchorQuery::merge` comment. Style requests: `ComputedStyle::isSizeContainer()`, `style::ScrollSnapAlign/ScrollSnapType`, `style::AnchorScope`, a text-change record in `StyleRecalcChange`. Bindings: CSSOM View needs partial-interface support (bindings-generator). |
| style-cascade | `getComputedStyle(el, ':garbage')` should return an empty declaration, as in Chrome. `establishesStackingContext()` should gain the ARCHITECTURE.md §10 triggers (filter, backdrop-filter, mix-blend-mode, isolation, clip-path, mask, contain, will-change, container-type, view-transition-name). |
| html-elements-embedded | `HTMLCanvasElement` should pass its width and height to the 2d context factory. |
| browser-core / browser-navigation | Reuse the initial about:blank Window (needs a js::Realm re-point API). `chrome_ref.mjs` canonicalises worktree `file:` URLs but html_render does not; html_compare should ignore `url`, or both should share one rule. Child frames are 300x150 and not offset into top-document coordinates. |
| url-idna | The toascii/idna runners call `domainToASCII` directly; WPT goes through the URL host parser, so toascii is capped near 96.5%. |
| tools/chrome owners | Out-of-process iframes and closed shadow roots are not dumped. `--fonts` covers only elements with their own text entries. |

## Conformance and fidelity (measured by w1-gate)

| Suite | Current | Floor (threshold.txt) | Target |
|---|---|---|---|
| html5lib tokenizer | 6135/7053 = **86.98%** | 86.98 | >= 99% |
| html5lib tree construction | 574/1604 = **35.79%** | 34.78 (raise requested: 35.78) | >= 99% |
| css-parsing-tests, syntax aggregate | 303/305 = **99.34%** (stylesheet_bytes 26/28: UTF-16) | 99.34 | >= 99% |
| css-parsing-tests, color aggregate | 522/8061 = **6.48%** (named and hex colours only) | 6.47 | css-color |
| css-parsing-tests, overall | 825/8366 = **9.86%** | 9.86 | >= 99% |
| WHATWG URL urltestdata | 776/896 = **86.61%** | 86.60 | >= 99% |
| WHATWG URL setters | 134/278 = **48.20%** | 48.20 | >= 99% |
| toascii | 41/87 = **47.13%** | 47.12 | >= 99% (capped near 96.5% by the runner, see url-idna) |
| IdnaTestV2 | 2105/2676 = **78.66%** | 78.66 | >= 99% |
| bindings_smoke | pass.js 7/7, fail.js and empty.js exit 1 as expected | - | - |

### Reference pages (`tools/run_pages.py`, area `basic`, thresholds 0)

| Page | Layout | Nodes | Text | Style | Image |
|---|---|---|---|---|---|
| blank | PASS | 1.000 | 1.000 | 0.922 | pass |
| boxes | FAIL | 0.944 | 1.000 | 0.924 | pass |
| hello | FAIL | 0.429 | 0.000 | 0.913 | pass (0.47% px differ) |
| inline | FAIL | 0.182 | 0.000 | 0.871 | FAIL |
| **area** | layout_pages 0.250 | node_rate 0.639 | text_rate 0.500 | style_rate 0.908 | image_pages 0.750 |

Results are identical with JS on and off. hello fails on text metrics: our h1 is 32 px tall against Chrome's 37, and
our p 16 against 18. Those are the em-based approximations used until fonts-database supplies real Times metrics.
Text fragments are not yet emitted in Chrome's per-item form (layout-inline). The `basic` thresholds stay at 0; the
corpus and fidelity packages raise them.

### JS

Per-realm creation cost (`[js_unit] realm creation`, 5 runs): **0.087-0.226 ms**, with 0.087 ms once warm. The
generated registry is still empty (no `src/*/manifests` interfaces are generated in wave 0), so this is the cost of a
bare QuickJS context plus bootstrap globals, not yet the eager-installation cost js.md §2 budgets for. Re-measure after
bindings-generator and bindings-dom.

## Line counts (w1-gate)

`python3 tools/loc.py`: engine **77,979** lines in 787 files, vendored **409,049** in 780 files, total **487,028**
of the 1,000,000 budget (generated 51,253 lines, not counted). By directory: third_party 316,865, tests/data 92,184,
src 68,580, tools 5,099, tests 2,550, apps 1,340, cmake 236, top level 174.

Wave 0 (`git diff --numstat 0087b49..6e358e7`, engine net): +54,383 against est_loc 43,000 (**126%**).

| Package | Net engine lines (incl. fix rounds) | est_loc | % |
|---|---|---|---|
| w0-build | 1,891 | 2,500 | 76% |
| w0-lower-modules | 1,861 (3,531 added, 1,670 of them moved verbatim) | 2,500 | 74% |
| w0-existing | 4,929 | 3,500 | 141% |
| w0-chrome-tools | 2,331 | 3,000 | 78% |
| w0-css | 9,937 (vendored UA refresh +141/-198) | 4,500 | 221% |
| w0-style | 6,098 | 4,500 | 136% |
| w0-js-bindings | 5,365 | 5,000 | 107% |
| w0-layout | 6,077 | 5,000 | 122% |
| w0-paint | 2,808 | 3,500 | 80% |
| w0-svg-canvas2d | 4,211 | 2,500 | 168% |
| w0-webapi-browser | 8,875 | 6,500 | 137% |
| w1-gate | 104 (+130/-26) | 1,500 | 7% |

**Cumulative gate (rule 7)**:
`python3 tools/loc.py --projection --merged w0-build,w0-lower-modules,w0-existing,w0-chrome-tools,w0-css,w0-style,w0-js-bindings,w0-layout,w0-paint,w0-svg-canvas2d,w0-webapi-browser,w1-gate`
gives measured 487,028 + 492,900 est_loc of the 107 packages not yet started = **979,928 (UNDER the 980,000 gate by
72)**. Without `--merged` the tool counts the wave-0 estimates on top of their measured lines (1,024,428). **Risk:**
a 72-line margin means any wave-2 overrun crosses the gate. Wave 0 ran at 126% of its estimates; the same rate over
wave 2's 152,300 would add about 40,000. The orchestrator should decide on the reallocations above, or cut scope,
before wave 2.

## What is stubbed (after wave 0)

| Module | Real | Stubbed (owner) |
|---|---|---|
| base | String/Atomic, RefPtr/WeakPtr, JSON, EventLoop with TaskGroups, virtual time, microtasks, Promise, ScriptWrappable contract | `worker_pool` runs work synchronously (codec-jpeg) |
| unicode | Properties over generated tables, case mappers | bidi LTR-only, normalization identity (unicode-bidi-norm); line breaking and segmentation (unicode-segmentation); IDNA ASCII-only (url-idna) |
| encoding / url | UTF-8, single-byte, WHATWG URL parser | UTF-16 and multi-byte legacy codecs (encoding-legacy); IDNA (url-idna) |
| gfx | Geometry, colour, matrices, paths, solid ExtCanvas | gradients/images/effects/layers/glyph batching in ExtCanvas, SVG path data (gfx-raster-core, gfx-effects-layers) |
| codec | inflate/deflate (encoder fixed by w1-gate), PNG, brotli | JPEG (codec-jpeg), WebP (codec-webp), GIF/BMP (codec-gif-bmp-png) |
| fonts | TrueType glyf/cmap/hmtx, basic database | CFF/CFF2, variations (fonts-outlines); WOFF/colour (fonts-containers-color); Blink-mac matching and metrics (fonts-database); shaping is cmap+advance (shaping-ot, shaping-aat, shaping-complex) |
| loader | file/data/about/blob, ImageResource | http(s) (loader-http), cache and sniffing (loader-core) |
| dom | Tree mutation, events, collections, contracts | Range/Selection, observers, traversal, custom elements, geometry (operations return copies), XPath (no results), `createEvent` table (dom-* packages) |
| html | HTMLElement base, registration, wave-0 ScriptRunner | Stub tokenizer and tree builder (no templates, adoption agency, foster parenting or foreign content: html-parser); serializer; element subclasses (html-elements-*); modules/defer/async (html-interactive-scripting) |
| css | Tokenizer, parser, CSSOM rule tree, sheet builder, selector parser, media/supports/container queries, UA sheets | Generic value grammar, so most multi-token values stay unparsed (css-values); colour functions (css-color); quirks values (props-*) |
| style | Cascade priority, ComputedStyle generator, basic selector checker, getComputedStyle | Only the document's own `<style>` sheets, no @layer ordering, `:has/:lang/:dir/:host`, var(), animations, images, web fonts (style-* and props-* packages) |
| layout | Naive block and inline pipeline, layout JSON, geometry mapper | Soft wrapping, bidi, anonymous boxes, markers, floats with exclusions, flex/grid/table/multicol, real out-of-flow, writing modes (layout-* packages) |
| paint | PaintLayers, property trees, display list, raster, opacity, basic hit test | Borders drawn solid, no radii, backgrounds images, decorations, shadows, filters or blend; replaced and forms painters (paint-* packages) |
| js / bindings | QuickJS runtime, realms, microtasks, timers, console, script tests, probes | Wrapper creation and GC (js-runtime-gc), generated interfaces (bindings-generator; `document` is not visible to JS yet), modules (js-script-execution), Intl (js-intl), structured clone of objects |
| webapi | 19 area headers with contract stubs | Everything behind them (webapi-* packages) |
| canvas2d / svg | State, paths, ImageData, drawImage, SVG attribute parsers and DOM value types, outermost `<svg>` box | Text, shadows, filters, compositing (canvas2d); SVG layout and paint (svg-layout-paint) |
| browser | Page, Frame, FrameLoader subset, headless pipeline, html_render (all options except `--input`), html_web | Session history, javascript: URLs, input dispatch (`--input` exits 2), interactive mode, html_view (no `main.cpp`), view transitions |

## Step 0 (orchestrator, 2026-10-15)

- Applied the four compile fixes from R3 (exact edits only) and the `.gitignore` additions; deleted `tools/gen/__pycache__/`.
- Baseline commit on `main` (`git init -b main`); no remote.
- cpp_canvas: HEAD `d7c75eb83e50e8ace29f600d5963a8b797ba894f`, `git diff | shasum` = `177855ac447514a99b7a2c8a436c2f2608028028` (uncommitted user edits to `canvas.cpp`, `svg.h`).
- Chrome: `Google Chrome 155.0.8059.80`. **Auto-update was NOT disabled**: that changes the user's system configuration and stops Chrome security updates, so it needs the user's explicit consent. Until then, record the version at every status update and regenerate references if it drifts (`run_pages` warns on drift).

## Found by the review before wave 0 (all resolved in wave 0 except R12)

| # | Finding | Handled by |
|---|---|---|
| R1 | `/Users/darren/cpp_html` is not a git repository; no `main`, no remote | WORKPLAN §2 step 0 (`git init -b main`, baseline commit) |
| R2 | Root `CMakeLists.txt` calls `enable_testing()` after the module loop, so no `<module>_unit` test is registered | w0-build (moved above the loop; every acceptance uses `--no-tests=error`) |
| R3 | Compile/link breaks in `html_element.cpp`, `ui_events.h`, `node_traversal.h` | WORKPLAN §2 step 0 applied the four fixes |
| R4 | `test_codec` crashes in `Png.DecodesChromeStylePng`; `test_fonts` fails `FontData.LoadsTimesAndMeasures` | w0-lower-modules (crash fix; `TEST_SKIP_UNTIL("fonts-database")`) |
| R5 | Merging w0-build first would break main (generators registered before their inputs exist) | w0-build guards; w0-style and w0-js-bindings register their generators |
| R6 | `tests/CMakeLists.txt` defined `css_parsing_runner` and `url_runner` directly | w0-build (each suite registers itself) |
| R7 | 64 webref `legacyAliasOf` names got their own PropertyId | w0-build (`gen_css_properties.py`) |
| R8 | No `"disabled"` key; webref lists properties Chrome does not ship | w0-build, w0-chrome-tools (`probe_properties.mjs`), css-values (`chrome_properties.json`) |
| R9 | `third_party/chromium-ua` fetched from chromium main | w0-css re-fetched at the Chrome 155 branch (`blink_features.json`) |
| R10 | The SDK libcurl (8.7.1) has no `ws`/`wss` | webapi-websocket-eventsource implements RFC 6455 in-tree |
| R11 | Peak RSS per compile 170-300 MB; late build dirs estimated at 0.8-1.3 GB | `-j2`, at most 4 concurrent builds, `df` check, dead-strip; measured at w1-gate: 53-60 MB per full build dir |
| R12 | Chrome auto-update enabled | **Open**: needs the user's consent; version recorded at every status (no drift so far) |
| R13 | `CPP_CANVAS_DIR` default only works for sibling checkouts | every build passes `-DCPP_CANVAS_DIR=/Users/darren/cpp_canvas` |
