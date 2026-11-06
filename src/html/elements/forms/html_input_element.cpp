#include "dom/character_data.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/interactive/invokers.h"

#include <cmath>
#include <limits>

#include "dom/events/ui_events.h"
#include "base/string_utils.h"
#include "dom/node_traversal.h"
#include "html/elements/forms/html_select_element.h"
#include "html/forms/form_support.h"
#include "html/forms/form_ua_shadow.h"

namespace web::html {

using namespace forms;
using forms::InputType;

namespace {
String nullable(const AtomicString& a) { return a.isNull() ? String() : a.string(); }
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
}  // namespace

HTMLInputElement::HTMLInputElement(dom::Document& document, const dom::QualifiedName& name)
    : HTMLFormControlElement(document, name), value_(String::emptyString()) {}
HTMLInputElement::~HTMLInputElement() = default;

String HTMLInputElement::type() const { return inputTypeName(type_); }
void HTMLInputElement::setType(const String& v) { setAttr(*this, attr_names::kType, v); }

RangeAttributes HTMLInputElement::rangeAttributes() const {
  return {nullable(attrOf(*this, attr_names::kMin)), nullable(attrOf(*this, attr_names::kMax)), nullable(attrOf(*this, attr_names::kStep)),
          nullable(attrOf(*this, attr_names::kValue)), hasAttr(*this, attr_names::kMultiple)};
}
String HTMLInputElement::sanitize(const String& v) const { return sanitizeValue(type_, v, rangeAttributes()); }
String HTMLInputElement::defaultValueString() const { return attrString(*this, attr_names::kValue); }

// --- value (§4.10.5.4) ---------------------------------------------------------------------------------------------

String HTMLInputElement::value() const {
  switch (valueModeOf(type_)) {
    case ValueMode::Value: return value_;
    case ValueMode::Default: return defaultValueString();
    case ValueMode::DefaultOn: {
      const AtomicString& v = attrOf(*this, attr_names::kValue);
      return v.isNull() ? String("on") : v.string();
    }
    case ValueMode::Filename: return String::emptyString();  // no files can be selected without a picker
  }
  return String::emptyString();
}

void HTMLInputElement::setValue(const String& v, ExceptionState& es) {
  switch (valueModeOf(type_)) {
    case ValueMode::Value: {
      String old = value_;
      value_ = sanitize(v);
      dirtyValue_ = true;
      userEdited_ = false;
      badInput_ = false;
      committedValue_ = value_;
      bool changed = old != value_;
      if (changed && selectionApplies()) selection_ = {static_cast<unsigned>(value_.length()), static_cast<unsigned>(value_.length()), SelectionDirection::None};
      valueChanged(changed);
      return;
    }
    case ValueMode::Default:
    case ValueMode::DefaultOn: setAttr(*this, attr_names::kValue, v); return;
    case ValueMode::Filename:
      if (!v.isEmpty()) es.throwDOMException(DOMExceptionCode::InvalidStateError, "This input element accepts a filename, which may only be programmatically set to the empty string.");
      return;
  }
}

void HTMLInputElement::valueChanged(bool) {
  syncShadowText();
  validityChanged();
  pseudoChanged(*this, dom::PseudoState::PlaceholderShown);
}

void HTMLInputElement::setValueFromUserEdit(const String& v) {
  if (valueModeOf(type_) != ValueMode::Value) return;
  String old = value_;
  value_ = sanitize(v);
  dirtyValue_ = true;
  userEdited_ = true;
  if (selectionApplies()) selection_ = {static_cast<unsigned>(value_.length()), static_cast<unsigned>(value_.length()), SelectionDirection::None};
  valueChanged(true);
  setUserInteracted();
  if (old != value_) fireInputEvent(*this);
}

void HTMLInputElement::commitValueChange() {
  if (value_ == committedValue_) return;
  committedValue_ = value_;
  fireChangeEvent(*this);
}

void HTMLInputElement::setBadInput(bool v) {
  if (badInput_ == v) return;
  badInput_ = v;
  validityChanged();
}

// --- checkedness (§4.10.5.5) -----------------------------------------------------------------------------------

std::vector<HTMLInputElement*> HTMLInputElement::radioGroup() const {
  std::vector<HTMLInputElement*> out;
  String name = attrString(*this, attr_names::kName);
  if (type_ != InputType::Radio || name.isEmpty()) {
    out.push_back(const_cast<HTMLInputElement*>(this));
    return out;
  }
  HTMLFormElement* owner = formOwner();
  dom::ContainerNode& root = static_cast<dom::ContainerNode&>(*treeRoot());
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) {
    if (!isHTMLTag(e, html_names::kInput)) continue;
    auto* in = static_cast<HTMLInputElement*>(e);
    if (in->type_ == InputType::Radio && in->formOwner() == owner && attrString(*in, attr_names::kName) == name) out.push_back(in);
  }
  return out;
}

