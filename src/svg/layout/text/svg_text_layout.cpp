// SVG 2 §11.8.3 text layout algorithm, steps 4-8 (positions), the layout's geometry queries, and the layout cache.
#include "svg/layout/text/svg_text_layout.h"

#include <algorithm>
#include <cmath>
#include <list>
#include <numbers>
#include <unordered_map>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "style/style_engine.h"
#include "svg/elements/svg_element.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/text/svg_text_internal.h"
#include "svg/layout/text/svg_text_path.h"

namespace web::svg {
namespace {

constexpr double kDegrees = 180 / std::numbers::pi;

class Positioner {
 public:
  explicit Positioner(SVGTextBuilder& b) : b_(b), L_(b.layout), n_(b.layout.chars.size()), X_(n_), Y_(n_) {}

  void run() {
    adjustDxDy();
    for (const SVGTextLengthRequest& r : b_.textLengths) applyTextLength(r);
    applyAbsolutePositions();
    applyAnchoring();
    applyRotation();
    positionOnPaths();
    for (size_t i = 0; i < n_; ++i) {
      SVGTextCharacter& c = L_.chars[i];
      if (c.textPath == kNoIndex) {
        // baseline-shift and alignment-baseline move the position across the line (towards the glyph tops).
        const double shift = L_.elements[c.owner].shift;
        if (L_.vertical) X_[i] += shift;
        else Y_[i] -= shift;
        c.position = {X_[i], Y_[i]};
      }
      if (!std::isfinite(c.position.x) || !std::isfinite(c.position.y) || !std::isfinite(c.angle)) {
        c.position = {};
        c.angle = 0;
        c.hidden = true;
      }
    }
    // A character that continues a grapheme cluster follows the flow off a path; on one it sits where its cluster
    // starts (it has no distance of its own along the path).
    for (size_t i = 1; i < n_; ++i) {
      SVGTextCharacter& c = L_.chars[i];
      if (!c.middle || c.textPath == kNoIndex) continue;
      const SVGTextCharacter& p = L_.chars[i - 1];
      c.position = p.position;
      c.angle = p.angle;
      c.hidden = p.hidden;
      c.lengthAdjust = p.lengthAdjust;
    }
  }

 private:
  double& inlinePos(size_t i) { return L_.vertical ? Y_[i] : X_[i]; }
  double advance(size_t i) const { return L_.chars[i].advance * L_.chars[i].lengthAdjust; }
  // The inline extent [lo, hi] of character i (its position is the start edge).
  std::pair<double, double> extent(size_t i) {
    const double u = inlinePos(i), a = advance(i);
    return L_.chars[i].rtl && !L_.vertical ? std::make_pair(u - a, u) : std::make_pair(u, u + a);
  }

  // Step 4 "adjust positions: dx, dy": the CSS position plus the accumulated dx and dy.
  void adjustDxDy() {
    double dx = 0, dy = 0;
    for (size_t i = 0; i < n_; ++i) {
      const SVGTextCharAttributes& a = b_.attrs[i];
      if (!L_.chars[i].middle) {
        if (a.dx) dx += *a.dx;
        if (a.dy) dy += *a.dy;
      }
      X_[i] = (L_.vertical ? 0 : b_.css[i]) + dx;
      Y_[i] = (L_.vertical ? b_.css[i] : 0) + dy;
    }
  }

