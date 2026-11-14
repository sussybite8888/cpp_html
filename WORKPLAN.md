# cpp_html work plan

This file is the complete set of implementation work packages. Each package's brief (sections 3-10) is the
implementer's whole briefing, together with `ARCHITECTURE.md` and the design doc it names. Models are restricted to
**opus**, **sonnet** and **haiku**. Review decisions that shaped this revision are in `docs/review-responses.md`.

## 0. Rules for every package

1. **Worktree and ownership.** The orchestrator's step 0 (§2) creates a local git repository whose default branch is
   `main` (there is no remote). Work in `git worktree add ../cpp_html-<id> -b pkg/<id> main` (or the orchestrator's
   equivalent); after your package merges, the orchestrator runs `git worktree remove ../cpp_html-<id>`. Edit and
   create files **only inside your owned paths** (globs; "except" clauses carve out files other packages own). Every
   package also implicitly owns `tests/probes/<id>/**` (its Chrome probes) and `tests/http_routes/<id>.py` (routes it
   adds to `tools/http_test_server.py`); these are disjoint by construction. Owned paths are disjoint within a wave, so
   merges never conflict. Read anything. Never modify `/Users/darren/cpp_canvas` (read-only; the user has uncommitted
   edits there), `third_party/` or `tests/data/` unless a brief says so. Do not commit build directories or local
   shims. A change you need in a file nobody owns (shared infrastructure) goes in your final report as a request; the
   next status-wN package applies it.
2. **Contracts.** Public headers created in wave 0 are contracts. You may add declarations and members to headers you
   own; you may not change or remove a declaration in a header you do not own. If a contract is wrong or missing,
   implement around it and put the requested change in your final report; a later package or the next gate applies
   it.
3. **Build.** Before configuring, check `df -g .` shows at least 3 GB free (else wait and tell the orchestrator).
   `cmake -S . -B build-<id> -G Ninja -DCMAKE_BUILD_TYPE=Release` (cpp_canvas is the submodule third_party/cpp_canvas;
   configure checks it out; never edit it), then
   `ninja -C build-<id> -j2 <targets>`. Never use more than `-j2` (8 GB RAM; several agents build at once); never
   enable debug info. During development build only `test_<module>` and your own runners. Before finishing, rebase
   onto the latest `main`, run the **full** build once (`ninja -C build-<id> -j2`) and the tests named in your
   acceptance criteria on the rebased tree, always as `ctest --test-dir build-<id> --no-tests=error
   --output-on-failure -R '<anchored regex>'` (for example `-R '^(dom_unit|bindings_dom)$'`). Delete `build-<id>` when
   done. The orchestrator runs at most 4 builds concurrently, and at most 3 while any Chrome reference generation is
   running.
4. **Rolling merges.** Packages of a wave start together and merge as they finish; a package that finishes later
   rebases onto the ones already merged, so later same-wave packages see earlier results. A package listed in §1.1
   measures its acceptance only after the packages it lists there have merged (it may finish its code earlier and
   wait); the orchestrator merges in that order. Acceptance numbers are measured on the rebased tree.
5. **Tests.** Unit tests go in `src/<module>/test/<area>_test.cpp` files you own (the module's test binary picks them
   up). A test whose fix belongs to a later package is marked `TEST_SKIP_UNTIL("<owner id>")` (tests/framework),
   never deleted. Conformance runners read `tests/conformance/<suite>/threshold.txt`; page corpora read
   `tests/pages/<area>/threshold.txt` (layout metrics) and `image_threshold.txt` (image metric), with optional
   `[<glob>]` sections; raise the thresholds you own to your achieved floor (rounded down) so later packages cannot
   regress them. JS-level tests go in `tests/bindings/<area>/*.js` (harness: testharness.js subset,
   docs/design/js.md §10).
6. **Chrome references and probes** are produced only by `node tools/chrome/chrome_ref.mjs` (never edited by hand):
   page references with `--batch`, probes with `--probe tests/probes/<id>/<name>.js --out
   tests/probes/<id>/<name>.chrome.json` (ARCHITECTURE.md §14.3). Corpus pages are named `<feature>-<nn>.html`. Page
   fidelity is measured by `python3 tools/run_pages.py --area <area> [--glob '<feature>-*']` (ARCHITECTURE.md §14.4).
   The verifier re-captures one probe to check it reproduces.
7. **Line budget.** Report `python3 tools/loc.py --diff` (it diffs against `$(git merge-base HEAD main)` by default)
   in your final report. Stay within **110%** of your `est_loc`; explain any overrun. No new vendored code; small
   binary test assets (images, fonts with permissive licences) are allowed under owned `tests/data/<kind>/` paths and
   cost no lines. Only CODE counts: engine plus vendored source (`.c .h .cc .cpp .py .js` under `third_party/`).
   Data (all other `third_party/` files, and `tests/data/`) is reported on its own line by `tools/loc.py` and does
   not count. **Cumulative gate** (checked by w1-gate and every status-wN package, printed by `tools/loc.py
   --projection`): measured engine + vendored code lines (data excluded) plus the `est_loc` of every package not yet started must be
   <= 980,000; otherwise the orchestrator cuts scope before starting the next wave.
8. **Quality bar.** Cite the spec section at every algorithm. No `TODO`-shaped stubs left inside your scope. Untrusted
   input never crashes (fuzz your parsers with truncation/corruption sweeps). Chrome parity beats spec purity where they
   differ; record each deliberate deviation in a comment and in your report.
9. **Final report** (returned to the orchestrator): summary, the commit hash measured, acceptance numbers, known gaps,
   contract change requests, LOC delta. The `verifier_model` checks out that commit, reruns the acceptance commands,
   checks ownership and reviews spec fidelity.
10. **Status packages** (status-w3 to status-w6) run on a fixed commit of `main` taken when their wave starts, record
    that hash in `docs/STATUS.md`, apply queued infrastructure requests to `tools/run_pages.py`, `tools/loc.py`,
    `tests/framework/**`, `tools/chrome/**` (waves 3-5) with minimal edits, and review
    `generated/bindings/unclaimed.txt`.

## 1. Package index

Effort: low < medium < high < xhigh < max. Running total includes earlier rows. Only code counts toward the budget (rule 7); data
is reported separately. Measured baseline before wave 0 (all lines, historical): 433,538 lines (23,337 engine +
410,201 vendored code and data); plan total 537,400. Counting code only, the budget is checked as engine + vendored
code + the plan estimates against the 980,000 cumulative gate of rule 7 (stub code that implementations replace is
counted in both, so the real figure is lower). There are 119 packages.

| # | id | wave | model | effort | verifier | est_loc | running | depends on |
|---|---|---|---|---|---|---|---|---|
| 1 | w0-build | 0 | sonnet | high | opus | 2,500 | 2,500 | - |
| 2 | w0-lower-modules | 0 | sonnet | high | opus | 2,500 | 5,000 | (w0-build at merge) |
| 3 | w0-existing | 0 | opus | high | opus | 3,500 | 8,500 | (w0-lower-modules at merge) |
| 4 | w0-chrome-tools | 0 | sonnet | high | opus | 3,000 | 11,500 | - |
| 5 | w0-css | 0 | opus | high | opus | 4,500 | 16,000 | (headers of w0-existing at merge) |
| 6 | w0-style | 0 | opus | high | opus | 4,500 | 20,500 | (w0-css at merge) |
| 7 | w0-js-bindings | 0 | opus | high | opus | 5,000 | 25,500 | (w0-existing at merge) |
| 8 | w0-layout | 0 | opus | high | opus | 5,000 | 30,500 | (w0-style at merge) |
| 9 | w0-paint | 0 | opus | high | opus | 3,500 | 34,000 | (w0-layout at merge) |
| 10 | w0-svg-canvas2d | 0 | sonnet | high | opus | 2,500 | 36,500 | (w0-paint, w0-existing at merge) |
| 11 | w0-webapi-browser | 0 | opus | high | opus | 6,500 | 43,000 | (all other wave-0 packages at merge) |
| 12 | w1-gate | 1 | opus | xhigh | opus | 1,500 | 44,500 | all wave 0 |
| 13 | unicode-bidi-norm | 2 | sonnet | high | opus | 3,500 | 48,000 | w1-gate |
| 14 | unicode-segmentation | 2 | sonnet | high | sonnet | 3,000 | 51,000 | w1-gate |
| 15 | url-idna | 2 | sonnet | high | sonnet | 2,500 | 53,500 | w1-gate |
| 16 | encoding-legacy | 2 | sonnet | medium | sonnet | 3,000 | 56,500 | w1-gate |
| 17 | codec-jpeg | 2 | sonnet | high | sonnet | 3,700 | 60,200 | w1-gate |
| 18 | codec-webp | 2 | sonnet | high | opus | 5,000 | 65,200 | w1-gate |
| 19 | codec-gif-bmp-png | 2 | sonnet | medium | sonnet | 2,800 | 68,000 | w1-gate |
| 20 | fonts-outlines | 2 | sonnet | high | opus | 6,500 | 74,500 | w1-gate |
| 21 | fonts-containers-color | 2 | sonnet | high | sonnet | 5,000 | 79,500 | w1-gate |
| 22 | fonts-database | 2 | sonnet | high | opus | 5,000 | 84,500 | w1-gate |
| 23 | shaping-ot | 2 | opus | xhigh | opus | 7,500 | 92,000 | w1-gate |
| 24 | shaping-aat | 2 | opus | high | opus | 4,000 | 96,000 | w1-gate |
| 25 | loader-core | 2 | sonnet | medium | sonnet | 3,000 | 99,000 | w1-gate |
| 26 | loader-http | 2 | sonnet | high | sonnet | 4,000 | 103,000 | w1-gate |
| 27 | html-parser | 2 | opus | max | opus | 10,000 | 113,000 | w1-gate |
| 28 | html-serializer | 2 | sonnet | medium | sonnet | 2,200 | 115,200 | w1-gate |
| 29 | xml-parser | 2 | sonnet | high | sonnet | 4,200 | 119,400 | w1-gate |
| 30 | dom-core-shadow-custom | 2 | opus | high | opus | 5,500 | 124,900 | w1-gate |
| 31 | dom-ranges-selection | 2 | sonnet | high | opus | 3,000 | 127,900 | w1-gate |
| 32 | dom-observers-traversal | 2 | sonnet | medium | sonnet | 3,000 | 130,900 | w1-gate |
| 33 | dom-event-interfaces | 2 | sonnet | medium | sonnet | 2,500 | 133,400 | w1-gate |
| 34 | dom-geometry | 2 | sonnet | medium | sonnet | 2,500 | 135,900 | w1-gate |
| 35 | dom-xpath | 2 | sonnet | medium | sonnet | 3,000 | 138,900 | w1-gate |
| 36 | css-selectors | 2 | opus | high | opus | 4,000 | 142,900 | w1-gate |
| 37 | css-cssom-conditional | 2 | sonnet | high | opus | 6,500 | 149,400 | w1-gate |
| 38 | css-values | 2 | opus | high | opus | 7,500 | 156,900 | w1-gate |
| 39 | css-color | 2 | sonnet | high | sonnet | 3,000 | 159,900 | w1-gate |
| 40 | gfx-raster-core | 2 | sonnet | high | opus | 5,600 | 165,500 | w1-gate |
| 41 | gfx-effects-layers | 2 | sonnet | high | opus | 4,300 | 169,800 | w1-gate |
| 42 | js-runtime-gc | 2 | opus | xhigh | opus | 8,000 | 177,800 | w1-gate |
| 43 | bindings-generator | 2 | opus | high | opus | 6,500 | 184,300 | w1-gate |
| 44 | corpus-layout-text | 2 | sonnet | medium | sonnet | 4,500 | 188,800 | w1-gate |
| 45 | corpus-flex-grid-table | 2 | sonnet | medium | sonnet | 4,000 | 192,800 | w1-gate |
| 46 | corpus-visual | 2 | sonnet | medium | sonnet | 4,000 | 196,800 | w1-gate |
| 47 | status-w3 | 3 | sonnet | low | sonnet | 300 | 197,100 | wave 2 |
| 48 | style-cascade | 3 | opus | max | opus | 10,500 | 207,600 | css-cssom-conditional, css-selectors, css-values, css-color, dom-core-shadow-custom |
| 49 | style-selectors-invalidation | 3 | opus | xhigh | opus | 6,500 | 214,100 | css-selectors, dom-core-shadow-custom |
| 50 | props-box-display | 3 | sonnet | high | sonnet | 4,000 | 218,100 | css-values |
| 51 | props-backgrounds-borders | 3 | sonnet | high | sonnet | 5,200 | 223,300 | css-values, css-color, loader-core |
| 52 | props-fonts-text | 3 | sonnet | high | sonnet | 5,200 | 228,500 | css-values, fonts-database |
| 53 | props-layout | 3 | sonnet | high | sonnet | 5,000 | 233,500 | css-values |
| 54 | props-effects-animation | 3 | sonnet | high | sonnet | 5,200 | 238,700 | css-values, css-color |
| 55 | style-fontfaceset | 3 | sonnet | high | sonnet | 3,200 | 241,900 | css-cssom-conditional, fonts-database, fonts-containers-color, loader-core |
| 56 | shaping-complex | 3 | opus | high | opus | 7,000 | 248,900 | shaping-ot |
| 57 | layout-tree | 3 | opus | high | opus | 6,800 | 255,700 | dom-core-shadow-custom |
| 58 | html-elements-core | 3 | sonnet | high | opus | 6,700 | 262,400 | html-parser, css-cssom-conditional, loader-core |
| 59 | html-elements-embedded | 3 | sonnet | high | sonnet | 6,000 | 268,400 | html-parser, loader-core, codec-* |
| 60 | html-forms-dom | 3 | sonnet | high | opus | 8,000 | 276,400 | html-parser, dom-core-shadow-custom |
| 61 | html-interactive-scripting | 3 | opus | high | opus | 6,500 | 282,900 | html-parser, js-runtime-gc |
| 62 | js-script-execution | 3 | opus | high | opus | 5,500 | 288,400 | js-runtime-gc, loader-core |
| 63 | js-intl | 3 | opus | high | opus | 4,500 | 292,900 | js-runtime-gc, unicode-segmentation, unicode-bidi-norm |
| 64 | bindings-dom | 3 | sonnet | high | opus | 4,000 | 296,900 | bindings-generator, js-runtime-gc, dom-* |
| 65 | bindings-cssom | 3 | sonnet | medium | sonnet | 2,500 | 299,400 | bindings-generator, css-cssom-conditional |
| 66 | webapi-url-encoding-file | 3 | sonnet | medium | sonnet | 3,300 | 302,700 | bindings-generator, url-idna, encoding-legacy |
| 67 | webapi-fetch-xhr | 3 | sonnet | high | opus | 5,300 | 308,000 | loader-http, bindings-generator |
| 68 | webapi-streams | 3 | sonnet | high | opus | 6,500 | 314,500 | js-runtime-gc, bindings-generator |
| 69 | status-w4 | 4 | sonnet | low | sonnet | 300 | 314,800 | wave 3 |
| 70 | layout-block-sizing | 4 | opus | xhigh | opus | 9,500 | 324,300 | layout-tree, style-cascade |
| 71 | layout-inline-breaking | 4 | opus | max | opus | 8,000 | 332,300 | layout-tree, shaping-ot, unicode-* |
| 72 | layout-inline-lines | 4 | opus | xhigh | opus | 7,200 | 339,500 | layout-tree, unicode-bidi-norm |
| 73 | layout-flex | 4 | opus | xhigh | opus | 6,000 | 345,500 | layout-tree, props-layout |
| 74 | layout-grid | 4 | opus | xhigh | opus | 7,000 | 352,500 | layout-tree, props-layout |
| 75 | layout-table | 4 | opus | xhigh | opus | 6,500 | 359,000 | layout-tree, props-layout |
| 76 | layout-positioned | 4 | opus | high | opus | 5,500 | 364,500 | layout-tree, props-box-display |
| 77 | layout-replaced-forms | 4 | sonnet | high | sonnet | 5,500 | 370,000 | layout-tree, html-forms-dom, html-elements-embedded |
| 78 | style-animations | 4 | opus | high | opus | 8,200 | 378,200 | style-cascade, props-effects-animation |
| 79 | paint-core | 4 | opus | xhigh | opus | 8,000 | 386,200 | gfx-raster-core, gfx-effects-layers, layout-tree |
| 80 | paint-box-decorations | 4 | sonnet | high | sonnet | 5,500 | 391,700 | gfx-raster-core, props-backgrounds-borders |
| 81 | paint-text | 4 | sonnet | high | opus | 4,000 | 395,700 | gfx-raster-core, props-fonts-text |
| 82 | canvas2d | 4 | sonnet | high | opus | 6,500 | 402,200 | gfx-*, html-elements-embedded, props-fonts-text |
| 83 | svg-dom | 4 | sonnet | high | sonnet | 6,000 | 408,200 | dom-core-shadow-custom, dom-geometry, bindings-dom |
| 84 | props-svg | 4 | sonnet | medium | sonnet | 2,300 | 410,500 | css-values, style-cascade |
| 85 | browser-core | 4 | opus | high | opus | 7,200 | 417,700 | style-cascade, layout-tree, js-script-execution |
| 86 | browser-navigation | 4 | opus | high | opus | 6,000 | 423,700 | html-parser, xml-parser, loader-http |
| 87 | webapi-messaging-workers | 4 | opus | high | opus | 5,500 | 429,200 | js-runtime-gc, js-script-execution |
| 88 | webapi-websocket-eventsource | 4 | sonnet | high | sonnet | 3,500 | 432,700 | loader-http |
| 89 | bindings-html-custom | 4 | opus | high | opus | 2,500 | 435,200 | html-elements-*, bindings-dom |
| 90 | status-w5 | 5 | sonnet | low | sonnet | 300 | 435,500 | wave 4 |
| 91 | layout-multicol-fragmentation | 5 | opus | high | opus | 5,000 | 440,500 | layout-block-sizing, layout-inline-lines |
| 92 | layout-cssom-view-json | 5 | sonnet | high | opus | 4,500 | 445,000 | layout-block-sizing, layout-inline-lines |
| 93 | layout-mathml | 5 | opus | high | opus | 5,000 | 450,000 | layout-block-sizing, shaping-ot |
| 94 | layout-ruby | 5 | sonnet | high | opus | 2,500 | 452,500 | layout-inline-lines |
| 95 | style-layout-container-queries | 5 | opus | high | opus | 3,500 | 456,000 | style-cascade, layout-block-sizing |
| 96 | paint-replaced-forms | 5 | sonnet | high | sonnet | 5,000 | 461,000 | paint-core, layout-replaced-forms |
| 97 | paint-hit-test | 5 | sonnet | high | opus | 3,500 | 464,500 | paint-core |
| 98 | svg-layout-paint | 5 | opus | high | opus | 7,000 | 471,500 | svg-dom, paint-core, props-svg |
| 99 | svg-text | 5 | opus | high | opus | 4,200 | 475,700 | svg-dom, layout-inline-breaking |
| 100 | svg-filters | 5 | sonnet | high | opus | 4,200 | 479,900 | svg-dom, gfx-effects-layers |
| 101 | svg-smil | 5 | sonnet | medium | sonnet | 3,000 | 482,900 | svg-dom |
| 102 | browser-input-focus | 5 | opus | high | opus | 6,000 | 488,900 | browser-core, paint-core |
| 103 | browser-editing | 5 | opus | high | opus | 6,000 | 494,900 | browser-core, layout-inline-lines, dom-ranges-selection |
| 104 | browser-scrolling | 5 | sonnet | high | opus | 4,000 | 498,900 | browser-core, layout-block-sizing |
| 105 | browser-interactive-web | 5 | sonnet | high | sonnet | 4,200 | 503,100 | browser-core, paint-core |
| 106 | webapi-observers-perf | 5 | sonnet | high | sonnet | 5,000 | 508,100 | browser-core, layout-block-sizing |
| 107 | webapi-storage-idb | 5 | sonnet | high | sonnet | 6,000 | 514,100 | js-runtime-gc, bindings-generator |
| 108 | webapi-device-stubs | 5 | haiku | low | sonnet | 1,800 | 515,900 | bindings-generator |
| 109 | css-typed-om-highlight | 5 | sonnet | medium | sonnet | 4,000 | 519,900 | style-cascade, bindings-cssom |
| 110 | status-w6 | 6 | sonnet | low | sonnet | 300 | 520,200 | wave 5 |
| 111 | fidelity-text-inline | 6 | opus | high | opus | 2,500 | 522,700 | wave 5 |
| 112 | fidelity-block-positioned | 6 | opus | high | opus | 2,000 | 524,700 | wave 5 |
| 113 | fidelity-flex-grid-table | 6 | opus | high | opus | 2,000 | 526,700 | wave 5 |
| 114 | fidelity-style-css | 6 | sonnet | high | opus | 2,000 | 528,700 | wave 5 |
| 115 | fidelity-paint-visual | 6 | sonnet | high | opus | 2,000 | 530,700 | wave 5 |
| 116 | fidelity-forms | 6 | sonnet | high | sonnet | 2,000 | 532,700 | wave 5 |
| 117 | view-transitions | 6 | opus | high | opus | 4,000 | 536,700 | wave 5 |
| 118 | corpus-refresh | 7 | haiku | low | sonnet | 500 | 537,200 | wave 6 |
| 119 | final-report | 7 | haiku | low | sonnet | 200 | 537,400 | wave 6 |

### 1.1 Same-wave merge order (`merge_after`)

Dependencies inside one wave. The package on the left merges, and measures its acceptance, only after every
package on the right has merged (rule 4). Wave-0 order is in §2.

| package | wave | merge_after |
|---|---|---|
| url-idna | 2 | unicode-bidi-norm |
| shaping-ot | 2 | fonts-outlines, fonts-database |
| html-serializer | 2 | html-parser |
| css-values | 2 | css-color |
| css-cssom-conditional | 2 | css-values, css-color, css-selectors |
| corpus-flex-grid-table | 2 | corpus-layout-text |
| corpus-visual | 2 | corpus-layout-text |
| props-box-display | 3 | style-cascade |
| props-backgrounds-borders | 3 | style-cascade |
| props-fonts-text | 3 | style-cascade |
| props-layout | 3 | style-cascade |
| props-effects-animation | 3 | style-cascade |
| html-elements-core | 3 | bindings-dom |
| html-forms-dom | 3 | bindings-dom |
| html-interactive-scripting | 3 | bindings-dom, js-script-execution |
| html-elements-embedded | 3 | bindings-dom |
| webapi-fetch-xhr | 3 | webapi-streams |
| layout-inline-lines | 4 | layout-inline-breaking |
| layout-block-sizing | 4 | layout-inline-breaking, layout-inline-lines |
| layout-flex | 4 | layout-block-sizing |
| layout-grid | 4 | layout-block-sizing |
| layout-table | 4 | layout-block-sizing |
| layout-positioned | 4 | layout-block-sizing |
| layout-replaced-forms | 4 | layout-block-sizing |
| paint-core | 4 | paint-box-decorations, paint-text |
| browser-navigation | 4 | browser-core |
| webapi-messaging-workers | 4 | browser-core |
| svg-text | 5 | svg-layout-paint |
| browser-input-focus | 5 | paint-hit-test |
| browser-editing | 5 | browser-input-focus |
| final-report | 7 | corpus-refresh |

### 1.2 CSS property ownership

Every enabled property (`PropertyMeta::enabled`, ARCHITECTURE.md §7) has exactly one **parse/cascade/computed owner**
among the props-* packages (wave 3, props-svg wave 4) and one **behaviour owner** (the layout or paint package that
makes it do something). Rule: a property named in a props-* brief belongs to that package; every other property
belongs to the package mapped from its webref spec below. `gen_style_fields.py` fails when an enabled non-alias
PropertyId is defined in more than one `src/style/fields/<group>.json` (generic storage is the default for a property
no field file claims). Properties Chrome does not ship are disabled by the Chrome probe and need no owner.

| webref spec (third_party/webref/css) | props owner | typical behaviour owner |
|---|---|---|
| css-box, css-display, css-sizing(-4), css-logical, css-position(-4) (except `overlay`), css-writing-modes, css-contain (contain, content-visibility, contain-intrinsic-*), css-viewport (`zoom`), css-overflow(-4,-5) (overflow*, overflow-clip-margin, scrollbar-gutter excluded), css-scroll-anchoring, `reading-flow`, `reading-order`, `field-sizing` | props-box-display | layout-block-sizing, layout-positioned |
| css-backgrounds(-4), css-borders (incl. `corner-shape` and `corner-*-shape` longhands), css-images(-4,-5), css-image-animation, css-shadow (`box-shadow`), `mask-border*`, `-webkit-mask-box-image*`, outline | props-backgrounds-borders | paint-box-decorations, paint-replaced-forms |
| css-fonts(-5), css-text(-4,-5) (incl. `text-autospace`, `hyphenate-limit-chars`, `text-spacing-trim`), css-text-decor(-4), css-inline, css-ruby, css-size-adjust (`text-size-adjust`), css-color (`color`), mathml-core (`math-depth`, `math-style`, `math-shift`), `text-shadow`, `line-clamp`, `text-overflow`, `baseline-shift`, `alignment-baseline`, `dominant-baseline`, `-webkit-text-*`, `-webkit-text-decorations-in-effect`, `-webkit-locale` | props-fonts-text | layout-inline-breaking, layout-inline-lines, paint-text, layout-mathml |
| css-align, css-flexbox, css-grid(-3), css-tables, css-multicol, css-gaps, css-break, css-lists, css-content, css-anchor-position(-2), css-conditional(-5) (`container*`), css-page (`page`), `-webkit-box-*` (`-webkit-box-align/pack/flex/ordinal-group/direction/lines/orient`) | props-layout | layout-flex, layout-grid, layout-table, layout-multicol-fragmentation, layout-tree, layout-positioned |
| css-transforms(-2), compositing, filter-effects(-2) (except flood/lighting colors), css-masking (except mask-border), css-shapes(-2), motion, css-animations(-2), css-transitions(-2), scroll-animations, css-scroll-snap(-2), css-overscroll, css-scrollbars, css-ui, css-color-adjust, css-color-hdr (`dynamic-range-limit`), css-view-transitions, css-will-change, `overlay`, `interactivity`, `caret-animation`, `scroll-marker-group`, `scroll-target-group`, `scroll-initial-target`, `-webkit-box-reflect`, `-webkit-tap-highlight-color`, `-webkit-user-drag/modify`, `touch-action`, legacy `clip` | props-effects-animation | paint-core, style-animations, browser-scrolling |
| SVG, fill-stroke, svg-strokes, filter-effects (`flood-color`, `flood-opacity`, `lighting-color`), css-masking (`clip-rule`, `mask-type`), geometry properties (`cx` ... `d`) | props-svg | svg-layout-paint, svg-text |
| css-cascade (`all`), css-variables, custom properties | style-cascade | - |

### 1.3 Owners of shared infrastructure after wave 0

| Path | Wave 0 | Later owners |
|---|---|---|
| `tests/framework/**` | w0-build | status-wN (rule 10) |
| `tools/run_pages.py`, `tools/loc.py` | w0-build | w1-gate, then status-w3..status-w6 (rule 10) |
| `tools/chrome/**` | w0-chrome-tools | corpus-layout-text (wave 2), status-w3 / status-w4 / status-w5 (rule 10), fidelity-style-css (wave 6) |
| `tools/http_test_server.py` | - | loader-http (wave 2; loads `tests/http_routes/*.py`, each exporting `ROUTES = {path: handler}`; every package owns `tests/http_routes/<id>.py`) |
| `tools/gen/attribute_names.txt` | w0-build | html-elements-core (wave 3); other packages add names in their own `src/<module>/<dir>/attribute_names_<id>.txt` (globbed by gen_element_tables) |
| `src/base/worker_pool.{h,cpp}` | w0-existing (stub) | codec-jpeg (wave 2) |
| `src/bindings/custom/<module>/...` | w0-js-bindings (empty dirs) | dom: bindings-dom; css: bindings-cssom; html: bindings-html-custom; webapi/streams_*: webapi-streams; browser: browser-core; svg: svg-dom; canvas2d: canvas2d; style/animation_*: style-animations; layout: layout-cssom-view-json |
| `src/js/bootstrap/**` (wave-0 console, timers, aliases) | w0-js-bindings | js-runtime-gc |
| `src/browser/manifests/window.json` | w0-webapi-browser (seed) | browser-core |
| `tests/bindings/harness.js` | w0-webapi-browser (seed) | bindings-generator |
| `tests/pages/<area>/threshold.txt`, `image_threshold.txt` | - | named in each area's briefs; fidelity packages in wave 6 |

## 2. Wave 0 protocol

Wave 0 turns the skeleton into a tree that configures, builds and runs end to end, and lays down every public header
and every stub file that later packages own. All eleven wave-0 packages **start at the same time** and own disjoint
files. Some of them include headers that another wave-0 package creates; they write against the specifications in
`ARCHITECTURE.md` and `docs/design/*.md` (which name every type and method), and do their final compile after the
packages they depend on have merged.

**Step 0 (the orchestrator, before any wave-0 package starts).**
1. Apply the four known compile fixes found by the review (exact edits, nothing else): in
   `src/html/elements/html_element.cpp` add `#include "dom/character_data.h"` and `#include "dom/shadow_root.h"`;
   in `src/dom/events/ui_events.h` add `#include "dom/range.h"` (it stores `std::vector<RefPtr<StaticRange>>` with
   only a forward declaration); in `src/dom/node_traversal.h` mark `Node* firstWithin(const Node& node)` `inline`
   (it is defined in the header and breaks linking `test_dom`).
2. Append `/tools/gen/__pycache__/`, `src/*/_w0_shim.cpp` and `/build-*/` to `.gitignore` (the last is already
   there) and delete `tools/gen/__pycache__/`.
