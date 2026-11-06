// Form control sizing and layout (docs/design/layout.md §11 Forms; HTML §15.5 "Form controls"; Blink's
// LayoutTextControl, LayoutMenuList, LayoutListBox, LayoutTheme). Controls are laid out as ordinary blocks over their UA
// shadow trees (html/forms/form_ua_shadow.h); what this file adds is the size Chrome gives them on macOS where the
// shadow tree alone does not determine it: the width of text fields from `size` and the font, `cols` x `rows` of a
// textarea, the label-based width of a menulist, the rows of a list box and the fixed theme sizes of checkboxes,
// radio buttons, sliders, color and file fields.
#include <algorithm>
#include <cmath>

#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/forms/form_control_layout.h"
#include "layout/forms/metrics.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/layout_algorithm.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

using formmetrics::kChromeVersion;

const dom::Element* elementOf(const LayoutBox& box) {
  if (box.isPseudoElement() || !box.node() || !box.node()->isElementNode()) return nullptr;
  return static_cast<const dom::Element*>(box.node());
}

float shapedWidth(const style::ComputedStyle& style, std::u16string_view text) {
  if (text.empty()) return 0;
  const ShapedText shaped = shapeGeneratedText(style, style.direction(), StringView(text.data(), text.size()));
  return shaped.result ? shaped.result->width : 0.f;
}

std::string lowerFamily(const style::ComputedStyle& s) {
  const auto& families = s.fontDescription().families;
  std::string name = families.empty() ? std::string() : families.front().toUtf8();
  for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return name;
}

// The font's average character width as Blink sees it: Chrome on macOS has the advance of "x" (Arial's rounded to whole
// pixels), the advance of "0" for the families Blink distrusts (hasValidAvgCharWidth false).
float averageCharWidth(const style::ComputedStyle& s, bool* valid) {
  const fonts::ScaledMetrics& m = s.primaryFontMetrics();
  *valid = m.hasValidAvgCharWidth;
  if (!m.hasValidAvgCharWidth) return m.zeroAdvance;
  float x = shapedWidth(s, u"x");
  if (x <= 0) x = m.avgCharWidth;
  return lowerFamily(s) == "arial" ? std::round(x) : x;
}

// The widest glyph in px, rounded (SimpleFontData::MaxCharWidth).
float maxCharWidth(const style::ComputedStyle& s) {
  const std::string family = lowerFamily(s);
  float em = formmetrics::kDefaultMaxCharWidthEm;
  for (const formmetrics::MaxCharWidthEm& entry : formmetrics::kMaxCharWidthEm)
    if (family == entry.family) em = entry.em;
  return std::round(em * s.computedFontSize());
}

}  // namespace

// Blink LayoutTextControl::PreferredContentLogicalWidth: `factor` average characters, and for the families whose
// average is trusted the room the widest glyph needs beyond it ("for text inputs, IE adds some extra width").
float textFieldContentWidth(const style::ComputedStyle& s, unsigned factor) {
  if (factor == 0) factor = 20;
  bool valid = false;
  const float avg = averageCharWidth(s, &valid);
  float width = avg * static_cast<float>(factor);
  if (valid) width += std::max(0.f, maxCharWidth(s) - avg);
  return std::ceil(width);
}

// LayoutTextControlMultiLine::PreferredContentLogicalWidth: `cols` average characters plus the vertical scrollbar
// unless overflow-y is hidden.
float textAreaContentWidth(const style::ComputedStyle& s, unsigned cols) {
  bool valid = false;
  float width = std::ceil(averageCharWidth(s, &valid) * static_cast<float>(cols ? cols : 20));
  if (s.overflowY() != style::EOverflow::Hidden) width += formmetrics::kScrollbarThickness;
  return width;
}

