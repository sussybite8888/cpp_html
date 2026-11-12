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
#include "html/elements/embedded/html_map_area.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_textarea_element.h"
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

// A control Chrome treats as one unit: select, progress, meter and the inputs that are not typed text or buttons (checkbox, radio, range,
// colour, date and time pickers, file). Text fields, textareas and buttons hold text a position can be in.
bool isAtomicControl(const dom::Node* node) {
  if (!node || !node->isElementNode()) return false;
  const auto& element = static_cast<const dom::Element&>(*node);
  const String& name = element.localName().string();
  if (name == "select" || name == "progress" || name == "meter") return true;
  if (const auto* input = dynamic_cast<const html::HTMLInputElement*>(&element)) {
    const html::forms::InputType t = input->inputType();
    return !html::forms::isTextInputType(t) && !html::forms::isButtonType(t) && t != html::forms::InputType::Number &&
           t != html::forms::InputType::Hidden;
  }
  return false;
}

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
  // The offset is resolved inside the fragment's own text node: the mapping's whole-context lookup would answer the end of the
  // previous node when the offset is at this fragment's start (Chrome: #text(bold)@0, not #text(before )@7).
  if (const layout::OffsetMapping* mapping = t.itemsData() ? t.itemsData()->offsetMapping.get() : nullptr; mapping && text.node())
    return Position{text.node(), mapping->domOffsetFor(text, offset, false)};
  dom::Node* node = text.node();
  if (!node) return std::nullopt;
  const uint32_t base = text.textStartOffset();
  return Position{node, offset >= base ? offset - base : 0};
}

