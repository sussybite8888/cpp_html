// Chrome macOS form-control metrics (ARCHITECTURE.md §15 "Form controls", docs/design/layout.md §11 Forms), measured by
// layout-replaced-forms, which owns this file, from Chrome 156.0.8078.48 on macOS on the references of tests/pages/forms
// (control font `-webkit-small-control` = Arial 13.3333px) and tests/probes/fonts-database/metrics.chrome.json. A value
// that is a Chrome constant carries no comment; a value fitted to measurements says so.
#pragma once

#include <optional>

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
// Date and time fields: each field has 1px of padding on each side and a 1px gap; fitted to Chrome's 104x24 time input.
inline constexpr float kDateTimeFieldExtra = 11.3f;

// Fields below this font size are wider than hhea's advanceWidthMax predicts (CoreText's bounding box is larger at
// small ppem). Fitted: Arial 13.3333px gives 145, Arial 13px 145 and sizes from 16px match the unadjusted formula.
// metrics.chrome.json rows: (1,20) (3,41) (7,82) (9,103) (13,145) (16,166).
inline constexpr float kSmallSizeLimit = 14.5f;
inline constexpr float kSmallSizeBonusNear = 6.2f, kSmallSizeBonusFar = 9.4f;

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
