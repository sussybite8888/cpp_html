// <select> as a drop-down (HTML §15.5.7 "The select element"; Chrome's menulist theme, LayoutThemeMac): the frame and
// background of a text field, the selected option's label (layout builds no box for it) and the popup arrow. A styled
// menulist (author background or border) keeps its CSS box and gets the label and arrow only (Blink: menulist-button).
// A list box is an ordinary CSS box with its option rows and needs nothing here.
#include <algorithm>

#include "dom/element.h"
#include "html/elements/forms/html_select_element.h"
#include "layout/length_utils.h"
#include "paint/forms/control_text.h"
#include "paint/forms/theme.h"
#include "paint/painters.h"

namespace web::paint::forms {

namespace {

// Chrome's drop-down chevron, fitted to Chrome 156: 8px wide, 2px stroke, its tip 8px from the right edge.
void paintArrow(const Control& c, gfx::Color color) {
  const bool rtl = c.style.direction() == gfx::TextDirection::Rtl;
  const float cx = rtl ? c.rect.x + 9 : c.rect.right() - 9, cy = c.rect.y + c.rect.height / 2;
  gfx::Path chevron;
  chevron.moveTo({cx - 4.f, cy - 1.7f});
  chevron.lineTo({cx, cy + 2.3f});
  chevron.lineTo({cx + 4.f, cy - 1.7f});
  gfx::StrokeStyle stroke;
  stroke.width = 2.0f;
  stroke.cap = gfx::LineCap::Round;
  stroke.join = gfx::LineJoin::Round;
  c.builder().strokePath(std::move(chevron), stroke, gfx::Paint::solid(color));
}

String selectedLabel(const dom::Element& element) {
  const auto* select = dynamic_cast<const html::HTMLSelectElement*>(&element);
  if (!select) return String();
  for (const html::HTMLOptionElement* option : select->optionList())
    if (option->selected()) return option->label();
  return String();
}

}  // namespace

bool paintMenuList(const Control& c) {
  using namespace theme;
  const style::ComputedStyle& s = c.style;
  const gfx::Color expectedBorder = c.disabled ? kDisabledBorder : kBorder;
  const bool styled = !hasUaBackground(s, kField) || hasBorderRadius(s);
  const auto thin = [&](float w, style::EBorderStyle st) { return w == 1 && st == style::EBorderStyle::Solid; };
  const bool uaBorder = thin(s.borderTopWidth(), s.borderTopStyle()) && thin(s.borderRightWidth(), s.borderRightStyle()) &&
                        thin(s.borderBottomWidth(), s.borderBottomStyle()) && thin(s.borderLeftWidth(), s.borderLeftStyle());
  if (styled || !uaBorder) {
    BoxPainter::paint(c.fragment, c.offset, PaintPhase::BlockBackground, c.ctx);
  } else {
    gfx::Color border = c.disabled ? kDisabledBorder : c.hovered ? kHoverBorder : kBorder;
    paintCrispField(c, c.rect, border, c.disabled ? kDisabledFill : kField);
  }
  (void)expectedBorder;
  // The label sits in the inner box, 5px inside the border box's inline start edge (1px border, 4px padding) (LayoutThemeMac's popup padding).
  const bool rtl = s.direction() == gfx::TextDirection::Rtl;
  const String label = c.element ? selectedLabel(*c.element) : String();
  if (!label.isEmpty()) {
    const float arrowRoom = 20;   // layout's inner padding: 4px before the label, the arrow's room after it
    const float avail = std::max(0.f, c.rect.width - arrowRoom);
    const String shown = ellipsized(s, label, avail);
    DisplayListBuilder& b = c.builder();
    b.save();
    b.clipRect(c.rect);
    float baseline = c.offset.top.toFloat() + (c.fragment.firstBaseline() ? c.fragment.firstBaseline()->toFloat() : layout::inlineBoxHeight(s).ascent.toFloat());
    const float x = rtl ? c.rect.right() - 5 : c.rect.x + 5;
    drawText(c.ctx, s, shown.view(), x, baseline, c.currentColor());
    b.restore();
  }
  paintArrow(c, c.currentColor());
  return true;
}

bool paintListBox(const Control&) { return false; }

}  // namespace web::paint::forms
