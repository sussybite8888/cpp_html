// Physical fragments, the anchor query and sticky offsets (docs/design/layout.md §6). Created by w0-layout; owned
// afterwards by layout-block-sizing (StickyConstraints::computeOffset by layout-positioned).
#include "layout/fragment/physical_fragment.h"

#include <algorithm>

#include "layout/fragment/fragment_data.h"
#include "layout/inline/inline_item.h"
#include "layout/layout_object.h"
#include "style/types/anchor.h"

namespace web::layout {

PhysicalFragment::~PhysicalFragment() = default;

const style::ComputedStyle& PhysicalFragment::style() const {
  if (type_ == Type::LineBox) {
    const LayoutObject* cb = static_cast<const PhysicalLineBoxFragment*>(this)->containingBlockObject();
    return cb ? cb->style() : *style::ComputedStyle::initialStyle();
  }
  // CSS Pseudo 4 §2.3: the text of the first formatted line takes the style of the ::first-line variant of the inline items (the
  // fragment keeps that variant alive); the same for an inline box needs no more than the box's own style.
  if (isFirstLineStyle_ && type_ == Type::Text && object_)
    if (const style::ComputedStyle* firstLine = static_cast<const PhysicalTextFragment*>(this)->itemStyle()) return *firstLine;
  return object_ ? object_->style() : *style::ComputedStyle::initialStyle();
}

RefPtr<const PhysicalBoxFragment> PhysicalBoxFragment::create(Init init) {
  return adoptRef(new PhysicalBoxFragment(std::move(init)));
}

PhysicalBoxFragment::PhysicalBoxFragment(Init&& i)
    : PhysicalFragment(Type::Box, i.object, i.size, i.isFirstLineStyle), d_(std::move(i)) {}

PhysicalBoxFragment::~PhysicalBoxFragment() = default;

PhysicalRect PhysicalBoxFragment::paddingBoxRect() const {
  return {{d_.borders.left, d_.borders.top},
          {size_.width - d_.borders.horizontalSum(), size_.height - d_.borders.verticalSum()}};
}

PhysicalRect PhysicalBoxFragment::contentBoxRect() const {
  PhysicalRect r = paddingBoxRect();
  return {{r.x() + d_.padding.left, r.y() + d_.padding.top},
          {r.width() - d_.padding.horizontalSum(), r.height() - d_.padding.verticalSum()}};
}

RefPtr<const PhysicalLineBoxFragment> PhysicalLineBoxFragment::create(Init init) {
  return adoptRef(new PhysicalLineBoxFragment(std::move(init)));
}

PhysicalLineBoxFragment::PhysicalLineBoxFragment(Init&& i)
    : PhysicalFragment(Type::LineBox, nullptr, i.size, i.isFirstLine), d_(std::move(i)) {}

RefPtr<const PhysicalTextFragment> PhysicalTextFragment::create(Init init) {
  return adoptRef(new PhysicalTextFragment(std::move(init)));
}

PhysicalTextFragment::PhysicalTextFragment(Init&& i)
    : PhysicalFragment(Type::Text, i.text, i.size, i.isFirstLine), d_(std::move(i)) {}

// The style of the item this fragment was cut from (a first-line fragment's differs from the object's own).
const style::ComputedStyle* PhysicalTextFragment::itemStyle() const {
  if (!d_.itemsData) return nullptr;
  const std::vector<InlineItem>& items = d_.itemsData->items;
  auto covers = [&](const InlineItem& item) {
    return item.object == object_ && item.style && item.startOffset <= d_.startOffset && d_.startOffset < std::max(item.endOffset, item.startOffset + 1);
  };
  const uint32_t first = layoutText().firstItemIndex(), count = layoutText().itemCount();
  for (uint32_t i = first; i < items.size() && i < first + count; ++i)
    if (covers(items[i])) return items[i].style;
  for (const InlineItem& item : items)   // the object's items moved since (a rebuilt tree): find it the long way
    if (covers(item)) return item.style;
  return nullptr;
}

const LayoutText& PhysicalTextFragment::layoutText() const { return static_cast<const LayoutText&>(*object_); }

StringView PhysicalTextFragment::text() const {
  if (!d_.itemsData) return StringView();
  return d_.itemsData->textContent.view().substr(d_.startOffset, d_.endOffset - d_.startOffset);
}

// --- AnchorQuery (CSS Anchor Positioning 1 §2: the last anchor in tree order wins, within anchor-scope) ---------

namespace {

// Pre-order position of two objects of one tree, by the first ancestors that differ.
bool isBeforeInTreeOrder(const LayoutObject* a, const LayoutObject* b) {
  if (a == b || !a || !b) return false;
  std::vector<const LayoutObject*> chainA, chainB;
  for (const LayoutObject* o = a; o; o = o->parent()) chainA.push_back(o);
  for (const LayoutObject* o = b; o; o = o->parent()) chainB.push_back(o);
  int i = static_cast<int>(chainA.size()) - 1, j = static_cast<int>(chainB.size()) - 1;
  while (i >= 0 && j >= 0 && chainA[i] == chainB[j]) { --i; --j; }
  if (i < 0) return true;   // a is an ancestor of b
  if (j < 0) return false;  // b is an ancestor of a
  for (const LayoutObject* o = chainA[i]->nextSibling(); o; o = o->nextSibling())
    if (o == chainB[j]) return true;
  return false;
}

bool scopeCovers(const style::AnchorScope* scope, const AtomicString& name) {
  if (!scope || scope->mode == style::AnchorScope::Mode::None) return false;
  if (scope->mode == style::AnchorScope::Mode::All) return true;
  return std::find(scope->names.begin(), scope->names.end(), name) != scope->names.end();
}

}  // namespace

const std::vector<AnchorReference>* AnchorQuery::candidates(const AtomicString& name) const {
  auto it = named_.find(name);
  return it == named_.end() ? nullptr : &it->second;
}

const AnchorReference* AnchorQuery::find(const AtomicString& name) const {
  auto it = named_.find(name);
  return it == named_.end() || it->second.empty() ? nullptr : &it->second.back();
}

const AnchorReference* AnchorQuery::findImplicit(const LayoutObject& anchor) const {
  for (const AnchorReference& r : implicit_)
    if (r.anchor == &anchor) return &r;
  return nullptr;
}

void AnchorQuery::set(const AtomicString& name, AnchorReference ref, const style::AnchorScope*) {
  std::vector<AnchorReference>& list = named_[name];
  for (AnchorReference& r : list) {
    if (r.anchor != ref.anchor) continue;
    r.rect.uniteEvenIfEmpty(ref.rect);
    return;
  }
  const auto before = [&](const AnchorReference& r) {
    return r.treeOrder != ref.treeOrder ? r.treeOrder < ref.treeOrder : isBeforeInTreeOrder(r.anchor, ref.anchor);
  };
  auto at = list.begin();
  while (at != list.end() && before(*at)) ++at;
  // An in-flow anchor is acceptable to everything that could also accept one before it.
  if (!ref.isOutOfFlow) at = list.erase(list.begin(), at);
  list.insert(at, ref);
}

void AnchorQuery::setImplicit(AnchorReference ref) {
  for (AnchorReference& r : implicit_) {
    if (r.anchor != ref.anchor) continue;
    r.rect.uniteEvenIfEmpty(ref.rect);
    return;
  }
  implicit_.push_back(ref);
}

void AnchorQuery::merge(const AnchorQuery& child, PhysicalOffset offset, const style::AnchorScope* scope) {
  for (const auto& [name, list] : child.named_) {
    if (scopeCovers(scope, name)) continue;
    for (AnchorReference r : list) {
      r.rect = r.rect.moved(offset);
      set(name, r, nullptr);
    }
  }
  for (AnchorReference r : child.implicit_) {
    r.rect = r.rect.moved(offset);
    setImplicit(r);
  }
}

// CSS Position 3 §3.4: how far a sticky box moves to stay inside the scrollport minus its insets, without leaving its
// containing block. Top wins over bottom and left over right, in that the side checked last has the last word.
PhysicalOffset StickyConstraints::computeOffset(gfx::Point scrollOffset) const {
  const PhysicalRect constraining =
      constrainingRect.moved({LayoutUnit(scrollOffset.x), LayoutUnit(scrollOffset.y)});
  PhysicalOffset delta;
  if (right) {
    const LayoutUnit moved = constraining.right() - *right - stickyBoxRect.right();
    delta.left = gfx::layoutMax(gfx::layoutMin(moved, LayoutUnit()), containingBlockRect.x() - stickyBoxRect.x());
    delta.left = gfx::layoutMin(delta.left, LayoutUnit());
  }
  if (left) {
    const LayoutUnit moved = constraining.x() + *left - stickyBoxRect.x();
    if (moved > delta.left) {
      delta.left = gfx::layoutMin(moved, containingBlockRect.right() - stickyBoxRect.right());
      delta.left = gfx::layoutMax(delta.left, LayoutUnit());
    }
  }
  if (bottom) {
    const LayoutUnit moved = constraining.bottom() - *bottom - stickyBoxRect.bottom();
    delta.top = gfx::layoutMax(gfx::layoutMin(moved, LayoutUnit()), containingBlockRect.y() - stickyBoxRect.y());
    delta.top = gfx::layoutMin(delta.top, LayoutUnit());
  }
  if (top) {
    const LayoutUnit moved = constraining.y() + *top - stickyBoxRect.y();
    if (moved > delta.top) {
      delta.top = gfx::layoutMin(moved, containingBlockRect.bottom() - stickyBoxRect.bottom());
      delta.top = gfx::layoutMax(delta.top, LayoutUnit());
    }
  }
  return delta;
}

}  // namespace web::layout