void HTMLInputElement::uncheckOthersInGroup() {
  for (HTMLInputElement* other : radioGroup())
    if (other != this && other->checked_) {
      other->checked_ = false;
      pseudoChanged(*other, dom::PseudoState::Checked);
      other->validityChanged();
    }
}

void HTMLInputElement::setCheckedInternal(bool v, bool dirty) {
  bool was = checked_;
  checked_ = v;
  if (dirty) dirtyChecked_ = true;
  if (v && type_ == InputType::Radio) uncheckOthersInGroup();
  if (was != checked_) {
    pseudoChanged(*this, dom::PseudoState::Checked);
    if (type_ == InputType::Radio)
      for (HTMLInputElement* m : radioGroup()) {
        pseudoChanged(*m, dom::PseudoState::Indeterminate);
        m->validityChanged();
      }
    validityChanged();
  }
}
void HTMLInputElement::setChecked(bool v) { setCheckedInternal(v, true); }
void HTMLInputElement::setIndeterminate(bool v) {
  if (indeterminate_ == v) return;
  indeterminate_ = v;
  pseudoChanged(*this, dom::PseudoState::Indeterminate);
}

bool HTMLInputElement::matchesIndeterminatePseudo() const {
  if (type_ == InputType::Checkbox) return indeterminate_;
  if (type_ != InputType::Radio) return false;
  for (HTMLInputElement* m : radioGroup())
    if (m->checked_) return false;
  return true;
}
bool HTMLInputElement::isDefaultButton() const {
  HTMLFormElement* f = formOwner();
  return isSubmitButton() && f && f->defaultButton() == this;
}
bool HTMLInputElement::matchesDefaultPseudo() const {
  if (type_ == InputType::Checkbox || type_ == InputType::Radio) return hasAttr(*this, attr_names::kChecked);
  return isDefaultButton();
}

// --- attribute-backed IDL --------------------------------------------------------------------------------------------

String HTMLInputElement::autocomplete() const { return attrString(*this, attr_names::kAutocomplete); }
void HTMLInputElement::setAutocomplete(const String& v) { setAttr(*this, attr_names::kAutocomplete, v); }
String HTMLInputElement::popoverTargetAction() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kPopovertargetaction), {"toggle", "show", "hide"});
  return k ? k : "toggle";
}
void HTMLInputElement::setPopoverTargetAction(const String& v) { setAttr(*this, attr_names::kPopovertargetaction, v); }
String HTMLInputElement::colorSpace() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kColorspace), {"limited-srgb", "display-p3"});
  return k ? k : "limited-srgb";
}
void HTMLInputElement::setColorSpace(const String& v) { setAttr(*this, attr_names::kColorspace, v); }


String HTMLInputElement::formAction() const { return actionURLReflection(*this, attr_names::kFormaction); }
void HTMLInputElement::setFormAction(const String& v) { setAttr(*this, attr_names::kFormaction, v); }
String HTMLInputElement::formEnctype() const {
  const AtomicString& a = attrOf(*this, attr_names::kFormenctype);
  if (a.isNull()) return String::emptyString();
  const char* k = matchKeyword(a, {"application/x-www-form-urlencoded", "multipart/form-data", "text/plain"});
  return k ? k : "application/x-www-form-urlencoded";
}
void HTMLInputElement::setFormEnctype(const String& v) { setAttr(*this, attr_names::kFormenctype, v); }
String HTMLInputElement::formMethod() const {
  const AtomicString& a = attrOf(*this, attr_names::kFormmethod);
  if (a.isNull()) return String::emptyString();
  const char* k = matchKeyword(a, {"get", "post", "dialog"});
  return k ? k : "get";
}
void HTMLInputElement::setFormMethod(const String& v) { setAttr(*this, attr_names::kFormmethod, v); }

uint32_t HTMLInputElement::width() const { return static_cast<uint32_t>(limitedNonNegative(*this, attr_names::kWidth, 0)); }
void HTMLInputElement::setWidth(uint32_t v) { setAttr(*this, attr_names::kWidth, String::number(v > 2147483647u ? 0u : v)); }
uint32_t HTMLInputElement::height() const { return static_cast<uint32_t>(limitedNonNegative(*this, attr_names::kHeight, 0)); }
void HTMLInputElement::setHeight(uint32_t v) { setAttr(*this, attr_names::kHeight, String::number(v > 2147483647u ? 0u : v)); }

