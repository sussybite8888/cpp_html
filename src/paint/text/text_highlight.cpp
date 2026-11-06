// ::selection and the other highlight pseudo-elements on one text fragment (CSS Pseudo 4 §3, CSS Custom Highlight API 1).
#include <algorithm>
#include <utility>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/text/text_internal.h"
#include "paint/text/text_painter.h"
#include "style/style_engine.h"

namespace web::paint {

namespace {
TextHighlightSource gHighlightSource = nullptr;
}

void setTextHighlightSource(TextHighlightSource source) { gHighlightSource = source; }

namespace text {

namespace {

// DOM §5.2 intersection of a range with the characters [0, length) of one Text node: the DOM offsets inside it.
std::optional<std::pair<unsigned, unsigned>> intersect(const dom::AbstractRange& range, dom::Node& node) {
  if (!range.startContainer() || !range.endContainer() || range.collapsed()) return std::nullopt;
  const unsigned length = dom::nodeLength(node);
  dom::BoundaryPoint nodeStart{RefPtr<dom::Node>(&node), 0}, nodeEnd{RefPtr<dom::Node>(&node), length};
  unsigned from = 0, to = length;
  if (range.startContainer() == &node) from = std::min(range.startOffset(), length);
  else if (dom::compareBoundaryPoints(range.start(), nodeStart) > 0) return std::nullopt;   // starts after the node's start
  if (range.endContainer() == &node) to = std::min(range.endOffset(), length);
  else if (dom::compareBoundaryPoints(range.end(), nodeEnd) < 0) return std::nullopt;       // ends before the node's end
  if (from >= to) return std::nullopt;
  return std::make_pair(from, to);
}

// The default highlight colors of Chrome on macOS (LayoutThemeMac): the system selection background, grey when the
// page is not the active one.
gfx::Color defaultSelectionBackground(bool active) {
  return active ? gfx::Color::fromRGBA8(179, 215, 255) : gfx::Color::fromRGBA8(220, 220, 220);
}

struct Pending {
  uint32_t begin, end;
  int order;
  bool isSelection;
  std::shared_ptr<const style::ComputedStyle> style;
};

}  // namespace

std::vector<HighlightOverlay> collectOverlays(const layout::PhysicalTextFragment& f, const PaintContext& ctx) {
  std::vector<HighlightOverlay> out;
  const layout::LayoutText& lt = f.layoutText();
  dom::Node* node = lt.node();
  if (!node || !node->isTextNode() || !f.itemsData() || !f.itemsData()->offsetMapping) return out;
  const layout::OffsetMapping& mapping = *f.itemsData()->offsetMapping;
  const dom::Document& doc = ctx.view().document();
  std::vector<Pending> pending;
  dom::Element* element = nullptr;

  auto addRange = [&](const dom::AbstractRange& range, int order, bool selection, const dom::PseudoKey& key) {
    auto span = intersect(range, *node);
    if (!span) return;
    std::optional<uint32_t> a = mapping.textContentOffset(*node, span->first);
    std::optional<uint32_t> b = mapping.textContentOffset(*node, span->second);
    if (!a || !b) return;
    uint32_t begin = std::max(*a, f.startOffset()), end = std::min(*b, f.endOffset());
    if (begin >= end) return;
    if (!element) element = dom::FlatTreeTraversal::parentElement(*node);
    std::shared_ptr<const style::ComputedStyle> style;
    if (element && doc.renderingHost()) style = style::StyleEngine::from(const_cast<dom::Document&>(doc)).ensureComputedStyle(*element, key);
    pending.push_back({begin, end, order, selection, std::move(style)});
  };

  // CSS Pseudo 4 §3.3: custom highlights by priority, ::target-text above them, ::selection above all.
  if (gHighlightSource) {
    int order = 0;
    std::vector<TextHighlight> highlights = gHighlightSource(doc);
    std::stable_sort(highlights.begin(), highlights.end(), [](const TextHighlight& x, const TextHighlight& y) {
      bool xt = x.pseudo == dom::PseudoId::TargetText, yt = y.pseudo == dom::PseudoId::TargetText;
      if (xt != yt) return yt;
      return x.priority < y.priority;
    });
    for (const TextHighlight& h : highlights) {
      if (h.pseudo != dom::PseudoId::Highlight && h.pseudo != dom::PseudoId::TargetText) continue;
      dom::PseudoKey key = h.pseudo == dom::PseudoId::Highlight ? dom::PseudoKey(dom::PseudoId::Highlight, h.name)
                                                                 : dom::PseudoKey(dom::PseudoId::TargetText);
      for (const RefPtr<dom::AbstractRange>& r : h.ranges)
        if (r) addRange(*r, order, false, key);
      ++order;
    }
  }
  if (ctx.options().paintSelection && ctx.options().selection)
    addRange(*ctx.options().selection, 1 << 20, true, dom::PseudoKey(dom::PseudoId::Selection));
  if (pending.empty()) return out;

  std::stable_sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) { return a.order < b.order; });
  // A headless frame has no window to be inactive in: Chrome's screenshots show the active selection color.
  const bool active = ctx.options().headless || doc.hasFocus();
  for (Pending& p : pending) {
    HighlightOverlay o;
    o.begin = p.begin;
    o.end = p.end;
    o.isSelection = p.isSelection;
    o.style = p.style;
    if (p.style) {
      o.paint = resolveTextPaintStyle(*p.style);
      o.background = p.style->backgroundColor().resolve(o.paint.current);
      o.paintsText = true;
    }
    // An unstyled ::selection has no background of its own: the platform highlight color applies. (An author's
    // explicit `background: transparent` cannot be told from the initial value in a computed style.)
    if (p.isSelection && o.background.isTransparent()) o.background = defaultSelectionBackground(active);
    out.push_back(std::move(o));
  }
  return out;
}

std::pair<float, float> lineExtent(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset) {
  const float own = f.size().height.toFloat();
  for (const layout::InlineFragmentRef& ref : f.layoutText().fragmentRefs()) {
    if (!ref.containingBox) continue;
    const layout::PhysicalBoxFragment* box = ref.containingBox->fragment(ref.fragmentIndex);
    if (!box || ref.lineIndex >= box->children().size()) continue;
    const layout::PhysicalFragment& lineFragment = *box->children()[ref.lineIndex].fragment;
    if (!lineFragment.isLineBox()) continue;
    const auto& line = static_cast<const layout::PhysicalLineBoxFragment&>(lineFragment);
    if (ref.childIndex >= line.children().size() || line.children()[ref.childIndex].fragment.get() != &f) continue;
    return {offset.top.toFloat() - line.children()[ref.childIndex].offset.top.toFloat(), line.size().height.toFloat()};
  }
  return {offset.top.toFloat(), own};
}

}  // namespace text
}  // namespace web::paint
