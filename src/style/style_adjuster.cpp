// Post-cascade adjustments (docs/design/style.md §4 StyleAdjuster; Blink core/css/resolver/style_adjuster.cc).
// Created by w0-style; owned by style-cascade.
#include "style/style_adjuster.h"

#include "dom/document.h"
#include "style/computed/computed_value.h"
#include "style/style_resolver.h"

namespace web::style {

namespace {

bool isFlexOrGridContainer(EDisplay d) {
  return d == EDisplay::Flex || d == EDisplay::InlineFlex || d == EDisplay::Grid || d == EDisplay::InlineGrid ||
         d == EDisplay::WebkitBox || d == EDisplay::WebkitInlineBox;
}

const AtomicString& svgNamespace() {
  static const AtomicString ns("http://www.w3.org/2000/svg");
  return ns;
}

const AtomicString& mathMLNamespace() {
  static const AtomicString ns("http://www.w3.org/1998/Math/MathML");
  return ns;
}

// CSS Display 3 Appendix B ("unusual elements") as Chrome 156 applies it: display: contents computes to none on the
// HTML replaced and form-control elements whose contents are not CSS boxes; in SVG only <g>, <use>, <tspan> and an
// inner <svg> unbox (an outermost <svg>, including one directly in a <foreignObject>, does not); and on every MathML
// element.
bool contentsBecomesNone(const dom::Element& e) {
  if (e.isHTMLElement()) {
    static const char* const kNames[] = {"br", "wbr", "meter", "progress", "canvas", "embed", "object", "audio",
                                         "iframe", "img", "video", "frame", "frameset", "input", "textarea", "select"};
    for (const char* n : kNames) {
      if (e.localName() == n) return true;
    }
    return false;
  }
  if (e.namespaceURI() == mathMLNamespace()) return true;
  if (!(e.namespaceURI() == svgNamespace())) return false;
  const AtomicString& name = e.localName();
  if (name == "g" || name == "use" || name == "tspan") return false;
  if (name == "svg") {
    const dom::Element* parent = e.parentElement();
    const bool outermost = !parent || !(parent->namespaceURI() == svgNamespace()) || parent->localName() == "foreignObject";
    return outermost;
  }
  return true;
}

// HTML §15.3.13: the rendered legend of a fieldset (its first legend child, not floated or absolutely positioned) is
// blockified.
bool isRenderedLegend(const dom::Element& e, const ComputedStyleBuilder& b) {
  if (!e.isHTMLElement() || !(e.localName() == "legend")) return false;
  dom::Element* parent = e.parentElement();
  if (!parent || !parent->isHTMLElement() || !(parent->localName() == "fieldset")) return false;
  for (dom::Element* c = parent->firstElementChild(); c; c = c->nextElementSibling()) {
    if (c->isHTMLElement() && c->localName() == "legend") {
      if (c != &e) return false;
      break;
    }
  }
  return b.floating() == EFloat::None && b.position() != EPosition::Absolute && b.position() != EPosition::Fixed;
}

bool inTopLayer(const dom::Element& e) {
  for (const auto& t : e.document().topLayerElements()) {
    if (t.get() == &e) return true;
  }
  return false;
}

}  // namespace

EDisplay blockifiedDisplay(EDisplay d) {
  switch (d) {
    case EDisplay::Inline: case EDisplay::InlineBlock: case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup:
    case EDisplay::TableFooterGroup: case EDisplay::TableRow: case EDisplay::TableColumnGroup:
    case EDisplay::TableColumn: case EDisplay::TableCell: case EDisplay::TableCaption: case EDisplay::RubyText:
      return EDisplay::Block;
    case EDisplay::Ruby: return EDisplay::Block;  // CSS Ruby 1 §2.1: block ruby
    case EDisplay::InlineTable: return EDisplay::Table;
    case EDisplay::InlineFlex: return EDisplay::Flex;
    case EDisplay::InlineGrid: return EDisplay::Grid;
    case EDisplay::WebkitInlineBox: return EDisplay::WebkitBox;
    default: return d;
  }
}

void adjustComputedStyle(StyleResolverState& state) {
  ComputedStyleBuilder& b = state.style();
  const dom::PseudoKey& pseudo = state.pseudoKey();
  const bool isRoot = state.isRootElement();
  const dom::Element& element = state.element();
  EDisplay display = b.display();
  // The root element's stacking context is the LayoutView's root paint layer (paint.md §3.1), so the root is not
  // marked here.
  bool forcesStacking = false;

  if (pseudo.id == dom::PseudoId::Marker) {
    // CSS Lists 3 §3.1 (Blink StyleAdjuster): an outside marker is an inline-block, an inside one inline.
    if (display != EDisplay::None) {
      RefPtr<const css::CSSValue> pos = computedValueForProperty(css::PropertyId::ListStylePosition, b.style(), {});
      display = pos && pos->isKeyword(css::Keyword::Inside) ? EDisplay::Inline : EDisplay::InlineBlock;
      b.setDisplay(display);
    }
  } else if (display != EDisplay::None) {
    if (display == EDisplay::Contents) {
      // CSS Display 3 §2.8: the root cannot be display: contents; Appendix B unusual elements become none.
      if (isRoot) display = EDisplay::Block;
      else if (pseudo.isNone() && contentsBecomesNone(element)) display = EDisplay::None;
    }
    const bool topLayer = pseudo.isNone() && inTopLayer(element);
    if (topLayer) {
      // CSS Position 4 §2: an element in the top layer is absolutely positioned unless fixed.
      if (b.position() != EPosition::Absolute && b.position() != EPosition::Fixed) b.setPosition(EPosition::Absolute);
      forcesStacking = true;
    }
    // CSS 2.1 §9.7: absolutely positioned boxes do not float.
    const bool outOfFlow = b.position() == EPosition::Absolute || b.position() == EPosition::Fixed;
    if (outOfFlow) b.setFloating(EFloat::None);
    // CSS Display 3 §2.7 blockification: the root, floats, absolutely positioned boxes, flex/grid items and the
    // rendered legend.
    const ComputedStyle* layoutParent = state.layoutParentStyle();
    const bool flexOrGridItem = !isRoot && layoutParent && isFlexOrGridContainer(layoutParent->display()) &&
                                (pseudo.isNone() || pseudo.id == dom::PseudoId::Before || pseudo.id == dom::PseudoId::After);
    if (display != EDisplay::Contents && display != EDisplay::None &&
        (isRoot || b.floating() != EFloat::None || outOfFlow || flexOrGridItem ||
         (pseudo.isNone() && isRenderedLegend(element, b)))) {
      display = blockifiedDisplay(display);
    }
    // ARCHITECTURE.md §10: a flex or grid item with a z-index other than auto is a stacking context.
    if (flexOrGridItem && b.zIndex().has_value()) forcesStacking = true;
    b.setDisplay(display);
  }
  b.setForcesStackingContext(forcesStacking);
  b.setIsDocumentElement(isRoot);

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
  // Chrome 156 keeps outline-width and column-rule-width when their style is none (CSS UI 4 §3.3 and Multicol 1
  // §4.3 say 0): deliberately not adjusted (tests/probes/style-cascade row g6).
}

}  // namespace web::style
