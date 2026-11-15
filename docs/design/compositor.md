# Compositor: scrolling off the engine thread (html_view)

How the interactive window scrolls the way Chrome does without a GPU: the page is recorded beyond the viewport, split into
composited layers, rasterized in tiles that are kept, and drawn by a compositor on its own thread that applies wheel scrolls
itself. Code: `src/browser/compositor/` (`Compositor` on the UI thread, `LayerTreeHost` on the engine thread, the commit
types), `src/paint/compositing.{h,cpp}` (segmented recording), `src/browser/interactive/` (`InteractiveWindow`, the engine
side; `ThreadedWindow`, the UI thread and the engine thread; the presenters). Headless `html_render` never composites.

## 1. Threads

| Thread | Runs | Owns |
|---|---|---|
| UI / compositor (the process main thread: SDL's window, event pump and renderer must stay there on macOS) | SDL events, wheel routing, impl-side scrolling and its smooth-scroll animation, tile textures, sticky and scrollbar positions, drawing and presenting at vsync | the `Presenter`, the `Compositor` |
| Engine (64 MB stack, ARCHITECTURE.md §2.4) | the Page: event loop, DOM, style, layout, JS, paint, layerization, **raster** of tiles and patches, the address strip | the `InteractiveWindow`, `LayerTreeHost`, every cpp_canvas surface |
| Network, decode workers | unchanged (ARCHITECTURE.md §16) | |

cpp_canvas is drawn from exactly one thread, the engine thread: it is single-threaded per process (process-global glyph
cache and band pool), and the engine itself draws with it outside raster (canvas 2D from script, `shape-outside` images in
layout, SVG images). So raster runs between engine tasks, in idle time for raster-ahead, and the compositor never draws: it
copies textures. Chrome's raster workers are therefore missing here; while a script runs, no new tiles appear, and the
compositor shows the tiles it has and the page background where it has none (checkerboarding).

`html_view --smoke`, the unit tests and `InteractiveWindow` used directly run both sides on one thread (Chrome's
`SingleThreadProxy`): a frame commits and draws synchronously.

## 2. What crosses between them

Engine to compositor, in order on one queue (`compositor_frame.h`):
- **Commit** after each rendering update: the layer list (kind, bounds, sticky constraints copied by value, scrollbar
  track), the root scroller's offset/range and the newest ScrollSync applied, the regions where wheels must go to the engine,
  rasterized tiles and tile evictions, the **patches** (below), or, when the page cannot be layered, the reason and the
  damaged rectangles of the flat page texture (the view-perf damage path). Pixels are copied out of cpp_canvas; nothing
  in a commit points into the engine.
- Tiles-only commits from raster-ahead; window requests (title, cursor, clipboard, IME rectangle, mouse capture).

Compositor to engine: every SDL event except wheels the compositor scrolled; for those, a non-cancelable wheel event to
dispatch (passive listeners still see it) and a **ScrollSync** (an offset delta with an id).

## 3. Layers (Blink's PaintArtifactCompositor, reduced)

The main frame is painted with the viewport's scroll translation at zero (`Frame::setCompositing`), so the scrolling contents
are recorded in document space and stay valid at every offset. `DisplayListBuilder` cuts the list where the **segment key**
of the items changes at the root scope (`SegmentClassifier`): what their transform node moves with (the viewport scroll
translation, a sticky translation whose scroll container is the viewport, nothing), the viewport's scrollbar. Each segment is
a layer, in paint order: the bottom one (the scrolling contents, with the canvas background) is opaque, the others are drawn
over it with alpha. Sticky offsets are computed on the compositor from the copied constraints, as cc does
(`StickyConstraints::computeOffset`), and the scrollbar thumb is moved along its track. A clip around a layer's content that
moves with an outer space (Wikipedia's sticky sidebars sit in tall columns that clip) is not recorded: when it and the clips
above it are rectangles of one space, they are the layer's clip, applied when the compositor draws it (cc's clip node). A
later segment that scrolls joins the bottom layer when nothing painted between them can overlap it at any scroll offset
(Blink's overlap testing: fixed content may be anywhere along the scroll, sticky content anywhere its containing block lets it
go, within its layer clip); Wikipedia paints its article column after the sticky sidebars beside it.

**Recording beyond the viewport** (CullRectUpdater): content that scrolls is culled to an interest rect, the viewport expanded
by 4000 CSS px each way (clamped to the scrollable extent, on whole tiles), chosen after layout; viewport-fixed content to the
viewport; sticky content is not culled (it travels). The frame records again when the viewport comes within 1000 px of the
interest rect's edge. Measured cost of the larger recording: Wikipedia hover paint 3.8 -> 4.7 ms (253 -> 831 items), most of a
paint being the walk itself.

**Main-thread scrolling reasons** (the page is then flat: drawn as one texture by the old damage path, wheels go to the
engine, the bench prints the reason): mix-blend-mode in the root stacking context (the root group isolates across layers),
`background-attachment: fixed`, an effect group holding content that scrolls differently, a clip from another space that
is not a plain rectangle, more than 32 layers, a fractional device scale factor; wheels alone go to the engine when the root
snaps (CSS Scroll Snap 1: the engine chooses where the scroll ends). A group at opacity 0 is never recorded (it
shows nothing, a backdrop filter included, Filter Effects 2 §3). **Deviation:** a layer above the bottom one whose top-level
group reads what is below it (a backdrop filter, a blend mode: apple.com's navigation bar) is drawn from the patches, the
engine's full repaint of its area at the committed offset, moved with the layer; Chrome computes the backdrop on the
compositor, ours cannot read the pixels below a texture. While the compositor scrolls ahead of the engine, what such a layer
shows through lags by the frames the engine is behind; once settled it is exact. Per wheel, the compositor also sends the wheel to the engine over a non-passive wheel listener
(DOM §2.6 default passive: window, document, `<html>` and `<body>` listeners are passive unless they opt out), over an iframe
or over an overflow scroller the user can move along the wheel's axis (overflow auto or scroll with room to move; they are
not composited here; overflow hidden and clip take no wheel, and along an axis it cannot move in, the wheel chains to the root,
which the compositor scrolls, as cc chains on the impl thread), and with Control,
Command or Shift held. The bench prints how many wheels went to the engine and the last reason.

**Exactness.** Layers are composited with alpha blending, which is not bit-identical to drawing everything into one surface.
So every commit also carries **patches**: a full repaint of the page at the committed offset, over the union of the layers
above the bottom one. While the compositor's offset equals the committed one (the scroll has settled and the engine has
caught up), it draws the bottom layer's tiles and the patches instead of those layers: the settled frame is exactly a full
repaint. The patches are kept while the offset, the layers above the bottom one and what they show stay the same and the
bottom layer changes only away from them (a hover in the article under a sticky header): a commit then says so instead of
repainting them. Tiles themselves are exact: a scroll moves them by whole device px (whole CSS px offsets at DSF 1 or 2), raster is
translation-invariant at whole device px, and a tile is rasterized with the neighbourhood a backdrop filter reads. Translation
invariance is gfx's (`RasterOptions::translationInvariant`, set for every raster of html_view and off for headless output):
paths, rounded-rect rings and resampled images are rasterized relative to their own whole device pixel and coverage is
accumulated relative to the mask in double, so a shape a tile draws 117 px lower gives the same pixels (float device
coordinates of different magnitudes round differently: GitHub's large rounded cards and apple.com's photos were one level off
along their edges). How a path is rasterized does not depend on how much of it the canvas shows: the rasteriser is chosen by
the whole shape's area, and a large solid path or a stroke is drawn by cpp_canvas into 512x256 cells anchored at the shape's
own whole device pixel, then filled as coverage (a 256-row tile and the viewport chose different rasterisers for GitHub's
cards). A layer that reads its backdrop is patched whole, in one canvas (a backdrop filter reads
around each pixel within its element); the other layers' ink is patched outside it.