FormControlKind formControlKindOf(const LayoutBox& box) {
  const dom::Element* e = elementOf(box);
  if (!e || !e->isHTMLElement() || box.isReplaced()) return FormControlKind::None;
  const AtomicString& name = e->localName();
  if (name == "input") {
    const auto* input = dynamic_cast<const html::HTMLInputElement*>(e);
    if (!input) return FormControlKind::None;
    using T = html::forms::InputType;
    switch (input->inputType()) {
      case T::Hidden: case T::Image: return FormControlKind::None;
      case T::Text: case T::Search: case T::Tel: case T::Url: case T::Email: case T::Password: case T::Number:
        return FormControlKind::TextField;
      case T::Date: case T::Month: case T::Week: case T::Time: case T::DatetimeLocal: return FormControlKind::DateTime;
      case T::Range: return FormControlKind::Range;
      case T::Color: return FormControlKind::Color;
      case T::Checkbox: return FormControlKind::Checkbox;
      case T::Radio: return FormControlKind::Radio;
      case T::File: return FormControlKind::File;
      case T::Submit: case T::Reset: case T::Button: return FormControlKind::Button;
    }
    return FormControlKind::None;
  }
  if (name == "textarea") return dynamic_cast<const html::HTMLTextAreaElement*>(e) ? FormControlKind::TextArea : FormControlKind::None;
  if (name == "button") return FormControlKind::Button;
  if (name == "select") {
    const auto* select = dynamic_cast<const html::HTMLSelectElement*>(e);
    if (!select) return FormControlKind::None;
    return select->usesMenuList() ? FormControlKind::MenuList : FormControlKind::ListBox;
  }
  return FormControlKind::None;
}

bool formControlHasOwnLayout(const dom::Element& e) {
  if (!e.isHTMLElement()) return false;
  // Called for every element by LayoutBox::formattingContextKind(): interned names, pointer comparisons.
  static const AtomicString kInput("input"), kTextarea("textarea"), kSelect("select"), kButton("button");
  const AtomicString& name = e.localName();
  if (name == kInput) {
    const auto* input = dynamic_cast<const html::HTMLInputElement*>(&e);
    return input && input->inputType() != html::forms::InputType::Hidden && input->inputType() != html::forms::InputType::Image;
  }
  return name == kTextarea || name == kSelect || name == kButton;
}

namespace {

// The widest label of a menulist, in px (Blink LayoutMenuList::ComputeIntrinsicLogicalWidths over the options and
// optgroup labels).
float widestOptionLabel(const html::HTMLSelectElement& select, const style::ComputedStyle& style) {
  float widest = 0;
  for (const html::HTMLOptionElement* option : select.optionList()) {
    const std::u16string label = option->label().toU16();
    widest = std::max(widest, shapedWidth(style, label));
  }
  for (const dom::Node* n = select.firstChild(); n; n = n->nextSibling()) {
    if (!n->isElementNode()) continue;
    const auto* group = dynamic_cast<const html::HTMLOptGroupElement*>(n);
    if (!group) continue;
    const std::u16string label = group->getAttribute(AtomicString("label")).string().toU16();
    widest = std::max(widest, shapedWidth(style, label));
  }
  return widest;
}

// The height one row of a list box takes (Blink LayoutListBox::ItemHeight): the first option's box (line height or
// min-height, whichever is more, plus its padding and border), else the font's line spacing plus 1px of padding.
LayoutUnit listBoxItemHeight(const LayoutBox& select) {
  for (const LayoutObject* c = select.firstChild(); c; c = c->nextInPreOrder(&select)) {
    if (!c->isBox() || c->isAnonymousBox()) continue;
    const dom::Element* e = elementOf(static_cast<const LayoutBox&>(*c));
    if (!e || e->localName() != "option") continue;
    const style::ComputedStyle& os = c->style();
    LayoutUnit content = computedLineHeight(os);
    const style::Length& minHeight = os.minHeight();
    if (minHeight.isSpecified()) content = gfx::layoutMax(content, minHeight.resolve(LayoutUnit()));
    const PhysicalBoxStrut padding = computePhysicalPadding(os, LayoutUnit());
    return content + padding.verticalSum() + static_cast<const LayoutBox*>(c)->borderWidths().verticalSum();
  }
  return computedLineHeight(select.style()) + LayoutUnit(1);
}

// `line-height: normal` of the style's font: the menulist's inner box ignores the element's line-height.
LayoutUnit normalLineHeight(const style::ComputedStyle& s) {
  const fonts::Font* font = primaryFontOf(s);
  return font ? fixedLineSpacingOf(*font) : computedLineHeight(s);
}

bool hasThemeAppearance(const style::ComputedStyle& s) { return s.appearance() != style::EAppearance::None; }

// The label of an input button: its value, or the user agent's label for submit and reset (HTML §15.5.2).
String inputButtonLabel(const html::HTMLInputElement& input) {
  String label = input.value();
  if (!label.isEmpty()) return label;
  switch (input.inputType()) {
    case html::forms::InputType::Submit: return String(u"Submit");
    case html::forms::InputType::Reset: return String(u"Reset");
    default: return String();
  }
}

}  // namespace

