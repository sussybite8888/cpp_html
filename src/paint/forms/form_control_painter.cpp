// FormControlPainter (docs/design/paint.md §4): the entry the phase driver calls in BlockBackground for every box with
// `appearance` other than none. It recognizes the form controls among them (and the box tree's other boxes, for which it
// returns false at once), builds the Control description and hands it to the painter of that control's kind. A painter that
// returns true replaced the box's CSS decorations; false leaves them to BoxPainter.
//
// The controls are drawn from their host box and DOM state, not from the boxes of their UA shadow trees (which carry no
// decorations of their own and whose geometry follows the host's); the shadow parts that are boxes of their own (the
// text field's inner editor, a button's children, option rows, the legend) paint as ordinary content.
#include <cmath>
#include <cstdlib>

#include "dom/element.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "layout/forms/metrics.h"
#include "layout/layout_object.h"
#include "paint/forms/theme.h"
#include "paint/painters.h"

namespace web::paint {

namespace {

using namespace forms;
using layout::FormControlKind;

enum class Kind : uint8_t { None, PushButton, TextField, Checkbox, Radio, MenuList, Slider, Progress, Meter, ColorWell, Fieldset };

bool isDisabled(const dom::Element& e) { return e.isDisabledFormControl(); }

// Which native control the box is the host of. `appearance: auto` on any other element is not a control; an explicit
// appearance keyword on an element of another kind (CSS UI 4 §6 compat values) draws that control's frame.
Kind classify(const layout::LayoutObject& o, const style::ComputedStyle& s, const dom::Element& e) {
  if (!o.isBox() || o.isPseudoElement()) return Kind::None;
  const auto& box = static_cast<const layout::LayoutBox&>(o);
  const AtomicString& name = e.localName();
  if (e.isHTMLElement()) {
    if (name == "fieldset") return Kind::Fieldset;
    if (name == "progress") return Kind::Progress;
    if (name == "meter") return Kind::Meter;
  }
  switch (layout::formControlKindOf(box)) {
    case FormControlKind::Button: return Kind::PushButton;
    case FormControlKind::TextField: case FormControlKind::TextArea: case FormControlKind::DateTime: return Kind::TextField;
    case FormControlKind::Checkbox: return Kind::Checkbox;
    case FormControlKind::Radio: return Kind::Radio;
    case FormControlKind::MenuList: return Kind::MenuList;
    case FormControlKind::Range: return Kind::Slider;
    case FormControlKind::Color: return Kind::ColorWell;
    case FormControlKind::File: case FormControlKind::ListBox: return Kind::None;   // file: its button is a box of its own
    case FormControlKind::None: break;
  }
  // The file selector button: an <input type=button> in the file input's UA shadow tree (formControlKindOf sees it as
  // a plain button already; kept for hosts whose layout object lacks the HTML element wrapper).
  using A = style::EAppearance;
  switch (s.appearance()) {
    case A::Button: case A::PushButton: case A::SquareButton: return Kind::PushButton;
    case A::Textfield: case A::Searchfield: case A::Textarea: return Kind::TextField;
    default: return Kind::None;
  }
}

}  // namespace

bool FormControlPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (phase != PaintPhase::BlockBackground) return false;
  const layout::LayoutObject* o = f.layoutObject();
  if (!o || !o->node() || !o->node()->isElementNode()) return false;
  const style::ComputedStyle& s = f.style();
  if (s.appearance() == style::EAppearance::None) return false;
  const auto& element = static_cast<const dom::Element&>(*o->node());
  const Kind kind = classify(*o, s, element);
  if (kind == Kind::None) return false;
  if (s.visibility() != style::EVisibility::Visible) return true;   // nothing is drawn, and the CSS box would not be either

  Control c{f, offset, ctx, s, &element, &element, box::computeBoxGeometry(f, offset, s), {}};
  c.rect = c.geometry.borderBox;
  c.disabled = isDisabled(element);
  c.hovered = element.hovered() && !c.disabled;
  c.active = element.active() && !c.disabled;
  c.focused = element.focused();
  if (c.rect.isEmpty()) return true;
  const gfx::Rect cull = ctx.cullRectInLocalSpace();
  if (!cull.isEmpty() && !c.rect.inflated(8, 8).intersects(cull)) return true;

  switch (kind) {
    case Kind::PushButton: return paintPushButton(c);
    case Kind::TextField: return paintTextField(c);
    case Kind::Checkbox: return paintCheckbox(c, false);
    case Kind::Radio: return paintCheckbox(c, true);
    case Kind::MenuList: return paintMenuList(c);
    case Kind::Slider: return paintSlider(c);
    case Kind::Progress: return paintProgress(c);
    case Kind::Meter: return paintMeter(c);
    case Kind::ColorWell: return paintColorWell(c);
    case Kind::Fieldset: return paintFieldset(c);
    case Kind::None: break;
  }
  return false;
}

}  // namespace web::paint