namespace {

// Where along a line a position is wanted when the point is not over the line at all (Blink: above the first line the start of
// it, below the last line the end of it, whatever the other coordinate is).
enum class LineEdge { None, Start, End };

// The position in a line box nearest to the point: inside the child it is over, else at the edge of the nearest one. Children that
// carry no caret position (inline boxes, which hold nothing of their own in a flat line) are passed over.
std::optional<Position> positionInLine(const layout::PhysicalLineBoxFragment& line, PhysicalOffset origin, gfx::DoublePoint point,
                                       LineEdge edge = LineEdge::None) {
  struct Candidate {
    const layout::PhysicalFragment* fragment;
    PhysicalOffset at;
    bool isText;
  };
  std::vector<Candidate> candidates;
  for (const layout::PhysicalFragmentLink& link : line.children()) {
    const layout::PhysicalFragment& child = *link.fragment;
    const bool isText = child.isText() && static_cast<const layout::PhysicalTextFragment&>(child).textType() ==
                                              layout::PhysicalTextFragment::TextType::Normal;
    const bool isAtomic = child.isBox() && !static_cast<const PhysicalBoxFragment&>(child).isInlineBox() && child.layoutObject() &&
                          !child.layoutObject()->isFloating() && !child.layoutObject()->isOutOfFlowPositioned();
    if (isText || isAtomic) candidates.push_back({&child, origin + link.offset, isText});
  }
  if (candidates.empty()) return std::nullopt;
  const bool rtl = line.baseDirection() == gfx::TextDirection::Rtl;
  const bool lineHorizontal = candidates.front().fragment->style().isHorizontalWritingMode();
  if (edge == LineEdge::None) {
    // A point beyond the items on either side is at the start or the end of the line, in logical order.
    double first = 1e300, last = -1e300;
    for (const Candidate& c : candidates) {
      const double start = lineHorizontal ? c.at.left.toDouble() : c.at.top.toDouble();
      first = std::min(first, start);
      last = std::max(last, start + (lineHorizontal ? c.fragment->size().width.toDouble() : c.fragment->size().height.toDouble()));
    }
    const double along = lineHorizontal ? point.x : point.y;
    if (along < first) edge = rtl ? LineEdge::End : LineEdge::Start;
    else if (along >= last) edge = rtl ? LineEdge::Start : LineEdge::End;
  }
  bool atStartSide = false;   // for an edge: the side of the chosen child the position is at, its start of the inline axis or its end
  const Candidate* chosen = nullptr;
  if (edge != LineEdge::None) {
    // The logical start of the line is the start of the item with the lowest text offset, its end the end of the one with the highest
    // (a latin run in an rtl line starts at its left, whatever the line's direction).
    const Candidate* extreme = nullptr;
    for (const Candidate& c : candidates) {
      if (!c.isText) continue;
      const uint32_t at = edge == LineEdge::Start ? static_cast<const layout::PhysicalTextFragment&>(*c.fragment).startOffset()
                                                  : static_cast<const layout::PhysicalTextFragment&>(*c.fragment).endOffset();
      const uint32_t best = !extreme ? at : edge == LineEdge::Start ? static_cast<const layout::PhysicalTextFragment&>(*extreme->fragment).startOffset()
                                                                    : static_cast<const layout::PhysicalTextFragment&>(*extreme->fragment).endOffset();
      if (!extreme || (edge == LineEdge::Start ? at < best : at > best)) extreme = &c;
    }
    if (extreme) {
      chosen = extreme;
      const auto& t = static_cast<const layout::PhysicalTextFragment&>(*extreme->fragment);
      const bool runRtl = t.shape().result && t.shape().result->direction == gfx::TextDirection::Rtl;
      atStartSide = (edge == LineEdge::Start) != runRtl;   // the logical start of an rtl run is its right side
    } else {
      const bool wantsFirst = (edge == LineEdge::Start) != rtl;
      chosen = wantsFirst ? &candidates.front() : &candidates.back();
      atStartSide = wantsFirst;
    }
  } else {
    double best = 1e300;
    for (const Candidate& c : candidates) {
      const double start = lineHorizontal ? c.at.left.toDouble() : c.at.top.toDouble();
      const double length = lineHorizontal ? c.fragment->size().width.toDouble() : c.fragment->size().height.toDouble();
      const double along = lineHorizontal ? point.x : point.y;
      const double distance = along < start ? start - along : along >= start + length ? along - (start + length) : 0;
      if (distance < best) {
        best = distance;
        chosen = &c;
      }
    }
  }
  const layout::PhysicalFragment& child = *chosen->fragment;
  const bool horizontal = child.style().isHorizontalWritingMode();
  const double width = child.size().width.toDouble(), height = child.size().height.toDouble();
  double x = std::clamp(point.x - chosen->at.left.toDouble(), 0.0, width), y = std::clamp(point.y - chosen->at.top.toDouble(), 0.0, height);
  if (edge != LineEdge::None) (horizontal ? x : y) = atStartSide ? 0 : (horizontal ? width : height);
  if (chosen->isText) return textPositionAt(static_cast<const layout::PhysicalTextFragment&>(child), {x, y});
  dom::Node* node = nodeOf(*child.layoutObject());
  if (!node) return std::nullopt;
  return beforeNode(*node, (horizontal ? x : y) >= (horizontal ? width : height) / 2);   // a replaced or atomic box: before or after it
}

std::optional<Position> positionInBox(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth);

// Blink PositionForPointByClosestChild: the child box nearest to the point along the block axis; in-flow children first, floats and
// out-of-flow boxes only when there is nothing else (measured in Chrome: an only child that is absolutely positioned is entered).
std::optional<Position> positionInChildren(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth) {
  const PhysicalBoxFragment* best[2] = {};
  PhysicalOffset bestOrigin[2];
  double bestDistance[2] = {1e300, 1e300}, bestInline[2] = {1e300, 1e300};
  const bool horizontal = box.style().isHorizontalWritingMode();
  for (const layout::PhysicalFragmentLink& link : box.children()) {
    if (!link.fragment->isBox()) continue;
    const auto& child = static_cast<const PhysicalBoxFragment&>(*link.fragment);
    const layout::LayoutObject* o = child.layoutObject();
    if (!o || child.isInlineBox() || o->style().visibility() != style::EVisibility::Visible) continue;
    // Boxes that are not content in the flow (floats, out-of-flow boxes, generated pseudo-element boxes) have no positions of their own.
    const int kind = o->isOutOfFlowPositioned() || o->isFloating() || o->isPseudoElement() ? 1 : 0;
    const PhysicalOffset at = origin + link.offset;
    const double start = horizontal ? at.top.toDouble() : at.left.toDouble();
    const double length = horizontal ? child.size().height.toDouble() : child.size().width.toDouble();
    const double along = horizontal ? point.y : point.x;
    const double distance = along < start ? start - along : along >= start + length ? along - (start + length) : 0;
    // Along the inline axis only breaks ties (the items of a row flexbox lie side by side).
    const double crossStart = horizontal ? at.left.toDouble() : at.top.toDouble();
    const double crossLength = horizontal ? child.size().width.toDouble() : child.size().height.toDouble();
    const double cross = horizontal ? point.x : point.y;
    const double crossDistance = cross < crossStart ? crossStart - cross : cross >= crossStart + crossLength ? cross - (crossStart + crossLength) : 0;
    if (distance < bestDistance[kind] || (distance == bestDistance[kind] && crossDistance < bestInline[kind])) {
      bestDistance[kind] = distance;
      bestInline[kind] = crossDistance;
      best[kind] = &child;
      bestOrigin[kind] = at;
    }
  }
  const int pick = best[0] ? 0 : 1;
  if (!best[pick]) return std::nullopt;
  const layout::LayoutObject* chosen = best[pick]->layoutObject();
  // Measured in Chrome: a table is not entered from outside it; the position is before it or after it, by the side of its middle. A
  // control drawn as a replaced box (select, checkbox) is not entered either, and the position is always before it.
  const bool opaque = chosen && chosen->isBox() &&
                      (static_cast<const layout::LayoutBox*>(chosen)->formattingContextKind() == layout::FormattingContextKind::Table ||
                       isAtomicControl(chosen->node()));
  if (opaque) {
    if (dom::Node* node = nodeOf(*chosen)) {
      const double middle = horizontal ? bestOrigin[pick].left.toDouble() + best[pick]->size().width.toDouble() / 2
                                       : bestOrigin[pick].top.toDouble() + best[pick]->size().height.toDouble() / 2;
      return beforeNode(*node, !isAtomicControl(chosen->node()) && (horizontal ? point.x : point.y) >= middle);
    }
  }
  return positionInBox(*best[pick], bestOrigin[pick], point, depth + 1);
}

std::optional<Position> positionInBox(const PhysicalBoxFragment& box, PhysicalOffset origin, gfx::DoublePoint point, int depth) {
  const layout::LayoutObject* object = box.layoutObject();
  if (!object || depth > 64) return std::nullopt;
  // A checkbox, radio, select and the like are one unit: a point directly over one answers the place before it in its parent.
  if (isAtomicControl(object->node())) return beforeNode(*object->node(), false);
  if (object->isReplaced()) {
    const bool horizontal = box.style().isHorizontalWritingMode();
    const double mid = (horizontal ? origin.left.toDouble() + box.size().width.toDouble() / 2 : origin.top.toDouble() + box.size().height.toDouble() / 2);
    return positionForBox(*object, (horizontal ? point.x : point.y) >= mid);
  }
  // Inline content: the line the point is at; above the first line its start, below the last line its end.
  const bool horizontal = box.style().isHorizontalWritingMode();
  std::vector<std::pair<const layout::PhysicalLineBoxFragment*, PhysicalOffset>> lines;
  for (const layout::PhysicalFragmentLink& link : box.children())
    if (link.fragment->isLineBox()) lines.push_back({static_cast<const layout::PhysicalLineBoxFragment*>(link.fragment.get()), origin + link.offset});
  if (!lines.empty()) {
    // Lines follow each other along the block axis: down a horizontal block, and leftwards in vertical-rl and sideways-rl.
    const gfx::WritingMode mode = box.style().writingMode();
    const bool leftwards = mode == gfx::WritingMode::VerticalRl || mode == gfx::WritingMode::SidewaysRl;
    auto startOf = [&](size_t i) {
      if (horizontal) return lines[i].second.top.toDouble();
      return leftwards ? -(lines[i].second.left.toDouble() + lines[i].first->size().width.toDouble()) : lines[i].second.left.toDouble();
    };
    auto endOf = [&](size_t i) { return startOf(i) + (horizontal ? lines[i].first->size().height.toDouble() : lines[i].first->size().width.toDouble()); };
    const double along = horizontal ? point.y : leftwards ? -point.x : point.x;
    size_t index = 0;
    LineEdge edge = LineEdge::None;
    if (along < startOf(0)) {
      edge = LineEdge::Start;
    } else {
      while (index + 1 < lines.size() && startOf(index + 1) <= along) ++index;
      if (index + 1 == lines.size() && along >= endOf(index)) edge = LineEdge::End;
    }
    if (std::optional<Position> p = positionInLine(*lines[index].first, lines[index].second, point, edge)) return p;
    return positionForBox(*object, false);
  }
  if (std::optional<Position> p = positionInChildren(box, origin, point, depth)) return p;
  return positionForBox(*object, false);
}

// A text field or textarea: a widget whose caret position is an offset in its value (CSSOM View §7, the text-entry step).
bool isTextEntryWidget(const dom::Element& host) {
  if (dynamic_cast<const html::HTMLTextAreaElement*>(&host)) return true;
  const auto* input = dynamic_cast<const html::HTMLInputElement*>(&host);
  return input && (html::forms::isTextInputType(input->inputType()) || input->inputType() == html::forms::InputType::Number);
}

// The offset in a text control's value of a position in its inner editor (a Text node holding the whole value, or the empty editor).
uint32_t valueOffsetOf(const Position& pos) {
  if (!pos.first || !pos.first->isTextNode()) return 0;
  const dom::Node* editor = pos.first->parentNode();
  const bool inEditor = editor && editor->isElementNode() && static_cast<const dom::Element*>(editor)->idAttribute() == "inner-editor";
  return inEditor ? pos.second : 0;
}

// Whether `root` is a shadow-including inclusive ancestor of a root the caller named.
bool isNamedByCaller(const dom::ShadowRoot& root, const std::vector<RefPtr<dom::ShadowRoot>>& allowed) {
  for (const RefPtr<dom::ShadowRoot>& named : allowed) {
    const dom::ShadowRoot* r = named.get();
    for (int guard = 0; r && guard < 64; ++guard) {
      if (r == &root) return true;
      dom::ContainerNode& up = r->host().treeScope().rootNode();
      r = up.isShadowRoot() ? static_cast<const dom::ShadowRoot*>(&up) : nullptr;
    }
  }
  return false;
}

// CSSOM View §7: a position inside a shadow tree the caller did not name is answered from outside it: the text entry widget
// that hosts a user-agent inner editor with the offset in its value, otherwise the host's place in its parent. Chrome's
// caretRangeFromPoint (`textControlOffsets` false) never looks inside a control.
Position positionSeenFrom(Position pos, const std::vector<RefPtr<dom::ShadowRoot>>& allowed, bool textControlOffsets) {
  for (int guard = 0; pos.first && guard < 64; ++guard) {
    auto* root = pos.first->treeScope().rootNode().isShadowRoot() ? static_cast<dom::ShadowRoot*>(&pos.first->treeScope().rootNode()) : nullptr;
    if (!root) break;
    if (!root->isUserAgent() && isNamedByCaller(*root, allowed)) break;
    dom::Element& host = root->host();
    if (textControlOffsets && root->isUserAgent() && isTextEntryWidget(host)) pos = {&host, valueOffsetOf(pos)};
    else pos = beforeNode(host, false);
  }
  return pos;
}

std::optional<Position> positionAt(dom::Document& document, double x, double y) {
  HitTestResult result;
  if (!hitDocumentAt(document, x, y, HitTestRequest::ReadOnly | HitTestRequest::Active | HitTestRequest::TextOffsets, result)) return std::nullopt;
  // Measured in Chrome: over an image map's area there is no caret position.
  if (dynamic_cast<const html::HTMLAreaElement*>(result.innerNode)) return std::nullopt;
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
  Position seen = positionSeenFrom(*pos, options.shadowRoots, true);
  if (!seen.first) return nullptr;
  return dom::CaretPosition::create(*seen.first, seen.second);
}

RefPtr<dom::Range> caretRangeFromPoint(dom::Document& document, double x, double y) {
  std::optional<Position> pos = positionAt(document, x, y);
  if (!pos || !pos->first) return nullptr;
  Position seen = positionSeenFrom(*pos, {}, false);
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
