// The hit-test walk (docs/design/paint.md §7). Every function here answers "is the point inside what paint draws here, and
// what is it?" for the piece of the paint traversal in stacking/layer_painter.cpp that has the same name.
#include "paint/hit_test/hit_walk.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/box/box_geometry.h"
#include "paint/foreign_paint.h"
#include "paint/property_trees.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

using layout::PhysicalBoxFragment;
using layout::PhysicalOffset;

constexpr int kMaxFrameDepth = 8;

// A box past a -webkit-line-clamp point, in a collapsed track or hidden by position-visibility is not drawn, so it is not hit
// (as paint: the flag is read from the box's first fragment).
bool isHiddenForPaint(const layout::LayoutObject* o, const PhysicalBoxFragment* fallback) {
  if (o && o->isBox() && !o->isView())
    if (const PhysicalBoxFragment* first = static_cast<const layout::LayoutBox*>(o)->firstFragment()) return first->isHiddenForPaint();
  return fallback && fallback->isHiddenForPaint();
}

bool isFloat(const PhysicalBoxFragment& f) {
  return f.boxType() == PhysicalBoxFragment::BoxType::Floating || (f.layoutObject() && f.layoutObject()->isFloating());
}

// CSS 2.1 Appendix E step 7, CSS Flexbox 1 §4.3, CSS Grid 2: painted as one pseudo stacking context (Blink IsPaintedAtomically).
bool isPaintedAtomically(const PhysicalBoxFragment& f) {
  if (f.boxType() == PhysicalBoxFragment::BoxType::AtomicInline) return true;
  const layout::LayoutObject* o = f.layoutObject();
  if (!o || !o->isBox() || o->isOutOfFlowPositioned()) return false;
  const layout::LayoutBox* parent = o->parentBox();
  if (!parent || parent != o->parent()) return false;
  const layout::FormattingContextKind kind = parent->formattingContextKind();
  return kind == layout::FormattingContextKind::Flex || kind == layout::FormattingContextKind::Grid;
}

// CSS Tables 3 §3: rows, row groups, <col> and <colgroup> are never under a pointer by themselves, only their cells are (their
// backgrounds are painted through the cells; Blink: a table part other than a cell does not hit-test its own box). A point in a
// border-spacing gap hits the table.
bool isTableTrack(const layout::LayoutObject* o) {
  if (!o) return false;
  using D = style::EDisplay;
  const D d = o->style().display();
  return d == D::TableRow || d == D::TableRowGroup || d == D::TableHeaderGroup || d == D::TableFooterGroup || d == D::TableColumn ||
         d == D::TableColumnGroup;
}

// CSS Transforms 2 backface-visibility: the plane's normal, carried through the inverse transpose, points away from the viewer.
bool facesAway(const gfx::Transform& m) {
  std::optional<gfx::Transform> inverse = m.inverse();
  return inverse && inverse->at(2, 2) < -1e-6;
}

bool contains(PhysicalOffset offset, layout::PhysicalSize size, gfx::DoublePoint p) {
  const double x = offset.left.toDouble(), y = offset.top.toDouble();
  return p.x >= x && p.y >= y && p.x < x + size.width.toDouble() && p.y < y + size.height.toDouble();
}

// The element a node answers for: itself, or the element around it (a shadow root's host for a node directly in the tree).
dom::Element* elementOf(dom::Node* node) {
  if (!node) return nullptr;
  if (node->isElementNode()) return static_cast<dom::Element*>(node);
  dom::Node* parent = node->parentNode();
  if (!parent) return nullptr;
  if (parent->isElementNode()) return static_cast<dom::Element*>(parent);
  return parent->isShadowRoot() ? &static_cast<dom::ShadowRoot*>(parent)->host() : nullptr;
}

// CSS Backgrounds 3 §5.5: the border edge with its radii, for the box fragment `f` at `offset`.
bool insideBorderShape(const PhysicalBoxFragment& f, PhysicalOffset offset, gfx::DoublePoint p) {
  const style::ComputedStyle& s = f.style();
  gfx::Rect rect(offset.left.toFloat(), offset.top.toFloat(), f.size().width.toFloat(), f.size().height.toFloat());
  gfx::RoundedRect shape = box::borderRoundedRect(s, rect, box::fragmentSides(f, s));
  return !shape.isRounded() || roundedRectContains(shape, p);
}

