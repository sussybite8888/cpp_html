// Physical fragments, the anchor query and sticky offsets (docs/design/layout.md §6). Created by w0-layout; owned
// afterwards by layout-block-sizing (StickyConstraints::computeOffset by layout-positioned).
#include "layout/fragment/physical_fragment.h"

#include "layout/fragment/fragment_data.h"
#include "layout/layout_object.h"

namespace web::layout {

PhysicalFragment::~PhysicalFragment() = default;

const style::ComputedStyle& PhysicalFragment::style() const {
  if (type_ == Type::LineBox) {
    const LayoutObject* cb = static_cast<const PhysicalLineBoxFragment*>(this)->containingBlockObject();
    return cb ? cb->style() : *style::ComputedStyle::initialStyle();
  }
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

const LayoutText& PhysicalTextFragment::layoutText() const { return static_cast<const LayoutText&>(*object_); }

StringView PhysicalTextFragment::text() const {
  if (!d_.itemsData) return StringView();
  return d_.itemsData->textContent.view().substr(d_.startOffset, d_.endOffset - d_.startOffset);
}

// --- AnchorQuery (CSS Anchor Positioning 1 §2: the last anchor in tree order wins, within anchor-scope) ---------

const AnchorReference* AnchorQuery::find(const AtomicString& name) const {
  auto it = named_.find(name);
  return it == named_.end() ? nullptr : &it->second.ref;
}

const AnchorReference* AnchorQuery::findImplicit(const LayoutObject& anchor) const {
  for (const AnchorReference& r : implicit_)
    if (r.anchor == &anchor) return &r;
  return nullptr;
}

void AnchorQuery::set(const AtomicString& name, AnchorReference ref, const style::AnchorScope* scope) {
  auto it = named_.find(name);
  if (it == named_.end() || it->second.ref.treeOrder <= ref.treeOrder) named_[name] = Entry{ref, scope};
}

void AnchorQuery::setImplicit(AnchorReference ref) {
  for (AnchorReference& r : implicit_)
    if (r.anchor == ref.anchor) { r = ref; return; }
  implicit_.push_back(ref);
}

void AnchorQuery::merge(const AnchorQuery& child, PhysicalOffset offset) {
  for (const auto& [name, e] : child.named_) {
    AnchorReference r = e.ref;
    r.rect = r.rect.moved(offset);
    set(name, r, e.scope);
  }
  for (AnchorReference r : child.implicit_) {
    r.rect = r.rect.moved(offset);
    setImplicit(r);
  }
}

// CSS Position 3 §3.4 sticky offset. Wave-0 stub (sticky adjustments are zero, layout.md §15); layout-positioned
// implements it together with the constraints it computes.
PhysicalOffset StickyConstraints::computeOffset(gfx::Point) const { return {}; }

}  // namespace web::layout
