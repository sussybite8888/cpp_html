#include "html/forms/form_ua_shadow.h"

#include "base/string_utils.h"
#include "html/forms/form_support.h"

namespace web::html::forms {

// The user-agent shadow trees of the controls (HTML §15.5 "Form controls" rendering: the date/time fields of §15.5.x,
// <progress> and <meter> bars, the <select> button/popover parts). The structure and pseudo names follow Blink.
RefPtr<dom::Element> makeShadowElement(dom::Document& document, const char* tag, const char* pseudo, const char* id) {
  RefPtr<dom::Element> e = document.createElement(dom::QualifiedName::html(AtomicString(tag)), false);
  if (pseudo) e->setAttribute(qa(attr_names::kPseudo), AtomicString(pseudo));
  if (id) e->setAttribute(qa(attr_names::kId), AtomicString(id));
  return e;
}

dom::ShadowRoot& clearedShadowRoot(dom::Element& host) {
  dom::ShadowRoot& root = host.ensureUserAgentShadowRoot();
  root.removeAllChildren();
  return root;
}

namespace {
void append(dom::Node& parent, RefPtr<dom::Element> child) { parent.appendChildInternal(std::move(child)); }
RefPtr<dom::Element> textDiv(dom::Document& d, const char* pseudo, const String& text, const char* tag = "div") {
  RefPtr<dom::Element> e = makeShadowElement(d, tag, pseudo);
  e->appendChildInternal(dom::Text::create(d, text));
  return e;
}
String two(int v) { return String(((v < 10 ? "0" : "") + std::to_string(v)).c_str()); }
String pad4(int64_t v) {
  std::string s = std::to_string(v);
  while (s.size() < 4) s.insert(s.begin(), '0');
  return String(s.c_str());
}

// The multi-field date/time UI (input_multiple_fields.css): fields separated by -webkit-datetime-edit-text.
void buildDateTimeFields(dom::Element& wrapper, const InputShadowInput& in) {
  dom::Document& d = wrapper.document();
  DateTimeFields f = splitDateTimeValue(in.type, in.value);
  auto field = [&](const char* pseudo, const String& value, const char* placeholder) {
    RefPtr<dom::Element> span = makeShadowElement(d, "span", pseudo);
    span->setAttribute(qa(AtomicString("role")), AtomicString("spinbutton"));
    span->appendChildInternal(dom::Text::create(d, f.valid ? value : String(placeholder)));
    append(wrapper, span);
  };
  auto sep = [&](const char* text) { append(wrapper, textDiv(d, "-webkit-datetime-edit-text", text)); };
  auto dateFields = [&] {
    field("-webkit-datetime-edit-month-field", two(f.month), "mm");
    sep("/");
    field("-webkit-datetime-edit-day-field", two(f.day), "dd");
    sep("/");
    field("-webkit-datetime-edit-year-field", pad4(f.year), "yyyy");
  };
  auto timeFields = [&] {
    field("-webkit-datetime-edit-hour-field", two(f.hour % 12 == 0 ? 12 : f.hour % 12), "--");
    sep(":");
    field("-webkit-datetime-edit-minute-field", two(f.minute), "--");
    if (f.valid && (f.second || f.millisecond)) {
      sep(":");
      field("-webkit-datetime-edit-second-field", two(f.second), "--");
    }
    sep(" ");
    field("-webkit-datetime-edit-ampm-field", f.hour >= 12 ? "PM" : "AM", "AM");
  };
  switch (in.type) {
    case InputType::Date: dateFields(); break;
    case InputType::Month:
      field("-webkit-datetime-edit-month-field", two(f.month), "mmmm");
      sep(" ");
      field("-webkit-datetime-edit-year-field", pad4(f.year), "yyyy");
      break;
    case InputType::Week:
      sep("Week ");
      field("-webkit-datetime-edit-week-field", two(f.week), "--");
      sep(", ");
      field("-webkit-datetime-edit-year-field", pad4(f.year), "yyyy");
      break;
    case InputType::Time: timeFields(); break;
    default:
      dateFields();
      sep(" ");
      timeFields();
      break;
  }
}
}  // namespace

TextControlShadow buildInputShadow(dom::Element& host, const InputShadowInput& in) {
  dom::ShadowRoot& root = clearedShadowRoot(host);
  dom::Document& d = host.document();
  TextControlShadow out;
  auto editorAndPlaceholder = [&](dom::Node& parent) {
    if (!in.placeholder.isEmpty() && in.placeholderShown) {
      out.placeholder = textDiv(d, "-webkit-input-placeholder", in.placeholder);
      out.placeholder->setAttribute(qa(attr_names::kId), AtomicString("placeholder"));
      append(parent, out.placeholder);
    }
    out.editor = makeShadowElement(d, "div", nullptr, "inner-editor");
    out.editorText = dom::Text::create(d, in.value);
    out.editor->appendChildInternal(out.editorText);
    append(parent, out.editor);
  };
  switch (in.type) {
    case InputType::Search:
    case InputType::Number: {
      RefPtr<dom::Element> container = makeShadowElement(d, "div", "-webkit-textfield-decoration-container");
      editorAndPlaceholder(*container);
      append(*container, makeShadowElement(d, "div", in.type == InputType::Search ? "-webkit-search-cancel-button" : "-webkit-inner-spin-button",
                                           in.type == InputType::Search ? "search-clear" : "spin"));
      append(root, container);
      break;
    }
    case InputType::Text: case InputType::Tel: case InputType::Url: case InputType::Email: case InputType::Password: {
      if (in.hasDatalist) {
        RefPtr<dom::Element> container = makeShadowElement(d, "div", "-webkit-textfield-decoration-container");
        editorAndPlaceholder(*container);
        append(*container, makeShadowElement(d, "div", "-webkit-calendar-picker-indicator", "picker"));
        append(root, container);
      } else {
        editorAndPlaceholder(root);
      }
      break;
    }
    case InputType::Date: case InputType::Month: case InputType::Week: case InputType::Time: case InputType::DatetimeLocal: {
      RefPtr<dom::Element> edit = makeShadowElement(d, "div", "-webkit-datetime-edit", "date-time-edit");
      RefPtr<dom::Element> wrapper = makeShadowElement(d, "div", "-webkit-datetime-edit-fields-wrapper");
      buildDateTimeFields(*wrapper, in);
      append(*edit, wrapper);
      append(root, edit);
      append(root, makeShadowElement(d, "div", "-webkit-calendar-picker-indicator", "picker"));
      break;
    }
    case InputType::Range: {
      RefPtr<dom::Element> container = makeShadowElement(d, "div", "-webkit-slider-container", "slider-container");
      RefPtr<dom::Element> track = makeShadowElement(d, "div", "-webkit-slider-runnable-track", "track");
      RefPtr<dom::Element> thumb = makeShadowElement(d, "div", "-webkit-slider-thumb", "thumb");
      thumb->setAttribute(qa(AtomicString("data-ratio")), AtomicString(floatToString(in.ratio)));
      append(*track, thumb);
      append(*container, track);
      append(root, container);
      break;
    }
    case InputType::Color: {
      RefPtr<dom::Element> wrapper = makeShadowElement(d, "div", "-webkit-color-swatch-wrapper");
      RefPtr<dom::Element> swatch = makeShadowElement(d, "div", "-webkit-color-swatch");
      swatch->setAttribute(qa(attr_names::kStyle), AtomicString(String("background-color: ") + in.value));
      append(*wrapper, swatch);
      append(root, wrapper);
      break;
    }
    case InputType::File: {
      RefPtr<dom::Element> button = makeShadowElement(d, "input", "-webkit-file-upload-button", "file-upload-button");
      button->setAttribute(qa(attr_names::kType), AtomicString("button"));
      button->setAttribute(qa(attr_names::kValue), AtomicString("Choose File"));
      append(root, button);
      append(root, textDiv(d, nullptr, "No file chosen", "span"));
      break;
    }
    default: break;
  }
  return out;
}

TextControlShadow buildTextAreaShadow(dom::Element& host, const String& value, const String& placeholder) {
  dom::ShadowRoot& root = clearedShadowRoot(host);
  dom::Document& d = host.document();
  TextControlShadow out;
  if (!placeholder.isEmpty() && value.isEmpty()) {
    out.placeholder = textDiv(d, "-webkit-input-placeholder", placeholder);
    out.placeholder->setAttribute(qa(attr_names::kId), AtomicString("placeholder"));
    append(root, out.placeholder);
  }
  out.editor = makeShadowElement(d, "div", nullptr, "inner-editor");
  out.editorText = dom::Text::create(d, value);
  out.editor->appendChildInternal(out.editorText);
  append(root, out.editor);
  return out;
}

void buildProgressShadow(dom::Element& host, double percent) {
  dom::ShadowRoot& root = clearedShadowRoot(host);
  dom::Document& d = host.document();
  RefPtr<dom::Element> inner = makeShadowElement(d, "div", "-webkit-progress-inner-element");
  RefPtr<dom::Element> bar = makeShadowElement(d, "div", "-webkit-progress-bar");
  RefPtr<dom::Element> value = makeShadowElement(d, "div", "-webkit-progress-value");
  if (percent >= 0) value->setAttribute(qa(attr_names::kStyle), AtomicString(String("width: ") + floatToString(percent) + StringView(u"%;")));
  append(*bar, value);
  append(*inner, bar);
  append(root, inner);
}

void buildMeterShadow(dom::Element& host, double percent, const char* kind) {
  dom::ShadowRoot& root = clearedShadowRoot(host);
  dom::Document& d = host.document();
  RefPtr<dom::Element> inner = makeShadowElement(d, "div", "-webkit-meter-inner-element");
  RefPtr<dom::Element> bar = makeShadowElement(d, "div", "-webkit-meter-bar");
  RefPtr<dom::Element> value = makeShadowElement(d, "div", kind);
  value->setAttribute(qa(attr_names::kStyle), AtomicString(String("width: ") + floatToString(percent) + StringView(u"%;")));
  append(*bar, value);
  append(*inner, bar);
  append(root, inner);
}

void buildSelectShadow(dom::Element& host, bool menuList) {
  dom::ShadowRoot& root = clearedShadowRoot(host);
  RefPtr<dom::Element> inner = makeShadowElement(host.document(), "div", menuList ? "-internal-select-inner-element" : nullptr);
  inner->appendChildInternal(host.document().createElement(dom::QualifiedName::html(html_names::kSlot), false));
  append(root, inner);
}

}  // namespace web::html::forms
