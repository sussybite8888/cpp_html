# Wave-2 contract change requests: status after w2-followups

All 62 requests in `_tools/wave2_all_ccrs.json` were checked against main. DONE: already true on main (code cited). FIXED: changed by w2-followups inside its owned paths (tests named). DEFERRED: belongs to a named package, or needs files this package does not own.

Other changes in this package:

- `FontData::loadFromFile` memory-maps plain sfnt/ttcf files read-only instead of reading them into the heap (WOFF/WOFF2 are decoded from a read buffer). `fonts_unit` peak footprint on the system-font tests fell from 2.3-2.9 GB to 0.3 GB, and the run from 24 s to 11 s.
- Stale `TEST_SKIP_UNTIL` lines removed where the package merged and the test passes: gfx-raster-core x3 (effects_test, svg_contracts_test, canvas2d_contracts_test), dom-core-shadow-custom x2 (range_test), shaping-ot (shaping_aat_test), css-values (style_engine_test). Remaining skips in the tree (paint_core_test fonts-database, js callback_test js-script-execution, html parser_test html-forms-dom) name packages that have not merged or tests in files this package does not own.
- `Apple Color Emoji` is not part of the byte-corruption sweep: the shaping Face cache keeps each mutated copy of its 190 MB file alive. Futura (morx + GPOS) is swept instead.