std::optional<LogicalSize> formControlIntrinsicSize(const LayoutBox& box) {
  const FormControlKind kind = formControlKindOf(box);
  if (kind == FormControlKind::None) return std::nullopt;
  const style::ComputedStyle& s = box.style();
  const dom::Element& e = *elementOf(box);
  const auto size = [](float w, float h) { return LogicalSize{LayoutUnit::fromFloatRound(w), LayoutUnit::fromFloatRound(h)}; };
  const LogicalSize unknown{kIndefiniteSize, kIndefiniteSize};
  switch (kind) {
    case FormControlKind::TextField: {
      const auto* input = static_cast<const html::HTMLInputElement*>(&e);
      const float width = textFieldContentWidth(s, input->size());  // a number field reserves nothing for its spin button
      // The inner editor always has one line, also when the field is empty (Blink gives it the control's line height).
      return LogicalSize{LayoutUnit::fromFloatCeil(width), computedLineHeight(s)};
    }
    case FormControlKind::TextArea: {
      const auto* area = dynamic_cast<const html::HTMLTextAreaElement*>(&e);
      if (!area) return unknown;
      const float width = textAreaContentWidth(s, area->cols());
      const LayoutUnit height = computedLineHeight(s) * static_cast<int>(std::min<unsigned>(area->rows(), 100000));
      return LogicalSize{LayoutUnit::fromFloatCeil(width), height};
    }
    case FormControlKind::MenuList: {
      const auto* select = static_cast<const html::HTMLSelectElement*>(&e);
      const float label = std::ceil(widestOptionLabel(*select, s));
      return LogicalSize{LayoutUnit::fromFloatCeil(label + formmetrics::kMenuListInlinePadding),
                         normalLineHeight(s) + LayoutUnit(formmetrics::kMenuListBlockPadding / 2)};
    }
    case FormControlKind::ListBox: {
      const auto* select = static_cast<const html::HTMLSelectElement*>(&e);
      const unsigned rows = std::max(1u, std::min(select->displaySize(), 100000u));
      return LogicalSize{kIndefiniteSize, listBoxItemHeight(box) * static_cast<int>(rows)};
    }
    case FormControlKind::Checkbox: case FormControlKind::Radio:
      return hasThemeAppearance(s) ? size(formmetrics::kCheckboxSize, formmetrics::kCheckboxSize) : unknown;
    case FormControlKind::Range:
      return hasThemeAppearance(s) ? size(formmetrics::kRangeWidth, formmetrics::kRangeHeight) : unknown;
    case FormControlKind::Color: {
      if (!hasThemeAppearance(s)) return unknown;
      // The swatch button inside 1px of border and 1px 2px of padding: 44x23.
      return size(formmetrics::kColorWidth - 6, formmetrics::kColorHeight - 4);
    }
    case FormControlKind::File: {
      const float scale = s.computedFontSize() / formmetrics::kFileInputFontSize;
      return size(formmetrics::kFileInputWidth * scale, formmetrics::kFileInputHeight * scale);
    }
    case FormControlKind::DateTime: {
      const auto* input = static_cast<const html::HTMLInputElement*>(&e);
      const float scale = s.computedFontSize() / formmetrics::kDateTimeFontSize;
      for (const formmetrics::DateTimeSize& entry : formmetrics::kDateTimeSizes) {
        if (entry.type != input->inputType()) continue;
        const PhysicalBoxStrut borders = box.borderWidths(), padding = box.paddingFor(LayoutUnit());
        const float w = (entry.width - (borders.horizontalSum() + padding.horizontalSum()).toFloat()) * scale;
        const float h = (entry.height - (borders.verticalSum() + padding.verticalSum()).toFloat()) * scale;
        return LogicalSize{LayoutUnit::fromFloatRound(w), LayoutUnit::fromFloatRound(h)};
      }
      return unknown;
    }
    case FormControlKind::Button: {
      // <input type=submit|reset|button> shows its value (or the default label) as one line; <button> lays out its children.
      const auto* input = dynamic_cast<const html::HTMLInputElement*>(&e);
      if (!input) break;
      return LogicalSize{LayoutUnit::fromFloatRound(shapedWidth(s, inputButtonLabel(*input).toU16())), computedLineHeight(s)};
    }
    case FormControlKind::None: break;
  }
  return unknown;
}