// Blink's LayoutObject::NodeForHitTest finds no node for the text of an open-quote or close-quote (it sits inside an anonymous
// LayoutQuote, not directly in the pseudo-element), so the point belongs to the nearest enclosing box that is not inline-level.
// Measured in Chrome: an inline q, a span::before { content: open-quote } and a nested q answer the block around them, a block q
// itself. Deliberate Chrome parity, not spec behaviour.
const layout::LayoutObject& hitObjectFor(const layout::LayoutText& text) {
  const style::ContentItem* item = text.contentItem();
  if (!item || (item->kind != style::ContentItem::Kind::OpenQuote && item->kind != style::ContentItem::Kind::CloseQuote)) return text;
  const layout::LayoutObject* target = text.parent();
  while (target && (target->isInlineLevel() || !target->node())) target = target->parent();
  return target ? *target : text;
}

}  // namespace

HitWalk::HitWalk(const PaintLayerTree& layers, const PropertyTrees& trees, gfx::DoublePoint viewportPoint, const HitTestRequest& request,
                 HitTestResult& result, int depth)
    : layers_(layers), trees_(trees), request_(request), result_(&result), spaces_(trees, viewportPoint), depth_(depth) {}

bool HitWalk::run() {
  if (layers_.isEmpty()) return false;
  hitLayer(layers_.root());
  if (!result_->layoutObject && !result_->boxFragment) {
    // Nothing but the canvas is there: the nearest-position search of a caret starts at the document's root box.
    const auto& view = static_cast<const layout::LayoutBox&>(layers_.root().layoutObject());
    const BoxPaintProperties* props = trees_.propertiesFor(view);
    std::optional<PlanePoint> local = props ? spaces_.localPoint(props->contents) : std::nullopt;
    if (local && view.firstFragment()) {
      result_->boxFragment = view.firstFragment();
      result_->spacePoint = local->point;
    }
  }
  return result_->layoutObject != nullptr || !result_->listBased.empty();
}

// --- policy -----------------------------------------------------------------------------------------------------------

bool HitWalk::isInert(const layout::LayoutObject& object) {
  const layout::LayoutObject* withNode = &object;
  while (withNode && !withNode->node()) withNode = withNode->parent();
  const dom::Element* element = withNode ? elementOf(withNode->node()) : nullptr;
  if (!element) return false;
  auto [it, isNew] = inert_.try_emplace(element, false);
  if (isNew) it->second = element->isInert();   // HTML §6.3 "inert subtrees", including what a modal dialog blocks
  return it->second;
}

// CSS UI 4 pointer-events (for HTML boxes only `none` differs from `auto`; SVG's values go through ForeignPainter), CSS
// Display 4 visibility, HTML §6.3 inert (hit testing skips an inert node as it does pointer-events: none).
bool HitWalk::visibleToHit(const layout::LayoutObject& object, const style::ComputedStyle& s) {
  if (s.visibility() != style::EVisibility::Visible) return false;
  if (request_.has(HitTestRequest::IgnorePointerEventsNone)) return true;
  return s.pointerEvents() != style::EPointerEvents::None && !isInert(object);
}

const BoxPaintProperties* HitWalk::propertiesOf(const PhysicalBoxFragment& f) const {
  return f.layoutObject() && !f.isInlineBox() ? trees_.propertiesFor(*f.layoutObject()) : nullptr;
}

bool HitWalk::ownsSelfPaintingLayer(const layout::LayoutObject* o) const {
  if (!o) return false;
  const PaintLayer* l = layers_.layerOwnedBy(*o);
  return l && l->isSelfPaintingLayer();
}

bool HitWalk::belongsToInlineLayer(const layout::LayoutObject* o) const { return o && selfPaintingInlineFor(*o, layers_); }

