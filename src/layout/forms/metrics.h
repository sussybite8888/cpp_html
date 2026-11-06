// Chrome macOS form-control metrics (ARCHITECTURE.md §15 "Form controls", docs/design/layout.md §11 Forms), measured by
// layout-replaced-forms, which owns this file, from Chrome 156.0.8078.48 on macOS on the references of tests/pages/forms
// (control font `-webkit-small-control` = Arial 13.3333px) and tests/probes/fonts-database/metrics.chrome.json. A value
// that is a Chrome constant carries no comment; a value fitted to measurements says so.
#pragma once

#include <optional>

#include "html/forms/input_types.h"
#include "layout/geometry/logical.h"
#include "layout/layout_object.h"

namespace web::layout {

class LayoutBox;

namespace formmetrics {

inline constexpr const char* kChromeVersion = "156.0.8078.48 (macOS)";

// NativeThemeMac / LayoutTheme default sizes (content box == border box: the controls have no border or padding).
inline constexpr float kCheckboxSize = 13;       // input[type=checkbox], input[type=radio]
inline constexpr float kRangeWidth = 129;        // LayoutSlider default track length 129 px
inline constexpr float kRangeHeight = 16;        // thumb height
// input[type=color]: 50x27 border box = 1px border + 1px 2px padding around a 44x23 swatch button.
inline constexpr float kColorWidth = 50, kColorHeight = 27;
inline constexpr float kColorBaselineFromBottom = 6;  // the swatch's text baseline: 21 px from the top of the 27px box
// input[type=file]: the "Choose File" button, 4px, and the file name label at the default width, 253x21 at 13.3333px;
// scales with the font size (FileUploadControlIntrinsicInlineSize).
inline constexpr float kFileInputWidth = 253, kFileInputHeight = 21, kFileInputFontSize = 13.333333f;
// <select> menulist (LayoutThemeMac::AdjustMenuListStyle): the label's width plus 20 px of inner padding (4 px before,
// the popup arrow after) plus the 1px borders; the block size is the line height plus 2 px of padding above and below.
inline constexpr float kMenuListInlinePadding = 20, kMenuListBlockPadding = 4;  // block: 2 + 2 (borders count apart)
// <textarea>: Blink adds the classic scrollbar thickness to the width unless overflow-y is hidden.
inline constexpr float kScrollbarThickness = 15;
// input[type=number]: the inner spin button's width, reserved in the field (LayoutTheme spin button).
inline constexpr float kSpinButtonWidth = 15;
// Date and time fields (border-box sizes at the default 13.3333px monospace; the content scales with the font size):
// time 104x24 and the others 21.33 high. The editor's field layout is Chrome's own, so these are measured, not derived.
struct DateTimeSize {
  html::forms::InputType type;
  float width, height;
};
inline constexpr DateTimeSize kDateTimeSizes[] = {
    {html::forms::InputType::Date, 125.328125f, 21.328125f},          {html::forms::InputType::Month, 155.328125f, 21.328125f},
    {html::forms::InputType::Week, 147.328125f, 21.328125f},          {html::forms::InputType::DatetimeLocal, 211.328125f, 21.328125f},
    {html::forms::InputType::Time, 104.f, 24.f}};
inline constexpr float kDateTimeFontSize = 13.333333f;

// Text fields (LayoutTextControl::PreferredContentLogicalWidth), measured with tests/probes/layout-replaced-forms/
// textfield*.js: Chrome on macOS takes the average character width to be the advance of "x" (CoreText hints Arial's to
// whole pixels, so Arial's is rounded) and the maximum character width from the font's glyph bounds, which no font table
// gives; the table lists the maximum in em for the families measured, kDefaultMaxCharWidthEm stands for the others.
// Families on Blink's exclusion list (Helvetica, Times, Courier, Geneva, Gill Sans, ...) use the advance of "0" and no
// maximum (fonts::ScaledMetrics::hasValidAvgCharWidth).
struct MaxCharWidthEm {
  const char* family;
  float em;
};
inline constexpr MaxCharWidthEm kMaxCharWidthEm[] = {
    {"arial", 0.905f}, {"verdana", 1.01f}, {"georgia", 0.92f}, {"tahoma", 1.0f}, {"trebuchet ms", 0.94f}, {"menlo", 0.93f},
    {"monospace", 0.9f}, {"courier new", 0.83f}, {"avenir", 1.0f}, {"futura", 1.04f}, {"optima", 0.92f},
    {"palatino", 0.82f}, {"skia", 0.78f}, {"times new roman", 0.89f}, {"impact", 1.01f}, {"helvetica neue", 0.95f},
    {"system-ui", 0.97f}, {"-apple-system", 0.97f}, {"blinkmacsystemfont", 0.97f}, {"comic sans ms", 1.1f},
    {"baskerville", 0.9f}, {"didot", 0.94f}};
inline constexpr float kDefaultMaxCharWidthEm = 0.95f;

}  // namespace formmetrics

enum class FormControlKind : uint8_t {
  None,       // not a form control that forms/ lays out
  TextField,  // text, search, tel, url, email, password, number
  TextArea,
  MenuList,   // <select> drawn as a pop-up button
  ListBox,    // <select multiple> and <select size > 1>
  Checkbox,
  Radio,
  Range,
  Color,
  DateTime,   // date, month, week, time, datetime-local
  File,
  Button,     // <button>, input submit/reset/button
};

// Which control the box is the host of (the principal box of the element, not a UA shadow box).
FormControlKind formControlKindOf(const LayoutBox&);

// Intrinsic content size of a form control: the inline size of text fields (Blink's `size x avgCharWidth` +
// `maxCharWidth - avgCharWidth` unless the family fails hasValidAvgCharWidth), checkbox/radio 13x13, range 129x16,
// textarea `cols` x `rows`, menulist label width + padding, ... A dimension the control gets from its contents is
// kIndefiniteSize. nullopt when the box is not a form control, or when its appearance is none and it has no size.
std::optional<LogicalSize> formControlIntrinsicSize(const LayoutBox&);

// Blink's LayoutTextControl::PreferredContentLogicalWidth for a single-line field: `factor` characters of the
// style's primary font (the `size` attribute, 20 by default), content box, before decoration.
float textFieldContentWidth(const style::ComputedStyle&, unsigned factor);
// The textarea's content width for `cols` columns (LayoutTextControlMultiLine::PreferredContentLogicalWidth).
float textAreaContentWidth(const style::ComputedStyle&, unsigned cols);

}  // namespace web::layout