| # | From | Status | Notes |
|---|---|---|---|
| 0 | js-runtime-gc | DEFERRED | js-script-execution (wave 3b, src/js/script/**): not owned here; the request is in its notes. |
| 1 | js-runtime-gc | DEFERRED | js-script-execution: ScriptHostImpl::reportException is in src/js/script/. |
| 2 | dom-core-shadow-custom | DEFERRED | js-runtime-gc follow-up / w0-existing (src/js/wrapper.cpp, src/base/ref_counted.h are not owned here). |
| 3 | dom-core-shadow-custom | FIXED | Both TEST_SKIP_UNTIL("dom-core-shadow-custom") lines and the 'Expected failures' comment removed from src/dom/test/range_test.cpp; both tests pass with --run-skipped. |
| 4 | dom-core-shadow-custom | FIXED | Comments in range.cpp/range.h now describe Range::allLiveRanges() (filtered by the boundary nodes' document). Range::nodeWillBeRemoved decides whether the range is affected before computing nodeIndex(node) (range.cpp), so unaffected ranges cost O(1). Test: FollowupsRange.UnaffectedRangesSkipTheIndexComputation. |
| 5 | html-parser | DEFERRED | html-interactive-scripting (src/html/elements/scripting/script_runner.h). |
| 6 | html-parser | DEFERRED | html-interactive-scripting (ScriptRunner completion callback). |
| 7 | html-parser | DEFERRED | html-interactive-scripting (ScriptRunner::started_ is still a linear vector). |
| 8 | html-parser | DONE | node.cpp on main: insertBeforeInternal computes the child index only when Range::allLiveRanges() is non-empty (node.cpp ~589, ~733) and removeChildInternal no longer computes an index (Range::nodeWillBeRemoved does it lazily; FIXED in range.cpp here, see 4). TreeScope::addElementById, the other quadratic part, is request 34. |
| 9 | html-parser | DEFERRED | html-interactive-scripting (real HTMLTemplateElement implementing html::TemplateContentHost). |
| 10 | html-parser | DEFERRED | html-forms-dom, html-interactive-scripting and svg-dom register the parser hooks. |
| 11 | html-parser | DEFERRED | browser-navigation (parentEncoding, isSrcdoc, stop()) and bindings-dom/bindings-html-custom (document.open/write). |
| 12 | dom-observers-traversal | FIXED | Node::isInclusiveAncestorOf is now contains(&other) (node.h). Test: FollowupsNode.IsInclusiveAncestorOf. |
| 13 | dom-observers-traversal | DONE | node.cpp calls Document::forEachNodeIterator -> NodeIterator::nodeWillBeRemoved before unlinking in removeChildInternal (~647) and moveBefore (~721). |
| 14 | dom-observers-traversal | DONE | moveBefore queues the removal record for the old parent (node.cpp ~749) and the insertion record for the new parent; removeChildInternal callers with suppressObservers queue their own record. Transient registrations are created in MutationObserver::queueChildListRecord. |
| 15 | corpus-layout-text | DEFERRED | status-w3 / orchestrator decision (tests/pages/README.md is outside this package's paths). |
| 16 | corpus-layout-text | DEFERRED | layout-ruby (wave 4/5): html_render segfault on <ruby>; a ruby corpus page follows that fix. |
| 17 | dom-event-interfaces | DONE | Event::setInitializedFlag exists (event.h:98) and Document::createEvent calls it (document.cpp). Test: FollowupsEvent.CreatedEventsStartUninitialized. |
| 18 | dom-event-interfaces | DONE | Event::target_ is WrapperRef<EventTarget> (event.h:113). |
| 19 | dom-event-interfaces | FIXED | document.cpp includes dom/events/create_event.h instead of declaring its own prototype. |
| 20 | dom-event-interfaces | DEFERRED | webapi-device-stubs (registerCreateEventInterface for devicemotionevent/deviceorientationevent). |
| 21 | dom-event-interfaces | DEFERRED | bindings-dom (event manifests: optional PointerEvent members, empty JSValueSlot semantics). |
| 22 | bindings-generator | DEFERRED | orchestrator: wave2_packages.json merge_after is a tools/ and WORKPLAN decision; bindings-generator already merged. |
| 23 | bindings-generator | DEFERRED | js-runtime-gc / third_party/quickjs owner: third_party is out of scope for this package. |
| 24 | dom-ranges-selection | DONE | node.cpp (forEachLiveRange over Range::allLiveRanges(), filtered by document) and character_data.cpp already iterate allLiveRanges(); the Range-adopt cases pass (see 3). |
| 25 | dom-ranges-selection | DONE | Node::insertBeforeInternal removes an attached node from its old parent before the range insert fix-up (node.cpp ~583, with the Chrome citation). RangeWpt.MoveWithinParentAdjustsRanges passes without a skip. |
| 26 | dom-ranges-selection | FIXED | Document::getSelection() creates the Selection lazily for a document with a browsing context (host), and returns null without one, per the Selection API (document.h/.cpp); the Selection is released on tearDown and when the document leaves its frame (breaks the Document->Selection->Range->Document cycle). Window::getSelection (src/browser/window.cpp) still returns nullptr: browser-core must forward to Document::getSelection(). Tests: FollowupsSelection.*. |
| 27 | dom-ranges-selection | DEFERRED | browser-editing (Selection::setModifyHook, layout-aware toString). |
| 28 | css-values | DEFERRED | props-fonts-text (src/style/fields/fonts_text.json is theirs; wave 3a). |
| 29 | css-values | FIXED | CSSProperties.RegistryAndLonghandStub now expects nullptr for author-mode 1__qem (parser_test.cpp). |
| 30 | css-values | FIXED | parseLonghandValue rejects __qem outside UA mode (property_parser.cpp). |
| 31 | xml-parser | DEFERRED | html-serializer follow-up: src/html/markup/xml_serializer.cpp is not owned here; it should emit the <?xml ...?> prefix from html::xmlDeclaration(doc). |
| 32 | xml-parser | DEFERRED | html-serializer / fidelity: xml_test.cpp counts the XMLSerializer rows once serializeXML emits the declaration. |
| 33 | xml-parser | DONE | XMLParserParsesADocument is on main (src/html/test/contracts_test.cpp); ownership of contracts_test.cpp files now sits with this package (the listed paths). |
| 34 | xml-parser | FIXED | TreeScope::addElementById: appending in tree order (the parser and clone case) is one comparison with the last entry; other positions use a binary search with a two-sided sibling walk (tree_scope.cpp). Tests: FollowupsTreeScope.*. |
| 35 | xml-parser | DEFERRED | bindings-dom / bindings-html-custom (DOMParser and XMLSerializer manifests). |
| 36 | html-serializer | DEFERRED | bindings-dom (generated code for the markup.json partial members). |
| 37 | html-serializer | DEFERRED | html-interactive-scripting (script element already-started / parser-inserted setters). |
| 38 | html-serializer | DEFERRED | reviewer / bindings-dom: duplicate-claim check of html.idl Document members. |
| 39 | fonts-containers-color | FIXED | FontData installs opentype::installContainerDecoders() on first use (ensureContainerDecoders in font_data.cpp) unless setContainerDecoders was called first. Test: FollowupsContainers.WoffDecodersInstallThemselves. |
| 40 | fonts-containers-color | FIXED | FontData::faceCount returns opentype::woff2FaceCount for 'wOF2' data with the built-in decoder (collections come out as ttcf). Test: FollowupsContainers (geist-collection.woff2). |
| 41 | fonts-containers-color | FIXED | FontData::colorGlyphs() builds ColorGlyphs once (COLR/CPAL, outline callback = FontData::outline, normalizedCoordinates()); hasColorGlyph = colorGlyphs->hasGlyph || bitmapGlyphs->hasGlyph. Tests: FollowupsColor.*. |
| 42 | fonts-containers-color | FIXED | colorLayers -> layersV0, paletteColor -> paletteColor, paintColorGlyph -> ColorGlyphs::paint (palette 0). |
| 43 | fonts-containers-color | FIXED | colorBitmap decodes through BitmapGlyphs::glyph(g, size) (sbix and CBDT/CBLC) and copies scale/offset; the decoded bitmaps are cached per (glyph, size) with a 512-entry bound. Tests: FollowupsColor.SbixAndCbdtBitmaps, AppleColorEmojiSbix. |
| 44 | fonts-containers-color | DONE | style_.isColor already covers sbix, COLR, CBDT and 'SVG ' (opentype/metrics.cpp:260, parseFaceTables). Asserted in FollowupsColor tests. |
| 45 | fonts-containers-color | DEFERRED | style-fontfaceset / fonts-database: font-palette light/dark. FontData::colorGlyphs() now exposes ColorGlyphs and its Cpal::firstPaletteWithType so callers can pass ColorPaintOptions to ColorGlyphs::paint. |
| 46 | fonts-containers-color | DEFERRED | fonts-outlines follow-up, not done: the FreeType lsb shift for COLR outlines only matters when a font's lsb disagrees with glyf xMin; there is no such reference font to measure here, and Chrome on macOS uses CoreText, not FreeType. |
| 47 | shaping-aat | DONE | shaper.h states HarfBuzz's morx rule (lines 42-47). ARCHITECTURE.md section 11 is not owned here: orchestrator should update the sentence. |
| 48 | shaping-aat | DONE | fonts::shape calls shapeWithAAT first and applyAATPositioning after GPOS (shaping/shaper.cpp ~281); ShapingAAT.SfProbeWidthsThroughShape runs without a skip and passes. |
| 49 | shaping-aat | FIXED | applyGposOnAat (aat_shaper.cpp) runs ot::applyLayout on the morx output of morx+GPOS fonts. Tests: ShapingAAT.GposRunsOnMorxOutput (Apple Color Emoji), ScriptCorpusMatchesHbShape now includes Apple Color Emoji, Athelas, Brush Script, Papyrus, Futura and no longer skips GPOS plans: all runs match hb-shape. |
| 50 | shaping-aat | FIXED | FontData::glyphForCodePointWithVariation returns kMissingGlyph when cmap 14 has no entry (default UVS keeps the nominal glyph). Test: Outlines.CmapFormats. |
| 51 | shaping-aat | DONE | contracts_test.cpp on main asserts shapeWithAAT == aat::planFor(...).applyMorx. |
| 52 | shaping-ot | FIXED | TEST_SKIP_UNTIL("shaping-ot") removed from ShapingAAT.SfProbeWidthsThroughShape (shaping_aat_test.cpp); it passes. |
| 53 | shaping-ot | FIXED | positionDefault in aat_shaper.cpp no longer adds 1 px for synthetic bold. Test: ShapingAAT.SyntheticBoldAddsNoAdvance. |
| 54 | shaping-ot | FIXED | See 49. |
| 55 | shaping-ot | FIXED | FontList::choose counts HarfBuzz's space fallback (Zs -> U+0020, U+2011 -> U+2010) as coverage for database faces and loaded fonts (font.cpp). Test: FollowupsFontList.SpaceFallbackCountsAsCoverage. |
| 56 | shaping-ot | DEFERRED | fonts-database follow-up: a platform-advance hook on Font; shape() keeps emulating the measured Apple Color Emoji advances. |
| 57 | shaping-ot | DEFERRED | unicode / tools/gen follow-up (vendor VerticalOrientation.txt, generate both tables). |
| 58 | shaping-ot | DEFERRED | orchestrator: ARCHITECTURE.md section 11 and the WORKPLAN shaping-ot brief text (shaper.h is correct, see 47). |
| 59 | shaping-ot | DEFERRED | canvas2d (wave 4): measureText/fillText through fonts::wordShapingRanges. |
| 60 | shaping-ot | DEFERRED | layout-inline-breaking and props-fonts-text: ShapeOptions/ItemizeOptions wiring from style. |
| 61 | shaping-ot | DEFERRED | status-w4 / fidelity-* owners: the reference_pages thresholds for flex, grid and table need re-measuring. |