bool HitWalk::record(const layout::LayoutObject& object, dom::Node* nodeOverride, PhysicalOffset offset, const PlanePoint& local,
                     const PhysicalBoxFragment* box, bool addToList) {
  dom::Node* node = nodeOverride;
  if (!node) {
    const layout::LayoutObject* withNode = &object;
    while (withNode && !withNode->node()) withNode = withNode->parent();
    node = withNode ? withNode->node() : nullptr;
  }
  dom::Element* element = elementOf(node);
  if (!element) return false;   // the document itself (LayoutView): the caller falls back to the root element
  if (!result_->layoutObject) {
    result_->innerNode = node;
    result_->innerElement = element;
    result_->layoutObject = &object;
    result_->document = &element->document();
    result_->localPoint = {gfx::LayoutUnit(local.point.x - offset.left.toDouble()), gfx::LayoutUnit(local.point.y - offset.top.toDouble())};
    result_->boxFragment = box;
    result_->boxOrigin = {offset.left.toDouble(), offset.top.toDouble()};
    result_->spacePoint = local.point;
    result_->lineBox = line_;
    result_->lineOrigin = lineOrigin_;
  }
  if (!request_.has(HitTestRequest::ListBased)) return true;
  // Children are tested before their parents, so the list is top-most first; ancestors join when their own boxes are hit.
  // Text adds nothing of its own (Chrome lists an element only when its own box is hit), and an image map's area is not listed.
  if (!addToList) return false;
  if (listed_.insert(element).second) result_->listBased.push_back(element);
  return false;
}

// --- layers -----------------------------------------------------------------------------------------------------------

bool HitWalk::hitList(const std::vector<PaintLayer*>& list) {
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    const BoxPaintProperties* p = trees_.propertiesFor((*it)->layoutObject());
    if (p && p->renderingContext != 0 && p->plane) continue;   // a plane of a 3D context: sorted by depth with its context
    if (hitLayer(**it)) return true;
  }
  return false;
}

bool HitWalk::hitLayer(const PaintLayer& layer) {
  if (isHiddenForPaint(&layer.layoutObject(), nullptr)) return false;
  const BoxPaintProperties* props = trees_.propertiesFor(layer.layoutObject());
  if (!props) return false;
  if (props->contextRoot) return hit3dContext(layer);
  if (props->backfaceHidden && facesAway(trees_.transformToAncestor(props->local.transform, 0))) return false;
  return hitLayerContents(layer, *props);
}

bool HitWalk::hitLayerContents(const PaintLayer& layer, const BoxPaintProperties& props) {
  return layer.isInline() ? hitInlineLayerContents(layer, props) : hitBoxLayerContents(layer, props);
}

// Reverse of paintBoxLayerContents: top layer, positive z-order, z-index 0 / auto, the fragments' inline content, floats and
// block backgrounds, negative z-order, the box's own background.
bool HitWalk::hitBoxLayerContents(const PaintLayer& layer, const BoxPaintProperties& props) {
  const auto& box = static_cast<const layout::LayoutBox&>(layer.layoutObject());
  const bool isRoot = box.isView(), sc = layer.isStackingContext();
  const size_t fragments = std::max<size_t>(1, box.layoutResults().size());
  auto offsetOf = [&](size_t i) {
    if (i == 0) return props.paintOffset;
    return props.paintOffset + (layout::fragmentOffsetInRoot(box, i) - layout::fragmentOffsetInRoot(box, 0));
  };
  if (isRoot) {
    // CSS Position 4: the top layer is above everything, the last element first.
    const auto& top = layers_.topLayerList();
    for (auto it = top.rbegin(); it != top.rend(); ++it)
      if (hitLayer(**it)) return true;
  }
  if (sc && (hitList(layer.positiveZOrderList()) || hitList(layer.normalFlowAndZeroList()))) return true;
  for (size_t i = fragments; i-- > 0;) {
    const PhysicalBoxFragment* f = box.fragment(i);
    if (!f) continue;
    const PhysicalOffset offset = offsetOf(i);
    if (hitChildren(*f, offset, props.contents, Phase::Foreground)) return true;
    if (!isRoot && hitSelfForeground(*f, offset, props.local)) return true;
    if (hitChildren(*f, offset, props.contents, Phase::Float) || hitChildren(*f, offset, props.contents, Phase::Background)) return true;
  }
  if (sc && hitList(layer.negativeZOrderList())) return true;
  if (isRoot) return false;   // the canvas is not an element: the caller answers the root element
  for (size_t i = fragments; i-- > 0;)
    if (const PhysicalBoxFragment* f = box.fragment(i))
      if (hitSelfBackground(*f, offsetOf(i), props.local)) return true;
  return false;
}

