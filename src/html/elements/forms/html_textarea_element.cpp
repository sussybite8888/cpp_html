#include "dom/character_data.h"
#include "html/elements/forms/html_textarea_element.h"

#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;

String HTMLTextAreaElement::autocomplete() const { return attrString(*this, attr_names::kAutocomplete); }
void HTMLTextAreaElement::setAutocomplete(const String& v) { setAttr(*this, attr_names::kAutocomplete, v); }

unsigned HTMLTextAreaElement::cols() const {
  auto n = parseInteger(attrString(*this, attr_names::kCols));
  return n && *n > 0 && *n <= 2147483647 ? static_cast<unsigned>(*n) : 20;
}
unsigned HTMLTextAreaElement::rows() const {
  auto n = parseInteger(attrString(*this, attr_names::kRows));
  return n && *n > 0 && *n <= 2147483647 ? static_cast<unsigned>(*n) : 2;
}
void HTMLTextAreaElement::setCols(unsigned v, ExceptionState& es) {
  if (v == 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided is 0, which is an invalid size.");
  setAttr(*this, attr_names::kCols, String::number(v > 2147483647u ? 20u : v));
}
void HTMLTextAreaElement::setRows(unsigned v, ExceptionState& es) {
  if (v == 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided is 0, which is an invalid size.");
  setAttr(*this, attr_names::kRows, String::number(v > 2147483647u ? 2u : v));
}
long HTMLTextAreaElement::maxLength() const { return limitedNonNegative(*this, attr_names::kMaxlength, -1); }
long HTMLTextAreaElement::minLength() const { return limitedNonNegative(*this, attr_names::kMinlength, -1); }
void HTMLTextAreaElement::setMaxLength(long v, ExceptionState& es) {
  if (v < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided is negative.");
  setAttr(*this, attr_names::kMaxlength, String::number(static_cast<int64_t>(v)));
}
void HTMLTextAreaElement::setMinLength(long v, ExceptionState& es) {
  if (v < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided is negative.");
  setAttr(*this, attr_names::kMinlength, String::number(static_cast<int64_t>(v)));
}

String HTMLTextAreaElement::defaultValue() const {
  StringBuilder b;
  for (const dom::Node* c = firstChild(); c; c = c->nextSibling())
    if (c->isTextNode()) b.append(static_cast<const dom::Text*>(c)->data());
  return b.releaseString();
}
void HTMLTextAreaElement::setDefaultValue(const String& v) {
  IgnoredExceptionState es;
  setTextContent(v, es);
}

String HTMLTextAreaElement::value() const { return convertToLF(raw_); }

void HTMLTextAreaElement::setValue(const String& v) {
  String old = value();
  raw_ = v;
  dirty_ = true;
  userEdited_ = false;
  committed_ = value();
  if (old != value()) selection_ = {textLength(), textLength(), SelectionDirection::None};
  valueChanged();
}

void HTMLTextAreaElement::valueChanged() {
  if (shadowBuilt_) {
    if (shadow_.editorText && placeholderShown() == (shadow_.placeholder != nullptr)) shadow_.editorText->setData(value());
    else rebuildShadow();
  }
  validityChanged();
  pseudoChanged(*this, dom::PseudoState::PlaceholderShown);
}

void HTMLTextAreaElement::setValueFromUserEdit(const String& v) {
  String old = value();
  raw_ = v;
  dirty_ = userEdited_ = true;
  selection_ = {textLength(), textLength(), SelectionDirection::None};
  valueChanged();
  setUserInteracted();
  if (old != value()) fireInputEvent(*this);
}
void HTMLTextAreaElement::commitValueChange() {
  if (committed_ == value()) return;
  committed_ = value();
  fireChangeEvent(*this);
}

void HTMLTextAreaElement::select() {
  selection_ = {0, textLength(), SelectionDirection::None};
  document().eventLoop().postTask(TaskSource::UserInteraction, [keep = RefPtr<dom::Element>(this)] { fireEvent(*keep, "select", true, false); });
}
uint32_t HTMLTextAreaElement::selectionStart() const { return std::min<unsigned>(selection_.start, textLength()); }
uint32_t HTMLTextAreaElement::selectionEnd() const { return std::min<unsigned>(selection_.end, textLength()); }
void HTMLTextAreaElement::setSelectionRange(uint32_t start, uint32_t end, const std::optional<String>& direction, ExceptionState&) {
  applySelectionRange(selection_, textLength(), start, end, direction ? parseSelectionDirection(*direction) : SelectionDirection::None);
  document().eventLoop().postTask(TaskSource::UserInteraction, [keep = RefPtr<dom::Element>(this)] { fireEvent(*keep, "select", true, false); });
}
void HTMLTextAreaElement::setSelectionStart(uint32_t v, ExceptionState& es) { setSelectionRange(v, std::max(v, selection_.end), selectionDirection(), es); }
void HTMLTextAreaElement::setSelectionEnd(uint32_t v, ExceptionState& es) { setSelectionRange(selection_.start, v, selectionDirection(), es); }
void HTMLTextAreaElement::setSelectionDirection(const String& v, ExceptionState& es) { setSelectionRange(selection_.start, selection_.end, v, es); }
void HTMLTextAreaElement::setRangeText(const String& replacement, ExceptionState& es) {
  setRangeText(replacement, selection_.start, selection_.end, SelectionMode::Preserve, es);
}
void HTMLTextAreaElement::setRangeText(const String& replacement, uint32_t start, uint32_t end, SelectionMode mode, ExceptionState& es) {
  String result = applySetRangeText(selection_, value(), replacement, start, end, mode, es);
  if (es.hadException()) return;
  raw_ = result;
  dirty_ = true;
  userEdited_ = false;
  valueChanged();
}

void HTMLTextAreaElement::appendEntries(std::vector<FormDataEntry>& out, const dom::Element*, const String&) const {
  String name = nameAttribute();
  if (name.isEmpty()) return;
  FormDataEntry e;
  e.name = name;
  e.value = value();
  out.push_back(e);
  const AtomicString& dirname = attrOf(*this, attr_names::kDirname);
  if (!dirname.isEmpty()) {
    FormDataEntry d;
    d.name = dirname.string();
    d.value = directionality() == gfx::TextDirection::Rtl ? "rtl" : "ltr";
    out.push_back(d);
  }
}

void HTMLTextAreaElement::resetControl() {
  raw_ = defaultValue();
  dirty_ = userEdited_ = false;
  committed_ = value();
  selection_ = {};
  valueChanged();
}

bool HTMLTextAreaElement::isBarredFromConstraintValidation() const {
  return hasAttr(*this, attr_names::kReadonly) || HTMLFormControlElement::isBarredFromConstraintValidation();
}

uint16_t HTMLTextAreaElement::computeValidity() const {
  uint16_t bits = 0;
  String v = value();
  if (hasAttr(*this, attr_names::kRequired) && isMutable() && v.isEmpty()) bits |= kValueMissing;
  if (dirty_ && userEdited_) {
    long len = static_cast<long>(v.length()), max = maxLength(), min = minLength();
    if (max >= 0 && len > max) bits |= kTooLong;
    if (min >= 0 && len > 0 && len < min) bits |= kTooShort;
  }
  return bits;
}

String HTMLTextAreaElement::messageFor(ValidityBit bit) const {
  String len = String::number(static_cast<uint64_t>(value().length()));
  if (bit == kTooLong) return "Please shorten this text to " + String::number(static_cast<int64_t>(maxLength())) + " characters or less (you are currently using " + len + " characters).";
  if (bit == kTooShort) return "Please lengthen this text to " + String::number(static_cast<int64_t>(minLength())) + " characters or more (you are currently using " + len + " characters).";
  return ListedElement::messageFor(bit);
}

void HTMLTextAreaElement::rebuildShadow() {
  shadowBuilt_ = true;
  shadow_ = buildTextAreaShadow(*this, value(), stripNewlines(attrString(*this, attr_names::kPlaceholder)));
}
void HTMLTextAreaElement::ensureUserAgentShadowTree() {
  if (!shadowBuilt_) rebuildShadow();
}

void HTMLTextAreaElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFormControlElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kPlaceholder) {
    if (shadowBuilt_) rebuildShadow();
    pseudoChanged(*this, dom::PseudoState::PlaceholderShown);
  } else if (n == attr_names::kMaxlength || n == attr_names::kMinlength) {
    validityChanged();
  }
}

void HTMLTextAreaElement::childrenChanged(const ChildrenChange& change) {
  HTMLFormControlElement::childrenChanged(change);
  // §4.10.11: the child text content is the default value; while the value is not dirty, the raw value follows it.
  if (!dirty_) {
    raw_ = defaultValue();
    committed_ = value();
    valueChanged();
  }
}

void HTMLTextAreaElement::cloneNonAttributePropertiesFrom(const dom::Element& source) {
  const auto& other = static_cast<const HTMLTextAreaElement&>(source);
  raw_ = other.raw_;
  dirty_ = other.dirty_;
  valueChanged();
}

}  // namespace web::html
