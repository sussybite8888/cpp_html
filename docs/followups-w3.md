# Wave-3 contract change requests: status after w3-followups

All 48 requests of `_tools/notes/status-w4.txt` (S1-S48) and all 60 of `_tools/wave3_lost_ccrs.json` (L1-L60) were checked against `main`. DONE: already true on main (code cited). FIXED: changed by w3-followups inside its owned paths (tests named). DEFERRED: belongs to a named package, needs files this package does not own, or is recorded for `status-w5` with the reason.

Totals (counted from the tables below): 65 FIXED, 14 DONE, 29 DEFERRED. S: 40 FIXED, 3 DONE, 5 DEFERRED. L: 25 FIXED, 11 DONE, 24 DEFERRED.

Other changes in this package:

- Generator (tools/gen/webidl): Trusted Types unions are plain strings; a union alternative with no manifest drops out; `[Reflect]` honours manifest overrides, numeric `[ReflectDefault]`/`[ReflectRange]`/`[ReflectPositive*]`, `Element?` references and plain accessors for interface types; mixin claims for one includer (`"interface"`), `"overrides"` and `"hidden"` manifest keys; generated `@@iterator` for indexed getters; `OptString` and `Ptr` accept the optional-argument converter results.
- Bound members that threw before: HTMLScriptElement src/text/innerText/textContent/blocking, Document.write/writeln/currentScript, HTMLIFrameElement srcdoc/sandbox, relList/sizes/blocking/htmlFor, popoverTargetElement/commandForElement, the ARIA element references, dataset, attachInternals and ElementInternals.setFormValue/setValidity, requestSubmit, select.add, label.control, HTMLObjectElement form/validity, valueAsDate, the 101 Document.on* handlers, TouchEvent, DOMParser.parseFromString, XMLSerializer.serializeToString, input.size.
- Wiring: the popover and command APIs run the html::popover/invoker algorithms; modal dialogs make the rest of the document inert; `<details>` uses a manual-assignment UA root; the loader verifies SRI and shares its cookie jar with `document.cookie`.
- Style: -webkit-box children, overflow clip, lh/rlh, var() in logical shorthands, attr() string and namespaces, inset(), integer and aspect-ratio serialization, `@scope` bodies and relative preludes, scrollbar PseudoIds, the property overrides.
- Chrome parity: the touch handler attributes (`ontouchstart`, `ontouchend`, `ontouchmove`, `ontouchcancel`) are hidden on HTMLElement and on Document (touch-events.idl declares them; desktop Chrome does not), so `'ontouchstart' in document` stays false.
- Tests: `tests/bindings/html_core/followups.js` (21 tests), `tests/bindings/scripts/current-script.{html,js}`, generator tests in `tests/bindings/generator/js/attributes.js`, `FollowupsStyle.*` (style_unit), `Loader.VerifiesIntegrityMetadata`, `FormsDirection.*`, popover, template-slot and other previously skipped JS tests now run. The corpus page tests/pages/basic/link-01.html has its own floors.

## status-w4 requests (S1-S48)