  // Step 5 "apply textLength" for one element (requests come deepest first): its characters are spread
  // (lengthAdjust=spacing, the extra space shared between typographic characters) or stretched
  // (spacingAndGlyphs) so their extent is the textLength, and the characters after it move by the difference.
  void applyTextLength(const SVGTextLengthRequest& r) {
    const SVGTextElementInfo& e = L_.elements[r.element];
    if (e.first >= e.end) return;
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    size_t typographic = 0;
    for (size_t i = e.first; i < e.end; ++i) {
      if (L_.chars[i].hidden) continue;
      auto [a, b] = extent(i);
      lo = std::min(lo, a);
      hi = std::max(hi, b);
      if (!L_.chars[i].middle) ++typographic;
    }
    if (!typographic || !std::isfinite(lo) || !std::isfinite(hi)) return;
    const double delta = r.length - (hi - lo);
    double shift = 0;
    if (r.glyphs) {
      if (!(hi - lo > 0)) return;
      const double f = r.length / (hi - lo);
      for (size_t i = e.first; i < e.end; ++i) {
        double& u = inlinePos(i);
        // A right-to-left character's position is its right edge: scale about the left end like the others.
        u = lo + (u - lo) * f;
        L_.chars[i].lengthAdjust *= f;
      }
      shift = delta;
    } else {
      if (typographic < 2) return;
      const double step = delta / static_cast<double>(typographic - 1);
      double acc = 0;
      bool firstSeen = false;
      for (size_t i = e.first; i < e.end; ++i) {
        if (!L_.chars[i].middle) {
          if (firstSeen) acc += step;
          firstSeen = true;
        }
        inlinePos(i) += acc;
      }
      // The spec's running shift has grown by one more step after the last character, and the characters after the
      // element take all of it (Chrome 156: probe "tspl", "ef" after a textLength tspan moves by twice the delta of two
      // characters).
      shift = acc + step;
    }
    for (size_t i = e.end; i < n_; ++i) inlinePos(i) += shift;
  }

  // Step 6 "apply absolute positioning": an x (y) moves the character to x + its own dx and every later character
  // with it (SVG 1.1 current text position semantics, which Chrome keeps: probe "xdx"). Inside a textPath the inline
  // coordinate is a distance along the path, restarting at 0 on the textPath's first character, and the
  // cross-axis value only accumulates dy (dx in vertical text).
  void applyAbsolutePositions() {
    double offX = 0, offY = 0;
    for (size_t i = 0; i < n_; ++i) {
      SVGTextCharacter& c = L_.chars[i];
      const SVGTextCharAttributes& a = b_.attrs[i];
      const bool pathStart = c.textPath != kNoIndex && (i == 0 || L_.chars[i - 1].textPath != c.textPath);
      if (!c.middle) {
        std::optional<double> x = a.x, y = a.y;
        if (c.textPath != kNoIndex) {
          if (L_.vertical) {
            x.reset();
            if (pathStart && !y) y = 0;
            if (pathStart) offX = a.dx.value_or(0) - X_[i];
          } else {
            y.reset();
            if (pathStart && !x) x = 0;
            if (pathStart) offY = a.dy.value_or(0) - Y_[i];
          }
        }
        if (x) offX = *x + a.dx.value_or(0) - X_[i];
        if (y) offY = *y + a.dy.value_or(0) - Y_[i];
        c.anchored = i == 0 || pathStart || (L_.vertical ? y.has_value() : x.has_value());
      }
      X_[i] += offX;
      Y_[i] += offY;
    }
  }

  // Step 7 "apply anchoring": each anchored chunk moves so that text-anchor's edge (start and end in the chunk's
  // direction) or middle is at the chunk's first position.
  void applyAnchoring() {
    for (size_t s = 0; s < n_;) {
      size_t e = s + 1;
      while (e < n_ && !L_.chars[e].anchored) ++e;
      double lo = std::numeric_limits<double>::infinity(), hi = -lo;
      for (size_t i = s; i < e; ++i) {
        auto [a, b] = extent(i);
        lo = std::min(lo, a);
        hi = std::max(hi, b);
      }
      const style::ComputedStyle& st = *L_.elements[L_.chars[s].owner].style;
      const bool rtl = !L_.vertical && st.direction() == gfx::TextDirection::Rtl;
      const double x0 = inlinePos(s);
      double shift = 0;
      switch (st.textAnchor()) {
        case style::ETextAnchor::Start: shift = rtl ? x0 - hi : x0 - lo; break;
        case style::ETextAnchor::End: shift = rtl ? x0 - lo : x0 - hi; break;
        case style::ETextAnchor::Middle: shift = x0 - (lo + hi) / 2; break;
      }
      if (std::isfinite(shift))
        for (size_t i = s; i < e; ++i) inlinePos(i) += shift;
      s = e;
    }
  }