namespace {

// The space the control's own block flow runs in: the border-box sizes the control decided on are fixed, everything
// else is the caller's space.
ConstraintSpace spaceWithUsedSizes(const BlockNode& node, const ConstraintSpace& space, std::optional<LayoutUnit> inlineSize,
                                   std::optional<LayoutUnit> blockSize) {
  ConstraintSpaceBuilder b(space, space.writingDirection(), space.isNewFormattingContext());
  b.setAvailableSize({inlineSize.value_or(space.availableSize().inlineSize), blockSize.value_or(space.availableSize().blockSize)});
  b.setPercentageResolutionSize(space.percentageResolutionSize());
  b.setReplacedPercentageResolutionBlockSize(space.replacedPercentageResolutionBlockSize());
  b.setIsFixedInlineSize(space.isFixedInlineSize() || inlineSize.has_value());
  b.setIsFixedBlockSize(space.isFixedBlockSize() || blockSize.has_value());
  b.setInlineAutoBehavior(space.inlineAutoBehavior());
  b.setBlockAutoBehavior(space.blockAutoBehavior());
  b.setIsPaintedAtomically(space.isPaintedAtomically());
  b.setBaselineAlgorithmType(space.baselineAlgorithmType());
  b.setBfcOffset(space.bfcOffset());
  b.setMarginStrut(space.marginStrut());
  b.setIsInitialBlockSizeIndefinite(space.isInitialBlockSizeIndefinite());
  (void)node;
  return b.toConstraintSpace();
}

}  // namespace

// Blink's `-internal-align-content-block: center` (html.css: buttons and every input but file, image, checkbox and radio):
// the content of a control taller than its content is centered in the block axis, as in a flexbox with a single item.
bool centersContentBlock(FormControlKind kind) {
  return kind == FormControlKind::Button || kind == FormControlKind::TextField || kind == FormControlKind::DateTime ||
         kind == FormControlKind::MenuList;
}

// A baseline to set (the outer optional) and what to set: a value, or none for the margin-box bottom edge.
using BaselineChange = std::optional<std::optional<LayoutUnit>>;

