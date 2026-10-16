// Post-cascade adjustments (docs/design/style.md §4 StyleAdjuster). Created by w0-style with the rules the seed
// fields need; later owned by style-cascade (display:contents on unusual elements, form controls, <legend>,
// text-decoration propagation, zoom, content-visibility, root writing-mode propagation).
#include "dom/document.h"
#include "style/style_resolver.h"

namespace web::style {

namespace {

// CSS Display 3 §2.7: the blockified equivalent of an inner/outer display type.
EDisplay blockified(EDisplay d) {
  switch (d) {
    case EDisplay::Inline: case EDisplay::InlineBlock: case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup:
    case EDisplay::TableFooterGroup: case EDisplay::TableRow: case EDisplay::TableColumnGroup:
    case EDisplay::TableColumn: case EDisplay::TableCell: case EDisplay::TableCaption: case EDisplay::Ruby:
    case EDisplay::RubyText:
      return EDisplay::Block;
    case EDisplay::InlineTable: return EDisplay::Table;
    case EDisplay::InlineFlex: return EDisplay::Flex;
    case EDisplay::InlineGrid: return EDisplay::Grid;
    case EDisplay::WebkitInlineBox: return EDisplay::WebkitBox;
    default: return d;
  }
}

bool isFlexOrGridContainer(EDisplay d) {
  return d == EDisplay::Flex || d == EDisplay::InlineFlex || d == EDisplay::Grid || d == EDisplay::InlineGrid ||
         d == EDisplay::WebkitBox || d == EDisplay::WebkitInlineBox;
}

}  // namespace

void adjustComputedStyle(StyleResolverState& state) {
  ComputedStyleBuilder& b = state.style();
  const bool isRoot = state.pseudoKey().isNone() && state.document().documentElement() == &state.element();
  EDisplay display = b.display();
  if (display != EDisplay::None) {
    if (isRoot && display == EDisplay::Contents) display = EDisplay::Block;  // CSS Display 3 §2.8
    // CSS 2.1 §9.7: absolutely positioned boxes do not float.
    const bool outOfFlow = b.position() == EPosition::Absolute || b.position() == EPosition::Fixed;
    if (outOfFlow) b.setFloating(EFloat::None);
    // CSS Display 3 §2.7 blockification: the root, floats, absolutely positioned boxes and flex/grid items.
    const ComputedStyle* layoutParent = state.layoutParentStyle();
    const bool flexOrGridItem = !isRoot && state.pseudoKey().id != dom::PseudoId::Marker && layoutParent &&
                                isFlexOrGridContainer(layoutParent->display());
    if (display != EDisplay::Contents && (isRoot || b.floating() != EFloat::None || outOfFlow || flexOrGridItem)) {
      display = blockified(display);
    }
    b.setDisplay(display);
  }
  // CSS Overflow 3 §3.1: visible/clip become auto/hidden when the other axis scrolls.
  auto scrolls = [](EOverflow o) { return o != EOverflow::Visible && o != EOverflow::Clip; };
  if (scrolls(b.overflowX()) != scrolls(b.overflowY())) {
    auto promote = [](EOverflow o) {
      return o == EOverflow::Visible ? EOverflow::Auto : o == EOverflow::Clip ? EOverflow::Hidden : o;
    };
    b.setOverflowX(promote(b.overflowX()));
    b.setOverflowY(promote(b.overflowY()));
  }
  // CSS Backgrounds 3 §3.3: the computed border width is 0 when the border style is none or hidden.
  auto noBorder = [](EBorderStyle s) { return s == EBorderStyle::None || s == EBorderStyle::Hidden; };
  if (noBorder(b.borderTopStyle())) b.setBorderTopWidth(0);
  if (noBorder(b.borderRightStyle())) b.setBorderRightWidth(0);
  if (noBorder(b.borderBottomStyle())) b.setBorderBottomWidth(0);
  if (noBorder(b.borderLeftStyle())) b.setBorderLeftWidth(0);
}

}  // namespace web::style