unsigned HTMLInputElement::size() const {
  long v = limitedNonNegative(*this, attr_names::kSize, 20);
  return v > 0 ? static_cast<unsigned>(v) : 20;
}
void HTMLInputElement::setSize(unsigned v, ExceptionState& es) {
  if (v == 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided is 0, which is an invalid size.");
  setAttr(*this, attr_names::kSize, String::number(v > 2147483647u ? 20u : v));
}
long HTMLInputElement::maxLength() const { return limitedNonNegative(*this, attr_names::kMaxlength, -1); }
void HTMLInputElement::setMaxLength(long v, ExceptionState& es) {
  if (v < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided (" + String::number(static_cast<int64_t>(v)) + ") is negative.");
  setAttr(*this, attr_names::kMaxlength, String::number(static_cast<int64_t>(v)));
}
long HTMLInputElement::minLength() const { return limitedNonNegative(*this, attr_names::kMinlength, -1); }
void HTMLInputElement::setMinLength(long v, ExceptionState& es) {
  if (v < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided (" + String::number(static_cast<int64_t>(v)) + ") is negative.");
  setAttr(*this, attr_names::kMinlength, String::number(static_cast<int64_t>(v)));
}

String HTMLInputElement::src() const {
  const AtomicString& v = attrOf(*this, attr_names::kSrc);
  if (v.isNull()) return String::emptyString();
  url::URL u = url::URL::parse(stripLeadingAndTrailingWhitespace(v.string()).view(), &document().baseURL());
  return u.isValid() ? u.toString() : v.string();
}
void HTMLInputElement::setSrc(const String& v) { setAttr(*this, attr_names::kSrc, v); }

HTMLDataListElement* HTMLInputElement::list() const {
  const AtomicString& id = attrOf(*this, attr_names::kList);
  if (id.isNull() || !isConnected()) return nullptr;
  dom::Element* e = treeScope().getElementById(id);
  return isHTMLTag(e, html_names::kDatalist) ? static_cast<HTMLDataListElement*>(e) : nullptr;
}

RefPtr<dom::NodeList> HTMLInputElement::labels() { return type_ == InputType::Hidden ? nullptr : HTMLFormControlElement::labels(); }

// --- numbers and dates (§4.10.5.4) -----------------------------------------------------------------------------------

double HTMLInputElement::valueAsNumber() const {
  if (!hasStepRange(type_)) return kNaN;
  auto n = stringToNumber(type_, value_);
  return n ? *n : kNaN;
}

void HTMLInputElement::setValueAsNumber(double v, ExceptionState& es) {
  if (!hasStepRange(type_)) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "This input element does not support Number values.");
  if (std::isinf(v)) return es.throwTypeError("The provided double value is non-finite.");
  if (std::isnan(v)) return setValue(String::emptyString(), es);
  auto s = numberToString(type_, v);
  setValue(s ? *s : String::emptyString(), es);
}

double HTMLInputElement::valueAsDateMs() const {
  if (type_ != InputType::Date && type_ != InputType::Month && type_ != InputType::Week && type_ != InputType::Time) return kNaN;
  auto n = stringToNumber(type_, value_);
  if (!n) return kNaN;
  if (type_ == InputType::Month) {  // months since 1970-01 -> the first day of that month
    auto day = stringToNumber(InputType::Date, value_ + StringView(u"-01"));
    return day ? *day : kNaN;
  }
  return *n;
}

void HTMLInputElement::setValueAsDateMs(double ms, bool isNull, ExceptionState& es) {
  if (type_ != InputType::Date && type_ != InputType::Month && type_ != InputType::Week && type_ != InputType::Time)
    return es.throwDOMException(DOMExceptionCode::InvalidStateError, "This input element does not support Date values.");
  if (isNull || std::isnan(ms)) return setValue(String::emptyString(), es);
  std::optional<String> s;
  if (type_ == InputType::Month) {
    if (auto d = numberToString(InputType::Date, ms)) s = d->substring(0, d->length() - 3);
  } else {
    s = numberToString(type_, ms);
  }
  setValue(s ? *s : String::emptyString(), es);
}

void HTMLInputElement::step(int n, ExceptionState& es) {
  if (!hasStepRange(type_)) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "This form element does not have an allowed value step.");
  bool error = false;
  auto result = stepValue(type_, rangeAttributes(), valueAsNumber(), n, error);
  if (error) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "This form element does not have an allowed value step.");
  if (!result) return;
  if (auto s = stepToString(type_, stepRangeFor(type_, rangeAttributes()), *result)) setValue(*s, es);
}

std::optional<StepRange> HTMLInputElement::stepRange() const {
  if (!hasStepRange(type_)) return std::nullopt;
  return stepRangeFor(type_, rangeAttributes());
}

double HTMLInputElement::valueRatio() const {
  auto r = stepRange();
  auto v = stringToNumber(type_, value_);
  if (!r || !v || !r->hasMin || !r->hasMax || r->max <= r->min) return 0;
  return std::min(1.0, std::max(0.0, (*v - r->min) / (r->max - r->min)));
}

