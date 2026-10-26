# Reference pages (layout, text, positioned)

Small single-feature pages named `<feature>-<nn>.html`, each with `.ref.json` and `.ref.png` captured from Chrome by
`node tools/chrome/chrome_ref.mjs --batch tests/pages/<area>`. No external resources, system fonts only, 1280x720.

| Area | Features |
|---|---|
| `layout/` | `block-margin`, `block-size`, `margin-collapse`, `float-basic`, `float-shape`, `float-clear`, `bfc`, `overflow`, `list`, `content`, `wm` (writing modes), `quirks` (quirks and limited-quirks doctypes) |
| `text/` | `inline-lh`, `inline-valign`, `inline-wrap`, `ws`, `text-align`, `spacing`, `text-transform`, `text-indent`, `hyphens`, `ellipsis`, `bidi`, `cjk`, `emoji`, `text-fallback` (fallback fonts enlarging `line-height: normal`), `font` |
| `positioned/` | `pos-rel`, `pos-abs`, `pos-fixed`, `pos-sticky`, `stack-zindex`, `clip-abs`, `cb` (containing blocks) |

Run a subset: `python3 tools/run_pages.py --area text --glob 'ws-*'`. Thresholds are in each area's `threshold.txt`
and `image_threshold.txt` (zeros until the layout packages raise them).
