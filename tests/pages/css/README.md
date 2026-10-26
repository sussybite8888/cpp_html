# Reference pages (visual CSS, forms, SVG, canvas, images, JS)

Small single-feature pages named `<feature>-<nn>.html`, each with `.ref.json` and `.ref.png` captured from Chrome by
`node tools/chrome/chrome_ref.mjs --batch tests/pages/<area>`. System fonts only, 1280x720, no network.

| Area | Features |
|---|---|
| `css/` | `bg` (gradients, longhands, clip/origin/size/repeat), `border` (styles, radii, border-image), `shadow`, `outline`, `opacity`, `filter`, `blend`, `transform` (2D, `-o` origins, `-3d`), `clip-path`, `mask`, `mask-border`, `text-deco`, `text-shadow`, `pseudo` (generated content), `corner-shape`, `box-reflect`, `column-rule`, `stack`, `visibility` (overflow clipping), `color` |
| `forms/` | `input` (every type), `state`, `button`, `textarea`, `select`, `misc` (progress, meter, fieldset, details, ...) |
| `svg/` | `shape`, `paint` (gradients, patterns), `marker`, `clip`, `mask`, `filter`, `text`, `use` (use, symbol, viewBox), `css`, `inline-sizing` |
| `images/` | `img`, `object-fit`, `object-fit-svg`, `rendering`, `css-image`, `layout`; assets in `images/assets/` |
| `canvas/` | `draw` and `image` (2D context in scripts), `elements` |
| `js/` | `dom` (layout after mutation), `timer` (timers, rAF, microtasks), `iframe`, `shadow` (open shadow roots; refs made with `--shadow`), `canvas-js` |

`images/css-image-02` and `images/img-03` (animated GIF, frame 0) have references made with `--freeze-animations`.
Thresholds are the achieved floors (with a margin of 0.03) in each area's `threshold.txt` and `image_threshold.txt`.