void HTMLInputElement::showPicker(ExceptionState& es) {
  if (!isMutable()) es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input element is not mutable.");
  // §4.10.5.x: there is no picker UI in this engine, so a valid call does nothing.
}

// --- selection ---------------------------------------------------------------------------------------------------

namespace {
void queueSelectEvent(dom::Element& e) {
  e.document().eventLoop().postTask(TaskSource::UserInteraction, [keep = RefPtr<dom::Element>(&e)] { fireEvent(*keep, "select", true, false); });
}
}  // namespace

void HTMLInputElement::select() {
  if (!selectionApplies()) return;
  selection_ = {0, static_cast<unsigned>(value_.length()), SelectionDirection::None};
  queueSelectEvent(*this);
}
std::optional<uint32_t> HTMLInputElement::selectionStart() const {
  if (!selectionApplies()) return std::nullopt;
  return std::min<unsigned>(selection_.start, value_.length());
}
std::optional<uint32_t> HTMLInputElement::selectionEnd() const {
  if (!selectionApplies()) return std::nullopt;
  return std::min<unsigned>(selection_.end, value_.length());
}
String HTMLInputElement::selectionDirection() const { return selectionApplies() ? String(selectionDirectionName(selection_.direction)) : String(); }

void HTMLInputElement::setSelectionRange(uint32_t start, uint32_t end, const std::optional<String>& direction, ExceptionState& es) {
  if (!selectionApplies()) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input element's type ('" + type() + "') does not support selection.");
  applySelectionRange(selection_, static_cast<unsigned>(value_.length()), start, end, direction ? parseSelectionDirection(*direction) : SelectionDirection::None);
  queueSelectEvent(*this);
}
void HTMLInputElement::setSelectionStart(std::optional<uint32_t> v, ExceptionState& es) {
  uint32_t start = v.value_or(0);
  setSelectionRange(start, std::max<uint32_t>(start, selection_.end), selectionDirection(), es);
}
void HTMLInputElement::setSelectionEnd(std::optional<uint32_t> v, ExceptionState& es) {
  setSelectionRange(selection_.start, v.value_or(0), selectionDirection(), es);
}
void HTMLInputElement::setSelectionDirection(const String& v, ExceptionState& es) { setSelectionRange(selection_.start, selection_.end, v, es); }

void HTMLInputElement::setRangeText(const String& replacement, ExceptionState& es) {
  setRangeText(replacement, selection_.start, selection_.end, SelectionMode::Preserve, es);
}
void HTMLInputElement::setRangeText(const String& replacement, uint32_t start, uint32_t end, SelectionMode mode, ExceptionState& es) {
  if (!selectionApplies()) return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input element's type ('" + type() + "') does not support selection.");
  String result = applySetRangeText(selection_, value_, replacement, start, end, mode, es);
  if (es.hadException()) return;
  value_ = sanitize(result);
  dirtyValue_ = true;
  userEdited_ = false;
  valueChanged(false);
}

// --- form submission and reset -------------------------------------------------------------------------------------

void HTMLInputElement::appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const {
  String name = nameAttribute();
  auto add = [&](const String& n, const String& v) {
    FormDataEntry e;
    e.name = n;
    e.value = v;
    out.push_back(std::move(e));
  };
  switch (type_) {
    case InputType::Image: {
      if (submitter != this) return;
      String prefix = name.isEmpty() ? String::emptyString() : name + StringView(u".");
      add(prefix + StringView(u"x"), String::number(clickX_));
      add(prefix + StringView(u"y"), String::number(clickY_));
      return;
    }
    case InputType::Submit:
    case InputType::Reset:
    case InputType::Button: {
      if (submitter != this || name.isEmpty()) return;
      const AtomicString& v = attrOf(*this, attr_names::kValue);
      add(name, v.isNull() ? String(type_ == InputType::Submit ? "Submit" : "") : v.string());  // Blink: the default label
      return;
    }
    case InputType::Checkbox:
    case InputType::Radio:
      if (!checked_ || name.isEmpty()) return;
      add(name, value());
      break;
    case InputType::File: {
      if (name.isEmpty()) return;
      FormDataEntry e;  // no file is selected: a single empty file named "" (§4.10.21.4 step 5.x)
      e.name = name;
      e.isFile = true;
      e.fileName = String::emptyString();
      out.push_back(std::move(e));
      return;
    }
    case InputType::Hidden:
      if (name.isEmpty()) return;
      if (name.equalsIgnoringASCIICase(u"_charset_")) return add(name, encoding);
      add(name, value());
      break;
    default:
      if (name.isEmpty()) return;
      add(name, value_);
      break;
  }
  // §4.10.5.3.x dirname: a second entry with the element's directionality.
  const AtomicString& dirname = attrOf(*this, attr_names::kDirname);
  if (!dirname.isEmpty() && (isTextInputType(type_) || type_ == InputType::Search))
    add(dirname.string(), directionality() == gfx::TextDirection::Rtl ? "rtl" : "ltr");
}

