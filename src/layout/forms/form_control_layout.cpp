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

// The extra width Chrome's CoreText-derived bounding box gives fields at small font sizes (metrics.h).
float smallSizeBonus(float fontSize) {
  if (fontSize >= formmetrics::kSmallSizeLimit) return 0;
  return fontSize > 13.f ? formmetrics::kSmallSizeBonusNear : formmetrics::kSmallSizeBonusFar;
}

}  // namespace

// Blink LayoutTextControl::GetAvgCharWidth and PreferredContentLogicalWidth. The average width comes from OS/2
// xAvgCharWidth for families Blink trusts (fonts::ScaledMetrics::hasValidAvgCharWidth), else the advance of "0".
float textFieldContentWidth(const style::ComputedStyle& s, unsigned factor) {
  const fonts::ScaledMetrics& m = s.primaryFontMetrics();
  if (factor == 0) factor = 20;
  const bool valid = m.hasValidAvgCharWidth && m.avgCharWidth > 0;
  const float avg = valid ? m.avgCharWidth : m.zeroAdvance;
  float width = static_cast<float>(std::ceil(avg * static_cast<float>(factor)));
  // "For text inputs, IE adds some extra width": the widest glyph beyond the average one (not for excluded families).
  if (valid && m.maxCharWidth > 0) width += m.maxCharWidth - avg + smallSizeBonus(s.computedFontSize());
  return width;
}

// LayoutTextControlMultiLine::PreferredContentLogicalWidth: `cols` average characters plus the vertical scrollbar
// unless overflow-y is hidden.
float textAreaContentWidth(const style::ComputedStyle& s, unsigned cols) {
  const fonts::ScaledMetrics& m = s.primaryFontMetrics();
  const bool valid = m.hasValidAvgCharWidth && m.avgCharWidth > 0;
  const float avg = valid ? m.avgCharWidth : m.zeroAdvance;
  float width = avg * static_cast<float>(cols ? cols : 20);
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
  if (name == "textarea") return FormControlKind::TextArea;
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
  const AtomicString& name = e.localName();
  if (name == "input") {
    const auto* input = dynamic_cast<const html::HTMLInputElement*>(&e);
    return input && input->inputType() != html::forms::InputType::Hidden && input->inputType() != html::forms::InputType::Image;
  }
  return name == "textarea" || name == "select" || name == "button";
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

// The characters of a date/time field's value template and its number of fields (Blink DateTimeEditElement).
struct DateTimeTemplate {
  const char16_t* text;
  int fields;
};
DateTimeTemplate dateTimeTemplateFor(html::forms::InputType type) {
  using T = html::forms::InputType;
  switch (type) {
    case T::Date: return {u"00/00/0000", 3};
    case T::Month: return {u"September 0000", 2};
    case T::Week: return {u"Week 00, 0000", 2};
    case T::Time: return {u"00:00 PM", 3};
    default: return {u"00/00/0000, 00:00 PM", 6};
  }
}

bool hasThemeAppearance(const style::ComputedStyle& s) { return s.appearance() != style::EAppearance::None; }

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
      float width = textFieldContentWidth(s, input->size());
      if (input->inputType() == html::forms::InputType::Number) width += formmetrics::kSpinButtonWidth;
      // The inner editor always has one line, also when the field is empty (Blink gives it the control's line height).
      return LogicalSize{LayoutUnit::fromFloatCeil(width), computedLineHeight(s)};
    }
    case FormControlKind::TextArea: {
      const auto* area = static_cast<const html::HTMLTextAreaElement*>(&e);
      const float width = textAreaContentWidth(s, area->cols());
      const LayoutUnit height = computedLineHeight(s) * static_cast<int>(std::min<unsigned>(area->rows(), 100000));
      return LogicalSize{LayoutUnit::fromFloatCeil(width), height};
    }
    case FormControlKind::MenuList: {
      const auto* select = static_cast<const html::HTMLSelectElement*>(&e);
      const float label = std::ceil(widestOptionLabel(*select, s));
      return LogicalSize{LayoutUnit::fromFloatCeil(label + formmetrics::kMenuListInlinePadding),
                         computedLineHeight(s) + LayoutUnit(formmetrics::kMenuListBlockPadding / 2)};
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
      const DateTimeTemplate t = dateTimeTemplateFor(input->inputType());
      const float width = shapedWidth(s, t.text) + formmetrics::kDateTimeFieldExtra * static_cast<float>(t.fields);
      return LogicalSize{LayoutUnit::fromFloatCeil(width), computedLineHeight(s) + LayoutUnit(5)};
    }
    case FormControlKind::Button: case FormControlKind::None: break;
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
         kind == FormControlKind::Range || kind == FormControlKind::Color;
}

// The result with its in-flow children moved `delta` along the block axis. The fragment is rebuilt from the old one, the
// way BlockNode::simplifiedLayout does; nothing is done for boxes with out-of-flow descendants or in fragmentation.
RefPtr<const LayoutResult> shiftedContent(const BlockNode& node, const ConstraintSpace& space,
                                          const RefPtr<const LayoutResult>& result, LayoutUnit delta) {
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
  builder.setBaselines(shifted(old.firstBaseline()), shifted(old.lastBaseline()));
  builder.setExclusionSpace(result->exclusionSpace());
  builder.setIsMonolithic(old.isMonolithic());
  builder.setIsHiddenForPaint(old.isHiddenForPaint());
  builder.setBoxType(old.boxType());
  const WritingModeConverter converter(wd, old.size());
  for (const PhysicalFragmentLink& link : old.children()) {
    LogicalOffset offset = converter.toLogical(link.offset, link.fragment->size());
    offset.blockOffset += delta;
    builder.addChild(link.fragment, offset);
  }
  const RefPtr<const LayoutResult> fresh = builder.toBoxFragment();
  return LayoutResult::cloneWithFragment(*result, *fresh, result->outOfFlowDescendants());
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
  if (!result || result->status() != LayoutResult::Status::Success || !centersContentBlock(kind)) return result;
  // The content's block size is what the shadow tree needed; the rest of the box is split above and below it.
  const WritingDirectionMode wd = space.writingDirection();
  const LayoutUnit blockSize = toLogicalSize(result->fragment().size(), wd.mode).blockSize;
  const LayoutUnit contentExtent = (result->intrinsicBlockSize() - bp.blockSum()).clampNegativeToZero();
  const LayoutUnit free = blockSize - bp.blockSum() - contentExtent;
  return free > LayoutUnit() && contentExtent > LayoutUnit() ? shiftedContent(node, space, result, free / 2) : result;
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