// The boxes of a layered inline that are not in its line boxes: floats and blocks inside it (Blink's block-in-inline).
static void collectInlineBoxChildren(const layout::LayoutObject& parent, const PaintLayerTree& layers, std::vector<const layout::LayoutBox*>& out) {
  for (const layout::LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) {
    const PaintLayer* own = layers.layerOwnedBy(*c);
    const bool selfPainting = own && own->isSelfPaintingLayer();
    if (c->isInline()) {
      if (!selfPainting) collectInlineBoxChildren(*c, layers, out);
    } else if (c->isBox() && !selfPainting && !c->isInlineLevel()) {
      out.push_back(static_cast<const layout::LayoutBox*>(c));
    }
  }
}

bool HitWalk::hitInlineLayerContents(const PaintLayer& layer, const BoxPaintProperties& props) {
  const auto& object = static_cast<const layout::LayoutInline&>(layer.layoutObject());
  const bool sc = layer.isStackingContext();
  std::vector<const layout::LayoutBox*> boxes;
  collectInlineBoxChildren(object, layers_, boxes);
  // The line boxes the inline has pieces in, each once and in order.
  std::vector<layout::InlineFragmentRef> lines;
  std::set<std::tuple<const layout::LayoutBox*, uint32_t, uint32_t>> seen;
  for (const layout::InlineFragmentRef& ref : object.fragmentRefs())
    if (ref.containingBox && seen.insert({ref.containingBox, ref.fragmentIndex, ref.lineIndex}).second) lines.push_back(ref);

  if (sc && (hitList(layer.positiveZOrderList()) || hitList(layer.normalFlowAndZeroList()))) return true;

  // The children of one line each self-painting inline owns: its own pieces and what it holds.
  auto forEachOwned = [&](auto&& fn) {
    for (size_t i = lines.size(); i-- > 0;) {
      const layout::InlineFragmentRef& ref = lines[i];
      const PhysicalBoxFragment* fragment = ref.containingBox->fragment(ref.fragmentIndex);
      const BoxPaintProperties* containing = trees_.propertiesFor(*ref.containingBox);
      if (!fragment || !containing || ref.lineIndex >= fragment->children().size()) continue;
      const layout::PhysicalFragmentLink& link = fragment->children()[ref.lineIndex];
      if (!link.fragment->isLineBox()) continue;
      const auto& line = static_cast<const layout::PhysicalLineBoxFragment&>(*link.fragment);
      PropertyTreeState state = props.local;
      state.transform = containing->contents.transform;
      state.clip = containing->contents.clip;
      const PhysicalOffset lineOffset = containing->paintOffset + link.offset;
      const auto& children = line.children();
      for (size_t c = children.size(); c-- > 0;) {
        const layout::LayoutObject* childObject = children[c].fragment->layoutObject();
        if (!childObject) continue;
        const layout::LayoutObject* key =
            childObject->isInline() && ownsSelfPaintingLayer(childObject) ? childObject : selfPaintingInlineFor(*childObject, layers_);
        if (key != &object) continue;
        const layout::PhysicalLineBoxFragment* savedLine = line_;
        const gfx::DoublePoint savedOrigin = lineOrigin_;
        line_ = &line;
        lineOrigin_ = {lineOffset.left.toDouble(), lineOffset.top.toDouble()};
        const bool stop = fn(children[c], lineOffset, state, childObject == &object);
        line_ = savedLine;
        lineOrigin_ = savedOrigin;
        if (stop) return true;
      }
    }
    return false;
  };
  // Inline content: what the inline holds (its own pieces' decorations come with the background below).
  if (forEachOwned([&](const layout::PhysicalFragmentLink& link, PhysicalOffset lineOffset, PropertyTreeState state, bool isOwnPiece) {
        return !isOwnPiece && hitLineChild(link, lineOffset, state);
      }))
    return true;
  PropertyTreeState local = props.local;
  for (auto phase : {Phase::Foreground, Phase::Float, Phase::Background})
    for (size_t i = boxes.size(); i-- > 0;) {
      const PhysicalBoxFragment* fragment = boxes[i]->firstFragment();
      const BoxPaintProperties* p = trees_.propertiesFor(*boxes[i]);
      if (fragment && p && hitBox(*fragment, p->paintOffset, phase, local)) return true;
    }
  if (sc && hitList(layer.negativeZOrderList())) return true;
  // Its own pieces: the inline box of each line.
  return forEachOwned([&](const layout::PhysicalFragmentLink& link, PhysicalOffset lineOffset, PropertyTreeState state, bool isOwnPiece) {
    return isOwnPiece && link.fragment->isBox() &&
           hitSelfRect(static_cast<const PhysicalBoxFragment&>(*link.fragment), lineOffset + link.offset, state);
  });
}