void HTMLInputElement::resetControl() {
  // §4.10.5 "reset algorithm": back to the content attributes' state.
  dirtyValue_ = userEdited_ = badInput_ = false;
  dirtyChecked_ = false;
  value_ = valueModeOf(type_) == ValueMode::Value ? sanitize(defaultValueString()) : String::emptyString();
  committedValue_ = value_;
  selection_ = {0, 0, SelectionDirection::None};
  setCheckedInternal(hasAttr(*this, attr_names::kChecked), false);
  valueChanged(true);
}

// --- constraint validation (§4.10.5.3 and §4.10.20) -------------------------------------------------------------------

bool HTMLInputElement::isMutable() const { return !isActuallyDisabled() && !(readonlyApplies(type_) && hasAttr(*this, attr_names::kReadonly)); }

bool HTMLInputElement::isBarredFromConstraintValidation() const {
  if (type_ == InputType::Hidden || type_ == InputType::Reset || type_ == InputType::Button || type_ == InputType::Image) return true;  // image: Blink bars it too
  if (readonlyApplies(type_) && hasAttr(*this, attr_names::kReadonly)) return true;
  return HTMLFormControlElement::isBarredFromConstraintValidation();
}

bool HTMLInputElement::hasRangeLimitation() const {
  if (!hasStepRange(type_)) return false;
  if (type_ == InputType::Range) return true;
  StepRange r = stepRangeFor(type_, rangeAttributes());
  return r.hasMin || r.hasMax;
}

uint16_t HTMLInputElement::computeValidity() const {
  uint16_t bits = 0;
  if (valueModeOf(type_) != ValueMode::Value && type_ != InputType::Checkbox && type_ != InputType::Radio && type_ != InputType::File) return bits;
  if (requiredApplies(type_) && isMutable()) {
    bool required = hasAttr(*this, attr_names::kRequired), missing = false;
    if (type_ == InputType::Checkbox) missing = required && !checked_;
    else if (type_ == InputType::Radio) {
      // A radio group is required when any member is (Blink); it is missing when none is checked.
      bool anyChecked = false;
      required = false;
      for (HTMLInputElement* m : radioGroup()) {
        anyChecked = anyChecked || m->checked_;
        required = required || hasAttr(*m, attr_names::kRequired);
      }
      missing = required && !anyChecked && !attrString(*this, attr_names::kName).isEmpty();  // a nameless radio is in no group (Blink)
    } else if (type_ == InputType::File) missing = required;
    else missing = required && value_.isEmpty();
    if (missing) bits |= kValueMissing;
  }
  if (valueModeOf(type_) != ValueMode::Value) return bits;
  if (type_ == InputType::Email && !value_.isEmpty()) {
    if (hasAttr(*this, attr_names::kMultiple)) {
      for (const String& part : value_.split(',', true))
        if (!isValidEmailAddress(stripLeadingAndTrailingWhitespace(part))) bits |= kTypeMismatch;
    } else if (!isValidEmailAddress(value_)) bits |= kTypeMismatch;
  } else if (type_ == InputType::Url && !value_.isEmpty() && !url::URL::parse(value_.view()).isValid()) {
    bits |= kTypeMismatch;
  }
  const AtomicString& pattern = attrOf(*this, attr_names::kPattern);
  if (isTextInputType(type_) && !pattern.isEmpty() && !value_.isEmpty()) {
    bool valid = true, matched = true;
    if (type_ == InputType::Email && hasAttr(*this, attr_names::kMultiple)) {
      for (const String& part : value_.split(',', true)) matched = matched && patternMatches(pattern.string(), stripLeadingAndTrailingWhitespace(part), valid);
    } else {
      matched = patternMatches(pattern.string(), value_, valid);
    }
    if (valid && !matched) bits |= kPatternMismatch;
  }
  if (isTextInputType(type_) && dirtyValue_ && userEdited_) {  // length constraints only apply to what the user typed
    long max = maxLength(), min = minLength();
    long len = static_cast<long>(value_.length());
    if (max >= 0 && len > max) bits |= kTooLong;
    if (min >= 0 && len > 0 && len < min) bits |= kTooShort;
  }
  if (hasStepRange(type_) && !value_.isEmpty()) {
    StepRange r = stepRangeFor(type_, rangeAttributes());
    if (auto v = stringToNumber(type_, value_)) {
      if (r.reversed() && type_ == InputType::Time) {  // §4.10.5.1.x: a reversed time range wraps around midnight
        if (*v > r.max && *v < r.min) bits |= kRangeUnderflow | kRangeOverflow;
      } else {
        if (r.hasMin && *v < r.min) bits |= kRangeUnderflow;
        if (r.hasMax && *v > r.max) bits |= kRangeOverflow;
      }
      if (r.hasStep && !stepMatches(r, *v)) bits |= kStepMismatch;
    }
  }
  if (badInput_) bits |= kBadInput;
  return bits;
}

