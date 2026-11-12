// Text positions under a point (CSSOM View §7 caretPositionFromPoint, Chrome's caretRangeFromPoint): the caret offset inside a
// text fragment, the nearest position when the point is on a box or an empty part of a line (Blink's PositionForPoint), and
// the DOM position seen from a given shadow-tree vantage point.
#include <algorithm>
#include <cmath>

#include "base/exception_state.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/caret_position.h"
#include "dom/geometry/dom_rect.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "layout/cssom_view.h"
#include "layout/inline/inline_item.h"
#include "layout/layout_object.h"
#include "paint/hit_test/hit_walk.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

using layout::PhysicalBoxFragment;
using layout::PhysicalOffset;
using Position = std::pair<dom::Node*, uint32_t>;

unsigned indexInParent(const dom::Node& n) {
  unsigned i = 0;
  for (const dom::Node* p = n.previousSibling(); p; p = p->previousSibling()) ++i;
  return i;
}

unsigned childCount(const dom::Node& n) {
  unsigned i = 0;
  for (const dom::Node* c = n.firstChild(); c; c = c->nextSibling()) ++i;
  return i;
}

// The node a layout object answers for: its own, or its nearest ancestor's (anonymous boxes and generated text).
dom::Node* nodeOf(const layout::LayoutObject& object) {
  for (const layout::LayoutObject* o = &object; o; o = o->parent())
    if (o->node()) return o->node();
  return nullptr;
}

Position beforeNode(dom::Node& n, bool after) {
  if (!n.parentNode()) return {&n, 0};
  return {n.parentNode(), indexInParent(n) + (after ? 1 : 0)};
}

// Blink's PositionForPoint on an object with nothing to place a caret in: just inside an element, around a replaced one.
Position positionForBox(const layout::LayoutObject& object, bool after) {
  dom::Node* node = nodeOf(object);
  if (!node) return {nullptr, 0};
  if (object.isReplaced() || !node->isElementNode()) return beforeNode(*node, after);
  return {node, after ? childCount(*node) : 0};
}

// The coordinate along the fragment's inline axis, left to right for glyphs in visual order.
double alongInlineAxis(const layout::PhysicalTextFragment& t, gfx::DoublePoint p) {
  const style::ComputedStyle& s = t.style();
  if (s.isHorizontalWritingMode()) return p.x;
  return s.writingMode() == gfx::WritingMode::SidewaysLr ? t.size().height.toDouble() - p.y : p.y;
}

// The offset (a text-content offset) in the fragment whose caret is nearest `along`, ligatures split evenly per grapheme cluster
// (fonts::ShapeResult::offsetForPosition, as Blink's CaretOffsetForHitTest).
uint32_t contentOffsetAt(const layout::PhysicalTextFragment& t, double along) {
  const layout::ShapeResultView& view = t.shape();
  if (view.isEmpty() || !std::isfinite(along)) return t.startOffset();
  const size_t o = view.result->offsetForPosition(static_cast<float>(along) + view.startOffsetX);
  return static_cast<uint32_t>(std::clamp<size_t>(o, t.startOffset(), t.endOffset()));
}

}  // namespace

std::optional<std::pair<dom::Node*, uint32_t>> textPositionAt(const layout::PhysicalTextFragment& t, gfx::DoublePoint p) {
  const layout::LayoutText& text = t.layoutText();
  if (t.textType() != layout::PhysicalTextFragment::TextType::Normal) {
    // Generated text and markers have no DOM text: the position is in the element that generates them.
    dom::Node* node = nodeOf(text);
    if (!node) return std::nullopt;
    const bool after = text.parent() && text.parent()->pseudoKey().id == dom::PseudoId::After;
    return Position{node, after && node->isElementNode() ? childCount(*node) : 0};
  }
  const uint32_t offset = contentOffsetAt(t, alongInlineAxis(t, p));
  if (const layout::OffsetMapping* mapping = t.itemsData() ? t.itemsData()->offsetMapping.get() : nullptr) {
    layout::OffsetMapping::DomPosition pos = mapping->domPosition(offset, false);
    if (pos.node) return Position{const_cast<dom::Node*>(pos.node), pos.offset};
  }
  dom::Node* node = text.node();
  if (!node) return std::nullopt;
  const uint32_t base = text.textStartOffset();
  return Position{node, offset >= base ? offset - base : 0};
}