// CSS Transforms 2 "3D rendering contexts": the planes of the context are tried nearest first, by the depth at which the
// sight line meets them (paint draws them far to near, by its own depth sort).
bool HitWalk::hit3dContext(const PaintLayer& root) {
  std::vector<const PaintLayer*> planes;
  struct Collect {
    const PropertyTrees& trees;
    std::vector<const PaintLayer*>& out;
    void operator()(const PaintLayer& layer) {
      out.push_back(&layer);
      for (const std::vector<PaintLayer*>* list : {&layer.negativeZOrderList(), &layer.normalFlowAndZeroList(), &layer.positiveZOrderList()})
        for (const PaintLayer* child : *list) {
          const BoxPaintProperties* p = trees.propertiesFor(child->layoutObject());
          if (p && p->renderingContext != 0 && p->plane) (*this)(*child);
        }
    }
  };
  Collect{trees_, planes}(root);
  constexpr size_t kMaxPlanes = 1024;
  if (planes.size() > kMaxPlanes) planes.resize(kMaxPlanes);

  struct PlaneHit {
    double depth;
    size_t order;
    HitTestResult result;
  };
  std::vector<PlaneHit> hits;
  HitTestResult* const outer = result_;
  for (size_t i = 0; i < planes.size(); ++i) {
    const BoxPaintProperties* p = trees_.propertiesFor(planes[i]->layoutObject());
    if (!p || isHiddenForPaint(&planes[i]->layoutObject(), nullptr)) continue;
    if (p->backfaceHidden && facesAway(trees_.transformToAncestor(p->local.transform, 0))) continue;
    const std::optional<PlanePoint>& at = spaces_.plane(p->local.transform);
    if (!at) continue;
    PlaneHit hit{at->depth, i, {}};
    result_ = &hit.result;
    listed_.clear();
    hitLayerContents(*planes[i], *p);
    if (hit.result.layoutObject || !hit.result.listBased.empty()) hits.push_back(std::move(hit));
  }
  result_ = outer;
  listed_.clear();
  for (const dom::Element* e : outer->listBased) listed_.insert(e);
  std::stable_sort(hits.begin(), hits.end(), [](const PlaneHit& a, const PlaneHit& b) { return a.depth > b.depth; });
  for (PlaneHit& hit : hits) {
    std::vector<dom::Element*> own = std::move(hit.result.listBased);
    if (!outer->layoutObject && hit.result.layoutObject) {
      std::vector<dom::Element*> list = std::move(outer->listBased);
      *outer = std::move(hit.result);
      outer->listBased = std::move(list);
    }
    for (dom::Element* e : own)
      if (listed_.insert(e).second) outer->listBased.push_back(e);
    if (!request_.has(HitTestRequest::ListBased) && outer->layoutObject) return true;
  }
  return false;
}

// --- fragments --------------------------------------------------------------------------------------------------------