bool HTMLInputElement::isOutOfRange() const { return hasRangeLimitation() && (computeValidity() & (kRangeUnderflow | kRangeOverflow)); }

String HTMLInputElement::messageFor(ValidityBit bit) const {
  switch (bit) {
    case kValueMissing:
      return type_ == InputType::Checkbox ? "Please check this box if you want to proceed."
             : type_ == InputType::Radio  ? "Please select one of these options."
             : type_ == InputType::File   ? "Please select a file."
                                          : "Please fill out this field.";
    case kTypeMismatch:
      if (type_ == InputType::Url) return "Please enter a URL.";
      if (value_.find('@') == StringView::npos) return "Please include an '@' in the email address. '" + value_ + "' is missing an '@'.";
      return "Please enter an email address.";
    case kPatternMismatch: {
      const AtomicString& title = attrOf(*this, attr_names::kTitle);
      return title.isEmpty() ? String("Please match the requested format.") : "Please match the requested format: " + title.string();
    }
    case kTooLong:
      return "Please shorten this text to " + String::number(static_cast<int64_t>(maxLength())) + " characters or less (you are currently using " +
             String::number(static_cast<uint64_t>(value_.length())) + " characters).";
    case kTooShort:
      return "Please lengthen this text to " + String::number(static_cast<int64_t>(minLength())) + " characters or more (you are currently using " +
             String::number(static_cast<uint64_t>(value_.length())) + " characters).";
    case kRangeUnderflow: {
      StepRange r = stepRangeFor(type_, rangeAttributes());
      String min = formatForMessage(type_, r.min);
      return isDateTimeType(type_) ? "Value must be " + min + " or later." : "Value must be greater than or equal to " + min + ".";
    }
    case kRangeOverflow: {
      StepRange r = stepRangeFor(type_, rangeAttributes());
      String max = formatForMessage(type_, r.max);
      return isDateTimeType(type_) ? "Value must be " + max + " or earlier." : "Value must be less than or equal to " + max + ".";
    }
    case kStepMismatch: {
      StepRange r = stepRangeFor(type_, rangeAttributes());
      auto v = stringToNumber(type_, value_);
      if (!v) return "Please enter a valid value.";
      double lo = r.base + std::floor((*v - r.base) / r.step) * r.step, hi = lo + r.step;
      if (!numberToString(type_, lo) || !numberToString(type_, hi)) return "Please enter a valid value.";
      return "Please enter a valid value. The two nearest valid values are " + formatForMessage(type_, lo) + " and " + formatForMessage(type_, hi) + ".";
    }
    case kBadInput: return type_ == InputType::Number ? "Please enter a number." : "Please enter a valid value.";
    default: return ListedElement::messageFor(bit);
  }
}

bool HTMLInputElement::matchesReadWritePseudo() const { return readonlyApplies(type_) && isMutable(); }

// --- activation (§4.10.5.1.x) -----------------------------------------------------------------------------------------

bool HTMLInputElement::hasActivationBehavior() const {
  // A script-dispatched click toggles even a disabled checkbox or radio (Blink); buttons check disabled in their steps.
  return type_ != InputType::Hidden && !isTextInputType(type_) && !isDateTimeType(type_) && type_ != InputType::Number && type_ != InputType::Range;
}

void HTMLInputElement::legacyPreActivationBehavior() {
  activationChanged_ = false;
  if (type_ == InputType::Checkbox) {
    checkedBeforeActivation_ = checked_;
    indeterminateBeforeActivation_ = indeterminate_;
    activationChanged_ = true;
    setCheckedInternal(!checked_, true);
    setIndeterminate(false);
  } else if (type_ == InputType::Radio) {
    checkedBeforeActivation_ = checked_;
    previouslyCheckedRadio_ = nullptr;
    for (HTMLInputElement* m : radioGroup())
      if (m != this && m->checked_) previouslyCheckedRadio_ = m;
    activationChanged_ = !checked_;
    setCheckedInternal(true, true);
  }
}

void HTMLInputElement::legacyCanceledActivationBehavior() {
  if (type_ == InputType::Checkbox) {
    setCheckedInternal(checkedBeforeActivation_, true);
    setIndeterminate(indeterminateBeforeActivation_);
  } else if (type_ == InputType::Radio) {
    if (previouslyCheckedRadio_ && previouslyCheckedRadio_->formOwner() == formOwner()) previouslyCheckedRadio_->setCheckedInternal(true, true);
    if (!checkedBeforeActivation_) setCheckedInternal(false, true);
    previouslyCheckedRadio_ = nullptr;
  }
}

