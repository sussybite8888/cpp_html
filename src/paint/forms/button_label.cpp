// Push buttons (docs/design/paint.md §4; HTML §15.5.2 "The input element as a button"): the label of an <input> button drawn
// from the DOM, since layout sizes the control but gives the value text no box.
#include "dom/element.h"
#include "paint/painters.h"
#include "html/elements/forms/html_input_element.h"
#include "layout/length_utils.h"
#include "paint/forms/control_text.h"
#include "paint/forms/theme.h"

namespace web::paint::forms {

namespace {

// HTML §15.5.2: the label of a submit or reset button without a value is the user agent's.
String labelOf(const html::HTMLInputElement& input) {
  String label = input.value();
  if (!label.isEmpty()) return label;
  switch (input.inputType()) {
    case html::forms::InputType::Submit: return String(u"Submit");
    case html::forms::InputType::Reset: return String(u"Reset");
    default: return String();
  }
}

}  // namespace

void paintButtonLabel(const Control& c) {
  const auto* input = dynamic_cast<const html::HTMLInputElement*>(c.element);
  if (!input) return;
  using T = html::forms::InputType;
  if (input->inputType() != T::Submit && input->inputType() != T::Reset && input->inputType() != T::Button) return;
  const String label = labelOf(*input);
  if (label.isEmpty()) return;
  const layout::PhysicalRect content = c.fragment.contentBoxRect();
  const float left = c.offset.left.toFloat() + content.x().toFloat(), top = c.offset.top.toFloat() + content.y().toFloat();
  const float width = content.width().toFloat(), height = content.height().toFloat();
  const style::ComputedStyle& s = c.style;
  const float advance = measureText(s, label.view());
  // `text-align: center` of the UA sheet, and Blink's -internal-align-content-block: center for the line.
  float x = advance < width ? left + (width - advance) / 2 : left;
  // layout gives the control the baseline of its one line (Chrome's -internal-align-content-block: center splits the free
  // block space evenly around it); without one, the line is centered here.
  float baseline;
  if (c.fragment.firstBaseline()) {
    baseline = c.offset.top.toFloat() + c.fragment.firstBaseline()->toFloat();
  } else {
    const float lineHeight = layout::computedLineHeight(s).toFloat();
    baseline = baselineOfLine(s, top + (height > lineHeight ? (height - lineHeight) / 2 : 0));
  }
  DisplayListBuilder& b = c.builder();
  b.save();
  b.clipRect(gfx::Rect(left, top, width, height));
  drawText(c.ctx, s, label.view(), x, baseline, c.currentColor());
  b.restore();
}

bool paintPushButton(const Control& c) {
  const style::ComputedStyle& s = c.style;
  using namespace theme;
  const gfx::Color expectedBorder = c.cssDisabled ? kDisabledBorder : kBorder;
  const gfx::Color expectedFill = c.cssDisabled ? kDisabledCssFill : kButtonFill;
  // Blink's LayoutTheme::IsControlStyled: an author background or border switches the theme off and the CSS box is drawn.
  const bool styled = !hasUaBorder(s, expectedBorder, true, gfx::Color::black()) || !hasUaBackground(s, expectedFill) || hasBorderRadius(s);
  if (styled) {
    BoxPainter::paint(c.fragment, c.offset, PaintPhase::BlockBackground, c.ctx);
    paintButtonLabel(c);
    return true;
  }
  gfx::Color border = c.disabled ? kDisabledButtonBorder : kBorder, fill = c.disabled ? kDisabledButtonFill : kButtonFill;
  if (!c.disabled) {
    if (c.active) { border = kPressedBorder; fill = kPressedButtonFill; }
    else if (c.hovered) { border = kHoverBorder; fill = kHoverButtonFill; }
  }
  paintOuterShadow(c);
  paintRoundedBox(c, c.rect, 3, border, fill);
  paintButtonLabel(c);
  return true;
}

}  // namespace web::paint::forms