// Reverse of paintChildren for one phase.
bool HitWalk::hitChildren(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState contents, Phase phase) {
  if (f.children().empty()) return false;
  const layout::LayoutObject* object = f.layoutObject();
  // CSS Contain 2 §4.1: content-visibility: hidden skips the contents.
  if (object && object->isBox() && !object->isView() && object->style().contentVisibility() == style::EContentVisibility::Hidden) return false;
  const auto& children = f.children();
  for (size_t i = children.size(); i-- > 0;) {
    const layout::PhysicalFragment& child = *children[i].fragment;
    const PhysicalOffset childOffset = offset + children[i].offset;
    if (child.isBox()) {
      if (layers_.hasInlineLayers() && belongsToInlineLayer(child.layoutObject())) continue;
      if (hitBox(static_cast<const PhysicalBoxFragment&>(child), childOffset, phase, contents)) return true;
    } else if (child.isLineBox()) {
      if (phase == Phase::Foreground && hitLineBox(static_cast<const layout::PhysicalLineBoxFragment&>(child), childOffset, contents)) return true;
    } else if (child.isText() && phase == Phase::Foreground) {
      if (hitText(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, contents)) return true;
    }
  }
  return false;
}

// Reverse of paintBox.
bool HitWalk::hitBox(const PhysicalBoxFragment& f, PhysicalOffset offset, Phase phase, PropertyTreeState inherited) {
  const layout::LayoutObject* o = f.layoutObject();
  if (isHiddenForPaint(o, &f) || ownsSelfPaintingLayer(o)) return false;
  if (isFloat(f)) return phase == Phase::Float && hitAtomically(f, offset, inherited);
  if (isPaintedAtomically(f)) return phase == Phase::Foreground && hitAtomically(f, offset, inherited);
  if (f.isInlineBox()) return phase == Phase::Foreground && hitSelfRect(f, offset, inherited);   // Appendix E step 7
  const BoxPaintProperties* props = propertiesOf(f);
  const PropertyTreeState local = props ? props->local : inherited, contents = props ? props->contents : inherited;
  if (hitChildren(f, offset, contents, phase)) return true;
  if (phase == Phase::Foreground) return hitSelfForeground(f, offset, local);
  return phase == Phase::Background && hitSelfBackground(f, offset, local);
}

// Reverse of paintAtomically: the box and its content as one pseudo stacking context.
bool HitWalk::hitAtomically(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState inherited) {
  if (isHiddenForPaint(f.layoutObject(), &f)) return false;
  const BoxPaintProperties* props = propertiesOf(f);
  const PropertyTreeState local = props ? props->local : inherited, contents = props ? props->contents : inherited;
  return hitChildren(f, offset, contents, Phase::Foreground) || hitSelfForeground(f, offset, local) ||
         hitChildren(f, offset, contents, Phase::Float) || hitChildren(f, offset, contents, Phase::Background) ||
         hitSelfBackground(f, offset, local);
}

bool HitWalk::hitLineBox(const layout::PhysicalLineBoxFragment& line, PhysicalOffset offset, PropertyTreeState state) {
  const bool layered = layers_.hasInlineLayers();
  const layout::PhysicalLineBoxFragment* savedLine = line_;
  const gfx::DoublePoint savedOrigin = lineOrigin_;
  line_ = &line;
  lineOrigin_ = {offset.left.toDouble(), offset.top.toDouble()};
  bool stop = false;
  const auto& children = line.children();
  for (size_t i = children.size(); i-- > 0 && !stop;) {
    const layout::LayoutObject* object = children[i].fragment->layoutObject();
    if (layered && object && selfPaintingInlineFor(*object, layers_)) continue;   // left to its layer
    stop = hitLineChild(children[i], offset, state);
  }
  line_ = savedLine;
  lineOrigin_ = savedOrigin;
  return stop;
}

// The children of a line box are flat: text, inline boxes (each before what it holds) and atomic inlines.
bool HitWalk::hitLineChild(const layout::PhysicalFragmentLink& link, PhysicalOffset lineOffset, PropertyTreeState state) {
  const layout::PhysicalFragment& child = *link.fragment;
  const PhysicalOffset offset = lineOffset + link.offset;
  if (child.isText()) return hitText(static_cast<const layout::PhysicalTextFragment&>(child), offset, state);
  if (!child.isBox()) return false;
  const auto& box = static_cast<const PhysicalBoxFragment&>(child);
  // Whatever sits in a line next to the text is an atomic inline, however layout typed its fragment.
  if (!box.isInlineBox() && !isFloat(box) && !ownsSelfPaintingLayer(box.layoutObject())) return hitAtomically(box, offset, state);
  return hitBox(box, offset, Phase::Foreground, state);
}

// --- what is under the point ------------------------------------------------------------------------------------------

