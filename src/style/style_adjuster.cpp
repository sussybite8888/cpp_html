// Post-cascade adjustments (docs/design/style.md §4 StyleAdjuster; Blink core/css/resolver/style_adjuster.cc).
// Created by w0-style; owned by style-cascade.
#include "style/style_adjuster.h"

#include "dom/document.h"
#include "style/builder/converters.h"
#include "style/builder/style_builder.h"
#include "style/computed/computed_value.h"
#include "style/style_resolver.h"

namespace web::style {

namespace {

// Blink ComputedStyle::IsDisplayFlexibleOrGridBox: -webkit-box (the deprecated flexbox) is not one, so its children keep
// `inline`, `table-cell`, `ruby` and so on (Chrome 156 probes, props-box-display).
bool isFlexOrGridContainer(EDisplay d) {
  return d == EDisplay::Flex || d == EDisplay::InlineFlex || d == EDisplay::Grid || d == EDisplay::InlineGrid;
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

// The text-decoration-line bits of a computed value (none, a keyword or a space-separated list).
uint8_t decorationLines(const css::CSSValue* v) {
  if (!v) return 0;
  auto bit = [](css::Keyword k) -> uint8_t {
    switch (k) {
      case css::Keyword::Underline: return AppliedTextDecoration::kUnderline;
      case css::Keyword::Overline: return AppliedTextDecoration::kOverline;
      case css::Keyword::LineThrough: return AppliedTextDecoration::kLineThrough;
      case css::Keyword::Blink: return AppliedTextDecoration::kBlink;
      case css::Keyword::SpellingError: return AppliedTextDecoration::kSpellingError;
      case css::Keyword::GrammarError: return AppliedTextDecoration::kGrammarError;
      default: return 0;
    }
  };
  if (v->is<css::CSSValueList>()) {
    uint8_t lines = 0;
    for (const auto& item : v->to<css::CSSValueList>().items()) {
      if (item) lines |= bit(builder::keywordOf(*item));
    }
    return lines;
  }
  return bit(builder::keywordOf(*v));
}

// CSS Text Decoration 3 §2.1 as Chrome 156 propagates (Blink StopPropagateTextDecorations): atomic inline-level
// boxes, floats, absolutely positioned boxes, ruby text, inline math and an outermost <svg> do not receive their
// ancestors' decorations (probed: tests/probes/style-cascade row g7 and the StyleAdjuster test).
bool stopsDecorationPropagation(const ComputedStyleBuilder& b, const dom::Element& e, const dom::PseudoKey& pseudo) {
  switch (b.display()) {
    case EDisplay::InlineBlock: case EDisplay::InlineTable: case EDisplay::InlineFlex: case EDisplay::InlineGrid:
    case EDisplay::WebkitInlineBox: case EDisplay::RubyText: case EDisplay::Math:
      return true;
    default: break;
  }
  if (b.floating() != EFloat::None || b.position() == EPosition::Absolute || b.position() == EPosition::Fixed) {
    return true;
  }
  if (!pseudo.isNone()) return false;
  if (e.isHTMLElement() && e.localName() == "rt") return true;
  if (e.namespaceURI() == svgNamespace() && e.localName() == "svg") {
    const dom::Element* parent = e.parentElement();
    return !parent || !(parent->namespaceURI() == svgNamespace()) || parent->localName() == "foreignObject";
  }
  return false;
}

void applyTextDecorations(StyleResolverState& state, const dom::Element& element, const dom::PseudoKey& pseudo) {
  ComputedStyleBuilder& b = state.style();
  AppliedTextDecorations applied = b.appliedTextDecorations();  // inherited from the parent style
  if (stopsDecorationPropagation(b, element, pseudo)) applied = AppliedTextDecorations();
  const ComputedStyle& style = b.style();
  // Blink OverridesTextDecorationColors: in quirks mode a <font color> recolors the decorations it inherits.
  if (pseudo.isNone() && element.isHTMLElement() && element.localName() == "font" &&
      element.document().inQuirksMode() && element.hasAttribute(dom::QualifiedName::attribute("color"))) {
    applied.overrideColors(style.visitedDependentColor(css::PropertyId::Color));
  }
  RefPtr<const css::CSSValue> line = computedValueForProperty(css::PropertyId::TextDecorationLine, style, {});
  if (uint8_t lines = decorationLines(line.get())) {
    AppliedTextDecoration d;
    d.lines = lines;
    if (auto v = computedValueForProperty(css::PropertyId::TextDecorationStyle, style, {})) {
      css::Keyword k = builder::keywordOf(*v);
      if (k != css::Keyword::Invalid) d.style = k;
    }
    d.color = style.visitedDependentColor(css::PropertyId::TextDecorationColor);
    if (auto v = computedValueForProperty(css::PropertyId::TextDecorationThickness, style, {})) {
      if (builder::keywordOf(*v) == css::Keyword::FromFont) d.thicknessFromFont = true;
      else d.thickness = builder::convertLengthOrAuto(state, *v);
    }
    if (auto v = computedValueForProperty(css::PropertyId::TextUnderlineOffset, style, {})) {
      d.underlineOffset = builder::convertLengthOrAuto(state, *v);
    }
    applied.add(d);
  }
  if (!(applied == b.appliedTextDecorations())) b.setAppliedTextDecorations(std::move(applied));
}

bool isHTML(const dom::Element& e, const char* name) { return e.isHTMLElement() && e.localName() == name; }

void applyInitial(StyleResolverState& state, css::PropertyId id) {
  builder::applyProperty(id, state, css::CSSWideKeywordValue::get(css::CSSWideKeyword::Initial));
}

// The keyword a property computes to, Invalid when it is not a keyword.
css::Keyword computedKeyword(const ComputedStyleBuilder& b, css::PropertyId id) {
  RefPtr<const css::CSSValue> v = computedValueForProperty(id, b.style(), {});
  return v ? builder::keywordOf(*v) : css::Keyword::Invalid;
}

bool isInlineDisplayType(EDisplay d) {
  return d == EDisplay::Inline || d == EDisplay::InlineBlock || d == EDisplay::InlineTable ||
         d == EDisplay::InlineFlex || d == EDisplay::InlineGrid || d == EDisplay::WebkitInlineBox || d == EDisplay::Math;
}

// Blink StyleAdjuster::AdjustStyleForHTMLElement (values from Chrome 156): a textarea's visible overflow is auto, a
// marquee clips; frames and framesets are static, unfloated blocks; a table resets the legacy -webkit-left/center/
// right alignment it inherits (from <center>, align=) to start.
void adjustForHTMLElement(StyleResolverState& state, const dom::Element& e) {
  ComputedStyleBuilder& b = state.style();
  if (isHTML(e, "textarea")) {
    if (b.overflowX() == EOverflow::Visible) b.setOverflowX(EOverflow::Auto);
    if (b.overflowY() == EOverflow::Visible) b.setOverflowY(EOverflow::Auto);
  } else if (isHTML(e, "marquee")) {
    b.setOverflowX(EOverflow::Hidden);
    b.setOverflowY(EOverflow::Hidden);
  } else if (isHTML(e, "frame") || isHTML(e, "frameset")) {
    b.setPosition(EPosition::Static);
    b.setDisplay(EDisplay::Block);
    b.setFloating(EFloat::None);
  } else if (isHTML(e, "table")) {
    css::Keyword align = computedKeyword(b, css::PropertyId::TextAlignAll);
    if (align == css::Keyword::WebkitLeft || align == css::Keyword::WebkitCenter || align == css::Keyword::WebkitRight) {
      builder::applyProperty(css::PropertyId::TextAlignAll, state, *css::CSSKeywordValue::get(css::Keyword::Start));
    }
  }
}

// Blink AdjustStyleForSvgElement / AdjustForSVGTextElement (Chrome 156): SVG has no skip-ink, underline offset or
// position, or emphasis marks; <text> and <foreignObject> are block-level; columns do not apply to <text>.
void adjustForSVGElement(StyleResolverState& state, const dom::Element& e) {
  for (css::PropertyId id : {css::PropertyId::TextDecorationSkipInk, css::PropertyId::TextUnderlineOffset,
                             css::PropertyId::TextUnderlinePosition, css::PropertyId::TextEmphasisStyle}) {
    applyInitial(state, id);
  }
  const AtomicString& name = e.localName();
  const bool text = name == "text";
  if ((text || name == "foreignObject") && isInlineDisplayType(state.style().display())) {
    state.style().setDisplay(EDisplay::Block);
  }
  if (text) {
    for (css::PropertyId id : {css::PropertyId::ColumnCount, css::PropertyId::ColumnWidth, css::PropertyId::ColumnGap,
                               css::PropertyId::ColumnRuleStyle, css::PropertyId::ColumnRuleWidth,
                               css::PropertyId::ColumnRuleColor, css::PropertyId::ColumnSpan,
                               css::PropertyId::ColumnFill}) {
      applyInitial(state, id);
    }
  }
}

// Blink LayoutTheme::AdjustStyle: a form control drawn with a native appearance is atomic, so inline and table
// display types become inline-block and list-item/table block (Chrome 156; appearance: none keeps the display).
void adjustForTheme(StyleResolverState& state, const dom::Element& e) {
  if (!e.isHTMLElement()) return;
  static const char* const kControls[] = {"input", "textarea", "select", "button", "meter", "progress"};
  bool control = false;
  for (const char* n : kControls) control = control || e.localName() == n;
  if (!control) return;
  ComputedStyleBuilder& b = state.style();
  if (computedKeyword(b, css::PropertyId::Appearance) == css::Keyword::None) return;
  switch (b.display()) {
    case EDisplay::Inline: case EDisplay::InlineTable: case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup:
    case EDisplay::TableFooterGroup: case EDisplay::TableRow: case EDisplay::TableColumnGroup:
    case EDisplay::TableColumn: case EDisplay::TableCell: case EDisplay::TableCaption:
      b.setDisplay(EDisplay::InlineBlock);
      break;
    case EDisplay::ListItem: case EDisplay::Table: b.setDisplay(EDisplay::Block); break;
    default: break;
  }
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
    if (pseudo.isNone() && element.isHTMLElement()) adjustForHTMLElement(state, element);
    if (pseudo.isNone() && element.namespaceURI() == svgNamespace()) adjustForSVGElement(state, element);
    display = b.display();
    // Blink: math display types on elements other than MathML compute to flow ones (Chrome 156: display: math on a
    // span is inline).
    if (display == EDisplay::Math && !(pseudo.isNone() && element.namespaceURI() == mathMLNamespace())) {
      display = EDisplay::Inline;
    }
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
    if (layoutParent && !isRoot) {
      // Blink AdjustStyleForDisplay (Chrome 156): an inline box in another writing mode than its parent is an
      // inline-block (CSS Writing Modes 4 §3.1: an orthogonal inline is a new formatting context) ...
      if (display == EDisplay::Inline && pseudo.isNone() && b.writingMode() != layoutParent->writingMode()) {
        display = EDisplay::InlineBlock;
      }
      // ... and writing-mode does not apply to table row groups, rows, column groups and columns (§2.1): they take
      // their table's.
      switch (display) {
        case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup: case EDisplay::TableFooterGroup:
        case EDisplay::TableRow: case EDisplay::TableColumnGroup: case EDisplay::TableColumn:
          if (b.writingMode() != layoutParent->writingMode()) b.setWritingMode(layoutParent->writingMode());
          if (auto orientation = computedValueForProperty(css::PropertyId::TextOrientation, *layoutParent, {})) {
            builder::applyProperty(css::PropertyId::TextOrientation, state, *orientation);
          }
          break;
        default: break;
      }
    }
    // ARCHITECTURE.md §10: a flex or grid item with a z-index other than auto is a stacking context.
    if (flexOrGridItem && b.zIndex().has_value()) forcesStacking = true;
    b.setDisplay(display);
  }
  b.setForcesStackingContext(forcesStacking);
  b.setIsDocumentElement(isRoot);
  applyTextDecorations(state, element, pseudo);
  if (pseudo.isNone() && b.display() != EDisplay::None) adjustForTheme(state, element);

  // CSS Overflow 3 §3.1: visible/clip become auto/hidden when the other axis scrolls.
  // Chrome 156 deviation (probe: `overflow-x: hidden; overflow-y: clip` computes to `hidden clip`): clip stays clip, only
  // visible is promoted, to auto.
  auto scrolls = [](EOverflow o) { return o != EOverflow::Visible && o != EOverflow::Clip; };
  if (scrolls(b.overflowX()) != scrolls(b.overflowY())) {
    auto promote = [](EOverflow o) { return o == EOverflow::Visible ? EOverflow::Auto : o; };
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