namespace {

// The position in a line box nearest to the point: inside the child it is over, else at the edge of the nearest one. Children that
// carry no caret position (inline boxes, which hold nothing of their own in a flat line) are passed over.
std::optional<Position> positionInLine(const layout::PhysicalLineBoxFragment& line, PhysicalOffset origin, gfx::DoublePoint point) {
  double best = 1e300;
  std::optional<Position> found;
  for (const layout::PhysicalFragmentLink& link : line.children()) {
    const layout::PhysicalFragment& child = *link.fragment;
    const PhysicalOffset at = origin + link.offset;
    const bool isText = child.isText() && static_cast<const layout::PhysicalTextFragment&>(child).textType() ==
                                              layout::PhysicalTextFragment::TextType::Normal;
    const bool isAtomic = child.isBox() && !static_cast<const PhysicalBoxFragment&>(child).isInlineBox() && child.layoutObject() &&
                          !child.layoutObject()->isFloating() && !child.layoutObject()->isOutOfFlowPositioned();
    if (!isText && !isAtomic) continue;
    const bool horizontal = child.style().isHorizontalWritingMode();
    const double start = horizontal ? at.left.toDouble() : at.top.toDouble();
    const double length = horizontal ? child.size().width.toDouble() : child.size().height.toDouble();
    const double along = horizontal ? point.x : point.y;
    const double distance = along < start ? start - along : along >= start + length ? along - (start + length) : 0;
    if (distance >= best) continue;
    best = distance;
    const gfx::DoublePoint local{std::clamp(point.x - at.left.toDouble(), 0.0, child.size().width.toDouble()),
                                 std::clamp(point.y - at.top.toDouble(), 0.0, child.size().height.toDouble())};
    if (isText) {
      found = textPositionAt(static_cast<const layout::PhysicalTextFragment&>(child), local);
    } else if (dom::Node* node = nodeOf(*child.layoutObject())) {
      found = beforeNode(*node, along >= start + length / 2);   // a replaced or atomic box: before it or after it
    }
  }
  return found;
}

std::optional<Position> positionInBox(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth);

// Blink PositionForPointByClosestChild: the in-flow child box nearest to the point along the block axis.
std::optional<Position> positionInChildren(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth) {
  const PhysicalBoxFragment* best = nullptr;
  PhysicalOffset bestOrigin;
  double bestDistance = 1e300;
  const bool horizontal = box.style().isHorizontalWritingMode();
  for (const layout::PhysicalFragmentLink& link : box.children()) {
    if (!link.fragment->isBox()) continue;
    const auto& child = static_cast<const PhysicalBoxFragment&>(*link.fragment);
    const layout::LayoutObject* o = child.layoutObject();
    if (!o || o->isOutOfFlowPositioned() || o->isFloating() || child.isInlineBox() || o->style().visibility() != style::EVisibility::Visible) continue;
    const PhysicalOffset at = origin + link.offset;
    const double start = horizontal ? at.top.toDouble() : at.left.toDouble();
    const double length = horizontal ? child.size().height.toDouble() : child.size().width.toDouble();
    const double along = horizontal ? point.y : point.x;
    const double distance = along < start ? start - along : along >= start + length ? along - (start + length) : 0;
    if (distance < bestDistance) {
      bestDistance = distance;
      best = &child;
      bestOrigin = at;
    }
  }
  return best ? positionInBox(*best, bestOrigin, point, depth + 1) : std::nullopt;
}

std::optional<Position> positionInBox(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth) {
  const layout::LayoutObject* object = box.layoutObject();
  if (!object || depth > 64) return std::nullopt;
  if (object->isReplaced()) {
    const bool horizontal = box.style().isHorizontalWritingMode();
    const double mid = (horizontal ? origin.left.toDouble() + box.size().width.toDouble() / 2 : origin.top.toDouble() + box.size().height.toDouble() / 2);
    return positionForBox(*object, (horizontal ? point.x : point.y) >= mid);
  }
  // Inline content: the line the point is at (the first one below it, or the last).
  const layout::PhysicalLineBoxFragment* line = nullptr;
  PhysicalOffset lineOrigin;
  for (const layout::PhysicalFragmentLink& link : box.children()) {
    if (!link.fragment->isLineBox()) continue;
    const PhysicalOffset at = origin + link.offset;
    line = static_cast<const layout::PhysicalLineBoxFragment*>(link.fragment.get());
    lineOrigin = at;
    const bool horizontal = box.style().isHorizontalWritingMode();
    const double end = horizontal ? at.top.toDouble() + line->size().height.toDouble() : at.left.toDouble() + line->size().width.toDouble();
    if ((horizontal ? point.y : point.x) < end) break;
  }
  if (line) {
    if (std::optional<Position> p = positionInLine(*line, lineOrigin, point)) return p;
    return positionForBox(*object, false);
  }
  if (std::optional<Position> p = positionInChildren(box, origin, point, depth)) return p;
  return positionForBox(*object, false);
}

// CSSOM View §7: a position inside a shadow tree the caller was not given is answered from the host that hides it. A text
// control's inner editor is the one case that keeps its offset (the host's value offset, as the browser reports it).
Position positionSeenFrom(Position pos, const std::vector<RefPtr<dom::ShadowRoot>>& allowed) {
  for (int guard = 0; pos.first && guard < 64; ++guard) {
    auto* root = pos.first->treeScope().rootNode().isShadowRoot() ? static_cast<dom::ShadowRoot*>(&pos.first->treeScope().rootNode()) : nullptr;
    if (!root) break;
    const bool opened = !root->isUserAgent() && std::any_of(allowed.begin(), allowed.end(), [&](const RefPtr<dom::ShadowRoot>& r) { return r.get() == root; });
    if (opened) break;
    dom::Element& host = root->host();
    pos = {&host, host.isFormControl() && pos.first->isTextNode() ? pos.second : 0};
  }
  return pos;
}

std::optional<Position> positionAt(dom::Document& document, double x, double y) {
  HitTestResult result;
  if (!hitDocumentAt(document, x, y, HitTestRequest::ReadOnly | HitTestRequest::Active | HitTestRequest::TextOffsets, result)) return std::nullopt;
  if (result.textPosition) return Position{result.textPosition->first, result.textPosition->second};
  if (result.boxFragment) {
    const PhysicalOffset origin{layout::LayoutUnit(result.boxOrigin.x), layout::LayoutUnit(result.boxOrigin.y)};
    if (result.boxFragment->isInlineBox() && result.lineBox) {
      const PhysicalOffset lineOrigin{layout::LayoutUnit(result.lineOrigin.x), layout::LayoutUnit(result.lineOrigin.y)};
      if (std::optional<Position> p = positionInLine(*result.lineBox, lineOrigin, result.spacePoint)) return p;
    } else if (std::optional<Position> p = positionInBox(*result.boxFragment, origin, result.spacePoint, 0)) {
      return p;
    }
  }
  if (result.innerNode) return Position{result.innerNode, 0};
  if (dom::Element* root = document.documentElement()) return Position{root, 0};
  return std::nullopt;
}

}  // namespace

RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document& document, double x, double y) {
  return caretPositionFromPoint(document, x, y, CaretPositionFromPointOptions{});
}

RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document& document, double x, double y, const CaretPositionFromPointOptions& options) {
  std::optional<Position> pos = positionAt(document, x, y);
  if (!pos || !pos->first) return nullptr;
  Position seen = positionSeenFrom(*pos, options.shadowRoots);
  if (!seen.first) return nullptr;
  return dom::CaretPosition::create(*seen.first, seen.second);
}

RefPtr<dom::Range> caretRangeFromPoint(dom::Document& document, double x, double y) {
  std::optional<Position> pos = positionAt(document, x, y);
  if (!pos || !pos->first) return nullptr;
  Position seen = positionSeenFrom(*pos, {});
  if (!seen.first) return nullptr;
  RefPtr<dom::Range> range = dom::Range::create(document);
  ExceptionState es;
  range->setStart(*seen.first, seen.second, es);
  if (!es.hadException()) range->setEnd(*seen.first, seen.second, es);
  return es.hadException() ? nullptr : range;
}

RefPtr<dom::DOMRect> caretClientRect(dom::CaretPosition& position) {
  dom::Node& node = position.offsetNode();
  if (!node.isConnected()) return nullptr;
  RefPtr<dom::Range> range = dom::Range::create(node.document());
  ExceptionState es;
  range->setStart(node, position.offset(), es);
  if (!es.hadException()) range->setEnd(node, position.offset(), es);
  if (es.hadException()) return nullptr;
  RefPtr<dom::DOMRectList> rects = layout::rangeGetClientRects(*range);
  RefPtr<dom::DOMRect> rect = rects && rects->length() ? RefPtr<dom::DOMRect>(rects->item(0)) : layout::rangeGetBoundingClientRect(*range);
  if (!rect || (rect->width() == 0 && rect->height() == 0 && rect->x() == 0 && rect->y() == 0)) return nullptr;
  return dom::DOMRect::create(rect->x(), rect->y(), 0, rect->height());
}

}  // namespace web::paint