3. `git init -b main && git add -A && git commit -m baseline` in `/Users/darren/cpp_html`.
4. Record `git -C /Users/darren/cpp_canvas rev-parse HEAD` and `git -C /Users/darren/cpp_canvas diff | shasum` in
   `docs/STATUS.md` (and in every later status file); disable Chrome auto-update for the project's duration
   (`defaults write com.google.Keystone.Agent checkInterval 0`) and record `Google Chrome --version`.
5. If `ninja web_dom web_html test_dom` still fails on the baseline, w0-existing's first commit fixes only that, and
   the orchestrator merges it immediately, ahead of the order below; every other wave-0 package rebases on it.

**Merge order** (each later package rebases before its final build): `w0-build`, `w0-lower-modules`, `w0-existing`,
`w0-chrome-tools`, `w0-css`, `w0-style`, `w0-js-bindings`, `w0-layout`, `w0-paint`, `w0-svg-canvas2d`,
`w0-webapi-browser`. Then `w1-gate` (wave 1, alone) makes the whole tree green.

**Merge gate** (the orchestrator, after every wave-0 merge): on `main`, `cmake -S . -B build-gate -G Ninja
-DCMAKE_BUILD_TYPE=Release -DCPP_CANVAS_DIR=/Users/darren/cpp_canvas && ninja -C build-gate -j2 web_base` plus the
merged package's own acceptance targets must pass with JS on; a failure blocks the next merge.

**Local shim** (only needed until w0-build has merged; never commit it; zsh-safe):

```sh
for m in css style layout paint js webapi canvas2d svg browser bindings; do
  [ -d src/$m ] || continue
  find src/$m -name '*.cpp' -not -path '*/test/*' | grep -q . || printf '// w0 shim\n' > src/$m/_w0_shim.cpp; done
for f in apps/html_render/main.cpp apps/html_compare/main.cpp; do
  [ -f "$f" ] || printf 'int main() { return 0; }\n' > "$f"; done
# before committing: git status --porcelain must show none of these files unless you own them
```

After w0-build merges, modules without sources get a generated empty translation unit, `tests/CMakeLists.txt` only
adds conformance suites whose own `CMakeLists.txt` exists, `apps/CMakeLists.txt` only adds apps whose `main.cpp`
exists, and `src/bindings` is added only when its `CMakeLists.txt` exists, so no shim is needed.

**Header rule for wave 0**: a wave-0 header declares the cross-module contract from the design docs (the classes,
enums, structs and functions other modules call). Implementation packages may add members later; they may not change
what wave 0 declared without a contract-change request. The verifier of every wave-0 package checks that every type
and method named in the package's design doc §1 (and in the ARCHITECTURE.md sections its brief cites) is declared with
the documented signature.

**Stub rule**: every function declared in a wave-0 header has a definition (stub bodies return neutral values) in the
file that the later owner will replace, so the tree links. Stubs never crash.

### 2.1 Wave-0 file map (stub files and their later owners)

| Module | Files wave 0 creates or splits out (later owner) |
|---|---|
| base | new `promise.{h,cpp}`; ScriptWrappable contract (`WrapperTypeKey`, `DEFINE_WRAPPERTYPEINFO`, `JSValueSlot`, `WrapperRef`, `ScriptHooks`, `mayHavePendingActivity`) in `script_wrappable.{h,cpp}`; `event_loop.{h,cpp}` (TaskGroup, sequence numbers, microtask enqueuer, virtual-time pauser, `clear`); `exception_state.{h,cpp}` kinds (js-runtime-gc implements the hook installers; base files frozen after wave 0); `worker_pool.{h,cpp}` stub (codec-jpeg) |
| unicode | split `unicode_stubs.cpp` into `bidi.cpp`, `normalize.cpp` (unicode-bidi-norm); `line_break.cpp`, `segmentation.cpp` (unicode-segmentation); `idna.cpp` (url-idna) |
| codec | split `decoders_stub.cpp` into `jpeg.cpp` (codec-jpeg), `webp.cpp` (codec-webp), `gif.cpp`, `bmp.cpp` (codec-gif-bmp-png) |
| fonts | split `fonts_stub.cpp` into `font_data.cpp`, `opentype/{sfnt,cmap,metrics,glyf,cff,cff2,variations}.{h,cpp}` (fonts-outlines); `opentype/{woff,woff2,color,bitmap_glyphs,svg_glyphs}.{h,cpp}` (fonts-containers-color); `font_database.cpp`, `font.cpp`, `mac/font_discovery.cpp` (fonts-database); `shaping/{shaper,ot_layout,ot_gsub,ot_gpos,ot_features,itemize,emoji}.cpp` (shaping-ot); `shaping/aat/aat_shaper.{h,cpp}` with `bool shapeWithAAT(const Font&, StringView, size_t, size_t, const ShapeOptions&, ShapeResult&)` (shaping-aat); `shaping/complex/complex_shaper.{h,cpp}` with `class ComplexShaper` + `const ComplexShaper* complexShaperFor(unicode::Script)` (shaping-complex); contract changes of ARCHITECTURE.md §3.7 in `font_database.h`, `font.h`, `shaper.h` |
| loader | split `loader_stub.cpp` into `fetcher.cpp`, `local_schemes.cpp`, `mime_sniff.cpp`, `memory_cache.cpp`, `blob_registry.cpp` (loader-core); `cookie_jar.cpp`, `http/curl_backend.{h,cpp}` (loader-http); new `image_resource.{h,cpp}` (loader-core) |
| dom | split `dom_stubs.cpp` into `range.cpp`, `selection.cpp` (dom-ranges-selection); `mutation_observer.cpp`, `traversal_api.cpp`, `abort_controller.cpp` (dom-observers-traversal); `custom_elements.cpp`, `shadow_root.cpp`, `attr.cpp`, `document_type.cpp` (dom-core-shadow-custom); `events/ui_events.cpp` (dom-event-interfaces); new `execution_context.h` (dom-core-shadow-custom); new `timers.{h,cpp}` (dom-observers-traversal); new `events/create_event.cpp` stub (dom-event-interfaces); new `geometry/{dom_point,dom_rect,dom_quad,dom_matrix,caret_position}.h` + `geometry/geometry_stubs.cpp` (dom-geometry); new `xpath/{xpath_evaluator,xpath_expression,xpath_result}.h` + `xpath/xpath_stubs.cpp` (dom-xpath) |
| html | split `parser_stub.cpp` into `parser/{tokenizer,tree_builder,html_document_parser,encoding_sniffer,test_dump}.cpp` (html-parser) and `serializer.cpp` (html-serializer); new `elements/<area>/registration.cpp` for metadata, sections, text, tables, obsolete (html-elements-core), embedded (html-elements-embedded), forms (html-forms-dom), interactive, scripting (html-interactive-scripting); new `elements/scripting/script_runner.{h,cpp}` (html-interactive-scripting); new `canvas/canvas_context.{h,cpp}`, `frame_owner.{h,cpp}` (html-elements-embedded); `forms/entry_list.h` + `elements/forms/entry_list.cpp` (html-forms-dom); `xml/xml_parser.{h,cpp}` (xml-parser); `mathml/{mathml_element.h,registration.cpp}` (layout-mathml) |
| gfx | split `canvas_ext.cpp` into `canvas_ext.cpp` + `ext/{paint_sources,image_draw,glyphs}.cpp` (gfx-raster-core) and `ext/{effects,layers,blend}.cpp` (gfx-effects-layers); new `canvas_caps.h`, `writing_mode.h` (gfx-raster-core); contract changes of ARCHITECTURE.md §3.5 (`RoundedRect::cornerShape`/`toPath`, `FilterOp::Reference`/`BitmapFilter`, `EdgeMode`, `ImageSampling`, `DoubleQuad`) |
| css | every file of docs/design/css.md §1; `properties/{box,backgrounds,fonts_text,layout,effects,svg}_parsers.cpp` (props-* packages); `values/color_{value,parser}.*` (css-color); `selectors/**` (css-selectors); `parser/**`, `om/**`, `conditional/**` (css-cssom-conditional); rest (css-values per §5) |
| style | every file of docs/design/style.md §1; `fields/{box,backgrounds,fonts_text,layout,effects,svg,internal}.json` seeded (props-*, style-selectors-invalidation); `builder/<group>_builder.cpp` and `computed/<group>_computed.cpp` stubs (props-*); `selector/`, `invalidation/` (style-selectors-invalidation); `fonts/` (style-fontfaceset); `animation/` incl. `scroll_timeline_source.h` (style-animations); `container/` incl. `container_query_evaluator.h` (style-layout-container-queries); `highlight/` (css-typed-om-highlight) |
| layout | every file of docs/design/layout.md §1; `geometry/geometry_mapper.{h,cpp}` and `fragment/fragment_data.h` (layout-block-sizing); one stub per algorithm directory: `flex/flex_layout_algorithm.cpp`, `grid/grid_layout_algorithm.cpp`, `table/{table_layout_algorithm,table_fixup}.{h,cpp}`, `positioned/out_of_flow_layout_part.{h,cpp}` (with `AnchorEvaluator`, `AnchorScrollData`), `replaced/replaced_layout.cpp`, `forms/form_control_layout.cpp` + `forms/metrics.h` + `forms/fieldset_layout.cpp`, `multicol/column_layout_algorithm.cpp`, `fragmentation/fragmentation_utils.cpp`, `mathml/mathml_layout.cpp`, `ruby/{ruby_layout,ruby_fixup}.{h,cpp}`, `container/{container_hook.h,container_layout.cpp}`, `inline/items/inline_items_stub.cpp`, `inline/lines/inline_lines_stub.cpp`, `inline/line_info.h` (layout-inline-lines) |
| paint | every file of docs/design/paint.md §1 (`paint_layer`, `property_trees`, `painters.h`, `foreign_paint.h`: paint-core) with stubs in `box/`, `text/`, `replaced/`, `forms/`, `hit_test/`, `stacking/`, `effects/`, `scroll/` |
| js, bindings | every file of docs/design/js.md §1; `bootstrap/` (js-runtime-gc); `script/` and `manifests/js_script.json` (js-script-execution); `manifests/js_core.json` (js-runtime-gc); `intl/` (js-intl, empty in wave 0); `src/bindings/custom/<module>/` empty dirs (owners in §1.3) |
| webapi | one header + stub per area directory of docs/design/webapi.md §1, plus the §1.1 declarations in their area headers |
| browser | every file of docs/design/browser.md §1 with stubs in `navigation/`, `input/` (incl. `input/headless_input.cpp`: `HeadlessRenderer::dispatchInput`, browser-input-focus), `focus/`, `editing/`, `scroll/`, `interactive/`, `web/`; `view_transition_hooks.h` (browser-core) with `view_transition/registration.cpp` (`registerViewTransitions()` empty, view-transitions); seed `manifests/window.json` (browser-core) |
| svg, canvas2d | every file of docs/design/svg.md §1 and docs/design/canvas2d.md §1 |

## 3. Wave 0 briefs

### w0-build: CMake, tools, runners infrastructure

- **Model** sonnet, effort high, verifier opus, est 2,500 lines. **Depends on** nothing (merges first).
- **Owns**: `CMakeLists.txt`, `cmake/**`, `.gitignore`, `apps/CMakeLists.txt`, `apps/*/CMakeLists.txt`,
  `tests/CMakeLists.txt`, `tests/framework/**`, `tests/conformance/url/**`, `tests/conformance/html5lib/CMakeLists.txt`,
  `tests/conformance/html5lib/html5lib_runner.cpp`, `tests/conformance/html5lib/threshold.txt`,
  `tests/bindings/CMakeLists.txt`, `tools/loc.py`, `tools/run_pages.py`, `tools/fetch_test_data.py`,
  `tools/gen/{genlib.py,gen_css_properties.py,gen_ua_stylesheets.py,gen_element_tables.py,gen_entities.py,gen_encodings.py,gen_unicode.py,css_property_overrides.json,attribute_names.txt}`,
  `tools/gen/__pycache__/` (step 0 deletes it; delete it again if it reappears).