// The result with its in-flow children moved `delta` along the block axis and the baselines replaced when `baseline` is
// given (otherwise moved with them). The fragment is rebuilt from the old one, the way BlockNode::simplifiedLayout does;
// nothing is done for boxes with out-of-flow descendants or in fragmentation.
RefPtr<const LayoutResult> adjustedResult(const BlockNode& node, const ConstraintSpace& space, const RefPtr<const LayoutResult>& result,
                                          LayoutUnit delta, BaselineChange baseline) {
  const PhysicalBoxFragment& old = result->fragment();
  if (!result->outOfFlowDescendants().empty() || old.breakToken()) return result;
  for (const LayoutObject* c = node.box()->firstChild(); c; c = c->nextSibling())
    if (c->isOutOfFlowPositioned()) return result;  // static positions would have to move too
  const WritingDirectionMode wd = space.writingDirection();
  BoxFragmentBuilder builder(node, space, wd);
  const LogicalSize size = toLogicalSize(old.size(), wd.mode);
  builder.setInlineSize(size.inlineSize);
  builder.setFragmentBlockSize(size.blockSize);
  builder.setIntrinsicBlockSize(result->intrinsicBlockSize());
  builder.setBorders(old.borders().toLogical(wd));
  builder.setPadding(old.padding().toLogical(wd));
  const auto shifted = [&](std::optional<LayoutUnit> v) { return v ? std::optional<LayoutUnit>(*v + delta) : std::nullopt; };
  if (baseline) builder.setBaselines(*baseline, *baseline);
  else builder.setBaselines(shifted(old.firstBaseline()), shifted(old.lastBaseline()));
  builder.setExclusionSpace(result->exclusionSpace());
  builder.setIsMonolithic(old.isMonolithic());
  builder.setIsHiddenForPaint(old.isHiddenForPaint());
  builder.setBoxType(old.boxType());
  // The old overflow includes what the block algorithm added (the end padding of a scroll container, CSS Overflow 3 §2.2):
  // keep it, extended by the shift.
  if (wd.isHorizontal()) {
    PhysicalRect scrollable = old.scrollableOverflow(), ink = old.inkOverflow();
    scrollable.size.height += delta.clampNegativeToZero();
    ink.size.height += delta.clampNegativeToZero();
    builder.setScrollableOverflow(scrollable);
    builder.setInkOverflow(ink);
  }
  const WritingModeConverter converter(wd, old.size());
  for (const PhysicalFragmentLink& link : old.children()) {
    LogicalOffset offset = converter.toLogical(link.offset, link.fragment->size());
    offset.blockOffset += delta;
    builder.addChild(link.fragment, offset);
  }
  const RefPtr<const LayoutResult> fresh = builder.toBoxFragment();
  return LayoutResult::cloneWithFragment(*result, *fresh, result->outOfFlowDescendants());
}

// The baseline Chrome gives a control whose content the shadow tree does not lay out: theme-drawn checkboxes, radios and
// sliders sit on their border-box bottom edge (not the margin edge of an ordinary replaced element), and the drop-down,
// file and button inputs on the baseline of their one line of text.
BaselineChange syntheticBaseline(FormControlKind kind, const LayoutBox& box, LayoutUnit blockSize, const BoxStrut& bp,
                                 bool hasBaseline, LayoutUnit delta) {
  const auto at = [](LayoutUnit v) { return BaselineChange(std::optional<LayoutUnit>(v)); };
  const LayoutUnit ascent = inlineBoxHeight(box.style()).ascent;
  switch (kind) {
    case FormControlKind::Checkbox: case FormControlKind::Radio: case FormControlKind::Range: return at(blockSize);
    case FormControlKind::Color: return at(blockSize - LayoutUnit(formmetrics::kColorBaselineFromBottom));
    case FormControlKind::MenuList: {
      const fonts::Font* font = primaryFontOf(box.style());
      const LayoutUnit textAscent = font ? fixedAscentOf(*font, FontBaseline::Alphabetic) : ascent;
      return at(bp.blockStart + delta + LayoutUnit(formmetrics::kMenuListBlockPadding / 2 - 1) + textAscent);
    }
    case FormControlKind::File: return at(bp.blockStart + LayoutUnit(3) + ascent);
    case FormControlKind::Button:
      if (box.firstChild() && !box.firstChild()->isOutOfFlowPositioned()) return std::nullopt;  // <button>: its children have one
      return at(bp.blockStart + delta + ascent);
    case FormControlKind::TextField: case FormControlKind::DateTime:
      // An empty field has no line box, but its inner editor still has the line's baseline.
      return hasBaseline ? BaselineChange() : at(bp.blockStart + delta + ascent);
    case FormControlKind::TextArea: case FormControlKind::ListBox:
      // Scroll containers: the baseline of an inline-block is its margin box's bottom edge (CSS 2.1 §10.8.1).
      return hasBaseline ? BaselineChange(std::optional<LayoutUnit>()) : BaselineChange();
    default: return std::nullopt;
  }
}