| # | From | Status | Notes |
|---|---|---|---|
| S1 | status-w3 | FIXED | cmake/RunScriptTests.cmake tests the directory prefix with string(FIND) instead of a regex, so checkout paths with + ( ) [ ] work. |
| S2 | status-w3 | FIXED | tools/fetch_test_data.py reads the version from third_party/unicode/VERSION (`ucd_base()`), `latest` only without one. |
| S3 | status-w3 | FIXED | src/base/json.h: `JsonValue::asInt` returns the fallback for NaN and values outside the int range. |
| S4 | status-w3 | FIXED | docs/design/js.md (6.1, section 2, 3, 7), browser.md, css.md, style.md, layout.md, paint.md, svg.md, canvas2d.md and an ARCHITECTURE.md appendix describe the contracts as built; the WORKPLAN rows stay with the orchestrator. |
| S5 | status-w3 | FIXED | Out-of-date skips were removed by w2-followups; the last one in an owned file (html parser_test SelectedContentIsClonedFromTheSelectedOption) and the stale `test_skip_until` JS markers (DOMStringMap, DOMImplementation, document.write, handler getter, relList, popover x2, manual slots, currentScript, TouchEvent, colSpan) are removed. Remaining skips name packages that have not landed (see the list at the end). |
| S6 | status-w3 | DEFERRED | props-fonts-text / the area owners: the flex, grid and table floors live in tests/pages/<area>/ files this package does not own. |
| S7 | js-script-execution | FIXED | src/js/realm.cpp deletes QuickJS's built-in queueMicrotask before the registry installs; src/js/manifests/js_script.json maps `VoidFunction`. JS test: followups.js "queueMicrotask is the generated ... member". |
| S8 | js-script-execution | FIXED | support::eventHandlerToJS returns js::eventHandlerValue(ctx, listener). JS tests: followups.js (`typeof el.onclick` after setAttribute), html_core/elements.js (unskipped). |
| S9 | js-script-execution | FIXED | dom::ModuleSource has `startLine`, set by ScriptRunner::startModuleFetch from the script's position. The consumer (GraphFetch::startInline passing it to compileJavaScriptModule, now 1) is in src/js/script/ (js-script-execution): contract change request. |
| S10 | js-script-execution | DONE | ResourceFetcher::fetchSync loads http(s) through LoaderBackend::loadHttp (src/loader/fetcher.cpp, test http_test.cpp:1241 `fetchSync(req("/hello"))`). |
| S11 | bindings-dom | FIXED | emit.py emits `support::installArrayIterator(realm, proto)` for every interface with an indexed getter and no iterable/maplike/setlike (WebIDL 3.7.9); src/bindings/custom/dom/indexed_iterators.cpp and its call are deleted. JS test: followups.js "@@iterator". |
| S12 | bindings-dom | FIXED | dom::TouchEvent and TouchEventInit are claimed (uievents.json); Chrome has no named getter and no getModifierState on TouchEvent, so the manifest hides `getModifierState` (`t.foo` is undefined, `'foo' in t` is false). JS tests: followups.js TouchEvent, dom/UIEvents.js. |
| S13 | bindings-dom | DONE | Element::isValidShadowHost checks the local name only for the fixed list (Chrome 156 lets a non-HTML-namespace `div` host a shadow root, behaviors.chrome.json shadowHosts.svg), but a custom element name needs the HTML namespace: `createElementNS('urn:other', 'a-b').attachShadow()` throws NotSupportedError. dom/ShadowDOM.js asserts both. |
| S14 | bindings-dom | DONE | signalAbort copies the reason slot to every dependent and materialises the default reason once per source: `AbortSignal.any([s]).reason === s.reason` for aborted and later-aborted sources (followups.js "AbortSignal.any keeps reason identity"). |
| S15 | style-cascade | DEFERRED | css-cssom-conditional parse of a @scope nested in a style rule: RuleSet::withoutParserNesting keeps matching right; the written `& ... :scope` edge needs a dedicated nested-scope parser mode (status-w5). |
| S16 | style-cascade | FIXED | sheet_builder.cpp: a top-level @scope body is a style block; declarations in it become CSSNestedDeclarations styling the scoping root. style_unit FollowupsStyle.ScopeBodiesTakeDeclarationsAndLeadingCombinators. |
| S17 | style-cascade | FIXED | scopeRule(): `<scope-end>` is always relative to the scope root (`@scope (.a) to (> .b)`), a leading combinator in `<scope-start>` is relative to the enclosing @scope root, and a qualified rule directly in a @scope body may start with a combinator (`> .c` is `:scope > .c`). CSSScopeRule and CSSStyleRule keep the written form (`(> .r)`, `> .c`) when serialized. Tests: style_unit FollowupsStyle.ScopeBodiesTakeDeclarationsAndLeadingCombinators, ScopeEndAndBodyRulesTakeLeadingCombinators. |
| S18 | props-box-display | FIXED | style_adjuster.cpp: -webkit-box and -webkit-inline-box no longer blockify children (isFlexOrGridContainer). style_unit FollowupsStyle.WebkitBoxChildrenAreNotBlockifiedButFlexItemsAre. |
| S19 | props-box-display | FIXED | style_adjuster.cpp promotes only `visible` (to auto) beside a scrolling axis; `clip` stays. style_unit FollowupsStyle.OverflowClipStaysClipWhenTheOtherAxisScrolls. |
| S20 | props-box-display / props-backgrounds-borders | DEFERRED | A computed flag for every ShorthandSerializer is a cross-cutting change in src/css/properties/*_parsers.cpp. The shape-guessing serializers now match 1121/1122 shorthand computed rows of the box probe and 2638/2642 of the backgrounds probe; the explicit `border: 0 none red` edge remains (status-w5). |
| S21 | props-box-display | FIXED | CSSRatioValue keeps a math-function operand and prints `calc(<n>)` (css_value.h/.cpp, consume.cpp ratio()); css_unit CSSValues.ConsumersAndQuirks pins `calc(4 / 2)` -> `calc(2) / 1`, `calc(1 + 1) / 2` -> `calc(2) / 2`, `calc(16 / 9)` -> `calc(1.77778) / 1`. |
| S22 | props-box-display | FIXED | CSSNumericValue::cssText prints Unit::Integer in full. style_unit FollowupsStyle.IntegersPrintInFullAndRatiosKeepMathFunctions (z-index 1000000, order 2147483647). The CSSIntegerValue workaround in box stays valid. |
| S23 | props-box-display | DEFERRED | The em/rem/ch/cap bases under `zoom` (1em reports 8px under zoom: 2, Chrome 16px) live in StyleResolverState::setupFontSizes and the font builder (src/style/builder, props-fonts-text); 14 box probe rows remain (status-w5). |
| S24 | props-fonts-text | FIXED | css_property_overrides.json keywords: after-white-space, sideways-right, use-script, no-change, reset-size, -webkit-match-parent, distribute, palette-mix, -webkit-optimize-contrast (backgrounds_computed.cpp now names the infinity keywords by lookup, since the generated enumerators carry numeric suffixes). The grammars take them: `dominant-baseline: use-script \| no-change \| reset-size` and `line-break: after-white-space` (so `-webkit-line-break`). The style field enums (src/style/fields/fonts_text.json EDominantBaseline, ELineBreak) are another package's: until they list these keywords the values parse but compute as `auto` (contract change request). |
| S25 | props-fonts-text | FIXED | Shorthand lists: `font` adds font-language-override, `text-align` is [text-align-all], `white-space` drops white-space-trim and `font-synthesis` drops font-synthesis-position; fonts_text_parsers.cpp no longer emits the two implicit initials. |
| S26 | props-fonts-text | FIXED | ComputedStyleDeclaration::valueFor: the computed `vertical-align` of the initial pair (auto, 0px) is `baseline`, and `text-decoration` omits a currentcolor `text-decoration-color` (`none`, `underline`). Test: style_unit FollowupsStyle.ComputedVerticalAlignAndTextDecorationShorthands. The declaration-block serializers are unchanged, so no cross-cutting ShorthandSerializer flag was needed. |
| S27 | props-fonts-text | FIXED | length_resolution.cpp: lh and rlh call resolveMetrics, so they read the parent's (root's) computed line-height inside font-size and line-height. style_unit FollowupsStyle.LhAndRlhUseTheParentsLineHeightInFontDeclarations. |
| S28 | props-backgrounds-borders | FIXED | cascade.cpp resolvePending compares in physical terms (`logicalToPhysical(v.id, wm) == id`). style_unit FollowupsStyle.VarInAFlowRelativeShorthandSurvivesTheLogicalMapping. |
| S29 | props-backgrounds-borders | FIXED | The keyword `-webkit-optimize-contrast` is in the table. DEFERRED: `-webkit-border-image` as its own property (it would share longhands with border-image, which the registry does not model) and the typed image-rendering enum (src/style/types, props-backgrounds-borders). |
| S30 | props-backgrounds-borders | FIXED | value_grammar.cpp normalizeFunction("inset") flattens the sides before compressing; the effects_parsers.cpp re-parse stays as a harmless second path. style_unit FollowupsStyle.IntegersPrintInFullAndRatiosKeepMathFunctions covers `inset(10px 20px 30px)` and `round`. |
| S31 | props-layout | FIXED | css_property_overrides.json aliases: -webkit-column-break-before/after/inside -> break-before/after/inside. Remaining probe rows differ from Chrome (legacy values): `always` is dropped where Chrome maps it to `column`, and `left`/`right` are accepted where Chrome rejects them; no rendering effect before multicol, so recorded for the multicol owner (props-layout probe rows -webkit-column-break-*). |
| S32 | props-layout | FIXED | cascade.cpp substituteAttr: an unknown `<attr-type>` keyword (the legacy `string` included) is invalid and uses the fallback, else the value is invalid at computed-value time; raw-string of a missing attribute with no fallback is invalid. The attr() URL taint is tracked per token run (TokenSeq::urlTainted), so an author's own `url(a.png) / attr(title)` passes and only a url token or url()/src()/image-set() argument built from attribute text is rejected. style_unit FollowupsStyle.AttrFunctionStringKeywordAndNamespaces, AttrTaintOnlyRejectsUrlsBuiltFromAttributeText. |
| S33 | props-layout | FIXED | attr(ns\|name) is rejected while parsing (property_parser.cpp hasNamespacedAttr: the declaration is dropped, so an earlier `content` stays) and, as a backstop, at substitution (substituteAttr returns false). style_unit FollowupsStyle.AttrFunctionStringKeywordAndNamespaces. |
| S34 | props-effects-animation | FIXED | ComputedStyle::establishesStackingContext tests `!transform().empty()`. style_unit FollowupsStyle.TransformCreatesAStackingContextOnlyWhenItIsNotNone. |
| S35 | props-effects-animation | FIXED | cascade_test.cpp Inheritance test: the floor is `generic > 0` (every remaining generic property is still checked). |
| S36 | html-interactive-scripting | FIXED | HTMLElement::showPopover/hidePopover/togglePopover forward to html::*, popoverOpen() is isPopoverShowing, attributeChanged calls popoverAttributeChanged, removedFrom calls popoverRemovingSteps. traceJS no longer double-reports handlers (already true). JS tests: interactive/popover.js (unskipped, 3 tests). |
| S37 | html-interactive-scripting | FIXED | registration.cpp installs setCommandHandler(&runInvokerCommandSteps) and setDialogCloser (asDialog()->close); button and input activation run runButtonInvokerActivation / runPopoverTargetActivation. html_unit FormsSubmission.DialogMethodAndCommandInvokers. |
| S38 | html-interactive-scripting | FIXED | All three parts: Trusted Types unions collapse (model.py), HTMLScriptElement src/text/innerText/textContent/blocking and Document.write/writeln are bound, `[Reflect]` on DOMTokenList and Element? works, Document.currentScript is bound (the SVGScriptElement alternative drops out). JS tests: followups.js, scripts/current-script.js. |
| S39 | html-interactive-scripting | FIXED | Element::ensureUserAgentShadowRoot(SlotAssignmentMode) (details uses Manual and its slot-state workaround is gone); Element::setInertHook is installed by html with isBlockedByModalDialog. JS test: interactive/template-slot.js manual slot assignment (unskipped), details.js, dialog.js. |
| S40 | html-interactive-scripting | FIXED | html_document_parser.cpp uses ScriptRunner::abandonPendingParsingBlockingScript in detach() and whenAsapScriptsDone for the load-event delay (no 1 ms poll); createContextualFragment unmarks scripts (markup_apis.cpp). |
| S41 | html-interactive-scripting | FIXED | cmake/Generators.cmake lists attribute_names_*.txt two levels below the module too. The generator script (tools/gen/gen_element_tables.py, not owned) still globs one level: contract change request. |
| S42 | html-interactive-scripting | FIXED | src/loader/integrity.{h,cpp} is the one SHA-2 and SRI implementation; ResourceFetcher verifies ResourceRequest::integrity (IntegrityMismatch) on every load and refuses a cache entry that does not match; html delegates to it. loader_unit Loader.VerifiesIntegrityMetadata. js/script/integrity.cpp (js-script-execution) is the remaining duplicate. |
| S43 | html-forms-dom | FIXED | html_embedded.json binds HTMLObjectElement.form and validity. JS test: followups.js "HTMLObjectElement form and validity". |
| S44 | html-forms-dom | DEFERRED | Installing QuickJS libregexp through html::forms::setPatternMatcher needs src/js (js-script-execution / js-runtime-gc). |
| S45 | html-forms-dom | FIXED | src/bindings/custom/dom/date_glue.cpp (JS_NewDate / JS_IsDate over valueAsDateMs / setValueAsDateMs; the setter reads the [[DateValue]] through the intrinsic getTime, so no script runs), manifest `custom`. HTMLInputElement.files (null unless type=file, else an empty FileList) and HTMLMediaElement.srcObject (null; the setter takes null or an object) are custom too and no longer throw. JS tests: followups.js. |
| S46 | html-forms-dom | FIXED | The TEST_SKIP_UNTIL in parser_test.cpp is removed; the test passes. |
| S47 | html-elements-core | FIXED | manifest.py: a mixin partial may carry `"interface": "Document"`; html_core.json maps the 101 Document.on* handlers to documentOn<type>. JS test: followups.js "GlobalEventHandlers on Document". |
| S48 | html-elements-core | FIXED | tests/pages/basic/link-01.html with link-01*.css (@import, alternate, media=print, a media query), hidden, dir=rtl and a table without cellpadding; Chrome 156.0.8078.81 reference. Measured: node 0.542, text 0.444, style 0.970, image pass; its floors are a `[link-*]` section and the older pages keep theirs under `[[!l]*]`, so the wave-0 layout numbers stay out of the area-wide ones. |

## Recovered wave-3 requests (L1-L60)

| # | From | Status | Notes |
|---|---|---|---|
| L1 | w2-followups | DONE | ARCHITECTURE.md section 11 already says morx applies whenever the font has it in horizontal text and in vertical text only without GSUB, and `vert` only. The WORKPLAN shaping-ot brief text is outside this package (orchestrator). |
| L2 | w2-followups | DEFERRED | browser-core (Window::getSelection). |
| L3 | w2-followups | FIXED | serializeXML emits the `<?xml ...?>` declaration of a parsed Document (Blink AppendXMLDeclaration); XMLSerializer.serializeToString is bound. JS test: followups.js "DOMParser.parseFromString and XMLSerializer.serializeToString". |
| L4 | w2-followups | DEFERRED | style-fontfaceset / fonts-database (font-palette light and dark). |
| L5 | w2-followups | DEFERRED | base owners (a mapped SharedBuffer). |
| L6 | w2-followups | DONE | The note itself concludes no change is needed (fonts_unit peaks at 0.3 GB with the mmap change). |
| L7 | bindings-dom | FIXED | Same as status-w4 12. |
| L8 | bindings-dom | DEFERRED | dom-core-shadow-custom follow-up: the bindings keep a ref-counted handle for DOMImplementation, which behaves correctly; making the class ref-counted touches ScriptWrappable ownership in base (status-w5). |
| L9 | bindings-dom | FIXED | `Node::replaceWith()` with no arguments, `DOMTokenList::replace` and attachShadow are right on main (the glue, dom/ChildNode-before-after-replaceWith-remove.js, Element-classlist.js, and the Chrome-parity decision of status-w4 13). DEFERRED: `UIEvent::Init::sourceCapabilities` (InputDeviceCapabilities has no consumer). |
| L10 | bindings-dom | DEFERRED | js-runtime-gc follow-up (gc.cpp slot release, custom_element.h value(), markup.json) are in src/js, not owned here. |
| L11 | bindings-dom | DEFERRED | (a) DONE: createMutationObserver wraps the callback so `this` is the observer (dom_glue.cpp ObserverThisCallback; dom/MutationObserver.js). (b) a dictionary member skip, (c) FrozenArray caching without SameObject, (d) JSValueSlot in support::valueToJS and (e) a free-function named getter have no user on a real page; hand-written glue serves them (status-w5). |
| L12 | bindings-dom | DEFERRED | browser-core / tests/bindings/harness.js (not owned). |
| L13 | bindings-dom | FIXED | The `html-elements-core` skips in DOMImplementation.js and DOMStringMap.js are gone (they pass); CustomElements.js and forms/element_internals.js now name browser-core, because `window.customElements` is null until a Window installs a registry. GlobalEventHandlers on Document (pointer, touch, selection, animation, transition) are claimed. Window.event, Window.getSelection and pointer capture stay with browser-core and browser-input-focus. |
| L14 | html-elements-embedded | DONE | html_embedded.json binds Document-typed members; the WORKPLAN merge order is recorded in docs/ORCHESTRATION.md (commit 9650206). |
| L15 | html-elements-embedded | DONE | One definition of HTMLFrameElement and HTMLAreaElement exists on main (html/elements/embedded/); the full build links. |
| L16 | html-elements-embedded | DEFERRED | browser-navigation (Frame::didFireLoadEvent). |
| L17 | html-elements-embedded | DEFERRED | browser-navigation (FrameOwnerHost hooks, sandbox flags). |
| L18 | html-elements-embedded | FIXED | `[Reflect]` on DOMTokenList is a plain accessor; HTMLIFrameElement.sandbox and HTMLAreaElement.relList are bound. JS test: followups.js "DOMTokenList [Reflect] attributes". |
| L19 | html-elements-embedded | DEFERRED | canvas2d / bindings-html-custom (getContext, toBlob, transferControlToOffscreen). |
| L20 | html-elements-embedded | FIXED | HTMLIFrameElement.srcdoc is bound (Trusted Types union collapse). JS test: followups.js "HTMLIFrameElement srcdoc and sandbox". |
| L21 | html-elements-embedded | FIXED | Same as status-w4 43. |
| L22 | html-elements-embedded | DEFERRED | layout-replaced-forms / paint-replaced-forms. |
| L23 | html-elements-embedded | DEFERRED | browser-core. |
| L24 | 1 | DONE | Same as L14. |
| L25 | 2 | DEFERRED | WORKPLAN.md section 1.1 is not owned by this package (orchestrator); the order is in docs/ORCHESTRATION.md. |
| L26 | style-cascade | DONE | style_sheet_collection.cpp reads html::sheetOwnerState (line 89), so `<link rel=stylesheet>` applies in tree order; tests/pages/basic/link-01 renders pixel-identical to Chrome. Presentational hints and `:link` are in html-elements-core. |
| L27 | style-cascade | FIXED | dom::PseudoId has WebkitScrollbar, WebkitScrollbarThumb, -Track, -TrackPiece, -Button, -Corner, WebkitResizer and SearchText; style_resolver.cpp maps them to css::PseudoElement. Parsing the names in getComputedStyle(el, "::-webkit-scrollbar") is bindings-cssom / browser-core. |
| L28 | style-cascade | DONE | props-fonts-text merged: the font and white-space shorthands parse (style_unit PropsFontsText probe >= 99%), the remaining edges are in its report. |
| L29 | style-cascade | DONE | props-box-display merged (style_unit PropsBox probe: parse 99.95%, serialize 99.95%, computed 99.24%); the zoom rows are status-w4 23. |
| L30 | style-cascade | DEFERRED | props-backgrounds-borders merged except style::setStyleImageFactory (browser-core installs the real image loader). |
| L31 | style-cascade | DONE | props-layout merged (style_unit PropsLayout tests). |
| L32 | style-cascade | DEFERRED | style-selectors-invalidation (running in the same part). |
| L33 | style-cascade | DEFERRED | layout-block-sizing. |
| L34 | style-cascade | DEFERRED | paint-text and paint-core. |
| L35 | html-elements-core | DONE | Same as L26 (style_sheet_collection.cpp:89). |
| L36 | html-elements-core | FIXED | Generator: manifest get/set/impl beat [Reflect]; [ReflectDefault], [ReflectRange], [ReflectPositive], [ReflectPositiveWithFallback] are generated (support::reflectGetNumber/SetNumber); reflected interface types are plain accessors; the unsigned setter stores the default above 2147483647. tests/bindings/generator/js/attributes.js "numeric reflection ..." and followups.js. |
| L37 | html-elements-core | FIXED | Same as status-w4 8. |
| L38 | html-elements-core | FIXED | nodes.json gives DOMStringMap `dom/collections.h` and `web::dom::DOMStringMap`; HTMLElement.dataset is bound. JS test: followups.js "dataset and attachInternals", dom/DOMStringMap.js (unskipped). |
| L39 | html-elements-core | FIXED | ElementInternals.setFormValue and setValidity and HTMLElement.attachInternals are bound; textarea and the text-like inputs override autoDirectionalityControlValue (html_unit FormsDirection.AutoDirectionalityReadsTheControlValue); HTMLFormControlElement::insertedInto already calls HTMLElement::insertedInto first. The form-associated JS tests wait for browser-core's registry. |
| L40 | html-elements-core | FIXED | Document-level GlobalEventHandlers are bound (status-w4 47). DEFERRED: Window's on<event> accessors over html::windowEventHandlers (browser-core). |
| L41 | html-elements-core | DEFERRED | bindings-cssom (LinkStyle.sheet). |
| L42 | html-elements-core | FIXED | HTMLCollection::setReorder; table.rows orders thead, body and direct tr rows, then tfoot. JS test: followups.js "table.rows is ordered ...". |
| L43 | html-elements-core | DEFERRED | layout / style owner: HTMLElement::setInnerTextProvider needs rendered-text collection over computed style. |
| L44 | html-elements-core | FIXED | manifest `"hidden": true` removes HTMLElement.headingOffset, headingReset and accessKeyLabel (html_core.json). JS test: reflection.js "members Chrome does not ship are hidden". |
| L45 | html-elements-core | DEFERRED | html-elements-embedded follow-up (sharing the anchor URL decomposition is a refactor without behaviour change). |
| L46 | html-forms-dom | DONE | The generator carries the base indexed and named getters into derived interfaces (inherit_specials): form.elements[0], select.options[0] work (forms JS tests). |
| L47 | html-forms-dom | FIXED | Same as L18 plus Element? reflection for popoverTargetElement and commandForElement (aria_reflection storage, cleared on attribute change). JS test: followups.js "popoverTargetElement and commandForElement reflect elements". |
| L48 | html-forms-dom | FIXED | Absent size reads 20 and setting 0 throws IndexSizeError (HTMLInputElement::size via manifest get/set); ReflectDefault and ReflectPositiveWithFallback are generated. |
| L49 | html-forms-dom | FIXED | requestSubmit, label.control, select.add and options.add (index form), ElementInternals.setValidity are bound; HTMLElement is claimed; click() already returns early for disabled controls. JS test: followups.js "requestSubmit, select.add ...". |
| L50 | html-forms-dom | FIXED | The popoverTargetElement entries left `unimplemented`; setDialogCloser and setCommandHandler are installed (registration.cpp). |
| L51 | html-forms-dom | DEFERRED | webapi-url-encoding-file (FormData bridge, FileList). |
| L52 | html-forms-dom | DEFERRED | browser-navigation / browser-core (FormSubmitHost, input layer calls). |
| L53 | html-forms-dom | DEFERRED | style-selectors-invalidation (matchesFormPseudo). |
| L54 | html-forms-dom | FIXED | Same as status-w4 43. |
| L55 | html-forms-dom | FIXED | Same as status-w4 45. |
| L56 | html-forms-dom | FIXED | Same as status-w4 46. |
| L57 | html-forms-dom | DEFERRED | js (libregexp pattern matcher). |
| L58 | html-elements-core | FIXED | Same as status-w4 47. |
| L59 | html-elements-core | FIXED | ResourceFetcher::loadWithOwnCookies installs an HttpContext whose jar is the fetcher's, so Set-Cookie responses and document.cookie share one jar. |
| L60 | html-elements-core | FIXED | Same as status-w4 48. |

## Still skipped (named owners)

- `window.customElements` is null until browser-core installs a registry per Window: CustomElements.js (autonomous construction) and forms/element_internals.js (two tests).
- webapi-url-encoding-file: forms/submission.js (FormData and the formdata event).
- style-selectors-invalidation: dom/Node-namespaces.js (matches, closest, querySelector), `StyleSheets.ShadowTreeScopesAndContexts`.
- props-effects-animation: dom/Geometry.js (DOMMatrix from a transform string).
- fonts-database: `PaintDocument.TextGlyphRuns` when no system font resolves.
- js-runtime-gc: generator test "legacy platform object [[OwnPropertyKeys]] order".

## Contract change requests (for the next status package)

- tools/gen/gen_element_tables.py (not owned): glob `src/*/*/*/attribute_names_*.txt` as cmake/Generators.cmake now does.
- src/js/script/module_loader.cpp (js-script-execution): pass `dom::ModuleSource::startLine` to `compileJavaScriptModule` for inline modules; delete src/js/script/integrity.cpp in favour of loader/integrity.h.
- tests/bindings/harness.js (browser-core): a handled-error escape hatch for `window.onerror`.
- WORKPLAN.md: the `html-elements-embedded | 3 | bindings-dom` row of section 1.1; the shaping-ot brief's `vert/vrt2` text.
- browser-core: install a CustomElementRegistry per Window; accept the new PseudoIds in getComputedStyle(el, pseudo).