## 4. Tiles

Tiles are 256 device px tall and as wide as the viewport (cc's GPU-raster tile shape; one display-list walk per 256 rows),
keyed by layer and grid position in the layer's space. The commit rasterizes the tiles visible at the committed offset and
where the compositor is now, and every tile of the layers above the bottom one; raster-ahead rasterizes the rest of the
interest rect between tasks, nearest the viewport first, ahead of the scroll direction first (cc's TilePriority). Smoothness
first: before each rendering update the engine rasterizes, for up to 8 ms, the missing tiles within a viewport ahead of the
compositor's offset and half a viewport behind it (cc's NOW and SOON bins) and sends them at once, so an animating page, which
never leaves the engine idle, does not starve them. Tile
memory is capped at 128 MB (about 48 tiles of a 2560 px wide viewport, 3000 CSS px of page); past that the farthest tile is
evicted. Invalidation is the view-perf display-list diff per layer: the changed rectangles of a held tile (up to 32, merged to 4) are
rasterized again and uploaded into its texture (cc's partial raster); a tile far from the viewport with much changed is
dropped instead. When the diff needs more edits than one edit script takes (a recording of a larger interest rect brings
hundreds of items in at its edges), it anchors on the items found once on each side (patience diff) and aligns the gaps
between them, so only what came, went or changed is invalidated. A
tile is rasterized with the neighbourhood a backdrop filter reads. A layer above the bottom one has tiles only where it draws
(its ink, kept per tile from the damage walk), and its patches cover only that ink: a sparse layer over a long page costs
what it draws. The compositor redraws only what changed when the
presenter keeps its frame (the offscreen one; SDL redraws whole frames, cheap on the GPU).

## 5. Scroll offsets and the event loop

The compositor owns the root scroller's offset while it scrolls. A wheel with no main-thread reason moves it (precise deltas
at once, notches through the same `ScrollOffsetAnimation` the engine uses), the frame is drawn at the next vsync, and the
delta goes to the engine as a ScrollSync. At the start of its next rendering update the engine applies every pending sync
(`ScrollManager::scrollFromCompositor`, a user scroll: running animations stop and `scroll` is queued), so the `scroll` event
fires in that update's scroll steps (HTML §8.1.7.3 step 5), before requestAnimationFrame callbacks, as in Chrome. The commit
reports the newest sync applied; the compositor's offset is then the committed offset plus the deltas still unacknowledged
(cc's SyncedScrollOffset), so programmatic scrolls, scroll anchoring and clamping by the engine win over stale impl offsets.
A scroll marks no painted content stale (`Frame::scrollOffsetChanged`, also for the engine's own scrolls); a rendering update
with nothing but scrolls since the previous one (no task ran, no other input: `Page::skipNextPaintInvalidation`) paints
nothing unless the interest rect moved: it re-records the scrollbar thumb (so the composed frame stays exactly a full
repaint). While the root scrolls (the committed offset moved, and nothing but the scroll changed the page) a commit repaints
only the layers that read their backdrop and says the patches are partial (`Commit::patchesPartial`): the compositor draws
the frame from the layers. 50 ms after the last such commit the engine renders once more at the unchanged offset, which
makes the rest of the patches, and the settled frame is exact again. The hover state of content that scrolled under a still mouse
follows once scrolling pauses, 100 ms after the last scroll (Blink's fake mouse move after a scroll), not every frame.

## 6. Engine-side lifecycle (view-perf's change requests)

`Frame` is a `paint::HitTestTreeSource`: hit tests use the frame's own PaintLayerTree and PropertyTrees, brought to
PrePaint, with scroll offsets synced in place. `Frame` keeps its property trees while style and layout are clean: an
interactive frame repaints (`invalidatePaint`, "only paint is stale") without rebuilding them, and a scroll offset change
updates the scroll translations and sticky translations in place (`PropertyTrees::updateScrollOffsets`).

Paint invalidation: a rendering update re-records only when something painted may have changed. requestAnimationFrame asks for
a rendering opportunity alone (`Frame::scheduleAnimationFrame`); the restyles an animation asks for during "update animations"
do not mark the paint stale by themselves (`Frame::setUpdatingAnimations`; their event listeners, script, do); a style recalc
rebuilds the trees and repaints only when it changed a style (the recalc's changes) or the style sheets changed; a task, a
non-wheel input, an image or a canvas still marks it stale. A finished animation is restyled once, in the update that finishes
it. What is not proportional yet: a real change re-records the whole interest rect of the bottom layer and diffs it (GitHub's
two animated marks: prepaint 1.0 + paint 2.9 + diff 0.3 ms of an 11.5 ms engine frame); Blink's cached display items per
client (PaintController) or a recording split into bands re-recorded where the changed objects' visual rects fall would make
it so.