  void applyRotation() {
    for (size_t i = 0; i < n_; ++i)
      if (b_.attrs[i].rotate) L_.chars[i].angle = *b_.attrs[i].rotate;
  }

  // Step 8 "position on path": a character's middle goes to the point at its distance along the path (plus
  // startOffset), turned with the tangent; one whose middle is off the path is hidden. Characters after a textPath
  // continue from where its last glyph ends.
  void positionOnPaths() {
    std::vector<std::unique_ptr<SVGPathMeasure>> measures(L_.paths.size());
    gfx::DoublePoint pathEnd;
    bool afterPath = false;
    gfx::DoublePoint afterDelta;
    for (size_t i = 0; i < n_; ++i) {
      SVGTextCharacter& c = L_.chars[i];
      if (c.textPath == kNoIndex) {
        if (afterPath && c.anchored) afterPath = false;
        if (afterPath) {
          if (i == 0 || L_.chars[i - 1].textPath != kNoIndex) afterDelta = {pathEnd.x - X_[i], pathEnd.y - Y_[i]};
          X_[i] += afterDelta.x;
          Y_[i] += afterDelta.y;
        }
        continue;
      }
      const SVGTextPathInfo& path = L_.paths[L_.elements[c.textPath].textPath];
      if (c.middle) continue;
      if (!path.valid) {
        c.hidden = true;
        continue;
      }
      auto& m = measures[L_.elements[c.textPath].textPath];
      if (!m) m = std::make_unique<SVGPathMeasure>(path.path);
      const double adv = advance(i);
      const bool rtl = c.rtl && !L_.vertical;
      const double along = inlinePos(i);
      const double mid = along + (rtl ? -adv / 2 : adv / 2) + path.startOffset;
      gfx::DoublePoint p;
      double theta = 0;
      if (!(mid >= 0 && mid <= m->length()) || !m->pointAndTangent(mid, p, theta)) {
        c.hidden = true;
        c.offPath = true;
        continue;
      }
      // Across the path: the accumulated dy (dx in vertical text, whose line space runs against x) and the
      // baseline shift, along the normal.
      const double across = (L_.vertical ? -X_[i] : Y_[i]) - L_.elements[c.owner].shift;
      const gfx::DoublePoint t{std::cos(theta), std::sin(theta)}, normal{-t.y, t.x};
      const double back = rtl ? -adv / 2 : adv / 2;
      c.position = {p.x - back * t.x + across * normal.x, p.y - back * t.y + across * normal.y};
      c.angle += theta * kDegrees;
      pathEnd = {c.position.x + (rtl ? -adv : adv) * t.x, c.position.y + (rtl ? -adv : adv) * t.y};
      afterPath = true;
    }
  }