bool HitWalk::hitText(const layout::PhysicalTextFragment& t, PhysicalOffset offset, PropertyTreeState state) {
  std::optional<PlanePoint> local = spaces_.localPoint(state);
  if (!local || !contains(offset, t.size(), local->point)) return false;
  const layout::LayoutObject& object = t.layoutText();
  if (!visibleToHit(object, t.style())) return false;
  const layout::LayoutObject& target = hitObjectFor(t.layoutText());
  // A list-based test lists what is under the point and nothing for the quote itself; the boxes around it list themselves.
  if (&target != &object && request_.has(HitTestRequest::ListBased)) return false;
  const bool first = !result_->layoutObject;
  const bool stop = record(target, nullptr, offset, *local, nullptr, false);
  if (first && result_->layoutObject && request_.has(HitTestRequest::TextOffsets))
    result_->textPosition = textPositionAt(t, {local->point.x - offset.left.toDouble(), local->point.y - offset.top.toDouble()});
  return stop;
}

bool HitWalk::hitSelfRect(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState state) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return false;
  std::optional<PlanePoint> local = spaces_.localPoint(state);
  if (!local || !contains(offset, f.size(), local->point) || !visibleToHit(*o, f.style())) return false;
  if (!insideBorderShape(f, offset, local->point)) return false;
  if (o->isReplaced() && hitReplacedContent(f, offset, *local)) return true;
  return record(*o, nullptr, offset, *local, &f);
}

// Frame content (HTML §4.8.5) and image maps (HTML §4.8.14) lie inside a replaced box's content box.
bool HitWalk::hitReplacedContent(const PhysicalBoxFragment& f, PhysicalOffset offset, const PlanePoint& local) {
  const auto& replaced = static_cast<const layout::LayoutReplaced&>(*f.layoutObject());
  const layout::PhysicalRect content = f.contentBoxRect();
  const gfx::DoublePoint inContent{local.point.x - offset.left.toDouble() - content.x().toDouble(),
                                   local.point.y - offset.top.toDouble() - content.y().toDouble()};
  if (!(inContent.x >= 0 && inContent.y >= 0 && inContent.x < content.width().toDouble() && inContent.y < content.height().toDouble())) return false;
  using Kind = layout::LayoutReplaced::ReplacedKind;
  const Kind kind = replaced.replacedKind();
  if ((kind == Kind::IFrame || kind == Kind::Frame) && request_.has(HitTestRequest::AllowChildFrameContent) &&
      !request_.has(HitTestRequest::ListBased) && depth_ < kMaxFrameDepth)
    return hitChildFrame(replaced, inContent, request_, *result_, depth_ + 1);
  if ((kind == Kind::Image || kind == Kind::Object) && !request_.has(HitTestRequest::ListBased))
    if (dom::Element* area = imageMapAreaAt(replaced, f, {local.point.x - offset.left.toDouble(), local.point.y - offset.top.toDouble()}))
      return record(replaced, area, offset, local, &f);
  return false;
}

bool HitWalk::hitForeign(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState state) {
  const layout::LayoutObject* o = f.layoutObject();
  ForeignPainter* foreign = o ? foreignPainterFor(*o) : nullptr;
  if (!foreign) return false;
  std::optional<PlanePoint> local = spaces_.localPoint(state);
  if (!local) return false;
  const gfx::LayoutPoint p{gfx::LayoutUnit(local->point.x - offset.left.toDouble()), gfx::LayoutUnit(local->point.y - offset.top.toDouble())};
  return foreign->hitTest(*o, p, request_, *result_) && !request_.has(HitTestRequest::ListBased);
}

// Replaced and foreign boxes are hit with their content (Blink: LayoutReplaced and LayoutSVGRoot hit only in the foreground).
bool HitWalk::hitSelfForeground(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState local) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return false;
  if (hitForeign(f, offset, local)) return true;
  return (o->isReplaced() || o->isForeign()) && hitSelfRect(f, offset, local);
}

bool HitWalk::hitSelfBackground(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState local) {
  const layout::LayoutObject* o = f.layoutObject();
  return o && !o->isReplaced() && !o->isForeign() && !isTableTrack(o) && hitSelfRect(f, offset, local);
}

}  // namespace web::paint