- **Scope**:
  1. `cmake/CppHtmlModule.cmake`: when a module has no sources, compile a generated empty TU from the build dir;
     keep `CONFIGURE_DEPENDS` globbing; add `EXTRA_SOURCES` for generated files; link executables with
     `-Wl,-dead_strip` (Apple linker).
  2. Root `CMakeLists.txt`: move `if(CPP_HTML_BUILD_TESTS) enable_testing() endif()` **above** `include(CppHtmlModule)`
     and the module loop (today it runs after the loop, so no `<module>_unit` test is ever registered and every
     `ctest -R <module>_unit` passes vacuously); order modules `... loader dom css html style ...` (html now depends
     on css); add `bindings` after `browser` only `if(CPP_HTML_ENABLE_JS AND EXISTS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/bindings/CMakeLists.txt)`; keep options; `loc` target runs `tools/loc.py`.
  3. `cmake/Generators.cmake`: do **not** register `gen_style_fields` or the new `gen_bindings` outputs (w0-style
     registers `gen_style_fields` from `src/style/CMakeLists.txt`, w0-js-bindings registers `gen_bindings` from
     `src/bindings/CMakeLists.txt`; `cpp_html_add_generator` already supports module-private registration). Keep
     the existing skeleton `gen_bindings` registration but guard it with `if(CPP_HTML_ENABLE_JS AND NOT EXISTS
     ${CMAKE_SOURCE_DIR}/src/bindings/CMakeLists.txt)` so it disappears when w0-js-bindings merges. Extend
     `gen_ua_stylesheets` inputs with `src/*/ua/*.css` and `third_party/chromium-ua/blink_features.json` (optional,
     globbed) and outputs with `css/blink_features.inc`; add output `css/value_productions.inc` and the optional
     globbed input `src/css/properties/chrome_properties.json` to `gen_css_properties`; add the globbed input
     `src/*/*/attribute_names_*.txt` to `gen_element_tables`.
  4. `gen_css_properties.py`: emit `value_productions.inc` (`{name, syntax}` for every webref `values` entry of type
     `type` or `function` with a `value`); names with webref `legacyAliasOf` (and the overrides' `aliases`) produce
     **only alias-table entries, no PropertyId**; longhand lists come only from webref `longhands` or the overrides
     file, never from `<'x'>` references in grammars (today 11 aliases get bogus longhands, e.g. `-webkit-flex-basis`
     -> Width); emit `bool enabled` in PropertyMeta: when `chrome_properties.json` exists, enabled iff Chrome
     supports the name, else not in the overrides' new `"disabled"` list; `--check` lists Chrome-supported names
     that lack a grammar (Blink-only properties need an `add` entry); add `add` entries with Blink grammars for
     `-webkit-box-reflect`, `-webkit-box-align`, `-webkit-box-pack`, `-webkit-box-flex`, `-webkit-box-ordinal-group`,
     `-webkit-box-direction`, `-webkit-box-lines`, `-webkit-mask-box-image` (+ `-source`, `-slice`, `-width`,
     `-outset`, `-repeat`), `-webkit-text-decorations-in-effect`. `gen_ua_stylesheets.py`: embed `src/*/ua/*.css`
     (name = `<module>_<file>`) and emit `css/blink_features.inc` (`{name, enabled}` from `blink_features.json`; all
     false when absent). `gen_element_tables.py`: merge the globbed per-package attribute-name files.
  5. `tests/CMakeLists.txt`: `web_testing` library; **remove** the `css_parsing` and `url` `add_executable`/`add_test`
     lines; `file(GLOB ... tests/conformance/*/CMakeLists.txt)` and `add_subdirectory` each (every suite registers
     itself: html5lib and url here, css_parsing by w0-css); `tests/bindings/CMakeLists.txt` (added when JS and apps
     are enabled) registers one CTest `bindings_<dir>` per subdirectory containing `*.js` (running `html_render
     --script-test` over each file; a directory whose files print zero tests fails) and `add_subdirectory`s any
     subdirectory that has its own `CMakeLists.txt`; the `reference_pages` test runs `tools/run_pages.py`. Move the
     html5lib registration into `tests/conformance/html5lib/CMakeLists.txt`; teach `html5lib_runner.cpp`
     `--min-pass-file`.
  6. `tests/framework/`: add `TEST_SKIP_UNTIL("<package id>")` (reports SKIP with the owner, counts as pass, and the
     runner prints the list of skips) and `--list` (prints test names).
  7. `tests/conformance/url/`: `url_runner.cpp` over `third_party/whatwg/urltestdata.json`, `setters_tests.json`,
     `toascii.json`, `IdnaTestV2.json` (through `unicode::domainToASCII`), with `threshold.txt` = measured floor.
  8. `apps/CMakeLists.txt`: add each app subdirectory only if its `main.cpp` exists; html_render links
     `web_browser web_codec` and `web_bindings` only `if(TARGET web_bindings)`; html_compare links `web_codec
     web_base`; html_view (native, SDL2) and html_web (emscripten) as in docs/design/browser.md §8.
  9. `tools/loc.py` (ARCHITECTURE.md §18: groups engine/vendored/generated, `--diff [<ref>]` defaulting to `$(git
     merge-base HEAD main)`, `--json`, budget check exit code, `--projection` = measured engine + vendored + sum of
     `est_loc` of packages not yet merged, read from WORKPLAN.md §1 and a `--merged id,id,...` list, failing above
     980,000); `tools/run_pages.py` (ARCHITECTURE.md §14.3-14.4: render each page with `.ref.json`, compare,
     aggregate per area, `--glob`, enforce `threshold.txt` (`layout_pages`, `node_rate`, `text_rate`, `style_rate`)
     and `image_threshold.txt` (`image_pages`) including `[<glob>]` sections, warn when a reference's `generator`
     Chrome version differs from the installed Chrome, render with `--deterministic`, write a summary); `tools/fetch_test_data.py` (downloads UCD
     test files listed in a table to `${build}/testdata/unicode`, no-op and exit 0 when offline).
  10. `.gitignore`: `build-*/`, `tools/gen/__pycache__/`, `src/*/_w0_shim.cpp`, `tests/pages/**/*.actual.*`,
      `tests/pages/**/*.diff.png`.
- **Acceptance** (with the shim where needed): `cmake -S . -B build-w0b -G Ninja -DCPP_CANVAS_DIR=/Users/darren/cpp_canvas`
  succeeds with JS on and off; `ninja -C build-w0b -j2 web_base web_unicode web_encoding web_url web_gfx web_codec
  web_fonts web_loader web_dom web_html test_dom url_runner` builds; `ctest --test-dir build-w0b -N | grep -c
  '_unit$'` >= 10 (every module with a `test/` dir is registered); `ctest --test-dir build-w0b --no-tests=error -R
  '^(url_tests|base_unit|unicode_unit|encoding_unit|url_unit)$'` passes; `ninja -C build-w0b loc` prints the three
  groups and `python3 tools/loc.py --projection` prints the projection; generators produce `value_productions.inc`
  and `blink_features.inc`; no `legacyAliasOf` name appears in the PropertyId enum and `-webkit-flex-basis` resolves
  to FlexBasis (a generator self-test); `python3 tools/run_pages.py --help` works.
- **Out of scope**: module sources, headers, apps' main.cpp.

### w0-lower-modules: unicode, encoding, url, gfx, codec, fonts, loader surgery and contracts

- **Model** sonnet, effort high, verifier opus, est 2,500. **Depends on** w0-build at merge.
- **Owns**: `src/{unicode,encoding,url,gfx,codec,fonts,loader}/**` (all files, including their `CMakeLists.txt`).
- **Scope**:
  1. Build `web_unicode` through `web_loader` and their tests; fix compile errors and crashes in existing code,
     including the SIGSEGV of `test_codec` in `Png.DecodesChromeStylePng` (crash fix only). A failing behavioural test
     whose fix belongs to a later package is marked with `TEST_SKIP_UNTIL` (from w0-build):
     `FontData.LoadsTimesAndMeasures` -> `TEST_SKIP_UNTIL("fonts-database")` (the +15% Times ascent rule).
  2. Split every stub file per §2.1 (unicode, codec, fonts, loader, gfx rows): move code verbatim, no behaviour
     change, each new file starts with a comment naming its owning package.
  3. gfx contracts (ARCHITECTURE.md §3.5): `writing_mode.h` (fonts' `TextDirection` is replaced by
     `gfx::TextDirection` and its old `TextOrientation` by `fonts::GlyphOrientation`); `RoundedRect::cornerShape` + `toPath()` (stub honours
     round corners only); `FilterOp::Kind::Reference` + `class BitmapFilter`; `EdgeMode` on blur ops;
     `ImageSampling` replacing `drawBitmap`'s `bool smooth` (update callers); `DoubleQuad`; fix the `canvas_ext.h`
     comment (replace = `clearRect` with no clip + `putImageData`).
  4. fonts contracts (ARCHITECTURE.md §3.7): `FontDescription` fields and enum structs; `Font(RefPtr<FontData>, float,
     FontSynthesis, std::optional<MetricsOverride>)`; `ScaledMetrics` fields; `FontList::fontForCluster` and
     `isLoadingFallback` (stub: first family covering the cluster's first code point); `shaper.h`: `ItemizeOptions`,
     `GlyphOrientation`, `Run::orientation`, `ShapedGlyph::{verticalAdvance, verticalOrigin, unsafeToConcat}`,
     `ShapeResult::usedFonts()`, `shapeOptionsFor`, and the documented rules (absolute UTF-16 clusters, visual order
     with monotonic clusters per direction, even ligature split in `positionForOffset`/`offsetForPosition`, the
     HarfBuzz AAT/OT plan-selection rules as a comment); the `font_database.h` generic-family comment made identical
     to ARCHITECTURE.md §15. Update the stub implementations and callers so everything compiles.
  5. loader: `image_resource.{h,cpp}` (functional: decodes with `codec::decodeImage` on finish, observers, SVG factory
     hook `setSVGImageFactory`); `ResourceFetcher::inFlightCount()` for the virtual-time pauser; `gfx/canvas_caps.h`;
     fonts internal headers named in §2.1.
- **Acceptance**: `ninja -C build-<id> -j2 web_unicode web_encoding web_url web_gfx web_codec web_fonts web_loader
  test_unicode test_encoding test_url test_gfx test_codec test_fonts test_loader` builds; `ctest --no-tests=error -R
  '^(unicode|encoding|url|gfx|codec|fonts|loader)_unit$'` passes (only the documented skip); `test_codec` exits 0;
  one unit test per new contract (shared writing-mode enum used by fonts; `RoundedRect::toPath` round corners;
  `FontDescription` equality over the new fields; `shapeOptionsFor` maps kerning, caps and ligature settings to
  features).
- **Out of scope**: improving algorithms (moves, crash fixes, stubs and contract declarations only).

### w0-existing: base, dom and html surgery and cross-module contracts

- **Model** opus, effort high, verifier opus, est 3,500. **Depends on** w0-lower-modules at merge (gfx/writing_mode.h,
  loader, fonts headers).
- **Owns**: `src/{base,dom,html}/**` (all files, including their `CMakeLists.txt`).
- **Scope**:
  1. Build `web_base`, `web_dom`, `web_html` and their tests first (step 0 applied the four known compile fixes); fix
     remaining compile and link errors; if other packages are blocked, commit those fixes alone first so the
     orchestrator can merge them early (§2 step 0.5). Verify `src/dom/element.h` (last file edited by the
     interrupted session) against `element.cpp`, `document.cpp`, `html/elements/html_element.*`.
  2. Split the dom and html stub files per §2.1 (verbatim moves; each new file names its owner).
  3. base contracts (ARCHITECTURE.md §3.1, §6.2-§6.6, §8.3), real: `promise.{h,cpp}` (C++ side, `Promise` is a
     ScriptWrappable, PromiseValue with `PromiseNull` and `JSValueSlot`); `script_wrappable.{h,cpp}`
     (`WrapperTypeKey`, `DEFINE_WRAPPERTYPEINFO()` / `DEFINE_WRAPPERTYPEINFO_AS(Base)`, pure virtual
     `wrapperTypeKey()`, `JSValueSlot`, `WrapperRefBase` / `WrapperRef<T>`, `JSTracer` with only the two `trace`
     overloads, `mayHavePendingActivity()`, `ScriptHooks` with no-op defaults and `setScriptHooks`,
     `anyWrappersExist`, `notifyWrapperOwnerChanged`, `notifyPendingActivity`); `event_loop.{h,cpp}` (`TaskGroup`
     with `cancelAll`/`setSuspended`/`setMicrotaskRunner`, `postTask(source, task, TaskGroup*)` and the same on
     `postDelayedTask`, selection by global sequence number with UserInteraction and Rendering promoted,
     `setMicrotaskEnqueuer`, `setVirtualTimePauser` (waitForWork blocks in real time while it returns true and does
     not advance virtual time), `clear()`); `exception_state.{h,cpp}` (kinds JSException, SyntaxError,
     ReferenceError, EvalError, URIError; `rethrowJSException`, `isJSException`); `worker_pool.{h,cpp}` stub.
  4. dom contracts (ARCHITECTURE.md §3.9): RenderingHost `nodeWillBeRemoved`, `childrenChanged` (`ChildChange`),
     `idChanged`, `pseudoStateChanged(Element&, PseudoState)`, called from the node.cpp/element.cpp mutation paths in
     spec order; `PseudoKey` with the pseudo style/layout-object map in ElementRareData and the added ids;
     `styleAffectedFlags`; `customElementDefinition()` slot; `Element::TextDirection` replaced by
     `gfx::TextDirection` (gfx/writing_mode.h); `execution_context.h` with Document implementing it
     (`storageKey()` = `"file://"` for every file: document); `timers.{h,cpp}` (`DOMTimerManager` real: HTML §8.6,
     4 ms clamp after nesting level 5, tasks in the context's TaskGroup; `TimerHandler` abstract class); every
     `void*` JS handle replaced by `JSValueSlot`; `AbortSignal::create/abort/timeout/any(ExecutionContext&, ...)`;
     Document `currentScript`, the two counters, `scriptBlockingStyleSheetCount()` and
     `renderBlockingResourceCount()`; ScriptHost's new module API and `startLine`; `events/create_event.cpp` stub
     (Document::createEvent calls it); `DEFINE_WRAPPERTYPEINFO()` in every concrete web-exposed dom and html class;
     `dom/geometry/*` (DOMPointReadOnly/DOMPoint, DOMRectReadOnly/DOMRect, DOMRectList, DOMQuad,
     DOMMatrixReadOnly/DOMMatrix with all IDL members declared, CaretPosition; `setTransformListParser` hook for
     `DOMMatrix(string)`) and `dom/xpath/*` (XPathEvaluator, XPathExpression, XPathResult, XPathNSResolver callback
     class) headers with stubs.
  5. html: `html/canvas/canvas_context.{h,cpp}` (`CanvasRenderingContext` base with `contextType()`, `bitmap()`,
     `resize()`, `isOpaque()`; `registerCanvasContextFactory(type, fn)`/`canvasContextFactory(type)` real),
     `html/frame_owner.{h,cpp}` (`HTMLFrameOwnerElement`, `FrameOwnerHost`, `setFrameOwnerHost`),
     `html/forms/entry_list.h` (`FormDataEntry`, `constructEntryList`, `FormSubmission`) with stub
     `html/elements/forms/entry_list.cpp`, registration stubs `html/elements/<area>/registration.cpp`,
     `html/xml/xml_parser.{h,cpp}` (stub builds nothing and reports an error), `html/mathml/{mathml_element.h,
     registration.cpp}`, and `html/elements/scripting/script_runner.{h,cpp}` (ARCHITECTURE.md §3.10; stub: inline
     classic scripts run immediately through ScriptHost, external classic scripts are fetched with `fetchSync` and
     run, result `ExecutedImmediately`); the wave-0 parser driver calls `ScriptRunner::prepareScriptElement`.
     `src/html/CMakeLists.txt`: DEPENDS add `css`.
- **Acceptance**: `ninja -j2 web_base web_dom web_html test_base test_dom test_html html5lib_runner` builds;
  `ctest --no-tests=error -R '^(base_unit|dom_unit|html_unit)$'` passes; the html5lib runner runs and its numbers are
  recorded in the report; unit tests: Promise resolve/then ordering; EventLoop interleaves sources by sequence
  number, `TaskGroup::cancelAll` drops a group's tasks, a 3 s timer fires after a cross-thread completion that
  arrives 50 ms later in real time while the pauser reports in-flight work, a test enqueuer receives C++ microtasks
  in FIFO order; `nodeWillBeRemoved` runs with the parent still set and `childrenChanged` reports both siblings;
  PseudoKey map stores `::highlight(a)` and `::highlight(b)` separately; DOMTimerManager clamps at nesting level 6;
  JSValueSlot is inert with no hooks; canvas factory registry.
- **Out of scope**: algorithms beyond what is listed (later packages own them).

### w0-chrome-tools: Chrome reference tool, layout dump, probes, html_compare, sample pages

- **Model** sonnet, effort high, verifier opus, est 3,000. **Depends on** nothing.
- **Owns**: `tools/chrome/**`, `apps/html_compare/main.cpp` (and any `apps/html_compare/*.cpp|*.h`),
  `tests/pages/basic/**`.
- **Scope**: `tools/chrome/chrome_ref.mjs` (Node 26, no npm dependencies: spawn Chrome with the flags of
  ARCHITECTURE.md §14.3, read the DevTools WebSocket URL from stderr, CDP over the global `WebSocket`,
  `Emulation.setDeviceMetricsOverride`, `Emulation.setVirtualTimePolicy({policy: "pauseIfNetworkFetchesPending"})`,
  `Page.navigate`, the settle rule of §8.5 including network-idle tracking, `--freeze-animations` exactly as §8.5
  (`Animation.setPlaybackRate(0)`, then `pauseAnimations()` + `setCurrentTime(0)` on every `SVGSVGElement` before
  the dump), the caret hidden through an adopted constructed sheet, `Runtime.evaluate` of `layout_dump.js` with
  `returnByValue`, text fragments, pseudo-elements and frames from `DOMSnapshot.captureSnapshot({computedStyles: [],
  includeDOMRects: true})` per §14.2 (verify once whether `textBoxes.start` is a DOM or a LayoutText offset and record
  the rule and the mapping in `layout_dump.js`), `--shadow`, `--fonts` (`CSS.getPlatformFontsForNode` per
  text-bearing element), `--probe <script.js> --out <json>` (`Runtime.evaluate` with `awaitPromise` and
  `returnByValue` after settle), `--input <events.json>` (`Input.dispatchMouseEvent`/`dispatchKeyEvent` before the
  probe or dump), `Page.captureScreenshot`, `--batch <dir>`, the Chrome version in `generator`, robust shutdown and
  temp profile cleanup); `tools/chrome/layout_dump.js` implementing ARCHITECTURE.md §14.1-14.2 exactly (paths,
  numbers rounded to 1/64 and printed by `Number.prototype.toString`, scroll containers, style list, one node per
  line; the per-grapheme Range fallback with no length limit); `tools/chrome/probe_properties.mjs --out <json>`
  (ARCHITECTURE.md §7: every `getComputedStyle(document.body)` name, `CSS.supports` for every webref property name,
  shorthand expansions via `el.style`, initial computed values; css-values commits its output in wave 2);
  `apps/html_compare/main.cpp` with the `layout`, `image` and `page` subcommands and the metrics of §14.4 (pseudo and
  frame matching, page pass = node and text rates 1 and documentPass; uses `base/json.h` and `codec/png.h`, writes a
  diff PNG); sample pages `tests/pages/basic/{blank,hello,boxes,inline}.html` with Chrome references,
  `threshold.txt` and `image_threshold.txt` (all zeros).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/pages/basic/hello.html -o build-w0c/out/r.png --layout
  build-w0c/out/r.json` writes a 1280x720 PNG and schema-valid JSON whose text fragments come from DOMSnapshot;
  running it twice yields byte-identical JSON; `--batch tests/pages/basic` writes all references; `html_compare layout
  build-w0c/out/r.json build-w0c/out/r.json` reports 100% and exits 0; `html_compare image` of a PNG with itself
  reports 0 differing pixels; a mutated copy fails with a readable report; `--probe` of a probe returning
  `CSS.supports("corner-shape: bevel")` writes JSON; `probe_properties.mjs --out build-w0c/out/props.json` lists at
  least 400 properties and records whether `corner-shape` is supported; `--fonts` on hello.html records family and
  PostScript name. Outputs go under `build-w0c/out/`, never `/tmp`.
- **Out of scope**: engine code.

### w0-css: css headers, real tokenizer and parser, UA-sheet refresh

- **Model** opus, effort high, verifier opus, est 4,500. **Depends on** w0-existing headers at merge.
- **Owns**: `src/css/**`, `tests/conformance/css_parsing/**`, `third_party/chromium-ua/**` (re-fetch only).
- **Scope**: every header of docs/design/css.md §1 with the declarations given there (including `CSSRule::Type::
  Function`/`FunctionDeclarations`, `CSSFunctionRule`, `Unit::QuirkyEm`, the scroll-state `ContainerInfo`,
  `MediaEnvironment` fields, `blinkFeatureEnabled`, `serializeNumber`); stubs per §2.1. Real in wave 0: CSS
  tokenizer, `TokenizedText`, `TokenRange`, the Syntax §5 parser with `ParserHandler`, An+B (`parser/an_plus_b`,
  so css-selectors can parse `:nth-*` before css-cssom-conditional merges), `property_registry.cpp` over
  the generated tables (`isEnabled` from `PropertyMeta::enabled`), `CSSPropertyValueSet` storage and basic
  serialization, `css::serializeNumber` with the css.md §7 test vectors, a stub selector parser for
  type/class/id/universal/attribute-exists compounds with descendant and child combinators, a stub
  `parseLonghandValue` that accepts CSS-wide keywords, single keywords valid for the property (by grammar text
  lookup), px lengths, numbers and colors via `gfx::namedColor`/hex, otherwise an unparsed value;
  `CSSStyleSheet::createInline` building style rules; UserAgent mode: `@supports blink-feature(X)` evaluated through
  the generated `blinkFeatureEnabled`, the `__qem` unit, `-internal-auto-base(a, b)` kept as a `CSSFunctionValue`;
  `tests/conformance/css_parsing/` (`CMakeLists.txt` registering `css_parsing_tests`, runner for every
  css-parsing-tests JSON suite with the suite's expected JSON shapes, `threshold.txt` = measured floor).
  **UA sheets**: re-fetch `third_party/chromium-ua/*.css` from the Chrome 155 release branch
  (`branch-heads/<BUILD>`, BUILD = third component of the installed Chrome version), record branch and commit in
  `VERSION`, and write `third_party/chromium-ua/blink_features.json` (every `blink-feature()` name the sheets use, with
  its `status` in `runtime_enabled_features.json5` at that branch; `stable` = enabled). CMake: css DEPENDS base
  unicode url gfx dom.
- **Acceptance**: `ninja -j2 web_css test_css css_parsing_runner` builds; tokenizer unit tests (escapes, numbers,
  urls, bad tokens, comments) pass; `serializeNumber` vectors pass; `ctest --no-tests=error -R
  '^(css_unit|css_parsing_tests)$'` passes its threshold (expected >= 60% overall with a real tokenizer/parser); the
  branch html.css parses in UserAgent mode with no rule dropped except those gated off by `blink-feature()` (count
  logged in the report).
- **Out of scope**: real value grammar, full selectors, cascade layers, invalidation (later packages).

### w0-style: style headers, ComputedStyle generator, stub engine

- **Model** opus, effort high, verifier opus, est 4,500. **Depends on** w0-css at merge.
- **Owns**: `src/style/**`, `tools/gen/gen_style_fields.py`.
- **Scope**: every header of docs/design/style.md §1 with the declarations given there, including §13's declared
  types, `CascadePriority` with `make()` per the §4 encoding table, the RenderingHost overrides with their new
  signatures, `StyleEngine::styleForPositionTry` / `recalcStyleForContainer` / `setScrollTimelineSource`,
  `container/container_query_evaluator.h`, `animation/scroll_timeline_source.h`, `UnresolvedColor`, PseudoKey-keyed
  pseudo styles; stubs per §2.1. Real in wave 0: `gen_style_fields.py` (docs/design/style.md §2: schema, enums
  including `externalType` references to `gfx/writing_mode.h`, groups, accessors, builder setters, diff, initial
  values, generated builder dispatch and computed-value defaults using `css::serializeNumber`, generic storage for
  properties without fields, and the error when an enabled non-alias PropertyId is defined in more than one field
  file), registered from `src/style/CMakeLists.txt` with `cpp_html_add_generator`; seed field files with the fields
  layout and paint need first: display, position, float, clear, box-sizing, width/height/min/max, margins, paddings,
  border widths/styles/colors, inset properties, overflow-x/y, visibility, z-index, opacity, writing-mode,
  direction, color, background-color, font family/size/weight/style/stretch (font group), line-height,
  white-space-collapse, text-wrap-mode, text-align, vertical-align, list-style-type, content, transform (in the
  group files named in §2.1); `ComputedStyle`/`ComputedStyleBuilder`; a stub `StyleEngine` that collects `<style>`
  sheets and the UA sheets (parsed in UserAgent mode), matches with the naive checker, applies values through the
  generated dispatch and gives every element a style (display:none for `<head>` etc. comes from html.css);
  `getComputedStyle` declaration returning generated default serializations. CMake: style DEPENDS base css dom html
  fonts gfx plus the generated `computed_style_base.cpp`.
- **Acceptance**: `ninja -j2 web_style test_style` builds; a unit test resolves `<div style="display:block; width:
  10px">` with the stub engine; `CascadePriority` tests: a layered `!important` declaration beats an unlayered
  `!important` one, which beats inline normal style; inline normal beats a higher-specificity unlayered rule; inner
  shadow context wins for important and loses for normal; generated code compiles with no warnings; `ctest
  --no-tests=error -R '^style_unit$'` passes.
- **Out of scope**: cascade layers in the stub engine, full selectors, invalidation (later packages).

### w0-js-bindings: js and bindings headers, minimal real runtime

- **Model** opus, effort high, verifier opus, est 5,000. **Depends on** w0-existing at merge (`base/promise.h`,
  `script_wrappable.h`, `event_loop.h`, `dom/execution_context.h`, `dom/timers.h`).
- **Owns**: `src/js/**`, `src/bindings/**`, `tools/gen/gen_bindings.py`.
- **Scope**: every header of docs/design/js.md §1 with its declarations, split per js.md §1 (public headers contain
  no QuickJS types; `quickjs_interop.h` has them); stubs per §2.1. Real in wave 0: `Runtime` (constructed on the
  engine thread, `JS_UpdateStackTop`, `JS_SetMaxStackSize(32 MB)`, the base ScriptHooks for JSValueSlot copy/free and
  the live-slot list, `shutdown()` with the Release-mode zero-wrapper / zero-object check); `Realm` creation per
  js.md §2 steps 1-5 (raw context with the intrinsic list, no `JS_AddPerformance`, the global prototype chain using
  whatever Window/EventTarget prototypes the registry installed, the global -> Realm map, `Date` on the virtual
  clock, `SharedArrayBuffer` removed); `ScriptHostImpl::runClassicScript` (`JS_Eval` with `line_num = startLine`,
  exceptions logged); the microtask enqueuer (`JS_EnqueueJob` trampoline) and the checkpoint; the bootstrap globals
  (`src/js/bootstrap/`: `window`, `self`, `globalThis`; `setTimeout`/`clearTimeout`/`setInterval`/`clearInterval` on
  `ExecutionContext::timers()`; every `console` method writing to stderr; installed after the registry, skipping
  names it defined); `no_js.cpp` selected when JS is disabled; `src/bindings/CMakeLists.txt` (module `bindings`
  DEPENDS every module, LINK quickjs; registers `gen_bindings` with `cpp_html_add_generator`; runs `gen_bindings.py
  --emit-source-list` with `execute_process` at configure time into `${build}/generated/generated/bindings/
  sources.cmake` and includes it; `CMAKE_CONFIGURE_DEPENDS` on every manifest and IDL file); `bindings.cpp` with
  `initialize()` calling `js::setInterfaceInstaller(&installAll)`; `gen_bindings.py` keeps its skeleton but emits the
  new output layout (registry with `installAll(Realm&)` that fills `WrapperTypeKey::info`, empty per-interface list,
  `unclaimed.txt`) and supports `--emit-source-list`. `src/js/CMakeLists.txt`: DEPENDS base dom html loader url
  encoding (LINK quickjs when enabled); the registry moves to `web_bindings`. Measure the per-realm creation cost and
  report it (w1-gate records it in docs/STATUS.md).
- **Acceptance**: `ninja -j2 web_js test_js web_bindings` builds with JS on; `-DCPP_HTML_ENABLE_JS=OFF` builds
  `web_js` and omits `web_bindings`; a test target compiles a translation unit that includes every public js header
  without the quickjs include directory; `ctest --no-tests=error -R '^js_unit$'`: `1 + 1`; `queueMicrotask(b);
  Promise.resolve().then(a)` runs b then a, and a C++ microtask queued between them runs in FIFO position; an
  exception is reported, not crashed; teardown leaves zero wrappers and zero objects (checked in Release);
  recursion depth 8000 succeeds; `Date.now()` follows virtual time; every console method exists.
- **Out of scope**: wrappers and GC rooting beyond the hooks, generated bindings, module scripts.

### w0-layout: layout headers, geometry mapper, naive pipeline, layout JSON

- **Model** opus, effort high, verifier opus, est 5,000. **Depends on** w0-style headers at merge.
- **Owns**: `src/layout/**`.
- **Scope**: every header of docs/design/layout.md §1 with the declarations given there (including §6.1 shared
  types, §6.2 extension data and `AnchorQuery`, `OutOfFlowLayoutPart`/`AnchorEvaluator`/`AnchorScrollData`,
  `ContainerLayoutHook` with its call site in `BlockNode::layout`, `ForeignGeometryProvider`, the geometry mapper of
  §16, `inline/line_info.h` with the full `LineInfo`/`InlineItemResult` field lists); stubs per §2.1. Real in wave 0:
  geometry headers, `ConstraintSpace`/builder, `LayoutResult`, all fragment classes (`style()` reads the layout
  object; text fragments hold `RefPtr<const InlineItemsData>`), `BoxFragmentBuilder` (records
  `offsetInContainerFragment`), `LayoutObject` tree operations, dirty bits and the destruction invariant, a naive
  `LayoutTreeBuilder` (docs/design/layout.md §15), `LayoutView::layout`, naive block flow and single-line inline
  layout (recording `fragmentRefs`), the geometry mapper (2D transforms through `transformForBox`, scroll offsets,
  fixed positioning; sticky and anchor adjustments zero), `getBoundingClientRect`/`getClientRects` through the
  mapper, the layout JSON writer (ARCHITECTURE.md §14 complete: one entry per text fragment, `pseudo`, `frames`
  through the callback, `--shadow`, `--fonts`), stub `ResolvedValueProvider` and `ScrollTimelineSource`
  installation. CMake: layout DEPENDS base style fonts gfx dom html.
- **Acceptance**: `ninja -j2 web_layout test_layout` builds; `ctest --no-tests=error -R '^layout_unit$'`: three
  stacked fixed-height divs get the expected fragment offsets; the JSON writer output re-parses with
  `JsonValue::parse` and contains every schema key; the geometry mapper maps a `translate(10px, 5px)` box's rect;
  a paint-only style change (color) is visible through `fragment.style()` without relayout.
- **Out of scope**: real formatting contexts (later packages replace the stubs).

### w0-paint: paint headers, PaintLayer and property trees, display list, raster

- **Model** opus, effort high, verifier opus, est 3,500. **Depends on** w0-layout headers at merge.
- **Owns**: `src/paint/**`.
- **Scope**: every header of docs/design/paint.md §1 with the declarations given there (PaintLayer, PaintLayerTree,
  property trees, `PaintPropertyTreeBuilder`, `PaintPhase`, `PaintContext`, `PropertyTreeState`, `painters.h`,
  `LayerParams`, every display item struct, `ForeignPainter`); stubs per §2.1. Real in wave 0: the display list and
  builder, `rasterize` for rect/rounded-rect/path/glyph/image/transform/clip/layer (opacity) items with the
  `LayerParams` -> `gfx::LayerOptions` conversion, a naive `PaintLayerTree` (stacking contexts and positioned boxes,
  parent = nearest ancestor layer in layout-tree order) and `PaintPropertyTreeBuilder` (2D transforms, overflow clips
  along the containing-block chain, scroll offsets, opacity effects along layer ancestry), a naive painter (solid
  backgrounds, solid borders, text glyph runs from `Font::glyphPath`) driven through the layer tree in Appendix E
  phase order, and a hit-test stub that maps the point through the property trees and returns the deepest box under
  it. CMake: paint DEPENDS base layout gfx fonts codec.
- **Acceptance**: `ninja -j2 web_paint test_paint` builds; `ctest --no-tests=error -R '^paint_unit$'`: rasterizing a
  display list with a red rect yields red pixels at the expected place; `<div style="opacity:.5"><div
  style="position:absolute; ...">` whose containing block is further up paints the abspos box at half opacity;
  `overflow: hidden` on a non-containing-block ancestor does not clip an abspos descendant (pixel checks).
- **Out of scope**: real backgrounds, borders, text decorations, effects (later packages).

### w0-svg-canvas2d: svg and canvas2d headers

- **Model** sonnet, effort high, verifier opus, est 2,500. **Depends on** w0-paint and w0-existing at merge.
- **Owns**: `src/svg/**`, `src/canvas2d/**`.
- **Scope**: headers of docs/design/svg.md §1-§2 (SVGElement, SVGGraphicsElement, SVGGeometryElement, SVGSVGElement
  and the concrete element classes as declarations with `DEFINE_WRAPPERTYPEINFO()`; DOM types; parser function
  declarations; `LayoutSVGRoot` declaration; the `paint::ForeignPainter`, `layout::ForeignGeometryProvider` and
  `gfx::BitmapFilter` implementations as stub classes registered by `registerSVGModule()`; `SVGImage`) and
  docs/design/canvas2d.md §1 (all classes and the full method lists); stubs per §2.1. Real in wave 0:
  `registerSVGModule()` registering SVGElement for every SVG tag name and a LayoutSVGRoot factory sized from
  width/height attributes (default 300x150); `registerCanvasContexts()` registering "2d"; CanvasRenderingContext2D
  state stack, `fillRect`/`clearRect`/`fillStyle` (named and hex colors) through ExtCanvas, `bitmap()`.
- **Acceptance**: `ninja -j2 web_svg web_canvas2d test_svg test_canvas2d` builds; `ctest --no-tests=error -R
  '^(svg_unit|canvas2d_unit)$'`: `fillRect` then `bitmap()` pixel check; SVG element creation through
  `Document::createElementNS(svgNS, "rect")` yields an SVGElement.
- **Out of scope**: real SVG and canvas behaviour.

### w0-webapi-browser: webapi and browser headers, headless pipeline, html_render, script tests

- **Model** opus, effort high, verifier opus, est 6,500. **Depends on** every other wave-0 package at merge (merges
  last).
- **Owns**: `src/webapi/**`, `src/browser/**`, `apps/html_render/main.cpp`, `apps/html_web/main.cpp`,
  `apps/html_web/shell.html`, `tests/bindings/harness.js`, `tests/bindings/smoke/**`.
- **Scope**: headers of docs/design/webapi.md §1 (one header per area with the main classes, constructors taking
  `dom::ExecutionContext&`) including every §1.1 declaration (`ResizeObserverController`,
  `IntersectionObserverController`, `BodyBuffer`, `UnderlyingSource`/`UnderlyingSink`, `StorageArea`/
  `StorageNamespace`, `PerformanceTimeline`, `MessagePortChannel`), and docs/design/browser.md §1-§8 (all classes and
  declarations, `LifecycleTarget::PrePaint`, `view_transition_hooks.h` plus the empty `registerViewTransitions()` in
  `src/browser/view_transition/registration.cpp`); the seed `src/browser/manifests/window.json` (Window: `window`,
  `self`, `document`, `location`, `top`, `parent`, `frames`, timers, `requestAnimationFrame`/`cancelAnimationFrame`,
  `getComputedStyle`); stubs per §2.1. Real in wave 0: `initializeEngine()` (well-known names, case mappers,
  `registerHTMLElements`, `svg::registerSVGModule`, `canvas2d::registerCanvasContexts`, `registerViewTransitions`),
  `Page` (settings, `StorageNamespace`, the virtual-time pauser, the teardown order of browser.md §2), `Frame`
  (DocumentHost; creates StyleEngine, LayoutView, Window, Realm and installs ScriptHostImpl), a minimal
  `FrameLoader` (file:, data:, about:blank via the fetcher into `HTMLDocumentParser`, `load` event),
  `Frame::updateLifecycle` (style recalc, layout tree, layout, pre-paint, paint), `RenderingScheduler` for headless,
  `HeadlessRenderer` (load, settle rule, `renderBitmap`, `writePNG`, `layoutJson`, **`runScriptTest`** and
  **`runProbe`** real), `apps/html_render/main.cpp` implementing every option of ARCHITECTURE.md §14.3 except
  `--input`, which calls `HeadlessRenderer::dispatchInput` whose stub in `src/browser/input/headless_input.cpp`
  (owned by browser-input-focus) reports "not implemented" so html_render exits 2; exiting 2 on unknown options;
  running on a 64 MB-stack thread; `tests/bindings/harness.js` (test, promise_test, async_test and the assert subset of
  js.md §10) and `tests/bindings/smoke/{pass,fail,empty}.js`; `apps/html_web/main.cpp` compiling under emscripten
  only.
- **Acceptance** (after rebasing onto all wave-0 packages): `ninja -j2 html_render test_browser test_webapi` builds;
  `html_render tests/pages/basic/hello.html -o build-w0w/out/o.png --layout build-w0w/out/o.json` exits 0, the PNG
  decodes to 1280x720, the JSON validates against §14.1 and `html_compare layout build-w0w/out/o.json
  tests/pages/basic/hello.ref.json` runs and prints a report (any score); `<script>console.warn("hi")</script>`
  prints `hi`; `html_render --script-test tests/bindings/smoke/pass.js` exits 0 and prints PASS,
  `fail.js` exits 1, `empty.js` (zero tests) exits 1, `html_render --bogus` exits 2; `--probe` writes JSON; with
  `-DCPP_HTML_ENABLE_JS=OFF`, `web_webapi`, `web_browser` and `html_render` build; `ctest --no-tests=error -R
  '^(browser_unit|webapi_unit|bindings_smoke)$'` passes; a teardown unit test (page with timers and closures) ends
  with zero live wrappers.
- **Out of scope**: real web APIs, navigation features, input.

## 4. Wave 1 brief

### w1-gate: whole-tree green build

- **Model** opus, effort xhigh, verifier opus, est 1,500. **Depends on** all wave-0 packages. Runs alone.
- **Owns**: any file (minimal fixes only) and `docs/STATUS.md`.
- **Scope**: remove all shims; configure and build the full tree with JS on and with JS off (`ninja -j2`); run
  `ctest -j2 --no-tests=error`; confirm `ctest -N | grep -c '_unit$'` >= 19 (every module with tests); fix
  integration errors with the smallest possible edits, listing every contract change in a "Contract changes"
  section of `docs/STATUS.md`; run html_render on `tests/pages/basic/*.html` and `tools/run_pages.py` (thresholds 0)
  and the Chrome tool + html_compare on one page; attempt the emscripten build if `emcc` is available (report only);
  update `docs/STATUS.md` with real numbers (conformance rates, LOC, per-realm creation cost, cpp_canvas HEAD and diff
  hash, installed Chrome version, what is stubbed); run `python3 tools/loc.py --projection` (rule 7).
- **Acceptance**: clean configure + `ninja -j2` (JS on and off); `ctest --no-tests=error` all pass (only documented
  `TEST_SKIP_UNTIL` skips); html_render writes a valid PNG and a schema-valid layout JSON for every basic page;
  `reference_pages` passes; `python3 tools/loc.py` under budget and the projection <= 980,000.

## 5. Wave 2 briefs (foundations)

All wave-2 packages depend on `w1-gate` and only on code merged before wave 2 plus the wave-0 contracts, except the
same-wave merge order of §1.1.

### unicode-bidi-norm: UAX #9 bidi, normalization, full case mapping

- **Model** sonnet, high, verifier opus, est 3,500.
- **Owns**: `src/unicode/{bidi,normalize,properties}.{h,cpp}`, `src/unicode/CMakeLists.txt`,
  `src/unicode/test/{bidi_test,normalize_test,unicode_test}.cpp`, `src/unicode/test/data/bidi_norm/**`,
  `tests/conformance/unicode_bidi_norm/**`.
- **Scope**: UAX #9 (Unicode 18) complete: P2/P3 with isolates, X1-X10 explicit levels (embeddings, overrides,
  isolates, 125-depth), W1-W7, N0 paired brackets (BidiBrackets via `bidiPairedBracket`), N1-N2, I1-I2, L1
  (`resetTrailingWhitespaceLevels`), L2 (`reorderLine`); levels per UTF-16 code unit. UAX #15 NFC/NFD/NFKC/NFKD
  with Hangul composition, composition exclusions and the quick-check fast path. Full case mapping incl.
  SpecialCasing (final sigma, Lithuanian, Turkish/Azeri dotted i when `lang` given) behind `installCaseMappers`.
- **Tests**: unit tests on hand cases; conformance runner over BidiTest/BidiCharacterTest/NormalizationTest when
  `tools/fetch_test_data.py` has fetched them, else over a checked-in 300-line sample.
- **Acceptance**: `ninja -j2 test_unicode unicode_bidi_norm_runner`; `ctest --no-tests=error -R '^(unicode_unit|unicode_bidi_norm)$'`;
  BidiCharacterTest >= 99.5%, BidiTest >= 99.5%, NormalizationTest 100% (when data present).
- **Out of scope**: line breaking, segmentation, IDNA.

### unicode-segmentation: UAX #14 line breaking, UAX #29 segmentation

- **Model** sonnet, high, verifier sonnet, est 3,000.
- **Owns**: `src/unicode/{line_break,segmentation}.{h,cpp}`, `src/unicode/test/{line_break_test,segmentation_test}.cpp`,
  `src/unicode/test/data/break/**`, `tests/conformance/unicode_break/**`.
- **Scope**: UAX #14 pair table and rules LB1-LB31 (Unicode 18, including LB15a-d quotes, LB20a, LB28a Brahmic
  orthographic syllables, LB30b emoji), with the CSS Text tailoring options in `LineBreakOptions` (`line-break: loose|
  normal|strict|anywhere` CJK rules, `word-break: break-all|keep-all`, breaks after hyphens); UAX #29 grapheme
  clusters (extended, incl. GB9c Indic conjuncts), word and sentence boundaries; `isWordLike`. `hyphenationPoints`
  returns soft-hyphen positions only (no dictionaries).
- **Tests**: LineBreakTest, GraphemeBreakTest, WordBreakTest, SentenceBreakTest via fetched data, plus samples.
- **Acceptance**: `ctest --no-tests=error -R '^(unicode_unit|unicode_break)$'`; each UCD test >= 99.5% (LineBreakTest may exclude cases
  that CSS tailoring changes, listed in the runner).
- **Out of scope**: CSS white-space handling (layout).

### url-idna: IDNA and WHATWG URL conformance

- **Model** sonnet, high, verifier sonnet, est 2,500.
- **Owns**: `src/url/**`, `src/unicode/idna.{h,cpp}`, `src/unicode/test/idna_test.cpp`, `tests/conformance/url/**`.
- **Scope**: UTS #46 processing (mapping table from `generated/unicode/idna_table.inc`, NFC via unicode-bidi-norm's
  normalize (this package merges after unicode-bidi-norm, §1.1), Punycode, CheckHyphens false, CheckBidi, CheckJoiners, transitional
  false, VerifyDnsLength false as the URL Standard requires); fix every URL parser/setter failure.
- **Acceptance**: `ctest --no-tests=error -R '^(url_unit|url_tests)$'`; urltestdata >= 99.5%, setters >= 99%, toascii >= 99%, IdnaTestV2
  >= 99%.
- **Out of scope**: URL/URLSearchParams JS objects (webapi-url-encoding-file).

### encoding-legacy: every WHATWG encoding

- **Model** sonnet, medium, verifier sonnet, est 3,000.
- **Owns**: `src/encoding/**`.
- **Scope**: decoders and encoders for UTF-16LE/BE, gb18030 (with ranges), GBK, Big5 (with the HKSCS handling of the
  spec), EUC-JP, ISO-2022-JP (states), Shift_JIS, EUC-KR, x-user-defined, replacement; streaming state across chunks;
  HTML-mode encoder errors (`&#NNNN;`) for forms; fatal mode.
- **Tests**: per-encoding round trips over the index tables, streaming split at every byte boundary, error cases from
  the Encoding Standard; html5lib encoding tests through the parser package later.
- **Acceptance**: `ctest --no-tests=error -R '^encoding_unit$'` passes; every index entry decodes and (where specified) encodes back.
- **Out of scope**: charset detection heuristics (html-parser).

### codec-jpeg: baseline and progressive JPEG, encoder

- **Model** sonnet, high, verifier sonnet, est 3,700.
- **Owns**: `src/codec/jpeg.{h,cpp}`, `src/codec/jpeg/**`, `src/codec/test/jpeg_test.cpp`, `tests/data/images/jpeg/**`,
  `src/base/worker_pool.{h,cpp}`.
- **Scope**: ITU T.81 baseline and progressive Huffman (no arithmetic coding), 8-bit, 1/3/4 components (grayscale,
  YCbCr, Adobe CMYK/YCCK with inversion), all chroma subsampling factors with fancy upsampling matching libjpeg-turbo
  (what Chrome uses), restart markers, EXIF orientation parsing (`readJpegHeader` reports orientation;
  `decodeImage` applies it), truncated-file partial decode (gray fill like Chrome); `encodeJpeg` baseline 4:2:0
  encoder for `toDataURL("image/jpeg")`; `base::WorkerPool` (ARCHITECTURE.md §16: fixed pool of
  `hardwareConcurrency - 2` threads for pure kernels on plain buffers, results through `postCrossThread`; the stub
  declared in wave 0 becomes real), used for JPEG decodes above 1 megapixel.
- **Tests**: small test images (generated with `sips` or Chrome canvas) compared against reference RGBA dumps decoded by
  Chrome (store expected PNGs); corruption sweep.
- **Acceptance**: `ctest --no-tests=error -R '^codec_unit$'`; max per-channel error <= 2 versus Chrome's decode on the test set.
- **Out of scope**: color management (done by `image-color`), arithmetic coding, 12-bit.

### codec-webp: VP8, VP8L, alpha, animation

- **Model** sonnet, high, verifier opus, est 5,000.
- **Owns**: `src/codec/webp.{h,cpp}`, `src/codec/webp/**`, `src/codec/test/webp_test.cpp`, `tests/data/images/webp/**`.
- **Scope**: RIFF container (VP8, VP8L, VP8X with ALPH, ANIM/ANMF, ICCP applied by `image-color`, EXIF ignored except orientation), VP8 lossy
  decoding per RFC 6386 (boolean decoder, intra prediction, DCT/WHT, loop filter simple and normal, segment maps,
  YUV420 to RGB with libwebp's upsampling), VP8L lossless (prefix codes, color cache, transforms: predictor, color,
  subtract-green, color-indexing), alpha plane (filtering, compressed/uncompressed), animation frames with blend and
  dispose into `gfx::BitmapImage` frames.
- **Acceptance**: `ctest --no-tests=error -R '^codec_unit$'`; lossless files decode bit-exactly; lossy max channel error <= 2 versus
  Chrome; animated test plays the right frame at given times.
- **Out of scope**: encoding.

### codec-gif-bmp-png: GIF, BMP/ICO/CUR, PNG completion, decoder dispatch

- **Model** sonnet, medium, verifier sonnet, est 2,800.
- **Owns**: `src/codec/{gif,bmp,png,image_decoder}.{h,cpp}`, `src/codec/gif/**`, `src/codec/png/**`,
  `src/codec/test/{codec_test,gif_test,bmp_test,png_test}.cpp`, `tests/data/images/{gif,bmp,png}/**`.
- **Scope**: GIF87a/89a LZW, interlace, transparency, disposal methods, NETSCAPE loop count, Chrome's 10 ms -> 100 ms
  delay rule; BMP (all header versions, 1/4/8/16/24/32 bpp, RLE4/RLE8, bitfields, top-down) and ICO/CUR (largest
  entry, PNG-in-ICO); PNG: Adam7 interlace, 16-bit, gray+alpha, tRNS, APNG (acTL/fcTL/fdAT with blend/dispose), gAMA/
  iCCP applied by `image-color`; `sniffImageFormat` for all formats incl. AVIF/HEIC detection (reported unsupported).
- **Acceptance**: `ctest --no-tests=error -R '^codec_unit$'`; PngSuite-style cases (hand-picked small files) decode exactly.
- **Out of scope**: AVIF, HEIC, TIFF (unsupported: decode returns null and `<img>` shows broken).

### fonts-outlines: sfnt core, glyf, CFF, CFF2, variations

- **Model** sonnet, high, verifier opus, est 6,500.
- **Owns**: `src/fonts/font_data.{h,cpp}`, `src/fonts/opentype/{sfnt,cmap,metrics,glyf,cff,cff2,variations}.{h,cpp}`,
  `src/fonts/test/outlines_test.cpp`.
- **Scope**: table directory for sfnt/OTTO/true/ttcf with checksums ignored; `name`, `OS/2`, `post`, `hhea`, `vhea`,
  `head`, `maxp`, `hmtx`, `vmtx`, `VORG` parsing (vertical advances and origins for `ShapedGlyph`) into `FontStyleInfo`/`FontMetrics`; cmap formats 0/2/4/6/10/12/13/14 with
  variation selectors; TrueType outlines (simple, composite with every flag incl. scaled offsets and point matching,
  the correct 2x2 sign handling); CFF (Top DICT, CharStrings INDEX, private DICTs, local/global subrs, Type 2
  charstrings incl. flex, hint operators skipped, seac via endchar, FDSelect for CID fonts); CFF2 (blend, vsindex,
  ItemVariationStore); variations: `fvar`, `avar` (v1 and v2), `gvar` (shared tuples, IUP inference, phantom points),
  `HVAR`/`VVAR`/`MVAR`, named instances; `FontData::instance(coords)` returning a FontData whose outline/advance/metric
  accessors apply the deltas. Bounds checking everywhere; malformed fonts return null.
- **Tests**: every system font under `/System/Library/Fonts` loads (record count; target: all 372 that Chrome loads);
  outline point counts and advances match `fonttools`-like expectations computed once and stored as small JSON; a
  variable font (SF Pro / Skia) at several `wght` values; corruption sweep.
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; all CFF/CFF2 system fonts load; advances equal hmtx(+HVAR) values.
- **Out of scope**: WOFF/WOFF2, color tables, shaping, database.

### fonts-containers-color: WOFF, WOFF2, color fonts

- **Model** sonnet, high, verifier sonnet, est 5,000.
- **Owns**: `src/fonts/opentype/{woff,woff2,color,bitmap_glyphs,svg_glyphs}.{h,cpp}`,
  `src/fonts/test/containers_color_test.cpp`, `tests/data/fonts/**`.
- **Scope**: WOFF 1.0 (zlib per table, metadata ignored), WOFF 2.0 (brotli, table directory with known tags,
  transformed `glyf`/`loca` reconstruction including bbox and overlap flags, transformed `hmtx`, collections), sniffing
  hooks used by `FontData::loadFromMemory`; COLRv0 layers + CPAL palettes; COLRv1 paint graph (PaintColrLayers, solid,
  linear/radial/sweep gradients with extend modes, transforms, translate/scale/rotate/skew variants, composite modes,
  clip boxes, variable paints) rendered through `FontData::paintColorGlyph` onto `gfx::ExtCanvas`; `sbix` strikes
  (PNG/JPEG, best strike selection, origin offsets) and CBDT/CBLC (formats 17/18/19) via `colorBitmap`; SVG-in-OT
  documents exposed as bytes for the svg module (rendering is optional and falls back to outlines).
- **Tests**: WOFF/WOFF2 conversions of system fonts produced with Chrome-compatible tooling stored under
  `tests/data/fonts/` (small subsets), Apple Color Emoji glyph bitmap extraction, a COLRv1 test font.
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; WOFF2-decoded tables byte-identical to the original font's tables (after
  normalization); emoji bitmaps non-empty with correct metrics.
- **Out of scope**: shaping, matching.

### fonts-database: macOS discovery, Blink-mac matching, fallback, metrics, Font/FontList/FontCache

- **Model** sonnet, high, verifier opus, est 5,000.
- **Owns**: `src/fonts/{font_database,font}.{h,cpp}`, `src/fonts/mac/**`, `src/fonts/test/{fonts_test,database_test}.cpp`,
  `src/fonts/CMakeLists.txt`.
- **Scope**: ARCHITECTURE.md §11 "Font discovery", "Matching", "Fallback", "Metrics" and §15: directory scan
  (< 150 ms), FaceRecords, family lookup (typographic and legacy family names, localized names, then PostScript name,
  then full name), **Blink-mac face selection** (AppKit traits and AppKit weight-distance mapping, not CSS Fonts §5.2,
  for installed fonts; §5.2 stays for web fonts in style-fontfaceset), `system-ui` = SF Pro as
  `CTFontCreateUIFontForLanguage` returns, generic families exactly as ARCHITECTURE.md §15 (verify each against
  Chrome, request a change if Chrome differs), system fallback from data measured in Chrome: run probe pages for
  every Unicode block, script and weight through `chrome_ref.mjs --fonts` and store
  `src/fonts/mac/chrome_fallback.json` (block/script x weight x style x locale -> PostScript name, one entry per line),
  then a coverage scan with caching; `ScaledMetrics` with Chrome's macOS rules (hhea always, USE_TYPO_METRICS
  ignored; unrounded ascent/descent when `-ascent < 3` or `ascent + descent < 2`; the Times/Helvetica/Courier ascent
  adjustment; `avgCharWidth`, `maxCharWidth`, `hasValidAvgCharWidth` with Blink's exclusion list; ideographic and
  hanging baselines), synthetic bold/italic parameters, `FontCache` (FontData per file/face/variations, Font per
  size/synthesis/MetricsOverride), `FontList` with `fontForCluster` (clusters, emoji presentation, locale-sensitive
  CJK), `isLoadingFallback` and web font provider consultation. Remove the `TEST_SKIP_UNTIL("fonts-database")` of
  `FontData.LoadsTimesAndMeasures`.
- **Chrome parity**: verify ascent/descent/line-gap for Times, Helvetica, Courier, Arial, Georgia, Menlo, SF at 7,
  13, 16 and 32 px against Chrome (canvas `measureText` font bounding boxes and line box heights from a probe page
  captured with `chrome_ref.mjs --probe`), including a probe web font whose OS/2 typo metrics differ from hhea, and
  record the table in a unit test.
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; the metric table matches Chrome exactly (integers,
  and the unrounded tiny-font values); on `tests/probes/fonts-database/*.html` (weights 100-900 of Helvetica Neue,
  Avenir, SF, Menlo; PostScript-name families; CJK, Arabic, Devanagari, Thai, emoji, symbol and rare-script text)
  our chosen PostScript name equals Chrome's `CSS.getPlatformFontsForNode` dump for >= 98% of text-bearing elements
  (mismatches listed); every generic family maps to Chrome's font.
- **Out of scope**: @font-face (style-fontfaceset), shaping.

### shaping-ot: OpenType layout engine, itemization, emoji

- **Model** opus, xhigh, verifier opus, est 7,500. Merges after fonts-outlines and fonts-database (§1.1).
- **Owns**: `src/fonts/shaper.h`, `src/fonts/shaping/*.{h,cpp}` (top level of the shaping directory), `src/fonts/test/shaping_ot_test.cpp`.
- **Scope**: `fonts::shape()`, `fonts::itemize()` and `fonts::shapeOptionsFor()` (ARCHITECTURE.md §3.7 and §11
  "Shaping"), with **HarfBuzz at the version vendored in Chrome 155 as the reference behaviour**: GDEF (classes, mark
  attachment, mark glyph sets), GSUB 1-8 (incl. reverse chaining), GPOS 1-9 (pair kerning with class pairs, cursive,
  mark-to-base/ligature/mark, device tables ignored, variation deltas via fonts-outlines' ItemVariationStore),
  contextual and chained contextual lookups (formats 1-3), extension lookups, feature/script/language selection, CSS
  feature mapping from `FontDescription` (`font-feature-settings`, every `font-variant-*`, `font-kerning`, ligature
  control, small-caps synthesis hook), default shaper for simple scripts (Latin, Greek, Cyrillic, CJK incl. `vert`/
  `vrt2` and vmtx/VORG advances for vertical runs), legacy `kern` table, the HarfBuzz plan-selection rules for AAT
  (`shapeWithAAT` when `morx` applies because GSUB lacks the script; `kerx` only when GPOS was not applied; `trak`
  never, as Chrome does not request it) documented in `shaper.h`, dispatch to `complexShaperFor(script)` (stubbed
  until shaping-complex), absolute UTF-16 clusters, visual glyph order with monotonic clusters per direction, even
  ligature-advance split over grapheme clusters in `positionForOffset`/`offsetForPosition`, `safeToBreakBefore` and
  `unsafeToConcat`, `usedFonts()`, emoji sequences (ZWJ, modifiers, flags, keycaps, VS15/VS16) and itemization by
  bidi level, script (UAX #24 with bracket pairing), orientation (vertical-mixed upright/sideways runs), small caps,
  emoji presentation, locale and `FontList::fontForCluster`.
- **Tests**: shaping expectations for system fonts captured from Chrome (`measureText` widths through
  `chrome_ref.mjs --probe`, and `hb-shape` glyph sequences when `hb-shape` exists on the machine; never CoreText
  dumps) for Latin kerning ("AVATAR", "To Wa"), ligatures (fi/fl in Times), vertical CJK, emoji sequences; per-grapheme
  Range widths inside ligatures equal Chrome's.
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; text widths of the probe strings equal Chrome's
  `measureText` within 0.01 px for Helvetica, Times, Georgia, Arial, Menlo, SF.
- **Out of scope**: Arabic/Indic/SEA script shapers (shaping-complex), AAT tables.

### shaping-aat: morx, kerx, kern, trak

- **Model** opus, high, verifier opus, est 4,000.
- **Owns**: `src/fonts/shaping/aat/**`, `src/fonts/test/shaping_aat_test.cpp`.
- **Scope**: `shapeWithAAT`: extended state tables, `morx` chains with feature flags (default features + CSS feature
  mapping to AAT feature types/selectors), subtables: rearrangement, contextual (with substitution tables),
  ligature (ligature actions, component stack), noncontextual (lookup formats 0/2/4/6/8/10), insertion (current/
  marked, kashida flags); `kerx` formats 0/1/2/4/6 and legacy `kern` (incl. cross-stream), `trak` tracking by size,
  `ankr` anchors; mapping glyph actions back to clusters; selection follows HarfBuzz's planner as documented in
  `shaper.h` (morx unless GSUB has the script, kerx only when GPOS is not applied, trak only when requested).
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; Apple system fonts that ship only AAT (e.g. Zapfino,
  Apple Chancery, Geeza Pro morx path) produce widths equal to Chrome's `measureText` within 0.01 px on probe strings
  captured with `chrome_ref.mjs --probe` into `tests/probes/shaping-aat/`; SF Pro probe strings at 11, 13, 17, 20 and
  28 px (where `trak` would change widths) equal Chrome within 0.01 px; `hb-shape` output is compared too when it
  exists on the machine.
- **Out of scope**: OpenType tables.

### loader-core: fetcher, local schemes, sniffing, cache, ImageResource

- **Model** sonnet, medium, verifier sonnet, est 3,000.
- **Owns**: `src/loader/{resource_loader.h,fetcher.cpp,local_schemes.cpp,mime_sniff.cpp,memory_cache.h,memory_cache.cpp,blob_registry.h,blob_registry.cpp,image_resource.h,image_resource.cpp}`,
  `src/loader/test/{loader_test,mime_sniff_test,image_resource_test}.cpp`, `src/loader/CMakeLists.txt`.
- **Scope**: ResourceFetcher semantics of `resource_loader.h` (shared Resources per URL within a fetcher, client
  lifecycle, async delivery even for local schemes, `fetchSync`, `cancelAll`, inflight accounting for the settle rule),
  file:/data:/blob:/about: complete (file: directory traversal rules, missing files -> NotFound, MIME from extension
  table matching Chrome), MIME Sniffing §7-§8 complete, `parseContentType` (MIME Sniffing §4.4), MemoryCache
  semantics for local schemes, BlobRegistry with origin scoping, `ImageResource` (decode on finish via
  `codec::decodeImage`, observer notifications, SVG factory hook, animated images, error states).
- **Acceptance**: `ctest --no-tests=error -R '^loader_unit$'`; MIME sniffing tests cover every table row of the spec.
- **Out of scope**: http(s), cookies (loader-http).

### loader-http: libcurl backend, redirects, decoding, cookies, CORS

- **Model** sonnet, high, verifier sonnet, est 4,000.
- **Owns**: `src/loader/http/**`, `src/loader/{cookie_jar.h,cookie_jar.cpp}`, `src/loader/test/{http_test,cookie_test}.cpp`,
  `tools/http_test_server.py`.
- **Scope**: ARCHITECTURE.md §12: network thread with `curl_multi`, request building (method, headers, body, User-Agent,
  Accept defaults per destination as Chrome, Referer per policy), our own redirect handling (Fetch §4.4), content
  decoding (gzip, deflate, br) streamed, `Content-Length`/chunked progress, timeouts, connection limits, MemoryCache
  HTTP semantics (freshness, ETag/Last-Modified revalidation, `no-store`, `Vary`), CookieJar RFC 6265bis (parsing,
  storage, matching, SameSite with site computation by registrable-domain approximation, prefixes, eviction),
  CORS checks (preflight with `OPTIONS`, `Access-Control-*`, credentials mode, opaque responses), mixed-content
  blocking of http subresources on https pages; `tools/http_test_server.py` (stdlib http.server with routes for
  redirects, gzip/br, cookies, CORS, slow responses; it also loads every `tests/http_routes/*.py` module, each
  exporting `ROUTES = {path: handler}`, so later packages add routes in their own `tests/http_routes/<id>.py`
  without editing the server) used by tests.
- **Acceptance**: `ctest --no-tests=error -R '^loader_unit$'` with the test server started by the test (Python 3 is
  a configure requirement, so the test never skips); a route module dropped into `tests/http_routes/` is served
  without editing the server; builds with and without libcurl.
- **Out of scope**: fetch()/XHR APIs (webapi), HTTP/3.

### html-parser: tokenizer, tree builder, driver, encoding sniffing

- **Model** opus, max, verifier opus, est 10,000.
- **Owns**: `src/html/parser/**`, `src/html/test/{parser_test,html_test}.cpp`, `tests/conformance/html5lib/**`,
  `tests/conformance/html5lib_encoding/**`.
- **Scope**: HTML §13.2 complete. Tokenizer: every state, character references (named via the generated table with
  the longest-match and attribute rules, numeric with the replacement table), parse errors with spec codes, CDATA in
  foreign content, `document.write` insertion. Tree builder: every insertion mode, adoption agency, foster parenting,
  active formatting elements with Noah's Ark, template contents and template insertion modes, foreign content
  (SVG/MathML adjustments, integration points, attribute namespace fixups), frameset, quirks mode determination from
  DOCTYPE, `<selectedcontent>`/customizable select parsing as Chrome ships it, declarative shadow DOM
  (`<template shadowrootmode>` with clonable/serializable/delegatesfocus), Blink's 512 depth limit, fragment parsing
  with context element. Driver: streaming chunks with a time budget; scripts through `html::ScriptRunner`
  (ARCHITECTURE.md §3.10): at `</script>` call `prepareScriptElement(script, parserInserted=true, position)`, pause
  while `pendingParsingBlockingScript()` exists, resume through `executePendingParsingBlockingScript()` once it is
  ready and `Document::scriptBlockingStyleSheetCount()` is 0, run `executeScriptsWaitingForParsing` at "the end"
  and delay the load event while `hasPendingAsapScripts()`; the ignore-destructive-writes and
  throw-on-dynamic-markup-insertion counters; `document.write`/`writeln`/`open`/`close` re-entrancy and the
  insertion point, encoding sniffing (BOM, transport, meta prescan, the UTF-8 heuristic of
  ARCHITECTURE.md §12, change-the-encoding restart), end-of-file steps through `Document::finishedParsing`.
  `dumpTreeForTests` in html5lib format. html5lib_encoding runner over `tests/data/html5lib-tests/encoding`.
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|html5lib_tokenizer|html5lib_tree_construction|html5lib_encoding)$'`; tokenizer >= 99.5%, tree-construction >= 99% (script-on and
  script-off variants; failures listed in `threshold.txt` comments), encoding >= 95%; no crash on a fuzz sweep of
  truncated test inputs.
- **Out of scope**: element behaviour (html-elements-*), serializer, XML.

### html-serializer: HTML and XML serialization and markup APIs

- **Model** sonnet, medium, verifier sonnet, est 2,200.
- **Owns**: `src/html/serializer.{h,cpp}`, `src/html/markup/**`, `src/html/manifests/markup.json`,
  `src/html/test/serializer_test.cpp`, `tests/conformance/html5lib_serializer/**`. Merges after html-parser (§1.1).
- **Scope**: HTML fragment serialization (HTML §13.3) incl. serializable shadow roots and `getHTML` options, escaping
  rules, void elements, `<template>` contents, `plaintext`/raw text parents; XML serialization (DOM Parsing §3 with
  namespace prefix generation and `requireWellFormed`); `innerHTML`/`outerHTML`/`insertAdjacentHTML`/`setHTMLUnsafe`/
  `createContextualFragment` setters (fragment parsing from html-parser; XML documents use the XML fragment parser).
  html5lib serializer runner (options supported by the suite); `src/html/manifests/markup.json` binding the DOM
  Parsing and HTML partials (`innerHTML`, `outerHTML`, `insertAdjacentHTML`, `getHTML`, `setHTMLUnsafe`,
  `Document.parseHTMLUnsafe`, `Range.createContextualFragment`) and `XMLSerializer`.
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|html5lib_serializer)$'`; serializer suite >= 99% for the option sets that apply
  to DOM serialization (documented skip list for options such as `minimize_boolean_attributes`).
- **Out of scope**: parser internals.

### xml-parser: XML 1.0 + namespaces for XHTML/SVG documents, DOMParser XML

- **Model** sonnet, high, verifier sonnet, est 4,200.
- **Owns**: `src/html/xml/**`, `src/html/manifests/dom_parser.json`, `src/html/test/xml_test.cpp`.
- **Scope**: XML 1.0 (5th ed.) and Namespaces 1.0 streaming parser building the DOM: prolog, DOCTYPE with internal
  subset (entity declarations for internal general entities, no external DTD fetching; the XHTML entity set when the
  public id is an XHTML DTD as Chrome does), elements/attributes with namespace resolution, CDATA, PIs, comments,
  character/entity references, well-formedness errors producing Chrome's `<parsererror>` document; script execution
  hooks for XHTML documents; `parseXMLFragment` for innerHTML in XML documents; `DOMParser` (`parseFromString` for
  `text/html` through the HTML parser with scripting disabled, XML types through this parser) and its manifest
  `src/html/manifests/dom_parser.json`.
- **Acceptance**: `ctest --no-tests=error -R '^html_unit$'`; a corpus of at least 40 well-formed and malformed
  documents in `tests/probes/xml-parser/` whose expected serializations (DOMParser + XMLSerializer) and
  `<parsererror>` documents are captured from Chrome with `chrome_ref.mjs --probe` into `*.chrome.json`; 100% match,
  or each mismatch listed in an expected-failure file with a reason.
- **Out of scope**: XSLT, external entities, DTD validation.

### dom-core-shadow-custom: DOM core fidelity, shadow DOM, custom elements

- **Model** opus, high, verifier opus, est 5,500.
- **Owns**: `src/dom/{node,element,document,character_data,collections,tree_scope,node_traversal,names,event_dispatch,attr,document_type,shadow_root,custom_elements,event,event_target,qualified_name}.{h,cpp}`,
  `src/dom/execution_context.h`,
  `src/dom/test/{dom_test,shadow_test,custom_elements_test}.cpp`, `src/dom/CMakeLists.txt`.
- **Scope**: DOM Standard §4 mutation algorithms exactly (pre-insert validity, insert with fragments, adopt, remove,
  replace-all, live range and NodeIterator updates through their APIs, mutation record queueing calls, child text
  content change steps) with the RenderingHost calls of ARCHITECTURE.md §8.2 in spec order (`nodeWillBeRemoved`
  before detach, `childrenChanged` with siblings, `idChanged`, `pseudoStateChanged(PseudoState)`),
  `notifyWrapperOwnerChanged` calls on root changes including `attachShadow` and a host's root change, Document as a
  complete `ExecutionContext` (ARCHITECTURE.md §6.10), collections (live HTMLCollection caching,
  `getElementsByTagName/ClassName/Name`, named items), DOM §2 event dispatch complete (composed path, retargeting,
  relatedTarget retargeting, shadow-adjusted targets, activation behaviour, passive/once/signal, legacy pre-activation),
  shadow DOM (attachShadow rules, open/closed, delegatesFocus, slotAssignment named/manual, slot assignment algorithm
  and `slotchange` events, flat-tree traversal correctness, `assignedSlot`, declarative shadow roots from the parser),
  custom elements (registry define/get/getName/whenDefined/upgrade, element definition lookup, upgrade algorithm
  calling the definition's constructor through the js construction-stack hook (docs/design/js.md §5
  `[HTMLConstructor]`), `customElementDefinition()` slot, reaction queues, CEReactions scope, backup element queue microtask, `ElementInternals` hooks for form-associated
  elements (state via `:state()`), customized built-ins `is=`).
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; at least 25 WPT files from `dom/nodes`, `dom/events`,
  `shadow-dom` and `custom-elements` are hand-ported (WPT is not vendored), each test file header listing the upstream
  path and WPT commit; 100% of the ported assertions pass, or each failure is listed in
  `src/dom/test/expected_failures.txt` with its reason.
- **Out of scope**: Range/Selection, observers, traversal objects, event subclasses, XPath, geometry.

### dom-ranges-selection: Range, StaticRange, Selection

- **Model** sonnet, high, verifier opus, est 3,000.
- **Owns**: `src/dom/range.h`, `src/dom/{range,selection}.cpp`, `src/dom/test/range_test.cpp`.
- **Scope**: DOM §5 live ranges completely (boundary point comparisons, `setStart/End*`, `collapse`, `selectNode*`,
  `compareBoundaryPoints`, `deleteContents`, `extractContents`, `cloneContents`, `insertNode`, `surroundContents`,
  `isPointInRange`, `comparePoint`, `intersectsNode`, `toString`, live updates from mutations: insert, remove, split,
  merge, replace data), StaticRange validity; Selection API (Selection API spec: anchor/focus/direction, `addRange`,
  `removeRange`, `collapse*`, `extend`, `setBaseAndExtent`, `selectAllChildren`, `deleteFromDocument`, `containsNode`,
  `getComposedRanges`, `selectionchange` event scheduling; `modify()` delegates to browser editing through a hook).
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; at least 15 WPT files from `dom/ranges` and
  `selection/` hand-ported with upstream path and commit in each header; 100% of ported assertions pass or are
  listed as expected failures with reasons.
- **Out of scope**: layout-based caret movement (browser-editing).

### dom-observers-traversal: MutationObserver, NodeIterator/TreeWalker, AbortSignal

- **Model** sonnet, medium, verifier sonnet, est 3,000.
- **Owns**: `src/dom/{mutation_observer,traversal_api,abort_controller,timers}.{h,cpp}`, `src/dom/test/{observer_test,traversal_test}.cpp`.
- **Scope**: MutationObserver (observe options validation, transient registered observers, record coalescing rules,
  microtask delivery order, takeRecords, disconnect); NodeIterator (pre-removing steps) and TreeWalker with NodeFilter
  callbacks and the active flag (a throwing filter propagates `ExceptionState::Kind::JSException`);
  AbortController/AbortSignal on `ExecutionContext&` (abort algorithms, reason as `JSValueSlot`, `throwIfAborted`,
  `AbortSignal.timeout` on `DOMTimerManager`, `AbortSignal.any` with dependent signals and GC semantics; AbortSignal
  is an ActiveScriptWrappable while it has a timeout or dependents); `DOMTimerManager` completeness (dom/timers.h:
  intervals, nesting levels, clearing from inside callbacks, string handlers through ScriptHost, worker reuse).
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; at least 10 WPT files from `dom/abort`,
  `dom/traversal` and `dom/nodes/MutationObserver-*` hand-ported with upstream path and commit; 100% of ported
  assertions pass or are listed as expected failures with reasons.

### dom-event-interfaces: every Event subclass

- **Model** sonnet, medium, verifier sonnet, est 2,500.
- **Owns**: `src/dom/events/**`, `src/dom/test/events_test.cpp`.
- **Scope**: implementation of the event classes declared in `events/ui_events.h` and new headers in `events/` for:
  UIEvent, MouseEvent (pageX/offsetX via the existing resolver hook), PointerEvent, WheelEvent, KeyboardEvent (+
  `getModifierState`), FocusEvent, InputEvent (dataTransfer null, `getTargetRanges`), CompositionEvent,
  ProgressEvent, ErrorEvent, HashChangeEvent, PageTransitionEvent, PageRevealEvent, BeforeUnloadEvent,
  AnimationEvent, TransitionEvent, ToggleEvent, SubmitEvent, PopStateEvent, DragEvent (no data transfer),
  ClipboardEvent, TouchEvent/Touch/TouchList (constructible only), FormDataEvent, PromiseRejectionEvent (reason as
  `JSValueSlot`), SecurityPolicyViolationEvent, CloseEvent, StorageEvent, MessageEvent (data as `JSValueSlot`; webapi
  creates and dispatches CloseEvent, StorageEvent and MessageEvent but declares no class of its own), TrackEvent,
  CommandEvent, ContentVisibilityAutoStateChangeEvent; each with its `Init` struct (IDL dictionary rules of
  docs/design/js.md §6) and constructor `create(type, init)`; legacy `initXEvent` methods; `Event.target` and friends
  held as `WrapperRef`; the `Document::createEvent` interface-name table (DOM §4.5 list incl. legacy aliases) in
  `events/create_event.cpp` (`createEventForInterface`, which `Document::createEvent` calls).
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; every event's init defaults equal Chrome's, captured by a
  probe (`new X("t")` read back for every IDL attribute of every listed class) into
  `tests/probes/dom-event-interfaces/defaults.chrome.json`; the createEvent table matches Chrome for every alias.
- **Out of scope**: dispatching logic.

### dom-geometry: DOMPoint, DOMRect, DOMQuad, DOMMatrix

- **Model** sonnet, medium, verifier sonnet, est 2,500.
- **Owns**: `src/dom/geometry/**`, `src/dom/test/geometry_test.cpp`.
- **Scope**: Geometry Interfaces 1 complete: read-only and mutable points/rects/quads/matrices, `fromPoint`/`fromRect`/
  `fromQuad`/`fromMatrix`, `fromFloat32Array/64Array`, DOMMatrix 2D/3D flags, every method (multiply, translate,
  scale(3d), rotate, rotateAxisAngle, rotateFromVector, skewX/Y, flipX/Y, inverse, transformPoint, toFloat*Array,
  `toString` via the CSS transform serialization rules), string constructor through the installable transform-list
  parser hook (style installs it), `DOMRectList`, `CaretPosition`.
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; all of WPT `css/geometry` hand-ported (file list with
  upstream paths and commit in the test header); 100% of ported assertions pass or are listed as expected failures
  with reasons; `toJSON` comes from the generator's `[Default]` support (bindings-generator).

### dom-xpath: XPath 1.0 evaluator

- **Model** sonnet, medium, verifier sonnet, est 3,000.
- **Owns**: `src/dom/xpath/**`, `src/dom/test/xpath_test.cpp`.
- **Scope**: DOM XPath: `document.evaluate`, `createExpression`, `createNSResolver`, XPathResult types (snapshot,
  iterator with invalidation, first ordered node, number/string/boolean); XPath 1.0 grammar, axes, node tests, all
  core functions, HTML-document case rules (as Chrome: lowercase name tests match HTML elements case-insensitively).
- **Acceptance**: `ctest --no-tests=error -R '^dom_unit$'`; at least 8 WPT files from `domxpath/` hand-ported with
  upstream path and commit; 100% of ported assertions pass or are listed as expected failures with reasons.

### css-selectors: the selector parser

- **Model** opus, high, verifier opus, est 4,000.
- **Owns**: `src/css/selectors/**`, `src/css/test/selectors_test.cpp`.
- **Scope**: docs/design/css.md §4 completely: every pseudo-class and pseudo-element of §4 with its argument grammar
  (`:nth-*` with `of S` through An+B, `:is`/`:where` forgiving lists, `:not`, `:has` relative selectors with its
  nesting and pseudo-element restrictions, `:host()`, `:host-context()`, `::slotted()`, `::part()`, `::highlight()`,
  `::view-transition-*()`, `::scroll-button()`, `::picker()`, `:state()`, `:dir()`, `:lang()`, `:heading()`,
  `:active-view-transition-type()`), nesting (`&`, implicit `& ` prefixes, relative selectors in nested rules),
  namespaces and `@namespace` prefixes, attribute case flags, UA-only `-internal-*` pseudo-classes in UserAgent mode,
  `-webkit-` legacy aliases Chrome accepts, specificity (incl. `:is`/`:not`/`:has` maximum and `:where` zero),
  serialization (CSSOM §6.7.1); An+B parsing itself is `parser/an_plus_b` (real since wave 0; its conformance
  fixes belong to css-cssom-conditional), used here.
- **Acceptance**: `ctest --no-tests=error -R '^css_unit$'`; a table test round-trips the serialization of every pseudo-class and pseudo-element and matches Chrome's
  `CSSStyleRule.selectorText` for a 200-selector probe captured into `tests/probes/css-selectors/`.
- **Out of scope**: matching (style-selectors-invalidation), at-rules and CSSOM (css-cssom-conditional).

### css-cssom-conditional: syntax conformance, CSSOM, at-rules, conditional rules

- **Model** sonnet, high, verifier opus, est 6,500. Merges after css-values, css-color and css-selectors (§1.1).
- **Owns**: `src/css/{parser,om,conditional}/**`, `src/css/test/{tokenizer,parser,cssom,conditional}_test.cpp`,
  `tests/conformance/css_parsing/**`, `src/css/CMakeLists.txt`.
- **Scope**: docs/design/css.md §2-§3 and §7-§8: tokenizer/parser conformance fixes, An+B (`parser/an_plus_b`,
  css-parsing-tests An+B suite at 100%), urange; the sheet builder for
  every at-rule (`@import` with layer/supports/media, `@media`, `@supports`, `@container`, `@layer` statement and
  block, `@scope`, `@starting-style`, `@font-face`, `@keyframes`, `@counter-style`, `@property`, `@page` with margin
  rules, `@namespace`, `@font-feature-values`, `@font-palette-values`, `@position-try`, `@view-transition`,
  `@function` with `CSSFunctionRule`/`CSSFunctionDeclarations` (parameters with syntax and defaults, return type,
  local declarations, `result`, nested conditional rules)), nested style rules and `CSSNestedDeclarations`,
  descriptor validation using css-values' parsers for descriptors that share property grammars; every CSSOM class
  with mutation APIs (insertRule/deleteRule rules incl. HierarchyRequestError and InvalidStateError checks,
  selectorText setter, keyText, `CSSStyleSheet` constructor/replace/replaceSync, `MediaList`, `StyleSheetList` data);
  `CSSStyleDeclaration` over `CSSPropertyValueSet`; CSSOM serialization of rules and declarations with
  `css::serializeNumber` (Chrome's 6 significant digits, css.md §7 vectors verified against Chrome with
  `tests/probes/css-cssom-conditional/numbers.js`); Media Queries 5 parsing and evaluation (incl.
  `prefers-reduced-data`, `scan`, `scripting: none` when scripting is disabled), `@supports` evaluation (with
  `selector()`, `font-tech()`, `font-format()`, and `blink-feature()` in UserAgent mode only), container query
  parsing and evaluation against `ContainerInfo` including scroll-state queries with the physical bitmasks and
  logical mapping of css.md §8.
- **Acceptance**: `ctest --no-tests=error -R '^(css_unit|css_parsing_tests)$'`; css-parsing-tests >= 99% across all
  suites; a CSSOM round-trip probe (`insertRule` + `cssText` for every at-rule kind, 150 entries) matches Chrome's
  strings >= 98% (mismatches listed).
- **Out of scope**: selector parsing (css-selectors), property value grammars (css-values), colors (css-color),
  matching (style).

### css-values: values, units, calc, grammar engine, generic property parsing, Chrome property set

- **Model** opus, high, verifier opus, est 7,500. Merges after css-color (§1.1).
- **Owns**: `src/css/values/**` except `src/css/values/color_*`, `src/css/properties/{property_registry,property_parser,generic_shorthands}.{h,cpp}`,
  `src/css/properties/chrome_properties.json`, `src/css/test/values_test.cpp`, `tools/gen/gen_css_properties.py`,
  `tools/gen/css_property_overrides.json`.
- **Scope**: docs/design/css.md §5.1-§5.4 and §6: every CSSValue class with `cssText`/`equals` (numbers through
  `serializeNumber`), units (incl. `QuirkyEm`), math functions (all of Values 4/5: `calc`, `min`, `max`, `clamp`,
  `round`, `mod`, `rem`, trig, `pow`, `sqrt`, `hypot`, `log`, `exp`, `abs`, `sign`, `progress`, `calc-size`,
  `sibling-index/count`, `anchor`, `anchor-size` argument parsing; type checking, simplification, serialization),
  the value definition syntax engine with every multiplier and combinator, named productions from
  `value_productions.inc`, basic-type consumers (`values/consume.h`) with the unitless and hashless quirks,
  `<basic-shape>` including `shape()`, `PropertyParserRegistry` and the dispatch of §6 (CSS-wide keywords,
  `var()`/`env()`/`attr()`/`if()`/dashed-function capture as `CSSUnparsedValue`, generic grammar, generic shorthand
  expansion and serialization patterns), `supportsDeclaration`, image values (`url()`, gradients of all kinds incl.
  legacy `-webkit-gradient`, `image-set`, `cross-fade`). **Chrome property set**: run `node
  tools/chrome/probe_properties.mjs --out src/css/properties/chrome_properties.json` and commit it (one property per
  line); add `add` entries with Blink grammars to the overrides for every Chrome-supported name the generator's
  `--check` reports as missing; keep the overrides' `"disabled"` list only as the fallback when the JSON is absent.
- **Acceptance**: `ctest --no-tests=error -R '^(css_unit|css_parsing_tests)$'`; `python3 tools/gen/gen_css_properties.py
  --check` reports no missing grammar; a table test parses and serializes at least one valid and one invalid value
  for every enabled property; `node tools/chrome/chrome_ref.mjs tests/probes/css-values/probe.html --probe
  tests/probes/css-values/probe.js --out tests/probes/css-values/chrome.json` (300 entries: `CSS.supports` and
  `style.getPropertyValue` after `setProperty`), then the unit test compares with chrome.json: >= 98% exact string
  matches, every mismatch listed in the report.
- **Out of scope**: computed values (style), colors (css-color).

### css-color: color parsing and color spaces

- **Model** sonnet, high, verifier sonnet, est 3,000.
- **Owns**: `src/css/values/color_{value,parser}.{h,cpp}`, `src/gfx/{color,color_space}.{h,cpp}`,
  `src/gfx/test/color_test.cpp`, `src/css/test/color_test.cpp`.
- **Scope**: docs/design/css.md §5.5: every CSS Color 4/5 syntax (named, hex, rgb/hsl/hwb legacy and modern, lab, lch,
  oklab, oklch, `color()` with srgb, srgb-linear, display-p3, a98-rgb, prophoto-rgb, rec2020, xyz, xyz-d50, xyz-d65,
  relative color syntax, `color-mix()` with every interpolation space and hue method, `light-dark()`,
  `contrast-color()`, system colors, `currentcolor`, `none` components), serialization per Color 4 §15, conversion and
  CSS gamut mapping (`gfx::gamutMapToSrgb` with the OKLCH binary search), `resolveColor`.
  Forms that contain `currentcolor` (or need the used color scheme) stay unresolved for style's `UnresolvedColor`
  (docs/design/style.md §2.3).
- **Acceptance**: `ctest --no-tests=error -R '^(css_unit|gfx_unit|css_parsing_tests)$'`; all css-parsing-tests color suites >= 99%.

### gfx-raster-core: ExtCanvas core, paint sources, images, exact-coverage glyphs, paths

- **Model** sonnet, high, verifier opus, est 5,600.
- **Owns**: `src/gfx/{canvas_ext,path,gradient,geometry,matrix,bitmap,image,layout_unit,canvas_caps,writing_mode}.{h,cpp}`,
  `src/gfx/ext/{paint_sources,image_draw,glyphs}.cpp`, `src/gfx/test/{gfx_test,raster_test}.cpp`, `src/gfx/CMakeLists.txt`.
- **Scope**: docs/design/paint.md §6 rows owned here, implemented strictly with the techniques of
  `docs/cpp_canvas_capabilities.md` §11 and the "avoid" list of §12: state and clip stack (rect clips by geometric
  culling when possible), rounded rects with elliptical per-corner radii and `corner-shape` superellipses
  (`RoundedRect::toPath` with the CSS Borders 4 radius adjustment), gradients (linear/radial/conic, repeating,
  premultiplied interpolation in every `gfx::ColorSpace`, hue methods, caching), patterns, `drawBitmap` with
  `ImageSampling` (high-quality resampling and caching), tiling, `drawBitmapProjective`, **the exact-area-coverage
  glyph rasteriser as the default text path** (accumulation buffer, signed-area method; per-(font id, glyph, size,
  x subpixel phase of 1/4 px) alpha masks cached; masks tinted and composed into a pooled scratch bitmap, written
  with `putImageData` into a transparent virtual canvas and `drawCanvas`'d at an integer position; the same
  rasteriser for small paths when `RasterOptions::exactCoverage` is set; the batched Path2D fill kept as fallback),
  the text contrast LUT hook, SVG path data parsing/serialization in `gfx::Path` (complete grammar incl. arcs),
  `Path::contains`/`strokeBounds`/flattening, `Transform` completeness (decompose/recompose/interpolate per CSS
  Transforms 2).
- **Tests**: pixel tests against expected images rendered by Chrome canvas for the same operations (store PNGs);
  glyph coverage of 16 px Helvetica "Hamburgefonstiv" against a Chrome screenshot crop (mean absolute difference
  reported); run each pixel test also with the emscripten backend semantics in mind (document differences).
- **Acceptance**: `ctest --no-tests=error -R '^gfx_unit$'`; gradient and image tests within channel tolerance 3 of
  Chrome references; glyph mask edges within channel tolerance 8 of the Chrome crop for >= 99% of pixels. Timing
  budgets (median of 5 runs, no concurrent builds, informational if the machine is loaded): 1080p linear gradient
  fill < 30 ms, 1080p `drawBitmap` resample < 40 ms, 1000 cached glyph draws < 5 ms, 100-glyph uncached rasterisation
  < 10 ms.
- **Out of scope**: effects and layers.

### gfx-effects-layers: blur, shadows, filters, blend modes, layers

- **Model** sonnet, high, verifier opus, est 4,300.
- **Owns**: `src/gfx/ext/{effects,layers,blend}.cpp`, `src/gfx/test/effects_test.cpp`.
- **Scope**: docs/design/paint.md §4 (blur rules) and §6 rows owned here: blur with the per-feature sigma rules
  (box-shadow and text-shadow sigma = radius / 2, `filter: blur(L)` sigma = L), 3-pass box blur for sigma >= 2 and a
  true separable Gaussian below 2, `EdgeMode` (mirror for backdrop-filter blur), `drawBoxShadow` (outer, inset,
  spread, radii, corner shapes, caching), `drawPathShadow`, `applyFilters` (blur, brightness, contrast, drop-shadow,
  grayscale, hue-rotate, invert, opacity, saturate, sepia with the Filter Effects matrices,
  premultiplication-aware, and `FilterOp::Kind::Reference` calling `BitmapFilter::apply` in chain order),
  `blendPixel` (all separable and non-separable modes, Porter-Duff operators, plus-lighter), `beginLayer`/`endLayer`
  (opacity, blend with isolation, backdrop filters, masks luminance/alpha, clip paths, reflections, 3D projective
  composite).
- **Acceptance**: `ctest --no-tests=error -R '^gfx_unit$'`; box-shadow, text-shadow, drop-shadow and filter-blur
  tests at blur 1, 4, 20 and 60 px each within channel tolerance 4 of Chrome references; filter and blend tests
  within channel tolerance 4.

### js-runtime-gc: wrappers, GC rooting, realms, binding support, promises, callbacks, structured clone

- **Model** opus, xhigh, verifier opus, est 8,000.
- **Owns**: `src/js/**` except `src/js/script/**` and `src/js/intl/**` and `src/js/manifests/js_script.json`.
- **Scope**: docs/design/js.md §2-§5, §8, §9 and ARCHITECTURE.md §6 completely: Runtime and Realm (global object on
  the plain context with the WindowProperties -> Window.prototype -> EventTarget.prototype chain, eager interface
  installation, the global -> Realm map and `[Global]` `this` conversion, realm roots as unreported counted values,
  `Date` on the virtual clock, deterministic `Math.random`, `SharedArrayBuffer` removed, stack limit, teardown with
  the Release-mode zero-object check, relevant/entry/incumbent realms), the ScriptHooks implementations
  (JSValueSlot, WrapperRef, owner changed, pending activity), ScriptValue/ValueHandle, WrapperTypeInfo/WrapperData
  exactly as js.md §4 (owned wrappers inside WrapperData, `[SameObject]` slots), `toJS` dispatching on
  `wrapperTypeKey()` with custom-element prototypes and `JS_SetPrototype` on upgrade, `fromJS` through `toNative`,
  `ensureWrapper`, the exact gc_mark rule, the releasing finalizer and finalizer-order safety, deferred re-homing at
  safe points, the ActiveScriptWrappable active list, `CrossOriginWindowProxy`/`CrossOriginLocation` exotic classes
  (js.md §4), the `[HTMLConstructor]` runtime pieces (construction stack, "already constructed" marker, upgrade
  hook called by dom), the full binding support API (conversions incl. `ArrayBufferViewRef` and buffer modes,
  exceptions incl. `JSException` propagation, DOMException, promise bridge and `ScriptPromiseResolver`, callback base
  and JSEventListener/JSEventHandler, iterable/maplike/setlike/async-iterable support classes, exotic-method helpers
  with the atom cache and prototype-first lookup for legacy platform objects, `[CEReactions]` scope), structured
  serialization with `SerializableOps`, interrupt-based time limit, no-JS variant parity, `manifests/js_core.json`
  (DOMException, structuredClone), and the bootstrap globals of `src/js/bootstrap/` (kept until browser-core and
  webapi-observers-perf supersede them).
- **Tests** (hand-written wrapper classes in the test): expandos survive GC while the tree is reachable; a DOM <->
  closure cycle is collected; a node removed then re-inserted keeps identity; `div.parentNode`, `event.target` and
  `children[0]` reach the same object with the most-derived prototype whichever comes first; a Range keeps a
  detached node alive across a forced `JS_RunGC` and the node's expandos survive (no `traceWrapper` over-report); the
  XHR-without-reference case (an active object with `onload` assigned after `send()` inside a function) is not
  collected while active and its callbacks are released, not dangling, after it ends; finalizers of a collected
  owner/owned cycle run in both orders without touching freed memory; zero live wrappers after teardown.
- **Acceptance**: `ctest --no-tests=error -R '^js_unit$'` with JS on; the JS-off build passes `ctest
  --no-tests=error`.
- **Out of scope**: generated code, script execution features.

### bindings-generator: WebIDL parser and QuickJS binding generator

- **Model** opus, high, verifier opus, est 6,500.
- **Owns**: `tools/gen/gen_bindings.py`, `tools/gen/webidl/**`, `src/bindings/**` except `src/bindings/custom/**`,
  `tests/bindings/harness.js`, `tests/bindings/generator/**`.
- **Scope**: docs/design/js.md §5-§6: a WebIDL parser covering all of webref's IDL (parse every file without error),
  merging partials and mixins, manifest validation (one owner per (interface, fragment) pair per the js.md §6 table,
  claimed fragments, missing members are errors), emission of per-interface files, conversions per module
  (dictionary rules of js.md §6: optional vs defaulted members, `specified` fields, inheritance, lexicographic
  conversion order), WrapperTypeInfo with every field of js.md §4, the registry (`installAll` filling every
  `WrapperTypeKey::info`), `[Exposed]` sets, every extended attribute listed in js.md §5 (including
  `[HTMLConstructor]` generated constructors for HTMLElement and every HTML interface, `[LegacyFactoryFunction]`
  (`Image`, `Option`, `Audio`), `[Default] toJSON`, `[Unscopable]`, `[Global]`, `[LegacyNoInterfaceObject]`,
  `[LegacyNamespace]`, `[LegacyUnforgeable]` through `installUnforgeable`), constructors and global mixin members
  receiving `dom::ExecutionContext&`, the `bufferMode` manifest flag, overload resolution, special operations via
  exotic methods, the iterable/maplike/setlike/async-iterable C++ contracts of js.md §5, constants, stringifiers,
  promise-returning operations turning exceptions into rejections, `generated/bindings/unclaimed.txt`, the
  configure-time `--emit-source-list`; `tests/bindings/harness.js` completed (testharness.js subset of js.md §10) and
  `tests/bindings/generator/` (a test IDL, test C++ classes and manifest compiled into a test binary that exercises
  every generator feature without real modules).
- **Acceptance**: `python3 tools/gen/gen_bindings.py --check` parses all 338 IDL files; `ctest --no-tests=error -R
  '^bindings_generator$'` passes (the test binary runs JS against the test interfaces: attributes, operations,
  overloads, dictionaries with presence rules, enums, unions, sequences, records, promises incl. rejection on
  exception, callbacks, every iterable kind with live re-reads, named/indexed properties, exceptions,
  `[HTMLConstructor]` with a custom element definition, `[Default] toJSON`, `[Unscopable]`, in-place buffers); the
  generated code for the test set compiles warning-free.
- **Out of scope**: manifests for real modules (each module's packages write theirs).

### corpus-layout-text: reference pages for block, inline, text, positioned

- **Model** sonnet, medium, verifier sonnet, est 4,500 (pages + one-node-per-line references).
- **Owns**: `tests/pages/{layout,text,positioned}/**`, `tools/chrome/**` (fixes to the reference tools requested by
  wave-2 packages).
- **Scope**: about 120 small, focused pages (each tests one feature, no external resources, system fonts only, sizes
  that fit 1280x720) covering: normal flow, margins and collapsing, floats and clearance, BFCs, inline formatting
  (line height, vertical-align, white-space values, text-align/justify, bidi, CJK, emoji, fallback, letter/word
  spacing, text-transform, text-indent, hyphens manual, ellipsis), lists and markers, generated content, writing modes,
  relative/absolute/fixed/sticky positioning, z-index stacking, overflow and scroll containers, quirks mode variants,
  and line-height pages where emoji and CJK fallback fonts enlarge `line-height: normal` lines (`text-fallback-<nn>`).
  Pages are named `<feature>-<nn>.html` (`block-margin-03.html`, `float-clear-01.html`, `stack-zindex-02.html`) so
  briefs can select subsets with `run_pages.py --glob`. References produced with `chrome_ref.mjs --batch`;
  `threshold.txt` and `image_threshold.txt` with zeros; a `README.md` index (short).
- **Acceptance**: every page has `.ref.json` and `.ref.png`; regenerating gives identical JSON; pages load in
  html_render without errors.

### corpus-flex-grid-table: reference pages for flex, grid, table, multicol

- **Model** sonnet, medium, verifier sonnet, est 4,000.
- **Owns**: `tests/pages/{flex,grid,table,multicol}/**`.
- **Scope**: about 120 pages: flex (directions, wrap, grow/shrink/basis, min-size auto, alignment, baselines, gaps,
  nested, column flex with percentages, `-webkit-box`), grid (explicit/implicit, placement, named areas, auto-flow
  dense, repeat auto-fill/fit, fr/minmax/fit-content, intrinsic sizing, alignment, subgrid, abspos in grid), tables
  (auto/fixed layout, colspan/rowspan, border-collapse, captions, percentages, vertical-align, anonymous table
  fixup, empty cells), multicol (count/width, balancing, spanners, breaks). Pages named `<feature>-<nn>.html`;
  `threshold.txt` and `image_threshold.txt` with zeros. Merges after corpus-layout-text (§1.1).
- **Acceptance**: as corpus-layout-text.

### corpus-visual: reference pages for visual CSS, forms, SVG, canvas, images, JS

- **Model** sonnet, medium, verifier sonnet, est 4,000.
- **Owns**: `tests/pages/{css,forms,svg,canvas,images,js}/**`.
- **Scope**: about 150 pages: backgrounds (all longhands, gradients), borders (styles, radii, border-image),
  box-shadow, outline, opacity, filters, blend modes, transforms 2D/3D, clip-path, masks, text decorations and
  shadows; every form control in default and common states (macOS appearance); inline SVG (shapes, gradients,
  patterns, markers, clipping, masking, filters, text, use/symbol), SVG and raster images (`<img>`, CSS images,
  `object-fit`, `image-rendering`, animated GIF frame 0 with `--freeze-animations`), canvas 2D drawings in scripts,
  DOM-manipulating scripts (layout after mutation, timers, rAF), pseudo-element and generated-content pages, a
  same-origin and a file: iframe page, open shadow roots (references with `--shadow`), `corner-shape`,
  `-webkit-box-reflect`, `mask-border` and column-rule pages. Images under `tests/pages/images/assets/` (binary).
  Pages named `<feature>-<nn>.html` (`stack-*`, `opacity-*`, `transform-*`, `bg-*`, `border-*`, ...);
  `threshold.txt` and `image_threshold.txt` with zeros. Merges after corpus-layout-text (§1.1).
- **Acceptance**: as corpus-layout-text.

## 6. Wave 3 briefs (style, HTML elements, scripting, first bindings)

### status-w3: status snapshot after wave 2

- **Model** sonnet, low, verifier sonnet, est 300. **Owns**: `docs/STATUS.md`, and for rule-10 requests only:
  `tools/run_pages.py`, `tools/loc.py`, `tests/framework/**`, `tools/chrome/**`.
- **Scope**: on a fixed commit of `main` taken at the start of wave 3 (record the hash): run the full build and `ctest
  --no-tests=error`, `python3 tools/loc.py` and `--projection` (rule 7: stop and report if above 980,000), every
  conformance runner and `tools/run_pages.py`; rewrite the tables of `docs/STATUS.md` with the measured numbers (pass
  rates, LOC per group, which stubs remain per module, cpp_canvas HEAD and diff hash, installed Chrome version);
  review `generated/bindings/unclaimed.txt` and list unclaimed members per package; apply queued infrastructure
  requests from wave-2 reports with minimal edits (each listed in STATUS.md). No engine changes.
- **Acceptance**: STATUS.md numbers reproduce when the verifier checks out the recorded hash and reruns the commands.

### style-cascade: StyleEngine, cascade, resolver, builder framework, getComputedStyle

- **Model** opus, max, verifier opus, est 10,500.
- **Owns**: `src/style/{computed_style,style_types,style_engine,style_sheet_collection,rule_set,style_resolver,cascade,length_resolution,ua_stylesheets,presentational_hints,matched_properties_cache,style_adjuster}.{h,cpp}`,
  `src/style/builder/{style_builder,converters}.{h,cpp}`, `src/style/computed/{computed_style_declaration,computed_value}.{h,cpp}`,
  `src/style/ua/**` (mac.css passes to layout-replaced-forms in wave 4), `src/style/test/cascade_test.cpp`,
  `src/style/CMakeLists.txt`, `tools/gen/gen_style_fields.py`.
- **Scope**: docs/design/style.md §2-§5, §11-§13: generator completeness; StyleEngine with sheet collection per
  tree scope (incl. `adoptedStyleSheets`, alternate sheets, `disabled`, media), RuleSet indexing with nesting
  expansion, `@layer` ordering, `@scope` proximity, `@starting-style`; ElementRuleCollector over UA/user/author
  origins, shadow-tree cascade contexts (`:host`, `::slotted`, `::part` collection order per CSS Scoping), presentational
  hints, inline style; StyleCascade with `CascadePriority` exactly as the style.md §4 encoding table (specificity
  folded into position, origin/importance, context, element-attached, try styles, layers and scope proximity with
  their inversions), custom properties and the single substitution pass for `var()` (fallback and cycles),
  `attr()` (Values 5), `if()` (`style()`, `media()`, `supports()` conditions), `env()` (safe-area-* = 0) and
  `@function` custom-function calls (typed parameters, defaults, locals, `result`), registered properties from
  `@property` with syntax checking and computed values (`CSS.registerProperty` entry point), high-priority ordering
  with `appearance` and the UA sheet's `-internal-auto-base()` resolution, logical property mapping,
  `revert`/`revert-layer`, pending-substitution shorthands; `UnresolvedColor` for `color-mix()`/relative colors
  containing `currentcolor`; `styleForPositionTry`; PseudoKey-keyed pseudo styles with highlight inheritance
  (`::selection`, `::highlight()`, `::target-text` inherit from the parent element's same pseudo); StyleAdjuster rules; length resolution for every unit including
  font-relative (via FontBuilder from props-fonts-text), viewport and container units; matched-properties cache;
  recalc tree walk with flat tree, display:contents, pseudo-element styles, `ensureComputedStyle`;
  ComputedStyleDeclaration (enumeration order verified against Chrome) and the computed-value dispatch;
  UA sheets loading (html.css, input_multiple_fields.css, capability_element.css, mac.css, fullscreen.css, svg.css,
  mathml.css; quirks.css in quirks mode).
- **Chrome parity**: the UA sheet is Blink's html.css verbatim; resolved-value rules for getComputedStyle per CSSOM §9.
- **Tests**: cascade order unit tests (origins x importance x context x inline x layers x scope x specificity x order,
  including: a layered `!important` declaration beats an unlayered `!important` one, which beats inline normal
  style), var()/if()/@function edge cases and cycles, inheritance of every inherited property via the registry,
  getComputedStyle serialization (numbers through `serializeNumber`) for a 200-property probe captured with `node
  tools/chrome/chrome_ref.mjs tests/probes/style-cascade/probe.html --probe tests/probes/style-cascade/probe.js --out
  tests/probes/style-cascade/chrome.json`; enumeration order of `getComputedStyle` (`length`/`item()`) equals
  Chrome's list from `src/css/properties/chrome_properties.json`.
- **Acceptance**: `ctest --no-tests=error -R '^style_unit$'`; the probe comparison >= 97% exact string matches (remaining differences listed
  per property and owned by the props-* packages); html_render on `tests/pages/basic` produces Chrome-equal `style`
  arrays for display/position/margin/padding/color/font-size.
- **Out of scope**: selector matching internals and invalidation (style-selectors-invalidation), per-group custom
  converters (props-*), fonts loading, animations, container query interleaving.

### style-selectors-invalidation: selector matching, :has, query engine, invalidation sets

- **Model** opus, xhigh, verifier opus, est 6,500.
- **Owns**: `src/style/selector/**`, `src/style/invalidation/**`, `src/style/fields/internal.json`,
  `src/style/test/{selector_test,invalidation_test}.cpp`.
- **Scope**: docs/design/style.md §6-§7: SelectorChecker for every selector and pseudo-class of css.md §4 (state from
  dom/html predicates; `:dir`, `:lang` with the language tag matching of Selectors 4, `:nth-*` with `of S` and caches,
  `:has` with relative traversal and caching, `:host`/`:host()`/`:host-context()`/`::slotted()`/`::part()`, UA shadow
  pseudo-elements, `:defined`, `:state()`, `:popover-open`, `:modal`, `:open`, form pseudo-classes, `:target-within`,
  `:focus-visible` via the FocusController predicate, `:visited` never), SelectorFilter bloom filter, querySelector
  engine with caching and fast paths (implements `dom::SelectorEngine` methods of StyleEngine), RuleFeatureSet and
  invalidation sets with StyleInvalidator (class, id through `idChanged` with old and new ids, attribute,
  `PseudoState`, structural through `childrenChanged`/`nodeWillBeRemoved`, sibling invalidation), `:has()`
  invalidation exactly as docs/design/style.md §7.1 (flags in `Element::styleAffectedFlags()`,
  `HasInvalidationFeatures`, ancestor and previous-sibling walks, `:has` in non-subject position, per-pass caches),
  `ElementStyleFlags` stored in the internal field group.
- **Tests**: a large table of (markup, selector, expected matches) including every pseudo-class; invalidation tests
  that count recalculated elements after targeted mutations, with exact expected counts: class toggle under `.a .b`,
  `:nth-child` insertion, `+`/`~` removal, id change, `.a:has(.b)` with a class toggle deep inside a 10k-element tree
  (only the anchors recalc), `.a:has(.b) .c`, `:has(:hover)`.
- **Acceptance**: `ctest --no-tests=error -R '^style_unit$'`; querySelectorAll on a 10k-element document with 100
  selectors: median of 5 runs reported (target < 50 ms; informational when builds run concurrently).

### props-box-display: display, box model, positioning, overflow, logical, zoom

- **Model** sonnet, high, verifier sonnet, est 4,000.
- **Owns**: `src/css/properties/box_parsers.cpp`, `src/style/fields/box.json`, `src/style/builder/box_builder.cpp`,
  `src/style/computed/box_computed.cpp`, `src/style/types/box.{h,cpp}`, `src/style/test/props_box_test.cpp`.
- **Properties**: display (multi-keyword, legacy values, `-webkit-box`, list-item combos), position, float, clear,
  box-sizing, width/height/min/max/inline-size/block-size and logical variants, margin/padding/inset (+ logical and
  shorthands, `margin-trim`), border-width/style/color (+ logical, shorthands except border-image/radius), overflow
  (+ -x/-y/-inline/-block, `overflow-clip-margin`, `overflow-anchor`), visibility, z-index, writing-mode, direction,
  unicode-bidi, text-orientation, zoom, contain, content-visibility, contain-intrinsic-*, aspect-ratio, box-decoration-
  break, float/clear logical values (`inline-start`/`inline-end`), `field-sizing`, `interpolate-size`, `reading-flow`,
  `reading-order` (`isolation` belongs to props-effects-animation), plus every property mapped to this package by
  §1.2.
- **Scope**: parsing exceptions to the generic grammar, typed fields, custom converters, computed-value serializers
  matching Chrome (resolved values come from layout via ResolvedValueProvider).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-box-display/probe.html --probe tests/probes/props-box-display/probe.js
  --out tests/probes/props-box-display/chrome.json` (parse, serialize, computed and resolved values for every listed property),
  then `ctest --no-tests=error -R '^style_unit$'`: the unit test compares with chrome.json and requires >= 98% exact
  string matches for each of parse/serialize/computed, listing every mismatch in the report. Merges after
  style-cascade (§1.1).

### props-backgrounds-borders: backgrounds, borders, images, shadows, outline, object-*

- **Model** sonnet, high, verifier sonnet, est 5,200.
- **Owns**: `src/css/properties/backgrounds_parsers.cpp`, `src/style/fields/backgrounds.json`,
  `src/style/builder/backgrounds_builder.cpp`, `src/style/computed/backgrounds_computed.cpp`,
  `src/style/types/{backgrounds,image}.{h,cpp}`, `src/css/values/image_value.{h,cpp}`, `src/style/test/props_backgrounds_test.cpp`.
- **Properties**: background and every longhand (layers, `background-position-x/y`, `background-clip: text`,
  `background-blend-mode`), border-radius (+ longhands, logical), border-image (+ longhands), `border` shorthands,
  box-shadow, outline (+ longhands, `outline-offset`), object-fit, object-position, object-view-box, image-rendering,
  image-orientation, `mask-border` and `-webkit-mask-box-image*` (share the border-image converters), `corner-shape`
  and its longhands (`corner-top-left-shape` ...; `superellipse()`, `bevel`, `scoop`, `notch`, `squircle`, `round`,
  shipped by Chrome; confirmed by `chrome_properties.json`); `image-resolution` stays disabled unless the Chrome
  probe lists it; plus every property mapped to this package by §1.2.
- **Scope**: StyleImage subclasses (fetched through `loader::ImageResource` via the document fetcher, gradients with
  computed stops, image-set selection by DSF and type support, cross-fade), StyleImageObserver plumbing, computed
  values (`url("...")` absolute, gradients serialization as Chrome).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-backgrounds-borders/probe.html --probe tests/probes/props-backgrounds-borders/probe.js
  --out tests/probes/props-backgrounds-borders/chrome.json` (parse, serialize, computed and resolved values for every listed property),
  then `ctest --no-tests=error -R '^style_unit$'`: the unit test compares with chrome.json and requires >= 98% exact
  string matches for each of parse/serialize/computed, listing every mismatch in the report. Merges after
  style-cascade (§1.1).

### props-fonts-text: fonts, text, inline, decoration, FontBuilder

- **Model** sonnet, high, verifier sonnet, est 5,200.
- **Owns**: `src/css/properties/fonts_text_parsers.cpp`, `src/style/fields/fonts_text.json`,
  `src/style/builder/fonts_text_builder.cpp`, `src/style/computed/fonts_text_computed.cpp`,
  `src/style/types/{fonts,text}.{h,cpp}`, `src/style/font_builder.{h,cpp}`, `src/style/test/props_fonts_text_test.cpp`.
- **Properties**: font and longhands (family, size incl. keywords/math/`font-size-adjust`, weight, style with oblique
  angles, stretch/width, variant and all `font-variant-*`, feature/variation settings, kerning, optical sizing,
  palette, synthesis*, `font-language-override`), line-height, letter/word-spacing, text-transform, text-align(-last),
  text-justify, text-indent, white-space and its longhands (`white-space-collapse`, `text-wrap-mode`), text-wrap(-style),
  `text-autospace`, `hyphenate-limit-chars`, `text-size-adjust`, `math-depth`, `math-style`, `math-shift` (layout
  behaviour by layout-mathml), `-webkit-text-decorations-in-effect`,
  word-break, overflow-wrap/word-wrap, line-break, hyphens, hyphenate-character, tab-size, text-decoration and
  longhands, text-underline-offset/position, text-emphasis*, text-shadow, text-overflow, vertical-align (+ baseline-
  shift/alignment-baseline/dominant-baseline shared with SVG, coordinate with props-svg), text-combine-upright,
  text-box-trim/edge, line-clamp/-webkit-line-clamp, initial-letter, hanging-punctuation, text-spacing-trim,
  `-webkit-text-stroke*`, `-webkit-text-fill-color`, `-webkit-text-security`, `-webkit-locale`, color (incl.
  `currentcolor` inheritance rules), ruby-position, ruby-align (`quotes` belongs to props-layout).
- **Scope**: FontBuilder exactly as docs/design/style.md §8: every setter fills its `fonts::FontDescription` field
  (variant structs, feature and variation settings, kerning, optical sizing, palette, `font-size-adjust`, synthesis
  incl. small-caps and position, text-rendering, orientation, locale, specified vs computed size), keyword sizes from
  Blink's tables, monospace 13 px rule, generic family resolution, `font` shorthand system fonts `caption`, `menu`,
  ... mapped like Chrome mac; typed text fields; plus every property mapped to this package by §1.2.
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-fonts-text/probe.html --probe tests/probes/props-fonts-text/probe.js
  --out tests/probes/props-fonts-text/chrome.json` (parse, serialize, computed and resolved values for every listed property),
  then `ctest --no-tests=error -R '^style_unit$'`: the unit test compares with chrome.json and requires >= 98% exact
  string matches for each of parse/serialize/computed, listing every mismatch in the report; computed font-size for every keyword in normal/quirks and monospace
  contexts equals Chrome. Merges after
  style-cascade (§1.1).

### props-layout: flex, grid, alignment, tables, lists, counters, content, anchors, containers

- **Model** sonnet, high, verifier sonnet, est 5,000.
- **Owns**: `src/css/properties/layout_parsers.cpp`, `src/style/fields/layout.json`, `src/style/builder/layout_builder.cpp`,
  `src/style/computed/layout_computed.cpp`, `src/style/types/{grid,flex,content,counters,anchor}.{h,cpp}`,
  `src/style/test/props_layout_test.cpp`.
- **Properties**: flex and longhands, order, -webkit-box-*, grid, grid-template(-rows/-columns/-areas) with line names,
  repeat(), subgrid, masonry disabled, grid-auto-*, grid-row/column/area placements, align-*/justify-*/place-* (all
  CSS Align values incl. `safe`/`unsafe`, `anchor-center`, legacy), gap/row-gap/column-gap, column-* (multicol),
  break-*, orphans, widows, table-layout, border-collapse, border-spacing, caption-side, empty-cells, list-style*,
  counter-reset/increment/set, content (strings, counters, quotes, attr(), images, alt text after `/`), quotes,
  anchor-name, anchor-scope, position-anchor, position-area, position-try(-fallbacks/-order), position-visibility,
  container(-type/-name), `page`, the `-webkit-box-align/pack/flex/ordinal-group/direction/lines/orient` legacy
  properties (scroll-timeline and view-timeline belong to props-effects-animation), plus every property mapped to
  this package by §1.2.
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-layout/probe.html --probe tests/probes/props-layout/probe.js
  --out tests/probes/props-layout/chrome.json` (parse, serialize, computed and resolved values for every listed property),
  then `ctest --no-tests=error -R '^style_unit$'`: the unit test compares with chrome.json and requires >= 98% exact
  string matches for each of parse/serialize/computed, listing every mismatch in the report (grid-template serialization and computed track lists included). Merges after
  style-cascade (§1.1).

### props-effects-animation: transforms, effects, masking, motion, animations, scroll, UI

- **Model** sonnet, high, verifier sonnet, est 5,200.
- **Owns**: `src/css/properties/effects_parsers.cpp`, `src/style/fields/effects.json`, `src/style/builder/effects_builder.cpp`,
  `src/style/computed/effects_computed.cpp`, `src/style/types/{transforms,filters,shapes,animations,scroll,ui}.{h,cpp}`,
  `src/style/test/props_effects_test.cpp`.
- **Properties**: transform, translate, rotate, scale, transform-origin/-box/-style, perspective(-origin),
  backface-visibility, opacity, filter, backdrop-filter, mix-blend-mode, isolation, clip, clip-path, mask and
  longhands (incl. `-webkit-mask*` aliases; `clip-rule` and `mask-type` belong to props-svg), shape-outside/-margin/-image-threshold,
  offset and longhands, will-change, transition and longhands (incl. `transition-behavior`), animation and longhands
  (incl. `animation-timeline`, `animation-range*`, `animation-composition`), scroll-timeline*, view-timeline*,
  timeline-scope, scroll-behavior, scroll-snap-*, scroll-margin/padding*, overscroll-behavior*, scrollbar-width/color/
  gutter, cursor, caret-color, accent-color, appearance, pointer-events, user-select, touch-action, resize,
  color-scheme, forced-color-adjust, print-color-adjust, view-transition-name/-class, `-webkit-tap-highlight-color`,
  `overlay`, `interactivity`, `dynamic-range-limit`, `caret-animation`, `scroll-marker-group`,
  `scroll-target-group`, `scroll-initial-target`, `-webkit-box-reflect`, plus every property mapped to this package
  by §1.2.
- **Scope**: TransformOperations (computed lists with percentage translations), FilterOperations, BasicShape types,
  TimingFunction (linear(), cubic-bezier, steps, keywords), AnimationList/TransitionList, computed serializations
  (transform computed value is the list; resolved value `matrix()` comes from layout).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-effects-animation/probe.html --probe tests/probes/props-effects-animation/probe.js
  --out tests/probes/props-effects-animation/chrome.json` (parse, serialize, computed and resolved values for every listed property),
  then `ctest --no-tests=error -R '^style_unit$'`: the unit test compares with chrome.json and requires >= 98% exact
  string matches for each of parse/serialize/computed, listing every mismatch in the report. Merges after
  style-cascade (§1.1).

### style-fontfaceset: @font-face loading and the CSS Font Loading API

- **Model** sonnet, high, verifier sonnet, est 3,200.
- **Owns**: `src/style/fonts/**`, `src/style/manifests/font_loading.json`, `src/style/test/font_face_test.cpp`,
  `tests/bindings/fonts/**`.
- **Scope**: docs/design/style.md §8 and ARCHITECTURE.md §11 "@font-face": FontFace (descriptors, status, `load()`,
  `loaded`), FontFaceSet (`document.fonts`, add/delete/clear, iteration, `load`, `check`, `ready`, events),
  `local()`/`url()` sources with format/tech filtering, fetch via loader with CORS for cross-origin, decode via
  FontData, unicode-range splitting, font-display periods on the event loop (invisible fallback through
  `FontList::isLoadingFallback`), descriptor overrides passed to `Font` as `MetricsOverride` (`ascent-override`,
  `descent-override`, `line-gap-override`, `size-adjust`), web-font matching per CSS Fonts 4 §5.2, load-event delay,
  font generation bump and invalidation; FontFace and FontFaceSet are ActiveScriptWrappables while loading;
  implements `fonts::WebFontProvider`.
- **Acceptance**: `ctest --no-tests=error -R '^style_unit$'`; a page using a WOFF2 web font renders with it in html_render (fragment
  widths equal Chrome's within 0.5 px once layout packages land; in this wave: the FontList resolves to the web font).

### shaping-complex: complex script shapers

- **Model** opus, high, verifier opus, est 7,000.
- **Owns**: `src/fonts/shaping/complex/**`, `src/fonts/test/shaping_complex_test.cpp`.
- **Scope**: `complexShaperFor(script)` implementations following the OpenType script development specs and the
  Universal Shaping Engine: Arabic (joining types from UCD, `isol/init/medi/fina`, `rlig`, `calt`, mark reordering,
  Syriac, N'Ko, Mongolian basics), Hebrew (presentation forms fallback), Indic (Devanagari, Bengali, Gurmukhi,
  Gujarati, Oriya, Tamil, Telugu, Kannada, Malayalam: syllable clustering, reph, pre-base matras, half forms, `nukt/
  akhn/rphf/blwf/half/pstf/vatu/cjct/pres/abvs/blws/psts/haln`), USE for other Brahmic and Southeast Asian scripts,
  Khmer, Myanmar, Thai/Lao (sara am decomposition, mark positioning fallback), Hangul (jamo composition, `ljmo/vjmo/
  tjmo`), Tibetan basics; dotted-circle insertion for broken clusters.
- **Acceptance**: `ctest --no-tests=error -R '^fonts_unit$'`; for macOS system fonts (Devanagari Sangam MN, Kohinoor, Geeza Pro, Thonburi,
  Khmer Sangam MN, Myanmar Sangam MN, Apple SD Gothic Neo) probe strings shape to the same widths as Chrome's
  `measureText` within 0.05 px (captured with `chrome_ref.mjs --probe` into `tests/probes/shaping-complex/`) and,
  when `hb-shape` exists on the machine, to the same glyph sequences as HarfBuzz (Chrome's shaper; CoreText dumps are
  never an oracle).

### layout-tree: box tree construction, counters, markers, generated content

- **Model** opus, high, verifier opus, est 6,800.
- **Owns**: `src/layout/{layout_object,layout_view,layout_tree_builder,foreign_layout}.{h,cpp}`, `src/layout/tree/**`,
  `src/layout/counters/**`, `src/layout/test/tree_test.cpp`, `src/layout/CMakeLists.txt`.
- **Scope**: docs/design/layout.md §2-§3: every box-tree rule (display types, display:contents, anonymous blocks,
  block-in-inline items, whitespace-only text suppression, pseudo-elements keyed by `dom::PseudoKey` incl.
  `::first-letter` splitting, `::marker`, nested pseudos and argument pseudos (`::view-transition-*(name)`,
  `::scroll-button()`, `::picker()`), top layer and `::backdrop`, UA shadow trees, foreign factories and the
  `ForeignGeometryProvider` registry in `foreign_layout.h`), the destruction invariant (detaching a LayoutObject
  marks its container chain and clears their result caches), table fixup call site (the fixup itself
  is layout-table's), ruby fixup call site, synchronous detach (`style::LayoutDetachClient`), `setStyle` diff mapping
  to dirty bits, counters and quotes (CSS Lists 3 including `list-item`, reversed lists, `counter-set`, nested scopes,
  `@counter-style` with every predefined style of CSS Counter Styles 3 §6-§7 incl. CJK, Ethiopic numeric and
  `symbols()`), marker text, `content` evaluation (strings, `counter()`/`counters()`, quotes with nesting depth,
  `attr()`, images, alt text).
- **Tests**: tree dumps for markup + styles (hand-built ComputedStyles and, after rebase, real CSS) compared with
  expected box trees; counter/marker text table including every predefined counter style at 1, 7, 49, 3999, -5.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`.
- **Out of scope**: algorithms.

### html-elements-core: HTMLElement, metadata, sections, text-level, tables, obsolete, event handlers

- **Model** sonnet, high, verifier opus, est 6,700. Merges after bindings-dom (§1.1).
- **Owns**: `src/html/elements/{html_element.h,html_element.cpp}`, `src/html/elements/{metadata,sections,text,tables,obsolete}/**`,
  `src/html/event_handlers.{h,cpp}`, `src/html/manifests/html_core.json`, `src/html/test/elements_core_test.cpp`,
  `src/html/CMakeLists.txt`, `tests/bindings/html_core/**`, `tools/gen/attribute_names.txt`.
- **Scope**: every element interface of those areas with all IDL attributes reflected per HTML §2.6.1 (enumerated
  attributes with invalid/missing value defaults, URL reflection, limited-to-only-known values) and behaviours:
  `<html>` (manifest ignored), `<head>`, `<title>` (document.title), `<base>` (document base URL), `<link>` (rel
  tokens, stylesheet loading through the fetcher with media/disabled/alternate/`blocking`, `load`/`error` events,
  render- and script-blocking, `@import` loading for every sheet (pending imports), preload/modulepreload as fetch-only,
  icon ignored), `<meta>` (charset handled by parser, `http-equiv` refresh/content-type/default-style/
  content-security-policy (parsed, CSP not enforced: documented)), `<style>` (sheet creation, media, `blocking`),
  sectioning and grouping elements, `<a>`/`<area>` HTMLHyperlinkElementUtils + rel/relList/download/ping/referrerPolicy,
  text-level elements (`<br>`, `<wbr>`, `<data>`, `<time>`, `<q>`, `<bdi>`/`<bdo>` directionality), `<ol>`/`<ul>`/`<li>`
  reflection, tables DOM API (`HTMLTableElement` caption/tHead/tFoot/tBodies/rows/insertRow/deleteRow/createTHead...,
  sections, rows `insertCell`, `cellIndex`, `rowIndex`, cells `colSpan`/`rowSpan` clamping), presentational hints for
  every legacy attribute (`align`, `bgcolor`, `width`/`height`, `border`, `cellpadding`, `cellspacing`, `valign`,
  `nowrap`, `<font>`, `<body>` link colors and margins, `<hr>`; `<img>` hints belong to html-elements-embedded),
  obsolete elements (`<font>`,
  `<marquee>` DOM + rendering via UA styles (animation not run), `<frameset>`/`<frame>` DOM), event handler content
  attributes and IDL attributes for every global event handler (HTML §8.1.8) including window-reflecting body
  handlers, `HTMLElement.innerText`/`outerText` (layout-dependent algorithm using CSSOM View when layout available;
  textContent fallback for unrendered), `dir=auto` directionality, `lang`, `hidden` (`until-found`), `inert`,
  `autofocus` candidate registration, `accessKey`, `contenteditable` attribute state, `dataset`, `popover` attribute
  state (behaviour in html-interactive-scripting), ARIAMixin reflection (`role`, `ariaLabel`, every `aria*`
  attribute of the IDL, element-reference attributes), `document.cookie` (Document partial; reads and writes
  `loader::CookieJar` through DocumentHost, `"null"`-origin rules for file: as Chrome), manifest bindings for all of
  these; attribute names it needs go in `tools/gen/attribute_names.txt`.
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|bindings_html_core)$'`; the `tests/bindings/html_core` JS
  tests (reflection tables generated from the IDL for every reflected attribute) pass; stylesheets from `<link>`
  apply in html_render on the corpus.

### html-elements-embedded: images, picture, iframe, embed/object, media DOM, canvas element, maps

- **Model** sonnet, high, verifier sonnet, est 6,000.
- **Owns**: `src/html/elements/embedded/**`, `src/html/canvas/**`, `src/html/frame_owner.{h,cpp}`,
  `src/html/manifests/html_embedded.json`, `src/html/test/embedded_test.cpp`, `tests/bindings/embedded/**`.
- **Scope**: `HTMLImageElement` (update the image data algorithm, `srcset`/`sizes`/`<picture>`/`<source>` selection
  with the DSF and media queries, lazy loading `loading=lazy` (eager in headless at settle), `decoding`, `decode()`
  promise, `complete`, `naturalWidth/Height`, `currentSrc`, `load`/`error` events, load-event delay, `Image()`
  factory), `HTMLIFrameElement`/`HTMLFrameElement` (src/srcdoc/name/sandbox tokens/allow/loading through
  `FrameOwnerHost`), `HTMLEmbedElement`/`HTMLObjectElement` (no plugins: fallback content rendering; image types via
  ImageResource), `HTMLMediaElement`/`HTMLVideoElement`/`HTMLAudioElement`/`HTMLSourceElement`/`HTMLTrackElement` DOM
  (attributes, `canPlayType` returns "" for everything, `play()` rejects NotSupportedError, poster loading, readyState
  HAVE_NOTHING, `error` with MEDIA_ERR_SRC_NOT_SUPPORTED as Chrome does for unsupported sources), `HTMLCanvasElement`
  (width/height, `getContext` via the context factory registry, `toDataURL`, `toBlob`, `transferControlToOffscreen`,
  origin-clean), `<map>`/`<area>` image maps (hit regions for paint), `<picture>`, `<svg>`-in-img handled by loader.
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|bindings_embedded)$'`; image pages in the corpus load
  images (intrinsic sizes known) in html_render; `tests/probes/html-elements-embedded/images.js` (for 30 `<img>`/
  `<picture>`/`srcset`/`sizes`/broken/lazy cases: `complete`, `naturalWidth`, `naturalHeight`, `currentSrc`, the
  order of load/error events) captured from Chrome matches our `html_render --probe` output 100% (or listed
  expected failures).

### html-forms-dom: forms, controls, validation, submission

- **Model** sonnet, high, verifier opus, est 8,000. Merges after bindings-dom (§1.1).
- **Owns**: `src/html/elements/forms/**`, `src/html/forms/**`, `src/html/manifests/html_forms.json`,
  `src/html/test/forms_test.cpp`, `tests/bindings/forms/**`.
- **Scope**: HTML §4.10 complete on the DOM side: form owner association (incl. `form` attribute, parser rules),
  `HTMLFormElement` (elements collection, named getter, submit/requestSubmit/reset, `checkValidity`/`reportValidity`,
  submission algorithm producing `html::FormSubmission` for browser navigation, entry list construction
  `constructEntryList` incl. `formdata` event), `HTMLInputElement` all 22 types (value modes, value sanitization,
  `valueAsNumber`/`valueAsDate`, `stepUp/Down`, `min/max/step` rules, `list`, `files` (FileList empty), checkedness
  and radio groups, `indeterminate`, selection APIs `setSelectionRange`/`select`/`setRangeText`, `showPicker` no-op,
  `labels`), `HTMLButtonElement` (type behaviours incl. `command`/`commandfor` invokers), `HTMLSelectElement` (options
  collection, selectedness algorithm, `add`/`remove`, `size`/`multiple`, customizable select DOM), `HTMLOptionElement`,
  `HTMLOptGroupElement`, `HTMLDataListElement`, `HTMLTextAreaElement` (wrap, maxlength, API value vs raw value),
  `HTMLOutputElement`, `HTMLProgressElement`, `HTMLMeterElement`, `HTMLFieldSetElement` (disabled propagation),
  `HTMLLegendElement`, `HTMLLabelElement` (activation), constraint validation API and the validity pseudo-class
  predicates, `ElementInternals` form association for custom elements, UA shadow trees for controls (inner editor,
  placeholder, file button, date/time fields per `input_multiple_fields.css`, range thumb/track, color swatch,
  progress/meter bars) with the pseudo-element names Chrome uses, dirty-value and user-interaction flags for
  `:user-valid`/`:user-invalid`, autofill none. Extra attribute names go in
  `src/html/forms/attribute_names_html-forms-dom.txt` (globbed by gen_element_tables).
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|bindings_forms)$'`; `tests/bindings/forms` (value
  sanitization tables per type, validity tables, submission encodings) pass.
- **Out of scope**: control painting and intrinsic sizes (layout-replaced-forms, paint-replaced-forms), editing
  (browser-editing).

### html-interactive-scripting: details, dialog, popover, script, template, slot

- **Model** opus, high, verifier opus, est 6,500. Merges after bindings-dom and js-script-execution (§1.1).
- **Owns**: `src/html/elements/{interactive,scripting}/**`, `src/html/manifests/html_interactive.json`,
  `src/html/test/interactive_scripting_test.cpp`, `tests/bindings/interactive/**`.
- **Scope**: `<details>`/`<summary>` (toggle task, `name` exclusive accordion, UA shadow with `::details-content`),
  `<dialog>` (show/showModal/close/requestClose, top layer, inert-ness of the rest, `cancel`/`close` events, focus
  steps, `closedby`), popover API (auto/manual/hint, light dismiss, popover stack, `showPopover`/`hidePopover`/
  `togglePopover` with source, beforetoggle/toggle events, top layer, anchor relationship), invokers (`commandfor`),
  `<script>` through `html::ScriptRunner` (`src/html/elements/scripting/script_runner.{h,cpp}`, ARCHITECTURE.md
  §3.10; HTML §4.12.1: prepare the script element, classic/module/importmap/speculationrules(ignored) types,
  `PendingScript`, the list of scripts that execute in order as soon as possible, the as-soon-as-possible set, the
  defer list and the pending parsing-blocking script, `nomodule`, `crossorigin`, `integrity` (verified),
  `referrerpolicy`, `blocking=render`, dynamic insertion, `document.currentScript`, `load`/`error` events, execution
  through ScriptHost's `runClassicScript`/`fetchModuleGraph`/`evaluateModuleScript`/`registerImportMap`),
  CloseWatcher (`requestClose`, cancel/close events, user-activation grouping) used by dialog and popover, `<noscript>` (scripting flag), `<template>` (content DocumentFragment in the template document,
  cloning steps), `<slot>` (HTMLSlotElement: `name`, `assignedNodes`/`assignedElements` with flatten, `assign()`),
  `HTMLDocument`-level APIs owned by html: `document.open/write/writeln/close` glue to the parser,
  `document.designMode`, `document.execCommand` routing to browser editing via a hook.
- **Acceptance**: `ctest --no-tests=error -R '^(html_unit|bindings_interactive)$'`; script ordering tests (inline,
  external async/defer, in-order-asap, modules, import maps) in `tests/bindings/interactive` pass.

### js-script-execution: classic/module scripts, handlers, javascript: URLs

- **Model** opus, high, verifier opus, est 5,500.
- **Owns**: `src/js/script/**`, `src/js/manifests/js_script.json`, `src/js/test/script_test.cpp`, `tests/bindings/scripts/**`.
- **Scope**: docs/design/js.md §7 complete: ScriptHostImpl with the wave-0 ScriptHost API (`runClassicScript` with
  `startLine`, `fetchModuleGraph`, `evaluateModuleScript`, `registerImportMap`); the module map keyed by (URL, type
  attribute) and asynchronous graph fetching through the loader (CORS, MIME checks, integrity) with the
  import/export specifier scanner, the synchronous loader serving from the map and the `fetchSync` fallback for
  unfetched specifiers; import maps (parsing, merging, scopes, integrity, resolution in the normalizer); dynamic
  import, `import.meta`, JSON and CSS module scripts, top-level await; event handler compilation with the exact
  `with`-scope technique of js.md §7 (sloppy mode, line offsets, `onerror` signature, body/frameset handlers on
  Window); the host execution-context stack with `Realm::entry()`/`incumbent()` and the checkpoint at depth 0;
  `javascript:` URL evaluation; `reportError` and `queueMicrotask` (manifest `js_script.json`); uncaught exception
  reporting (ErrorEvent with filename/lineno/colno and muted errors); unhandled rejections
  (`unhandledrejection`/`rejectionhandled`); timeouts via the runtime interrupt.
- **Acceptance**: `ctest --no-tests=error -R '^(js_unit|bindings_scripts)$'`; module graph tests served by
  `tools/http_test_server.py` (routes in `tests/http_routes/js-script-execution.py`) and file: URLs; an inline
  script's error reports its document line; `onclick="submit()"` inside a form calls the form's submit.

### js-intl: en-US ECMA-402 subset

- **Model** opus, high, verifier opus, est 4,500.
- **Owns**: `src/js/intl/**`, `src/js/test/intl_test.cpp`, `tests/bindings/intl/**`.
- **Scope**: QuickJS-ng has no `Intl` (`grep Intl quickjs.c` is empty), so pages and libraries that format numbers
  and dates throw. Install, through the QuickJS C API at realm creation (an installer js-runtime-gc calls when
  present), a locale-data-free en-US / root `Intl`: `NumberFormat` (decimal, percent, currency with ISO symbols for the
  common currencies, compact short/long, unit core, `formatToParts`, rounding and grouping options),
  `DateTimeFormat` (Gregorian, the machine time zone through `localtime_r`, UTC and fixed offsets, `dateStyle`/
  `timeStyle` and component options as Chrome en-US, `formatToParts`, `formatRange`), `PluralRules` (en),
  `Collator` (normalization plus code-point order with case and accent sensitivity options, `numeric`),
  `Segmenter` (grapheme/word/sentence through `unicode/segmentation.h`), `ListFormat`, `RelativeTimeFormat`,
  `Locale`, `DisplayNames` (en), `getCanonicalLocales`, `supportedValuesOf`; and override `Number`, `BigInt`, `Date`,
  `String` and `Array` `toLocale*` methods and `String.prototype.localeCompare` to match Chrome en-US. Other locales
  behave as en-US (documented deviation, ARCHITECTURE.md §19).
- **Acceptance**: `ctest --no-tests=error -R '^(js_unit|bindings_intl)$'`; a 300-case probe (`toLocaleString`,
  `Intl.*` formatting with options) captured with `chrome_ref.mjs --probe` into `tests/probes/js-intl/` matches
  Chrome exactly for >= 97% of cases (mismatches listed).
- **Out of scope**: non-English locale data, non-Gregorian calendars.

### bindings-dom: manifests and custom bindings for the DOM

- **Model** sonnet, high, verifier opus, est 4,000.
- **Owns**: `src/dom/manifests/**`, `src/bindings/custom/dom/**`, `tests/bindings/dom/**`.
- **Scope**: manifests for every interface of `dom.idl`, `uievents.idl`, `pointerevents.idl`, `geometry.idl`,
  `selection-api.idl`, DOM parts of `html.idl` events (including `MessageEvent`, `CloseEvent` and `StorageEvent`,
  which are dom classes), `touch-events.idl` (constructors only), XPath from `dom.idl`, with member mappings to the
  dom C++ classes and the partial-interface ownership of docs/design/js.md §6; custom bindings where needed (EventListener objects with
  `handleEvent`, `Event.composedPath`, `HTMLCollection`/`NodeList` indexed/named properties, `DOMTokenList`,
  `DOMStringMap`, `NamedNodeMap`, `Node.prototype` getters that need the realm). JS tests port the essential WPT
  `dom/` assertions (nodes, events, ranges, traversal, collections, mutation observers, abort, shadow DOM, custom
  elements through the wave-2 `[HTMLConstructor]` support) as `tests/bindings/dom/*.js`, at least 30 files, each
  naming its upstream WPT path and commit.
- **Acceptance**: `ctest --no-tests=error -R '^bindings_dom$'`; all JS tests pass.

### bindings-cssom: manifests and custom bindings for CSSOM

- **Model** sonnet, medium, verifier sonnet, est 2,500.
- **Owns**: `src/css/manifests/**` except `src/css/manifests/typed_om.json`; plus `src/bindings/custom/css/**`,
  `tests/bindings/css/**`.
- **Scope**: manifests for `cssom.idl`, `css-conditional*.idl`, `css-cascade*.idl`, `css-nesting.idl`,
  `css-animations*.idl` rules, `css-fonts*.idl` rules, `css-counter-styles.idl`, `css-properties-values-api.idl`
  (rule part), the `CSS` namespace (`supports`, `escape`, `registerProperty` -> StyleEngine), `CSSStyleProperties`
  generated attributes for every enabled property (camelCase, dashed, `webkit`-cased), `getComputedStyle` declaration
  objects, `document.styleSheets`, `adoptedStyleSheets` (ObservableArray semantics via custom binding).
- **Acceptance**: `ctest --no-tests=error -R '^bindings_css$'`; JS tests for CSSOM mutation and `element.style` round trips.

### webapi-url-encoding-file: URL, URLSearchParams, URLPattern, encoding objects, Blob/File/FileReader, FormData

- **Model** sonnet, medium, verifier sonnet, est 3,300.
- **Owns**: `src/webapi/{url,encoding,file,formdata}/**`, `src/webapi/manifests/{url,encoding,file,formdata}.json`,
  `src/webapi/test/{url,encoding,file,formdata}_test.cpp`, `src/webapi/CMakeLists.txt`, `tests/bindings/webapi_basic/**`.
- **Scope**: docs/design/webapi.md §1 rows url, encoding, file, formdata, with constructors on
  `dom::ExecutionContext&` (Window and workers); `URL.origin` serializes file: URLs as `"file://"` (Chrome);
  `TextEncoder.encodeInto` uses `bufferMode: inPlace`. TextEncoderStream/TextDecoderStream are webapi-streams'.
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_webapi_basic)$'`; JS tests port the WPT url/ (with
  `urltestdata.json` through the JS URL object, >= 99%), encoding/ and FileAPI/ essentials.

### webapi-fetch-xhr: Fetch and XMLHttpRequest

- **Model** sonnet, high, verifier opus, est 5,300. Merges after webapi-streams (§1.1).
- **Owns**: `src/webapi/{fetch,xhr}/**`, `src/webapi/manifests/{fetch,xhr}.json`, `src/webapi/test/{fetch,xhr}_test.cpp`,
  `tests/bindings/fetch/**`.
- **Scope**: docs/design/webapi.md §1 rows fetch and xhr, and §1.1 `BodyBuffer`: `fetch(ExecutionContext&, ...)`,
  Headers/Request/Response, `Response.json()` through `js::ScriptPromiseResolver` + `JS_ParseJSON`, XHR, and
  `navigator.sendBeacon` (keepalive POST); integration with streams (Response.body, Request bodies from
  ReadableStream, `UnderlyingSource` for network bodies); XMLHttpRequest is an ActiveScriptWrappable while in
  flight. Test routes in `tests/http_routes/webapi-fetch-xhr.py`.
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_fetch)$'` against `tools/http_test_server.py` (CORS, redirects,
  credentials, abort, timeouts, sync XHR, response types).

### webapi-streams: Streams and Compression

- **Model** sonnet, high, verifier opus, est 6,500.
- **Owns**: `src/webapi/{streams,compression}/**`, `src/webapi/manifests/{streams,compression}.json`,
  `src/webapi/test/streams_test.cpp`, `tests/bindings/streams/**`, `src/bindings/custom/webapi/streams_*.cpp`.
- **Scope**: docs/design/webapi.md §1 rows streams and compression: the Streams Standard algorithms exactly (queues,
  backpressure, pull/start/cancel promises, readers incl. BYOB and byte streams, tee for both, pipeTo with options and
  abort signals, async iteration, `ReadableStream.from`, transferable streams via structured clone), C++ underlying
  sources and sinks for native producers (`UnderlyingSource`/`UnderlyingSink` of webapi.md §1.1), BYOB reads with
  `bufferMode: transfer`, async iteration through `AsyncIteratorSource`, `TextEncoderStream`/`TextDecoderStream`
  (`streams/text_streams.{h,cpp}`, entries in `streams.json`), Compression/DecompressionStream.
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_streams)$'`; JS tests port the WPT streams/ essentials.

## 7. Wave 4 briefs (layout algorithms, paint, animations, browser core)

Layout packages in this wave measure page fidelity with `tools/run_pages.py --area <area>` after rebasing onto the
packages already merged in the wave; thresholds below are the floors for this wave (wave 6 raises them).

### status-w4: status snapshot after wave 3

- **Model** sonnet, low, verifier sonnet, est 300. **Owns**: `docs/STATUS.md`, and for rule-10 requests only:
  `tools/run_pages.py`, `tools/loc.py`, `tests/framework/**`, `tools/chrome/**`. Scope and acceptance as status-w3 (fixed commit, recorded hash, projection gate, unclaimed-members review,
  queued infrastructure requests).

### layout-block-sizing: block flow, margins, floats, sizing helpers, fragments, geometry mapper

- **Model** opus, xhigh, verifier opus, est 9,500. Merges after layout-inline-breaking and layout-inline-lines (§1.1).
- **Owns**: `src/layout/{geometry,fragment,exclusions,block}/**`,
  `src/layout/{constraint_space,layout_result,layout_input_node,layout_algorithm,length_utils}.{h,cpp}`,
  `src/layout/test/block_test.cpp`, `tests/pages/layout/threshold.txt`.
- **Scope**: docs/design/layout.md §4-§9 and §16: ConstraintSpace/LayoutResult/fragments/builders completeness (every
  builder setter of §5-§6, `offsetInContainerFragment`, `propagateAnchorQuery` and `AnchorQuery` merging by tree order
  and `anchor-scope`, the §6.2 extension data structs that other algorithms fill), dispatch and caching (incl.
  simplified layout and BFC-offset reuse), the `ContainerLayoutHook` call site and child re-enumeration, the
  intrinsic-size protocol, every sizing helper of §8, block flow (§9 complete: margin collapsing incl. quirks and
  `Length::isQuirky()` margins, BFC offset resolution and relayout, floats and `shape-outside`, clearance,
  self-collapsing blocks, `flow-root`, outside markers, `line-clamp`, `text-box-trim`, body/html quirks,
  content-visibility, size containment, baselines, scrollable overflow), out-of-flow candidate propagation to
  `OutOfFlowLayoutPart` (layout-positioned implements the part), orthogonal writing-mode roots, and **ownership of
  the geometry mapper** (layout.md §16: `transformForBox` for every transform-related property, scroll offsets,
  sticky offsets from `StickyData`, anchor scroll adjustments, fixed positioning, child-frame offsets, clipping along
  the containing-block chain). The fieldset/legend algorithm is layout-replaced-forms'.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `python3 tools/run_pages.py --area layout --glob
  'block-*'` and `--glob 'float-*'` and `--glob 'margin-*'`: node pass rate >= 0.95 and layout_pages >= 0.70 (record
  them as `[block-*]`, `[float-*]`, `[margin-*]` sections of `tests/pages/layout/threshold.txt`); geometry mapper unit
  tests for transforms with origins, nested scrollers, sticky and fixed boxes.

### layout-inline-breaking: inline items, white space, offset mapping, line breaker

- **Model** opus, max, verifier opus, est 8,000.
- **Owns**: `src/layout/inline/*.h` except `src/layout/inline/line_info.h`, `src/layout/inline/items/**`,
  `src/layout/test/inline_items_test.cpp`.
- **Scope**: docs/design/layout.md §10 for InlineNode, InlineItemsData (immutable, `RefPtr<const>`; a rebuild makes a
  new object), item segmentation exactly where Blink's InlineItemsBuilder/RunSegmenter split (bidi level, script,
  orientation, emoji presentation; not font fallback), OffsetMapping, ShapeResultView, LineBreaker (filling the full
  `LineInfo`/`InlineItemResult` fields of layout-inline-lines' `line_info.h`):
  CSS Text 3 white-space processing (collapse, preserve, segment break transformation incl. CJK rules, tab handling),
  `text-transform` with offset mapping for length-changing mappings, `-webkit-text-security`, bidi levels with isolation
  and `unicode-bidi` values, itemization and shaping per item with a shape cache, every break rule and wrapping mode
  of §10 (incl. `text-wrap: balance|pretty`, `word-break: auto-phrase` fallback, `overflow-wrap: anywhere` affecting
  min-content), letter/word spacing, reshaping at edges, atomic inline sizing hand-off, float interruption via
  LayoutOpportunity, min/max-content inline sizes.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; line break positions equal Chrome's on the
  `tests/pages/text` corpus, compared through the layout JSON `text` fragment offsets (`python3 tools/run_pages.py
  --area text`, text_rate >= 0.90 measured with whatever line-box code is on main); the final text-rate target is
  layout-inline-lines'.

### layout-inline-lines: line boxes, vertical-align, alignment, bidi reordering

- **Model** opus, xhigh, verifier opus, est 7,200. Merges after layout-inline-breaking (§1.1).
- **Owns**: `src/layout/inline/lines/**`, `src/layout/inline/line_info.h`, `src/layout/test/inline_lines_test.cpp`,
  `tests/pages/text/threshold.txt`.
- **Scope**: docs/design/layout.md §10 for InlineLayoutAlgorithm and `inline/line_info.h` (the full LineInfo and
  InlineItemResult field lists): recording `fragmentRefs()` on every LayoutText and LayoutInline, line-height normal
  enlarged by every font of each text item's `ShapeResult::usedFonts()`, line box construction from LineInfo, inline box
  fragments per line (borders/padding/margins with `box-decoration-break`), strut and line-height computation with
  quirks, every `vertical-align` value, `text-align`/`text-align-last`/`text-justify` with expansion opportunities,
  `text-indent`, `hanging-punctuation`, bidi L1-L2 reordering, `text-overflow: ellipsis`, `initial-letter`,
  `text-combine-upright`, vertical writing modes and `text-orientation`, `::first-line` style application, list marker
  positioning for inside markers, baselines for inline-block and the block container, `-webkit-line-clamp` ellipsis.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/text`: node pass rate >= 0.95, text pass rate >= 0.93,
  layout_pages >= 0.60.

### layout-flex: flexbox and -webkit-box

- **Model** opus, xhigh, verifier opus, est 6,000.
- **Owns**: `src/layout/flex/**`, `src/layout/test/flex_test.cpp`, `tests/pages/flex/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Flex, including Chrome-specific intrinsic sizing and the legacy `-webkit-box`
  behaviours, abspos static positions, anchor-query propagation, fragmentation of flex containers in multicol
  (basic). Merges after layout-block-sizing (§1.1).
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/flex`: node pass rate >= 0.97, layout_pages >= 0.80.

### layout-grid: grid and subgrid

- **Model** opus, xhigh, verifier opus, est 7,000.
- **Owns**: `src/layout/grid/**`, `src/layout/test/grid_test.cpp`, `tests/pages/grid/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Grid complete (placement, track sizing, alignment, subgrid, baselines, abspos,
  intrinsic sizes, auto-repeat, gaps, `grid-template-areas`, fragmentation basics), `GridLayoutData` on fragments
  for resolved `grid-template-*` values, anchor-query propagation. Merges after layout-block-sizing (§1.1).
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/grid`: node pass rate >= 0.97, layout_pages >= 0.80.

### layout-table: tables

- **Model** opus, xhigh, verifier opus, est 6,500. Merges after layout-block-sizing (§1.1).
- **Owns**: `src/layout/table/**`, `src/layout/test/table_test.cpp`, `tests/pages/table/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Table complete, including `table_fixup.cpp` (anonymous table objects, CSS Tables 3
  §3.1), column/colgroup handling, collapsed-border resolution data for paint (`TableFragmentData`), captions,
  baselines, quirks, and the algorithm data cache in `LayoutAlgorithmData`.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/table`: node pass rate >= 0.97, layout_pages >= 0.75.

### layout-positioned: out-of-flow, anchor positioning, relative, sticky

- **Model** opus, high, verifier opus, est 5,500. Merges after layout-block-sizing (§1.1).
- **Owns**: `src/layout/positioned/**`, `src/layout/test/positioned_test.cpp`, `tests/pages/positioned/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Positioned complete, implementing the wave-0 `OutOfFlowLayoutPart`
  declaration (static position, containing blocks incl. inline ones, insets/auto margins, alignment in abspos,
  replaced abspos, fixed against the viewport and transformed ancestors), anchor positioning through `AnchorQuery`
  and `AnchorEvaluator` (`anchor()`, `anchor-size()`, `position-area`, `anchor-scope`, implicit anchors), fallbacks
  with `StyleEngine::styleForPositionTry` per attempt and `position-try-order`, `position-visibility`,
  `AnchorScrollData` for anchors inside scrollers, relative offsets, sticky constraints (`StickyData`) consumed by the
  geometry mapper and paint.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/positioned`: node pass rate >= 0.97.

### layout-replaced-forms: replaced elements and form control layout

- **Model** sonnet, high, verifier sonnet, est 5,500. Merges after layout-block-sizing (§1.1).
- **Owns**: `src/layout/{replaced,forms}/**`, `src/style/ua/mac.css`, `src/layout/test/replaced_forms_test.cpp`,
  `tests/pages/forms/threshold.txt`, `tests/pages/images/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Replaced and Forms: replaced sizing for img/canvas/video/iframe/embed/object
  (natural sizes from ImageResource with density, defaults, `object-fit` concrete size helper), broken image and alt
  text boxes as Chrome, the fieldset/legend algorithm (`forms/fieldset_layout.cpp`), text-field intrinsic width by
  Blink's rule (`size x avgCharWidth` + `maxCharWidth - avgCharWidth` unless `!hasValidAvgCharWidth`), form control
  intrinsic sizes and inner layout over the UA shadow trees with Chrome macOS
  metrics measured from `tests/pages/forms` references (record values and Chrome version in `forms/metrics.h`;
  macOS theme defaults in `src/style/ua/mac.css`).
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/forms` node pass rate >= 0.90; `tests/pages/images` >= 0.97.

### style-animations: CSS animations, transitions, Web Animations, scroll-driven animations

- **Model** opus, high, verifier opus, est 8,200.
- **Owns**: `src/style/animation/**`, `src/style/manifests/web_animations.json`, `src/style/test/animation_test.cpp`,
  `tests/bindings/animations/**`, `src/bindings/custom/style/animation_*.cpp`.
- **Scope**: docs/design/style.md §10 complete: timing model (Web Animations §4: playback, pending tasks, finished
  promises, replacement and `persist`, `commitStyles`), keyframe effects (keyframe processing, computed keyframes,
  composite add/accumulate, iteration composite), CSS Animations 1/2 (animation-* lists, `@keyframes` lookup per tree
  scope, events, `animation-composition`, `animation-timeline`), CSS Transitions 1/2 (before/after-change styles with
  `@starting-style`, `transition-behavior: allow-discrete`, reversing shortening, events), interpolation for every
  animation type, scroll and view timelines through `ScrollTimelineSource` (installed by layout; ranges,
  `timeline-scope`, `animation-range`) with the frame-start snapshot and the post-layout `snapshotScrollTimelines()`
  re-run of ARCHITECTURE.md §8.4 step 11, AnimationEngine integration with recalc and the update-the-rendering step,
  `--freeze-animations` as a DocumentTimeline time scale of 0 (`setTimelineTimeScale`, invisible to
  `animation.playbackRate`), Animation/CSSAnimation/CSSTransition as ActiveScriptWrappables with `Animation.effect`
  held as a `WrapperRef`, `Element.animate`, `getAnimations`, `document.timeline`.
- **Acceptance**: `ctest --no-tests=error -R '^(style_unit|bindings_animations)$'`; JS tests port WPT web-animations
  essentials; `node tools/chrome/chrome_ref.mjs tests/probes/style-animations/probe.html --probe
  tests/probes/style-animations/probe.js --out tests/probes/style-animations/chrome.json` samples computed values of
  transitions and animations at virtual times 0, 250 and 1000 ms (the probe sets `document.timeline` /
  `animation.currentTime` explicitly); the unit test requires >= 98% exact string matches, mismatches listed.

### paint-core: PaintLayer tree, property trees, stacking, display list builder, effects, scroll, raster

- **Model** opus, xhigh, verifier opus, est 8,000. Merges after paint-box-decorations and paint-text (§1.1).
- **Owns**: `src/paint/**` except `src/paint/{box,text,replaced,forms,hit_test}/**` and
  `src/paint/test/{box_test,text_paint_test,replaced_forms_paint_test,hit_test_test}.cpp` (so it owns
  `src/paint/test/paint_core_test.cpp`); plus `tests/pages/css/image_threshold.txt`.
- **Scope**: docs/design/paint.md §2-§3, §5 and §8 complete: the PaintLayer tree (a layer per stacking context,
  positioned box, scroll container and effect box; parent = nearest ancestor layer in layout-tree order; z-order
  lists), the property trees built by `PaintPropertyTreeBuilder` (effects along DOM/layer ancestry, clips and scroll
  translations along the containing-block chain; transforms, scroll, sticky and anchor offsets only from the layout
  geometry mapper's functions), display list items and builder (culling, opacity folding, property-tree state per
  item), `paintDocument`, canvas background propagation, CSS 2.1 Appendix E phases (`PaintPhase`) including floats
  and inline-level pseudo stacking contexts, outlines phase, top layer, effects to `LayerParams` (opacity, filter
  chains incl. `FilterOp::Reference` for `url()` filters, backdrop-filter, blend, isolation, clip-path shapes incl.
  `shape()`, masks, `mask-border`, `-webkit-box-reflect`, legacy `clip: rect()`), 2D transforms as items and
  3D/preserve-3d via layers, `backface-visibility`, scroll container clips and offsets, sticky and fixed
  positioning, child frames, `ForeignPainter` dispatch, `rasterize` with DSF, damage and the LayerParams ->
  LayerOptions conversion.
- **Acceptance**: `ctest --no-tests=error -R '^paint_unit$'` including the review's regression cases (abspos under a
  non-containing-block `opacity`/`filter`/`mix-blend-mode`/`mask`/`clip-path` ancestor is inside the effect; an abspos
  box escapes a non-containing-block `overflow: hidden` clip; a fixed box under a scroller does not scroll);
  `python3 tools/run_pages.py --area css --glob 'stack-*'` (and `opacity-*`, `transform-*`, `zindex-*`): image pass
  (channel tolerance 24, threshold 0.02) >= 0.80, recorded as `[<glob>]` sections of
  `tests/pages/css/image_threshold.txt`, together with the `[bg-*]` and `[border-*]` floors paint-box-decorations
  reports (it merged first).

### paint-box-decorations: backgrounds, borders, border-image, shadows, outlines, column rules

- **Model** sonnet, high, verifier sonnet, est 5,500.
- **Owns**: `src/paint/box/**`, `src/paint/test/box_test.cpp`, `tests/pages/css/threshold.txt`.
- **Scope**: docs/design/paint.md §4 BoxPainter complete with Chrome's geometry for dashed/dotted borders, corner
  joins, radius scaling, `corner-shape` (superellipse, bevel, scoop, notch, squircle) through
  `RoundedRect::toPath`, background positioning/sizing/repeat/space/round, `background-attachment: fixed|local`,
  collapsed table borders from `TableFragmentData`, column rules from `ColumnRuleData`, `box-decoration-break: clone`,
  `mask-border` geometry, focus rings (`outline-style: auto`), box-shadow with the blur rules of paint.md §4.
- **Acceptance**: `ctest --no-tests=error -R '^paint_unit$'`; `python3 tools/run_pages.py --area css --glob 'bg-*'`
  and `--glob 'border-*'`: image pass >= 0.85 (reported; paint-core records the floors in `image_threshold.txt`).

### paint-text: text painting

- **Model** sonnet, high, verifier opus, est 4,000.
- **Owns**: `src/paint/text/**`, `src/paint/test/text_paint_test.cpp`, `tests/pages/text/image_threshold.txt`.
- **Scope**: docs/design/paint.md §4 TextPainter complete on top of gfx-raster-core's exact-coverage glyph masks,
  including transparent text during the font-display block period and the contrast LUT calibration against Chrome on
  `tests/pages/text` (choose the LUT that minimizes mean absolute difference; record it).
- **Acceptance**: `ctest --no-tests=error -R '^paint_unit$'`; `python3 tools/run_pages.py --area text`: image pass
  (channel tolerance 32, threshold 0.03) >= 0.70, recorded in `tests/pages/text/image_threshold.txt`.

### canvas2d: Canvas 2D, OffscreenCanvas, ImageBitmap

- **Model** sonnet, high, verifier opus, est 6,500.
- **Owns**: `src/canvas2d/**`, `tests/pages/canvas/threshold.txt`, `tests/pages/canvas/image_threshold.txt`,
  `tests/bindings/canvas/**`, `src/bindings/custom/canvas2d/**`.
- **Scope**: docs/design/canvas2d.md complete (text through `FontDescription` and `fonts::shapeOptionsFor`, shadows
  with sigma = shadowBlur / 2), manifests for `html.idl` canvas interfaces and ImageBitmap, `createImageBitmap`
  (WindowOrWorkerGlobalScope member owned here per js.md §6).
- **Acceptance**: `ctest --no-tests=error -R '^(canvas2d_unit|bindings_canvas)$'`; JS tests port WPT `html/canvas/element` essentials
  (state, paths, transforms, compositing, gradients, patterns, text metrics, image data); `tests/pages/canvas` image
  pass >= 0.80.

### svg-dom: SVG elements, SVG DOM types, parsing, UA sheet

- **Model** sonnet, high, verifier sonnet, est 6,000.
- **Owns**: `src/svg/{elements,dom_types,parsing}/**`, `src/svg/registration.cpp`, `src/svg/ua/**`, `src/svg/manifests/**`,
  `src/svg/test/svg_dom_test.cpp`, `src/svg/CMakeLists.txt`, `tests/bindings/svg/**`, `src/bindings/custom/svg/**`.
- **Scope**: docs/design/svg.md §2 complete: every element class, presentation attributes mapping (css ParserMode
  SVGAttribute), DOM value types and animated wrappers, `<use>` shadow instance trees, `getBBox`/`getCTM`/
  `getScreenCTM` through the svg layout (stubbed until svg-layout-paint), SVG path data parsing (shared with
  `gfx::Path::parseSvgPathData`), transform lists, `ua/svg.css` (Blink's svg.css transcribed), manifests for `SVG.idl`.
- **Acceptance**: `ctest --no-tests=error -R '^(svg_unit|bindings_svg)$'`.

### props-svg: SVG properties

- **Model** sonnet, medium, verifier sonnet, est 2,300.
- **Owns**: `src/css/properties/svg_parsers.cpp`, `src/style/fields/svg.json`, `src/style/builder/svg_builder.cpp`,
  `src/style/computed/svg_computed.cpp`, `src/style/types/svg.{h,cpp}`, `src/style/test/props_svg_test.cpp`.
- **Properties**: fill, fill-opacity, fill-rule, stroke and longhands (width, opacity, dasharray, dashoffset, linecap,
  linejoin, miterlimit), marker(-start/-mid/-end), paint-order, vector-effect, stop-color/-opacity, flood-color/
  -opacity, lighting-color, clip-rule, mask-type, color-interpolation(-filters), shape-rendering, text-rendering,
  text-anchor, cx, cy, r, rx, ry, x, y, d (geometry properties), plus every property mapped to this package by §1.2
  (`dominant-baseline`, `alignment-baseline` and `baseline-shift` belong to props-fonts-text; `buffered-rendering` is
  disabled unless the Chrome probe lists it).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/props-svg/probe.html --probe
  tests/probes/props-svg/probe.js --out tests/probes/props-svg/chrome.json`, then `ctest --no-tests=error -R
  '^style_unit$'`: >= 98% exact string matches for parse/serialize/computed, mismatches listed.

### browser-core: Page, Frame, Window, lifecycle, rendering steps, headless

- **Model** opus, high, verifier opus, est 7,200.
- **Owns**: `src/browser/{engine,page,frame,window,animation_frame,rendering,media_query_list,navigator,screen,visual_viewport,bar_prop,headless,script_test,view_transition_hooks}.{h,cpp}`,
  `src/browser/manifests/{window,navigator,screen,media_query_list,visual_viewport,bar_prop}.json`,
  `src/browser/test/browser_core_test.cpp`, `src/browser/CMakeLists.txt`, `apps/html_render/**`,
  `tests/bindings/window/**`, `src/bindings/custom/browser/**`.
- **Scope**: docs/design/browser.md §2-§3, §5-§6 complete: lifecycle states and forced updates (incl. PrePaint),
  update-the-rendering steps of ARCHITECTURE.md §8.4 in order (reveal/`pagereveal`, the scroll-timeline snapshot
  re-run, the view-transition hooks, the observer controllers of webapi.md §1.1), RenderingScheduler (headless
  virtual frames, interactive vsync hook), the Page teardown order and the virtual-time pauser, the Page's
  `webapi::StorageNamespace`, Window members (timers through `dom::DOMTimerManager`, rAF, rIC, getComputedStyle,
  matchMedia + MediaQueryList change events, viewport/scroll metrics, `postMessage` through webapi messaging,
  `alert`/`confirm`/`prompt` headless behaviour, named properties via the WindowProperties custom binding hooks,
  `window.open` null, `window.event`, `scheduler.postTask`/`scheduler.yield`, Page Visibility (`visibilityState`
  "visible", `visibilitychange` never fired headless), `performance.memory` with fixed values), the full
  `window.json` manifest (extending the wave-0 seed; atob/btoa and timers from WindowOrWorkerGlobalScope per js.md
  §6), Navigator (userAgent, platform, language(s), hardwareConcurrency, cookieEnabled, onLine, webdriver false,
  `userAgentData` Chrome-like), Screen, VisualViewport, BarProp, the settle rule and `HeadlessRenderer` complete
  (full-page mode, script tests, probes), html_render CLI complete (`--input` keeps exiting 2 until
  browser-input-focus fills `HeadlessRenderer::dispatchInput`). The bootstrap globals of `src/js/bootstrap/` are no
  longer needed for Window members once this lands (they skip defined names).
- **Acceptance**: `ctest --no-tests=error -R '^(browser_unit|bindings_window)$'`; rAF/timer ordering tests with
  virtual time; an ordering test where `setTimeout(check, 3000)` and a 50 ms XHR complete in Chrome's order; the whole
  page corpus renders without crashes or timeouts (`tools/run_pages.py` completes for every area); teardown leaves
  zero live wrappers on every corpus page with scripts.

### browser-navigation: FrameLoader, navigation, history, location, iframes

- **Model** opus, high, verifier opus, est 6,000. Merges after browser-core (§1.1).
- **Owns**: `src/browser/navigation/**`, `src/browser/manifests/{location,history}.json`, `src/browser/test/navigation_test.cpp`,
  `tests/bindings/navigation/**`.
- **Scope**: docs/design/browser.md §4 complete: navigate algorithm (fetch, response handling by MIME type,
  document creation for HTML/XML/SVG/text/image, streaming parse in tasks), initial about:blank and its replacement,
  srcdoc, javascript: URLs, fragment navigation (scroll to fragment, `:target`, `hashchange`), session history with
  `pushState`/`replaceState`/traversal and `popstate`, Location (all members, `ancestorOrigins`), History
  (`scrollRestoration`, state via structured clone), form submission navigation (GET/POST encodings from html forms),
  meta refresh policy, child frames via `html::FrameOwnerHost` (creation, navigation, load event coupling, removal),
  `beforeunload`/`pagehide`/`unload`, TaskGroup cancellation of navigated-away documents, cross-origin access through
  js's `CrossOriginWindowProxy`/`CrossOriginLocation` (every file: iframe is cross-origin; `contentWindow` identity
  changes after the child navigates, as documented), `location.origin` = `"file://"` for file: documents (Chrome),
  entry-realm URL parsing for `location` setters.
- **Acceptance**: `ctest --no-tests=error -R '^(browser_unit|bindings_navigation)$'` against file: pages and the HTTP
  test server (routes in `tests/http_routes/browser-navigation.py`); a cross-origin probe page reproduces Chrome's
  allow/deny list for every WindowProxy and Location property (`tests/probes/browser-navigation/`).

### webapi-messaging-workers: messaging, postMessage, dedicated workers

- **Model** opus, high, verifier opus, est 5,500. Merges after browser-core (§1.1).
- **Owns**: `src/webapi/{messaging,workers}/**`, `src/webapi/manifests/{messaging,workers}.json`,
  `src/webapi/test/{messaging,workers}_test.cpp`, `tests/bindings/workers/**`.
- **Scope**: docs/design/webapi.md §1 rows messaging and workers and §1.1 `MessagePortChannel`: WorkerGlobalScope
  implementing `dom::ExecutionContext` with its own Runtime and Realm on the main thread, its tasks in its own
  `TaskGroup` on the page loop whose microtask runner drains the worker runtime, timers through
  `dom::DOMTimerManager`, `importScripts`, module workers, error propagation, `terminate` (cancels the group),
  transfer through `SerializedScriptValue`; `MessageChannel`/`MessagePort`/`BroadcastChannel` dispatching
  `dom::MessageEvent`; Web Locks (`navigator.locks`, per storage key across windows and workers).
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_workers)$'`.

### webapi-websocket-eventsource: WebSocket and EventSource

- **Model** sonnet, high, verifier sonnet, est 3,500.
- **Owns**: `src/webapi/{websocket,eventsource}/**`, `src/webapi/manifests/{websocket,eventsource}.json`,
  `src/webapi/test/{websocket,eventsource}_test.cpp`, `src/webapi/test/ws_server.py`.
- **Scope**: docs/design/webapi.md §1 rows websocket and eventsource: the in-tree RFC 6455 client (the SDK libcurl
  8.7.1 on this machine has no ws/wss protocol): HTTP/1.1 upgrade handshake (`Sec-WebSocket-Key`/`Accept`,
  subprotocols, extensions refused), framing, client masking, fragmentation, ping/pong, close handshake and codes,
  UTF-8 validation, over a raw connection (libcurl `CURLOPT_CONNECT_ONLY` + `curl_easy_send`/`curl_easy_recv` on the
  network thread, TLS for `wss:`; plain BSD sockets for `ws:` when libcurl is absent); `dom::CloseEvent`;
  EventSource with SSE routes in `tests/http_routes/webapi-websocket-eventsource.py`; `src/webapi/test/ws_server.py`
  (stdlib echo server for the tests). WebSocket and EventSource are ActiveScriptWrappables while open.
- **Acceptance**: `ctest --no-tests=error -R '^webapi_unit$'` with no skips on this machine: echo of text and binary
  messages, fragmented frames, ping/pong, close codes, a server-initiated close, SSE reconnection with `retry` and
  `lastEventId`.

### bindings-html-custom: custom HTML bindings

- **Model** opus, high, verifier opus, est 2,500.
- **Owns**: `src/bindings/custom/html/**`, `tests/bindings/html/**`.
- **Scope**: hand-written bindings the generator cannot express: `HTMLAllCollection` (`document.all` with
  `[[IsHTMLDDA]]` through `JS_SetIsHTMLDDA` and the `WrapperTypeInfo::call` handler), `HTMLFormElement` and
  `HTMLSelectElement` named/indexed specials, `HTMLOptionsCollection` setters (length, indexed assignment), document
  named properties (`[LegacyOverrideBuiltIns]`, with the atom cache and per-document name maps of js.md §5), window
  named properties object (`WindowProperties` exotic class at the head of the global's prototype chain:
  frames by name, elements by id/name, invalidated by the tree version). The `HTMLElement` `[HTMLConstructor]` and the
  legacy factory functions (`Image`, `Option`, `Audio`) are generated by bindings-generator (wave 2) and not
  repeated here.
- **Acceptance**: `ctest --no-tests=error -R '^bindings_html$'`: `typeof document.all === "undefined"`,
  `document.all("id")`, form/select named access, document and window named properties with shadowing rules, and
  identity of named results across GC.

## 8. Wave 5 briefs (fragmentation, geometry APIs, SVG rendering, interaction, remaining APIs)

### status-w5: status snapshot after wave 4

- **Model** sonnet, low, verifier sonnet, est 300. **Owns**: `docs/STATUS.md`, and for rule-10 requests only:
  `tools/run_pages.py`, `tools/loc.py`, `tests/framework/**`, `tools/chrome/**`. Scope and acceptance as status-w3 (fixed commit, recorded hash, projection gate, unclaimed-members review,
  queued infrastructure requests).

### layout-multicol-fragmentation: multicol and block fragmentation

- **Model** opus, high, verifier opus, est 5,000.
- **Owns**: `src/layout/{multicol,fragmentation}/**`, `src/layout/test/multicol_test.cpp`, `tests/pages/multicol/threshold.txt`.
- **Scope**: docs/design/layout.md §11 Multicol/fragmentation: column count/width resolution, column boxes as
  fragmentainers, balancing, `column-fill`, `column-span: all`, nested multicol, break-before/after/inside with appeal
  and avoidance, orphans/widows, monolithic content, out-of-flow in fragmentation, `getClientRects` per fragment
  through the geometry mapper, and `ColumnRuleData` (layout.md §6.2) on multicol fragments for every gap that gets a
  rule; paint-box-decorations (wave 4) paints them.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/multicol` node pass rate >= 0.95.

### layout-cssom-view-json: CSSOM View geometry, scroll areas, resolved values, layout JSON fidelity

- **Model** sonnet, high, verifier opus, est 4,500.
- **Owns**: `src/layout/{cssom_view,layout_json}.{h,cpp}`, `src/layout/scroll/**`, `src/layout/manifests/**`,
  `src/layout/test/cssom_view_test.cpp`, `tests/bindings/cssom_view/**`, `src/bindings/custom/layout/**`.
- **Scope**: docs/design/layout.md §12-§14 complete, using **only** the geometry mapper for positions: every CSSOM
  View member on Element/HTMLElement/Range/Document/Window with Chrome's rounding rules (offset* and client* integer
  semantics, scroll* snapping, transforms in client rects), foreign objects through `ForeignGeometryProvider`,
  ScrollableArea (offset clamping incl. RTL and flipped blocks, scroll origin), `style::ResolvedValueProvider`
  (width/height/margins/paddings/insets/transform matrix serialized with `css::serializeNumber`, grid track sizes
  from `GridLayoutData`), `checkVisibility`, `getBoxQuads`, and layout JSON writer parity with
  `tools/chrome/chrome_ref.mjs` on every corpus page (identical node lists, paths, `pseudo` entries and `frames`;
  text fragments one per `PhysicalTextFragment`).
- **Acceptance**: `ctest --no-tests=error -R '^(layout_unit|bindings_cssom_view)$'`; for every corpus page the node
  list (paths, tags, ids, classes, pseudo types, frame owners) equals the Chrome reference; the text fragment count
  equals Chrome's for >= 95% of text nodes; JS tests port WPT `css/cssom-view` essentials (at least 15 files with
  upstream paths).

### layout-mathml: MathML Core DOM and layout

- **Model** opus, high, verifier opus, est 5,000.
- **Owns**: `src/layout/mathml/**`, `src/html/mathml/**`, `tests/pages/mathml/**`, `src/layout/test/mathml_test.cpp`.
- **Scope**: docs/design/layout.md §11 MathML: MathMLElement attributes (`displaystyle`, `scriptlevel`, `mathvariant`
  via text-transform, `dir`), `mathml.css` UA sheet (`src/html/mathml/ua/mathml.css`, transcribed from Blink), layout of
  every MathML Core element with the OpenType MATH table (STIX Two Math), stretchy operators and the operator
  dictionary, the layout behaviour of `math-depth`, `math-style` and `math-shift` (parsed and computed by
  props-fonts-text), `MathData` (italic correction, accent attachment) on fragments; reference pages with Chrome
  references.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/mathml` node pass rate >= 0.90.

### layout-ruby: ruby layout

- **Model** sonnet, high, verifier opus, est 2,500.
- **Owns**: `src/layout/ruby/**`, `tests/pages/ruby/**`, `src/layout/test/ruby_test.cpp`.
- **Scope**: docs/design/layout.md §11 Ruby with Chrome's current (LayoutNG ruby) behaviour: fixup, column pairing,
  annotation placement, `ruby-position` over/under/inter-character (as shipped), `ruby-align`, line spacing effects.
- **Acceptance**: `ctest --no-tests=error -R '^layout_unit$'`; `tests/pages/ruby` node pass rate >= 0.90.

### style-layout-container-queries: container queries and container units

- **Model** opus, high, verifier opus, est 3,500.
- **Owns**: `src/style/container/**`, `src/layout/container/**`, `tests/pages/container/**`, `src/style/test/container_test.cpp`.
- **Scope**: docs/design/style.md §9 and layout.md §11 "Container queries": the bodies of
  `StyleEngine::recalcStyleForContainer` / `ContainerQueryEvaluator` and `layout::ContainerLayoutHook::run` (both
  declared with their call sites in wave 0): size container queries with interleaved style and layout
  (container-type size/inline-size, names, axes, nested containers, `cq*` units), the children re-enumeration
  invariant, style queries, scroll-state queries (physical bitmasks with logical mapping), invalidation when
  container sizes change, `contain` side effects.
- **Acceptance**: `ctest --no-tests=error -R '^(style_unit|layout_unit)$'`; `tests/pages/container` node pass rate >= 0.95.

### paint-replaced-forms: replaced content and form control painting

- **Model** sonnet, high, verifier sonnet, est 5,000.
- **Owns**: `src/paint/{replaced,forms}/**`, `src/paint/test/replaced_forms_paint_test.cpp`.
- **Scope**: docs/design/paint.md §4 ReplacedPainter and FormControlPainter complete (images with object-fit/position
  and image-rendering, broken image icon, canvas bitmaps, video posters, child frames, every macOS form control in
  every state, accent-color).
- **Acceptance**: `ctest --no-tests=error -R '^paint_unit$'`; `tests/pages/forms` image pass (channel tolerance 24, threshold 0.02) >= 0.70;
  `tests/pages/images` >= 0.90.

### paint-hit-test: hit testing and elementFromPoint

- **Model** sonnet, high, verifier opus, est 3,500.
- **Owns**: `src/paint/hit_test/**`, `src/paint/manifests/**`, `src/paint/test/hit_test_test.cpp`, `tests/bindings/hit_test/**`.
- **Scope**: docs/design/paint.md §7 complete on the PaintLayer tree and property trees (reverse paint order,
  inverse transforms, clips along the containing-block chain, scroll translations, `ForeignPainter::hitTest`), image
  maps (`<area>` shapes), `caretPositionFromPoint` and `document.caretRangeFromPoint` (Chrome, using the even ligature
  split), shadow-DOM retargeting of results for `DocumentOrShadowRoot` callers.
- **Acceptance**: `ctest --no-tests=error -R '^(paint_unit|bindings_hit_test)$'`; `tests/probes/paint-hit-test/
  center.js` (elementFromPoint at the centre of every visible node's box) run on every corpus page with
  `chrome_ref.mjs --probe` and `html_render --probe`: >= 98% of probes agree.

### svg-layout-paint: SVG layout, painting, resources, SVG images

- **Model** opus, high, verifier opus, est 7,000.
- **Owns**: `src/svg/{layout,paint}/**` except `src/svg/layout/text/**`, `src/svg/svg_image.{h,cpp}`,
  `src/svg/test/svg_render_test.cpp`, `tests/pages/svg/threshold.txt`.
- **Scope**: docs/design/svg.md §3-§4 and §7: LayoutSVGRoot sizing in CSS layout, containers, shapes, images,
  foreignObject, nested viewports and `preserveAspectRatio`, use instances, resources (gradients with units/transforms/
  spread/href chains, patterns, clipPath, mask, markers), paint order, non-scaling stroke, `getBBox`/`getCTM`
  implementations, the `paint::ForeignPainter` implementation (paint, hit test, ink overflow), the
  `layout::ForeignGeometryProvider::absoluteQuads` implementation (stroke-free object bounding box mapped through the
  CTM, as Chrome's `getBoundingClientRect`), SVGImage for `<img>`/CSS/`<image>`/canvas.
- **Acceptance**: `ctest --no-tests=error -R '^svg_unit$'`; `tests/pages/svg` image pass >= 0.80 and node pass rate
  >= 0.95 (every `svg:*` node has a box).

### svg-text: SVG text layout

- **Model** opus, high, verifier opus, est 4,200. Merges after svg-layout-paint (§1.1).
- **Owns**: `src/svg/layout/text/**`, `src/svg/test/svg_text_test.cpp`.
- **Scope**: docs/design/svg.md §3 SVG text: SVG 2 text layout algorithm with per-character positioning, rotate,
  textLength/lengthAdjust, text-anchor with bidi chunks, baselines, `textPath`, vertical text, painting through glyph
  runs, `getComputedTextLength`, `getSubStringLength`, `getStartPositionOfChar`, `getExtentOfChar`, `getCharNumAtPosition`,
  and `ForeignGeometryProvider::textQuads` (rects of SVG text runs for Range rects and the layout JSON).
- **Acceptance**: `ctest --no-tests=error -R '^svg_unit$'`; `python3 tools/run_pages.py --area svg --glob 'svgtext-*'`:
  image pass (tolerance 32, threshold 0.03) >= 0.80 and text pass rate >= 0.90.

### svg-filters: SVG filter effects

- **Model** sonnet, high, verifier opus, est 4,200.
- **Owns**: `src/svg/filters/**`, `src/svg/test/svg_filters_test.cpp`.
- **Scope**: docs/design/svg.md §5 complete; the `gfx::BitmapFilter` implementation for `<filter>` elements so CSS
  `filter: url(#id)` and mixed chains (`blur(2px) url(#f) sepia(1)`) run through `FilterOp::Kind::Reference`.
- **Acceptance**: `ctest --no-tests=error -R '^svg_unit$'`; per-primitive tests within channel tolerance 4 of Chrome references.

### svg-smil: SVG animations

- **Model** sonnet, medium, verifier sonnet, est 3,000.
- **Owns**: `src/svg/animation/**`, `src/svg/test/svg_smil_test.cpp`.
- **Scope**: docs/design/svg.md §6 complete, including `--freeze-animations` as `pauseAnimations()` +
  `setCurrentTime(0)` on every SVG root (identical to the Chrome tool).
- **Acceptance**: `node tools/chrome/chrome_ref.mjs tests/probes/svg-smil/probe.html --probe
  tests/probes/svg-smil/probe.js --out tests/probes/svg-smil/chrome.json` (animated attribute and property values at
  `setCurrentTime(0)`, `0.25` and `1`), then `ctest --no-tests=error -R '^svg_unit$'`: >= 98% exact matches,
  mismatches listed.

### browser-input-focus: input events, hover/active, focus

- **Model** opus, high, verifier opus, est 6,000. Merges after paint-hit-test (§1.1).
- **Owns**: `src/browser/{input,focus}/**`, `src/browser/test/input_focus_test.cpp`, `tests/bindings/input/**`.
- **Scope**: docs/design/browser.md §7 EventHandler and FocusController complete (pointer and mouse event sequences,
  click counts, capture, hover/active chains with `:hover` invalidation, wheel, keyboard with key/code tables,
  composition, default actions, label/link/form activation, focus navigation incl. shadow DOM and iframes, autofocus,
  `:focus-visible`, focus fixup, `inert`), `HeadlessRenderer::dispatchInput` in `input/headless_input.cpp` (the
  `--input` JSON format of chrome_ref.mjs, so html_render's `--input` works) and a JS-test hook
  `cpp_html_test.click(x, y)` etc. exposed only in script-test mode, pointer-capture members of Element.
- **Acceptance**: `ctest --no-tests=error -R '^(browser_unit|bindings_input)$'`; for every
  `tests/probes/browser-input-focus/*.events.json`, `chrome_ref.mjs --input X.events.json --probe log.js` and
  `html_render --input X.events.json --probe log.js` produce identical event-sequence logs (target, type, key/code,
  buttons, detail) for >= 95% of the 40 scripted interactions.

### browser-editing: selection, caret, editing commands

- **Model** opus, high, verifier opus, est 6,000. Merges after browser-input-focus (§1.1).
- **Owns**: `src/browser/editing/**`, `src/browser/test/editing_test.cpp`, `tests/bindings/editing/**`.
- **Scope**: docs/design/browser.md §7 Editor complete: caret and selection movement by grapheme/word/line/paragraph
  using layout positions, selection by mouse (with browser-input-focus's hooks), typing and deletion in text controls
  and contenteditable (`beforeinput`/`input` with inputType, `insertText`, `deleteContentBackward/Forward`,
  `insertParagraph`, `insertLineBreak`), `execCommand` subset (insertText, delete, forwardDelete, insertParagraph,
  insertLineBreak, selectAll, bold, italic, underline, createLink, unlink, undo, redo) with an undo stack, in-process
  clipboard (copy/cut/paste events), `Selection.modify`, selection painting data (`::selection`).
- **Acceptance**: `ctest --no-tests=error -R '^(browser_unit|bindings_editing)$'`.

### browser-scrolling: scrolling, snapping, anchoring, scroll events

- **Model** sonnet, high, verifier opus, est 4,000.
- **Owns**: `src/browser/scroll/**`, `src/browser/test/scroll_test.cpp`, `tests/bindings/scroll/**`.
- **Scope**: docs/design/browser.md §7 ScrollManager complete: programmatic scrolling for the viewport and elements,
  smooth scrolling animation (Chrome's curve and duration), `scrollIntoView` alignment options with nested scrollers,
  CSS Scroll Snap 1 (snap types, alignments, stop, re-snapping after layout), scroll anchoring with suppression
  triggers, `scroll`/`scrollend` events, fragment scrolling helper used by navigation, wheel/keyboard scrolling hooks.
- **Acceptance**: `ctest --no-tests=error -R '^(browser_unit|bindings_scroll)$'`.

### browser-interactive-web: interactive window and emscripten target

- **Model** sonnet, high, verifier sonnet, est 4,200.
- **Owns**: `src/browser/{interactive,web}/**`, `apps/html_view/**`, `apps/html_web/**`.
- **Scope**: docs/design/browser.md §8 complete: SDL2 presenter with HiDPI, damage-rect repaint and partial texture
  upload, full input mapping, cursor, clipboard, IME, resize, macOS overlay scrollbars painted in the `Overlay`
  phase honouring `scrollbar-color` and `scrollbar-width`, an address bar-less viewer (`html_view <url>` with
  reload/back/forward keys); emscripten glue, font preloading (`CPP_HTML_WEB_FONTS`), input forwarding, main loop.
- **Acceptance**: `ninja html_view` builds and opening `tests/pages/basic/hello.html` shows the page (smoke test that
  opens, renders one frame to an offscreen surface and quits with `--smoke`); if `emcc` exists, `html_web` builds and
  renders `hello.html` in headless Chrome through the shell page (scripted check), else documented as untested.

### webapi-observers-perf: Intersection/Resize/Performance observers, performance, console, crypto

- **Model** sonnet, high, verifier sonnet, est 5,000.
- **Owns**: `src/webapi/{observers,performance,console,crypto}/**`, `src/webapi/manifests/{observers,performance,console,crypto}.json`,
  `src/webapi/test/{observers,performance,console,crypto}_test.cpp`, `tests/bindings/observers/**`.
- **Scope**: docs/design/webapi.md §1 rows observers, performance, console, crypto and the §1.1 controller and
  `PerformanceTimeline` declarations: `ResizeObserverController` (per-depth gather, shallowest-depth broadcast,
  skipped-observation detection, loop-limit error) and `IntersectionObserverController::updateObservations`,
  invoked from the update-the-rendering steps; geometry only through the layout geometry mapper (with
  `kApplyClips` for intersections); the real `console` namespace (replacing the wave-0 bootstrap console);
  `crypto.getRandomValues` in place (`bufferMode: inPlace`, returns its argument) with an injectable RNG.
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_observers)$'`; `tests/probes/
  webapi-observers-perf/io.js` (IntersectionObserver entries of every element of a scroller-heavy page) agrees with
  Chrome within 1 px for >= 98% of entries; ResizeObserver loop-limit behaviour matches Chrome's error message.

### webapi-storage-idb: Web Storage and IndexedDB

- **Model** sonnet, high, verifier sonnet, est 6,000.
- **Owns**: `src/webapi/{storage,indexeddb}/**`, `src/webapi/manifests/{storage,indexeddb}.json`,
  `src/webapi/test/{storage,indexeddb}_test.cpp`, `tests/bindings/storage/**`.
- **Scope**: docs/design/webapi.md §1 rows storage and indexeddb and §1.1 `StorageArea`/`StorageNamespace`
  (in-memory, owned by `browser::Page`, keyed by `ExecutionContext::storageKey()`: every file: document shares the
  key `"file://"` as Chrome, so `localStorage` works on file pages), StorageEvent (dom) dispatch to other same-key
  windows, `navigator.storage` (estimate, persisted, persist), IDB results resolved with JS values.
- **Acceptance**: `ctest --no-tests=error -R '^(webapi_unit|bindings_storage)$'`; JS tests port WPT IndexedDB
  essentials (transactions, cursors, indexes, key ranges, versionchange); a `tests/bindings/storage/file_page.js` test
  run on a file: page reads back `localStorage` and `indexedDB` data written by another file: page of the same Page.

### webapi-device-stubs: deterministic denial stubs

- **Model** haiku, low, verifier sonnet, est 1,800.
- **Owns**: `src/webapi/stubs/**`, `src/webapi/manifests/stubs.json`, `src/webapi/test/stubs_test.cpp`.
- **Scope**: docs/design/webapi.md §1 row stubs: Permissions, Geolocation, Notification, `navigator.vibrate`,
  `navigator.clipboard` (read rejects, write through the browser clipboard hook), `Element.requestFullscreen` /
  `document.exitFullscreen` / `fullscreenElement` (rejection), `requestPointerLock` (rejection),
  `screen.orientation` (type `landscape-primary`, `lock()` rejects), with the exact behaviours listed.
- **Acceptance**: `ctest --no-tests=error -R '^webapi_unit$'`; `tests/probes/webapi-device-stubs/stubs.js` (each
  API's result or rejection name and message in headless Chrome) matches our output for every listed API.

### css-typed-om-highlight: CSS Typed OM, Highlight API, Properties and Values JS API

- **Model** sonnet, medium, verifier sonnet, est 4,000.
- **Owns**: `src/css/typed_om/**`, `src/style/highlight/**`, `src/css/manifests/typed_om.json`,
  `src/style/manifests/highlight.json`, `tests/bindings/typed_om/**`.
- **Scope**: CSS Typed OM 1 (CSSStyleValue and subclasses, CSSNumericValue math, CSSUnitValue, CSSMathValue family,
  CSSTransformValue and components, CSSKeywordValue, CSSUnparsedValue, `StylePropertyMap(ReadOnly)`,
  `attributeStyleMap`, `computedStyleMap()`, `CSS.px()`... factory functions), CSS Custom Highlight API (`CSS.highlights`
  registry (maplike), `Highlight` (setlike), `::highlight(name)` styles through `dom::PseudoKey` with highlight
  inheritance, painting data handed to paint-text), `CSS.registerProperty` JS binding to the style engine.
- **Acceptance**: `ctest --no-tests=error -R '^bindings_typed_om$'`.

## 9. Wave 6 briefs (fidelity)

Fidelity packages improve Chrome parity on the reference corpus within their owned areas. Each starts by running
`tools/run_pages.py` on its areas, ranks the worst nodes and pages, fixes root causes (with unit tests), adds up to
20 new focused pages per area (with Chrome references) where coverage is thin, and raises its areas' thresholds.
Target for every package: **layout geometry within 1 px of Chrome on tests/pages/<area>/*: node pass rate >= 0.99,
layout_pages >= 0.90**; image pass >= 0.85 (visual areas).

### status-w6: status snapshot after wave 5

- **Model** sonnet, low, verifier sonnet, est 300. **Owns**: `docs/STATUS.md`, and for rule-10 requests only:
  `tools/run_pages.py`, `tools/loc.py`, `tests/framework/**`. Scope and acceptance as status-w3 (fixed commit, recorded hash, projection gate, unclaimed-members review,
  queued infrastructure requests).

### fidelity-text-inline: text, fonts and inline fidelity

- **Model** opus, high, verifier opus, est 2,500.
- **Owns**: `src/fonts/**`, `src/layout/inline/**`, `src/paint/text/**`, `src/layout/test/fidelity_text_test.cpp`,
  `tests/pages/{text,ruby,mathml}/**`.
- **Focus**: line heights and baselines, font metrics and fallback, shaping widths, break positions, justification,
  bidi, vertical text, decorations, text rendering darkness, ruby and MathML pages. **Acceptance**: thresholds above
  on `tests/pages/{text,ruby,mathml}`.

### fidelity-block-positioned: block, float, sizing and positioning fidelity

- **Model** opus, high, verifier opus, est 2,000.
- **Owns**: `src/layout/{block,positioned,fragment,exclusions,tree,counters}/**`, `src/layout/length_utils.{h,cpp}`,
  `src/layout/test/fidelity_block_test.cpp`, `tests/pages/{layout,positioned,container}/**`.
- **Focus**: margins, floats, sizing keywords, aspect-ratio, abspos and anchors, lists and markers, quirks.
  container queries. **Acceptance**: thresholds above on `tests/pages/{layout,positioned,container}`.

### fidelity-flex-grid-table: flex, grid, table and multicol fidelity

- **Model** opus, high, verifier opus, est 2,000.
- **Owns**: `src/layout/{flex,grid,table,multicol}/**`, `src/layout/test/fidelity_flex_grid_table_test.cpp`,
  `tests/pages/{flex,grid,table,multicol}/**`.
- **Focus**: intrinsic sizing, percentage resolution, alignment and baselines, table width distribution and collapsed
  borders, column balancing. **Acceptance**: thresholds above on those areas.

### fidelity-style-css: computed style and CSSOM fidelity

- **Model** sonnet, high, verifier opus, est 2,000.
- **Owns**: `src/css/**`, `src/style/**` except `src/style/view_transition/**` and `src/style/ua/mac.css`,
  `tests/conformance/css_parsing/**`, `tests/pages/js/**`, `tools/chrome/**`.
- **Focus**: getComputedStyle string parity across the corpus `style` arrays (target styleMatch >= 0.99 on every
  area), property serialization, cascade edge cases discovered by fidelity runs, invalidation correctness under
  scripted mutations (pages in `tests/pages/js` re-rendered after each script step), `tests/pages/js` thresholds,
  and reference-tool fixes requested by wave-6 packages. **Acceptance**: corpus-wide styleMatch >= 0.99
  (`style_rate` lines in every area's `threshold.txt` it owns or reports); css-parsing-tests >= 99.5%;
  `tests/pages/js` node pass rate >= 0.97.

### fidelity-paint-visual: painting and visual effects fidelity

- **Model** sonnet, high, verifier opus, est 2,000.
- **Owns**: `src/paint/**` except `src/paint/{text,forms,view_transition}/**`, `src/gfx/**`, `src/svg/paint/**`,
  `tests/pages/{css,svg,canvas,images}/**`.
- **Focus**: AA seams and pixel snapping, gradients, shadows and blur radii, border geometry, filters and blending,
  3D transforms, SVG paint servers, canvas parity. **Acceptance**: image pass >= 0.85 on those areas.

### fidelity-forms: form control fidelity

- **Model** sonnet, high, verifier sonnet, est 2,000.
- **Owns**: `src/layout/forms/**`, `src/paint/forms/**`, `src/html/elements/forms/**`, `src/style/ua/mac.css`,
  `src/layout/test/fidelity_forms_test.cpp`, `tests/pages/forms/**`.
- **Focus**: form control metrics, fonts, states and painting versus Chrome macOS. **Acceptance**: node pass rate
  >= 0.98 and image pass >= 0.80 on `tests/pages/forms`.

### view-transitions: same-document View Transitions

- **Model** opus, high, verifier opus, est 4,000.
- **Owns**: `src/browser/view_transition/**`, `src/paint/view_transition/**`, `src/style/view_transition/**`,
  `src/browser/manifests/view_transition.json`, `src/browser/test/view_transition_test.cpp`, `tests/pages/view_transitions/**`,
  `tests/bindings/view_transitions/**`.
- **Scope**: CSS View Transitions 1 (same-document): `document.startViewTransition` (callback and options with
  types), capture of old state (snapshots of named elements and the root via paint into bitmaps), the
  `::view-transition` pseudo-element tree with UA styles and generated keyframes, `ViewTransition` promises
  (`updateCallbackDone`, `ready`, `finished`), `skipTransition`, `view-transition-name`/`-class`, `:active-view-transition`
  and `:active-view-transition-type()`, rendering suppression during the update callback, animation through
  style-animations, cleanup; integration only through the wave-0 hooks: fill `registerViewTransitions()` in
  `src/browser/view_transition/registration.cpp` to install `ViewTransitionHooks` (`performPendingOperations`,
  `captureState`, `isRenderingSuppressed`), pseudo-elements through `dom::PseudoKey` (`::view-transition-group(name)`
  etc.). Cross-document transitions are out of scope.
- **Acceptance**: `ctest --no-tests=error -R '^bindings_view_transitions$'`; reference pages captured mid-transition with
  `--freeze-animations` match Chrome (image pass >= 0.80).

## 10. Wave 7 briefs (wrap-up)

### corpus-refresh: regenerate and validate references

- **Model** haiku, low, verifier sonnet, est 500.
- **Owns**: `tests/pages/**/*.ref.json`, `tests/pages/**/*.ref.png`, `tests/pages/REFERENCES.md`.
- **Scope**: rerun `chrome_ref.mjs --batch` for every area with the installed Chrome (auto-update was disabled in
  step 0; if the version still changed, say so first); record the Chrome version in
  `tests/pages/REFERENCES.md`; list every page whose reference changed and by how much (`html_compare` of old versus
  new reference); flag nondeterministic pages (two runs differ) in the same file. No engine changes.
- **Acceptance**: all references regenerate deterministically or are listed as flaky.

### final-report: final status

- **Model** haiku, low, verifier sonnet, est 200. Merges after corpus-refresh (§1.1) and measures the refreshed
  references.
- **Owns**: `docs/STATUS.md`.
- **Scope**: as status-w3 (fixed commit, recorded hash), plus a summary table per area (node pass rate, text pass
  rate, layout_pages, image pass, styleMatch), every
  conformance suite, LOC by group against the 1,000,000 budget, and the list of remaining stubs and documented
  deviations collected from package reports.
- **Acceptance**: numbers reproduce when the verifier reruns the commands.