// A form control is a block container over its shadow tree; the sizes Chrome's theme and font metrics dictate replace
// the ones the shadow tree alone would give. The block algorithm runs with those sizes as fixed.
RefPtr<const LayoutResult> layoutFormControl(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  const LayoutBox& box = *node.box();
  const FormControlKind kind = formControlKindOf(box);
  const std::optional<LogicalSize> intrinsic = formControlIntrinsicSize(box);
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  RefPtr<const LayoutResult> result;
  if (!intrinsic || intrinsic->blockSize == kIndefiniteSize || space.isFixedBlockSize()) {
    result = layoutBlockFlow(node, space, token);
  } else {
    const LayoutUnit inlineSize = computeInlineSizeForFragment(space, node, bp);
    const LayoutUnit blockSize = computeBlockSizeForFragment(space, node, bp, intrinsic->blockSize + bp.blockSum(), inlineSize);
    if (blockSize == kIndefiniteSize) return layoutBlockFlow(node, space, token);
    const ConstraintSpace used = spaceWithUsedSizes(node, space, inlineSize, blockSize);
    result = layoutBlockFlow(node, used, token);
    if (result && result->status() == LayoutResult::Status::Success) result = LayoutResult::cloneWithSpace(*result, space);
  }
  if (!result || result->status() != LayoutResult::Status::Success) return result;
  const WritingDirectionMode wd = space.writingDirection();
  const LayoutUnit blockSize = toLogicalSize(result->fragment().size(), wd.mode).blockSize;
  // Blink's `-internal-align-content-block: center`: the content line of a taller box is split evenly above and below.
  LayoutUnit delta;
  if (centersContentBlock(kind)) {
    LayoutUnit contentExtent = (result->intrinsicBlockSize() - bp.blockSum()).clampNegativeToZero();
    if (kind == FormControlKind::MenuList) contentExtent = normalLineHeight(box.style()) + LayoutUnit(formmetrics::kMenuListBlockPadding / 2);
    else if (kind == FormControlKind::TextField || kind == FormControlKind::DateTime || !box.firstChild()) contentExtent = computedLineHeight(box.style());
    const LayoutUnit free = blockSize - bp.blockSum() - contentExtent;
    if (free > LayoutUnit() && contentExtent > LayoutUnit()) delta = free / 2;
  }
  const BaselineChange baseline = syntheticBaseline(kind, box, blockSize, bp, result->fragment().firstBaseline().has_value(), delta);
  return delta != LayoutUnit() || baseline ? adjustedResult(node, space, result, delta, baseline) : result;
}

// CSS Sizing 3 §5: the intrinsic inline sizes of a control (border box, as the algorithm entry points return them).
MinMaxSizesResult computeMinMaxSizesFormControl(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  const std::optional<LogicalSize> intrinsic = formControlIntrinsicSize(*node.box());
  if (!intrinsic || intrinsic->inlineSize == kIndefiniteSize) return computeMinMaxSizesBlockFlow(node, space, type);
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  const LayoutUnit width = intrinsic->inlineSize + bp.inlineSum();
  return {{width, width}, false};
}

}  // namespace web::layout