  SVGTextBuilder& b_;
  SVGTextLayout& L_;
  size_t n_;
  std::vector<double> X_, Y_;
};

}  // namespace

void positionSVGText(SVGTextBuilder& b) {
  if (b.layout.chars.empty()) return;
  Positioner(b).run();
}

std::unique_ptr<SVGTextLayout> layoutSVGText(const SVGElement& text, double scale) {
  auto layout = std::make_unique<SVGTextLayout>();
  layout->scale = std::isfinite(scale) && scale > 0 ? scale : 1;
  SVGTextBuilder builder(*layout);
  collectSVGText(text, builder);
  if (layout->elements.empty()) return layout;
  for (uint32_t i = 0; i < layout->elements.size(); ++i) layout->elementIndex.emplace(layout->elements[i].element, i);
  shapeSVGText(builder);
  positionSVGText(builder);
  return layout;
}

// --- geometry queries ---------------------------------------------------------------------------------------------

uint32_t SVGTextLayout::indexOf(const SVGElement& e) const {
  auto it = elementIndex.find(&e);
  return it == elementIndex.end() ? kNoIndex : it->second;
}

double SVGTextLayout::frameAngle(uint32_t i) const { return vertical && chars[i].textPath == kNoIndex ? 90 : 0; }

gfx::AffineTransform SVGTextLayout::charTransform(uint32_t i) const {
  const SVGTextCharacter& c = chars[i];
  gfx::AffineTransform m = gfx::AffineTransform::translation(c.position.x, c.position.y);
  const double angle = c.angle + frameAngle(i);
  if (angle != 0) m = m * gfx::AffineTransform::rotation(angle / kDegrees);
  if (c.lengthAdjust != 1) m = m * gfx::AffineTransform::scaling(c.lengthAdjust, 1);
  if (c.rtl && !vertical) m = m * gfx::AffineTransform::translation(-c.advance, 0);
  return m;
}

gfx::DoubleRect SVGTextLayout::localCell(uint32_t i) const {
  const SVGTextElementInfo& e = elements[chars[i].owner];
  return {0, e.dominant - e.ascent, chars[i].advance, e.ascent + e.descent};
}

gfx::DoubleQuad SVGTextLayout::cell(uint32_t i) const {
  const gfx::AffineTransform m = charTransform(i);
  const gfx::DoubleRect r = localCell(i);
  return {m.map(gfx::DoublePoint(r.x, r.y)), m.map(gfx::DoublePoint(r.right(), r.y)), m.map(gfx::DoublePoint(r.right(), r.bottom())),
          m.map(gfx::DoublePoint(r.x, r.bottom()))};
}

gfx::DoublePoint SVGTextLayout::startPoint(uint32_t i) const {
  const bool rtl = chars[i].rtl && !vertical;
  return charTransform(i).map(gfx::DoublePoint(rtl ? chars[i].advance : 0, 0));
}

gfx::DoublePoint SVGTextLayout::endPoint(uint32_t i) const {
  const bool rtl = chars[i].rtl && !vertical;
  return charTransform(i).map(gfx::DoublePoint(rtl ? 0 : chars[i].advance, 0));
}

std::optional<gfx::DoubleRect> SVGTextLayout::boundingBox(uint32_t index) const {
  if (index >= elements.size()) return std::nullopt;
  std::optional<gfx::DoubleRect> box;
  for (uint32_t i = elements[index].first; i < elements[index].end; ++i) {
    const SVGTextCharacter& c = chars[i];
    const SVGTextElementInfo& e = elements[c.owner];
    // The fragment's height covers the fallback fonts its glyphs use.
    const double ascent = std::max(e.ascent, c.boxAscent), descent = std::max(e.descent, c.boxDescent);
    gfx::DoubleRect r;
    if (c.offPath) {
      // Chrome 156 keeps a character that falls off its path in the text's bounding box, centred on the user-space
      // origin (probe "tpo").
      r = {-c.advance / 2, e.dominant - ascent, c.advance, ascent + descent};
    } else if (c.hidden) {
      continue;
    } else {
      const gfx::AffineTransform m = charTransform(i);
      const gfx::DoubleRect l{0, e.dominant - ascent, c.advance, ascent + descent};
      r = gfx::DoubleQuad(m.map(gfx::DoublePoint(l.x, l.y)), m.map(gfx::DoublePoint(l.right(), l.y)),
                          m.map(gfx::DoublePoint(l.right(), l.bottom())), m.map(gfx::DoublePoint(l.x, l.bottom())))
              .boundingBox();
      // Chrome's object bounding box of text also covers the glyphs' ink where it leaves the cell (a negative side
      // bearing, an italic overhang, an accent above the ascent: tests/probes/svg-text/ink.chrome.json); vertical text
      // keeps its cells (probe "vert": an upright ideograph hanging below its advance does not grow the box).
      for (uint32_t k = 0; !vertical && k < c.glyphCount; ++k) {
        const SVGTextGlyph& g = glyphs[c.firstGlyph + k];
        const gfx::Rect ink = fonts[g.font]->glyphBoundsPx(g.id);
        if (ink.isEmpty()) continue;
        const double s = 1 / e.fontScale;
        const gfx::AffineTransform gm = m * gfx::AffineTransform::translation(g.x, e.dominant + g.y) * gfx::AffineTransform::scaling(s, s);
        const gfx::DoubleRect gr = gfx::DoubleQuad(gm.map(gfx::DoublePoint(ink.x, ink.y)), gm.map(gfx::DoublePoint(ink.right(), ink.y)),
                                                   gm.map(gfx::DoublePoint(ink.right(), ink.bottom())), gm.map(gfx::DoublePoint(ink.x, ink.bottom())))
                                       .boundingBox();
        if (std::isfinite(gr.x) && std::isfinite(gr.y) && std::isfinite(gr.width) && std::isfinite(gr.height)) r = r.uniteEvenIfEmpty(gr);
      }
    }
    box = box ? box->uniteEvenIfEmpty(r) : r;
  }
  return box;
}

double SVGTextLayout::rangeLength(uint32_t first, uint32_t end) const {
  double sum = 0;
  for (uint32_t i = first; i < end && i < chars.size();) {
    uint32_t j = i;
    double lo = chars[i].cssLeft, hi = chars[i].cssLeft + chars[i].advance;
    while (j + 1 < end && j + 1 < chars.size() && chars[j + 1].item == chars[i].item) {
      ++j;
      lo = std::min(lo, chars[j].cssLeft);
      hi = std::max(hi, chars[j].cssLeft + chars[j].advance);
    }
    sum += (hi - lo) * chars[i].lengthAdjust;
    i = j + 1;
  }
  return sum;
}

uint32_t SVGTextLayout::unitCount(uint32_t index) const {
  uint32_t n = 0;
  if (index < elements.size())
    for (uint32_t i = elements[index].first; i < elements[index].end; ++i) n += chars[i].units;
  return n;
}

uint32_t SVGTextLayout::charAtUnit(uint32_t index, uint32_t unit) const {
  if (index >= elements.size()) return kNoIndex;
  uint32_t at = 0;
  for (uint32_t i = elements[index].first; i < elements[index].end; ++i) {
    if (unit < at + chars[i].units) return i;
    at += chars[i].units;
  }
  return kNoIndex;
}

uint32_t SVGTextLayout::unitOfChar(uint32_t index, uint32_t c) const {
  uint32_t at = 0;
  if (index < elements.size())
    for (uint32_t i = elements[index].first; i < elements[index].end && i < c; ++i) at += chars[i].units;
  return at;
}

uint32_t SVGTextLayout::charAtPoint(gfx::DoublePoint user) const {
  for (uint32_t i = static_cast<uint32_t>(chars.size()); i-- > 0;) {
    if (chars[i].hidden) continue;
    std::optional<gfx::AffineTransform> inverse = charTransform(i).inverse();
    if (!inverse) continue;
    const gfx::DoublePoint local = inverse->map(user);
    const gfx::DoubleRect r = localCell(i);
    if (local.x >= r.x && local.x <= r.right() && local.y >= r.y && local.y <= r.bottom()) return i;
  }
  return kNoIndex;
}

// --- scale and cache ------------------------------------------------------------------------------------------------

double screenScaleOf(const SVGElement& text) {
  const gfx::AffineTransform m = userToOutermostContent(text);
  double scale = std::sqrt((m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d) / 2);
  if (auto* engine = dynamic_cast<style::StyleEngine*>(text.document().renderingHost())) {
    const double dpr = engine->mediaEnvironment().devicePixelRatio;
    if (dpr > 0 && std::isfinite(dpr)) scale *= dpr;
  }
  return std::isfinite(scale) && scale > 1e-6 ? scale : 1;
}

namespace {

// What a layout depends on: the DOM (tree version: text, attributes, children anywhere in the document), the
// computed styles of the text subtree and of the textPath targets (pinned so their addresses stay unique), the
// screen scale and the viewport percentages resolve against.
struct Key {
  uint64_t tree = 0;
  double scale = 0;
  gfx::DoubleSize viewport;
  std::vector<std::shared_ptr<const style::ComputedStyle>> styles;
  bool operator==(const Key& o) const {
    if (tree != o.tree || scale != o.scale || !(viewport == o.viewport) || styles.size() != o.styles.size()) return false;
    for (size_t i = 0; i < styles.size(); ++i)
      if (styles[i] != o.styles[i]) return false;
    return true;
  }
};

Key keyFor(const SVGElement& text) {
  Key k;
  k.tree = text.document().domTreeVersion();
  k.scale = screenScaleOf(text);
  k.viewport = viewportSizeFor(text);
  k.styles.push_back(text.computedStyle());
  size_t guard = 0;
  for (dom::Node* n = dom::FlatTreeTraversal::firstChild(text); n && guard < (1u << 20); n = dom::FlatTreeTraversal::next(*n, &text), ++guard) {
    if (!n->isElementNode()) continue;
    const auto& e = static_cast<const dom::Element&>(*n);
    k.styles.push_back(e.computedStyle());
    if (isSVGElementNamed(e, "textPath"))
      if (dom::Element* target = hrefTarget(e)) k.styles.push_back(target->computedStyle());
  }
  return k;
}

struct Entry {
  RefPtr<SVGElement> element;   // kept alive while cached, purged once nothing else holds it
  Key key;
  std::shared_ptr<const SVGTextLayout> layout;
  uint64_t used = 0;
};

constexpr size_t kMaxEntries = 256;

struct Cache {
  std::unordered_map<const SVGElement*, Entry> entries;
  uint64_t clock = 0;
};

Cache& cache() {
  static auto* c = new Cache();
  return *c;
}

void purge(Cache& c) {
  for (auto it = c.entries.begin(); it != c.entries.end();) {
    if (it->second.element->hasOneRef() || !it->second.element->isConnected()) it = c.entries.erase(it);
    else ++it;
  }
  while (c.entries.size() >= kMaxEntries) {
    auto oldest = c.entries.begin();
    for (auto it = c.entries.begin(); it != c.entries.end(); ++it)
      if (it->second.used < oldest->second.used) oldest = it;
    c.entries.erase(oldest);
  }
}

}  // namespace

std::shared_ptr<const SVGTextLayout> svgTextLayoutFor(const SVGElement& text) {
  if (!isSVGElementNamed(text, "text") || !renderedStyle(text)) return nullptr;
  Cache& c = cache();
  Key key = keyFor(text);
  auto it = c.entries.find(&text);
  if (it != c.entries.end() && it->second.key == key) {
    it->second.used = ++c.clock;
    return it->second.layout;
  }
  std::shared_ptr<const SVGTextLayout> layout = layoutSVGText(text, key.scale);
  if (it == c.entries.end()) {
    purge(c);
    it = c.entries.emplace(&text, Entry{RefPtr<SVGElement>(const_cast<SVGElement*>(&text)), {}, nullptr, 0}).first;
  }
  it->second.key = std::move(key);
  it->second.layout = std::move(layout);
  it->second.used = ++c.clock;
  return it->second.layout;
}

void clearSVGTextLayoutCache() { cache().entries.clear(); }
size_t svgTextLayoutCacheSize() { return cache().entries.size(); }

}  // namespace web::svg
