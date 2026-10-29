// UA shadow trees of the form controls, with the pseudo-element names Chrome uses (third_party/chromium-ua/html.css and
// input_multiple_fields.css select them). The elements carry a `pseudo` attribute (Blink's shadow pseudo id) and, where
// Blink sets one, an id. Layout builds boxes from these trees; painting is paint-replaced-forms'. Owner: html-forms-dom.
#pragma once

#include "dom/character_data.h"
#include "dom/shadow_root.h"
#include "html/forms/input_types.h"

namespace web::html::forms {

// A shadow-tree element `<tag pseudo=... id=...>` in the host's document (HTML namespace).
RefPtr<dom::Element> makeShadowElement(dom::Document& document, const char* tag, const char* pseudo, const char* id = nullptr);
// The host's UA shadow root, emptied.
dom::ShadowRoot& clearedShadowRoot(dom::Element& host);

// What the input/textarea shadow builder hands back so the control can update the text in place.
struct TextControlShadow {
  RefPtr<dom::Text> editorText;      // the inner editor's text node
  RefPtr<dom::Element> editor;       // #inner-editor
  RefPtr<dom::Element> placeholder;  // #placeholder, when shown
};

struct InputShadowInput {
  InputType type = InputType::Text;
  String value, placeholder;
  bool hasDatalist = false;
  bool placeholderShown = false;  // value is empty and a placeholder exists
  double ratio = 0;               // range: position of the thumb along the track, 0..1
};
TextControlShadow buildInputShadow(dom::Element& host, const InputShadowInput& in);
TextControlShadow buildTextAreaShadow(dom::Element& host, const String& value, const String& placeholder);
void buildProgressShadow(dom::Element& host, double percent);
// kind: "-webkit-meter-optimum-value" | "-webkit-meter-suboptimum-value" | "-webkit-meter-even-less-good-value".
void buildMeterShadow(dom::Element& host, double percent, const char* kind);
void buildSelectShadow(dom::Element& host, bool menuList);

}  // namespace web::html::forms