void HTMLInputElement::activationBehavior(dom::Event& event) {
  RefPtr<HTMLInputElement> keep(this);
  switch (type_) {
    case InputType::Checkbox:
      if (isConnected()) {
        fireInputEvent(*this);
        fireChangeEvent(*this);
      }
      break;
    case InputType::Radio:
      if (isConnected() && activationChanged_) {
        fireInputEvent(*this);
        fireChangeEvent(*this);
      }
      previouslyCheckedRadio_ = nullptr;
      break;
    case InputType::Image:
      if (event.isMouseEvent()) {
        auto& mouse = static_cast<dom::MouseEvent&>(event);
        clickX_ = static_cast<int>(std::lround(mouse.offsetX()));
        clickY_ = static_cast<int>(std::lround(mouse.offsetY()));
      }
      [[fallthrough]];
    case InputType::Submit:
      if (HTMLFormElement* f = formOwner(); f && isConnected() && !isActuallyDisabled()) f->submitForm(this, false);
      break;
    case InputType::Reset:
      if (HTMLFormElement* f = formOwner(); f && isConnected() && !isActuallyDisabled()) f->reset();
      break;
    default: break;
  }
  // HTML §4.10.5.1.21 Button state, §4.10.5.1.18-20 (submit, image, reset): the popover target attribute activation behavior (HTML §6.12.3) follows the form action.
  if (type_ == InputType::Button || type_ == InputType::Submit || type_ == InputType::Reset || type_ == InputType::Image)
    runPopoverTargetActivation(*this, event.target());
}

// --- attributes, tree and shadow ------------------------------------------------------------------------------------

void HTMLInputElement::typeChanged(InputType oldType) {
  ValueMode oldMode = valueModeOf(oldType), newMode = valueModeOf(type_);
  if (oldMode == ValueMode::Value && newMode != ValueMode::Value && newMode != ValueMode::Filename) {
    // §4.10.5.4: leaving the value mode stores the value in the content attribute.
    if (!value_.isEmpty()) setAttr(*this, attr_names::kValue, value_);
    dirtyValue_ = false;
  } else if (oldMode != ValueMode::Value && oldMode != ValueMode::Filename && newMode == ValueMode::Value) {
    value_ = sanitize(defaultValueString());
    dirtyValue_ = false;
  } else if (oldMode == ValueMode::Filename && newMode == ValueMode::Value) {
    // Chrome parity: leaving the file state restores the value attribute (HTML says the empty string).
    value_ = sanitize(defaultValueString());
    dirtyValue_ = false;
  } else if ((oldMode == ValueMode::Filename) != (newMode == ValueMode::Filename)) {
    value_ = String::emptyString();
    dirtyValue_ = false;
  } else if (newMode == ValueMode::Value) {
    value_ = sanitize(value_);
  }
  if (!selectionApplies()) selection_ = {};
  if (type_ == InputType::Radio && checked_) uncheckOthersInGroup();
  committedValue_ = value_;
  indeterminate_ = indeterminate_ && type_ == InputType::Checkbox;
  shadowBuilt_ = false;
  if (isConnected() || userAgentShadowRoot()) ensureUserAgentShadowTree();
  validityChanged();
  for (dom::PseudoState s : {dom::PseudoState::Checked, dom::PseudoState::Indeterminate, dom::PseudoState::Default, dom::PseudoState::Required,
                             dom::PseudoState::Optional, dom::PseudoState::ReadOnly, dom::PseudoState::ReadWrite, dom::PseudoState::PlaceholderShown})
    pseudoChanged(*this, s);
}

void HTMLInputElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFormControlElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kType) {
    InputType old = type_;
    type_ = inputTypeFromAttribute(nullable(mod.newValue));
    if (old != type_) typeChanged(old);
  } else if (n == attr_names::kValue) {
    if (valueModeOf(type_) == ValueMode::Value && !dirtyValue_) {
      value_ = sanitize(defaultValueString());
      committedValue_ = value_;
      valueChanged(true);
    } else if (valueModeOf(type_) != ValueMode::Value) {
      validityChanged();
    } else if (type_ == InputType::Range) {
      value_ = sanitize(value_);
      valueChanged(false);
    }
  } else if (n == attr_names::kChecked) {
    pseudoChanged(*this, dom::PseudoState::Default);
    if (!dirtyChecked_) setCheckedInternal(!mod.newValue.isNull(), false);
  } else if (n == attr_names::kMin || n == attr_names::kMax || n == attr_names::kStep || n == attr_names::kMultiple) {
    if (type_ == InputType::Range || (type_ == InputType::Email && n == attr_names::kMultiple)) value_ = sanitize(dirtyValue_ ? value_ : defaultValueString());
    if (type_ == InputType::Range) shadowBuilt_ = false, ensureUserAgentShadowTree();
    validityChanged();
  } else if (n == attr_names::kPlaceholder || n == attr_names::kList) {
    if (shadowBuilt_) shadowBuilt_ = false, ensureUserAgentShadowTree();
    pseudoChanged(*this, dom::PseudoState::PlaceholderShown);
  } else if (n == attr_names::kName) {
    for (HTMLInputElement* m : radioGroup()) {
      pseudoChanged(*m, dom::PseudoState::Indeterminate);
      m->validityChanged();
    }
  } else if (n == attr_names::kMaxlength || n == attr_names::kMinlength || n == attr_names::kPattern) {
    validityChanged();
  } else if (n == attr_names::kReadonly) {
    validityChanged();
  }
}

void HTMLInputElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLFormControlElement::insertedInto(insertionPoint);
  if (type_ == InputType::Radio && checked_) uncheckOthersInGroup();
}
void HTMLInputElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLFormControlElement::removedFrom(insertionPoint);
  if (type_ == InputType::Radio) validityChanged();
}

void HTMLInputElement::cloneNonAttributePropertiesFrom(const dom::Element& source) {
  // §4.10.5 cloning steps: the value, dirty value flag, checkedness and dirty checkedness flag.
  const auto& other = static_cast<const HTMLInputElement&>(source);
  value_ = other.value_;
  dirtyValue_ = other.dirtyValue_;
  dirtyChecked_ = other.dirtyChecked_;
  committedValue_ = value_;
  setCheckedInternal(other.checked_, other.dirtyChecked_);
  valueChanged(false);
}

bool HTMLInputElement::placeholderShown() const {
  return placeholderApplies(type_) && !attrString(*this, attr_names::kPlaceholder).isEmpty() && value_.isEmpty();
}

void HTMLInputElement::ensureUserAgentShadowTree() {
  if (shadowBuilt_) return;
  shadowBuilt_ = true;
  switch (type_) {
    case InputType::Checkbox: case InputType::Radio: case InputType::Hidden: case InputType::Submit: case InputType::Image:
    case InputType::Reset: case InputType::Button:
      shadow_ = {};
      if (userAgentShadowRoot()) clearedShadowRoot(*this);
      return;
    default: break;
  }
  InputShadowInput in;
  in.type = type_;
  in.value = type_ == InputType::File ? String::emptyString() : value_;
  in.placeholder = stripNewlines(attrString(*this, attr_names::kPlaceholder));
  in.placeholderShown = placeholderShown();
  in.hasDatalist = list() != nullptr;
  in.ratio = valueRatio();
  shadow_ = buildInputShadow(*this, in);
}

void HTMLInputElement::syncShadowText() {
  if (!shadowBuilt_) return;
  bool textLike = isTextInputType(type_) || type_ == InputType::Number || type_ == InputType::Search;
  if (textLike && shadow_.editorText && (placeholderShown() == (shadow_.placeholder != nullptr))) {
    shadow_.editorText->setData(value_);
    return;
  }
  shadowBuilt_ = false;
  ensureUserAgentShadowTree();
}

bool HTMLInputElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  if (type_ != InputType::Image || !name.namespaceURI().isNull()) return false;
  const AtomicString& n = name.localName();
  return n == attr_names::kWidth || n == attr_names::kHeight || n == attr_names::kAlign || n == attr_names::kBorder ||
         n == attr_names::kHspace || n == attr_names::kVspace;
}

void HTMLInputElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  if (type_ != InputType::Image) return;
  out.addDimension("width", attrOf(*this, attr_names::kWidth));
  out.addDimension("height", attrOf(*this, attr_names::kHeight));
  if (const char* align = matchKeyword(attrOf(*this, attr_names::kAlign), {"left", "right"})) out.add("float", align);
  else if (const char* v = matchKeyword(attrOf(*this, attr_names::kAlign), {"top", "middle", "bottom", "absmiddle", "texttop"}))
    out.add("vertical-align", String(v) == "middle" || String(v) == "absmiddle" ? "middle" : String(v) == "texttop" ? "text-top" : v);
  if (auto h = parseHTMLNonNegativeInteger(attrOf(*this, attr_names::kHspace).view())) {
    out.add("margin-left", String::number(*h) + StringView(u"px"));
    out.add("margin-right", String::number(*h) + StringView(u"px"));
  }
  if (auto v = parseHTMLNonNegativeInteger(attrOf(*this, attr_names::kVspace).view())) {
    out.add("margin-top", String::number(*v) + StringView(u"px"));
    out.add("margin-bottom", String::number(*v) + StringView(u"px"));
  }
}

}  // namespace web::html
