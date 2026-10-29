// The 22 states of the input element's type attribute (HTML §4.10.5.1) as pure functions over strings: value modes,
// value sanitization, "convert a string to a number" and back for the numeric and date/time types, the min/max/step
// rules (§4.10.5.2.x) and the stepUp/stepDown arithmetic. No DOM access: HTMLInputElement feeds the attribute values in.
// Owner: html-forms-dom.
#pragma once

#include <optional>

#include "base/string.h"

namespace web::html::forms {

enum class InputType : uint8_t {
  Hidden, Text, Search, Tel, Url, Email, Password, Date, Month, Week, Time, DatetimeLocal, Number, Range, Color,
  Checkbox, Radio, File, Submit, Image, Reset, Button
};
// §4.10.5.1: the type attribute's enumerated mapping; missing and invalid values give Text.
InputType inputTypeFromAttribute(const String& typeAttribute);
const char* inputTypeName(InputType t);

enum class ValueMode : uint8_t { Value, Default, DefaultOn, Filename };
ValueMode valueModeOf(InputType t);

bool isDateTimeType(InputType t);   // date month week time datetime-local
bool hasStepRange(InputType t);     // the above plus number and range
bool isTextInputType(InputType t);  // text search tel url email password: maxlength, minlength, pattern, size apply
bool selectionApplies(InputType t); // text search tel url password (§4.10.5.2.10)
bool requiredApplies(InputType t);
bool readonlyApplies(InputType t);
bool placeholderApplies(InputType t);
bool isButtonType(InputType t);     // submit image reset button
bool isSubmitButtonType(InputType t);

// §4.10.5.1.x "convert a string to a number" (valueAsNumber, min, max, step base, stepUp) for the numeric types, and
// "convert a number to a string". Number: months for month, milliseconds otherwise. nullopt = the string is not valid.
std::optional<double> stringToNumber(InputType t, const String& s);
std::optional<String> numberToString(InputType t, double v);

// The tunable attributes the sanitization and the constraint checks need (null String = attribute absent).
struct RangeAttributes {
  String min, max, step, valueAttribute;
  bool multiple = false;
};

// §4.10.5.2.x "value sanitization algorithm" for the value-mode types. `range` is only read for Range.
String sanitizeValue(InputType t, const String& value, const RangeAttributes& range);

// §4.10.5.2.x the step range: minimum, maximum, step base and allowed value step for a type + attributes.
struct StepRange {
  bool hasMin = false, hasMax = false, hasStep = true;  // hasStep false = step="any"
  double min = 0, max = 0, base = 0, step = 1;          // `step` is the allowed value step (already scaled)
  double defaultStep = 1, scale = 1;
  // The limits stepping respects when no min/max attribute applies (Blink: the type's representable range).
  double stepMin = -INFINITY, stepMax = INFINITY;
  bool reversed() const { return hasMin && hasMax && min > max; }
};
StepRange stepRangeFor(InputType t, const RangeAttributes& attrs);
// The serialization of a stepped value: time and datetime-local show seconds and milliseconds as the step demands.
std::optional<String> stepToString(InputType t, const StepRange& range, double v);
// Whether `v - base` is an integral multiple of the allowed step (with decimal-safe tolerance).
bool stepMatches(const StepRange& r, double v);
// The valid value nearest to `v` (ties toward the larger), clamped into [min, max] when those exist.
double nearestValidValue(const StepRange& r, double v);

// §4.10.5.2.x stepUp()/stepDown() arithmetic (with Blink's count rules: a value off the step grid snaps in the stepping
// direction and that snap counts as the first step; limits clamp to the nearest valid value inside them). `current` is the
// value as a number (NaN when invalid). Returns the new number, or nullopt when the algorithm returns without changing the
// value. `error` is set when an InvalidStateError applies (step="any").  The result is serialized with stepToString.

std::optional<double> stepValue(InputType t, const RangeAttributes& attrs, double current, int n, bool& error);

// Value checks shared by sanitization and constraint validation.
bool isValidSimpleColor(const String& s);
bool isValidEmailAddress(const String& s);
// Chrome's en-US display of a value inside validation messages ("01/02/2011", "February 2011", "Week 05, 2011", "2:05 AM", ...).
String formatForMessage(InputType t, double number);
// The default value of a range control: the midpoint between its minimum and maximum, snapped to the step.
double rangeDefaultValue(const StepRange& r);

// A date/time value split into the fields the multi-field UI shows (§4.10.5.1.x), for the UA shadow tree.
struct DateTimeFields {
  bool valid = false;
  int64_t year = 0;
  int month = 0, day = 0, week = 0, hour = 0, minute = 0, second = 0, millisecond = 0;
};
DateTimeFields splitDateTimeValue(InputType t, const String& value);

}  // namespace web::html::forms
