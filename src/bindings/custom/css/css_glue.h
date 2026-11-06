// Glue between the CSSOM IDL (cssom.idl, css-conditional*, css-cascade*, css-animations, css-fonts*, ...) and the css
// C++ classes (docs/design/js.md section 6 conventions): free functions the css manifests name as "impl"/"get" where
// a css class does not have the member the IDL signature implies, the two abstract IDL parents that have no C++ class
// of their own (StyleSheet, CSSConditionRule), and the hand-written bindings in custom/css/*.cpp.
#pragma once

#include <optional>
#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "bindings/support/support.h"
#include "css/conditional/media_query.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_declaration.h"
#include "css/om/css_style_sheet.h"
#include "css/om/media_list.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/execution_context.h"
#include "html/elements/metadata/html_link_element.h"
#include "html/elements/metadata/html_style_element.h"

namespace web::bindings::csscustom {

// StyleSheet (CSSOM section 6.1) is an abstract IDL parent: css::CSSStyleSheet is its only implementation, and the
// generator maps one C++ class to one interface. This class is never instantiated; its WrapperTypeKey only gives the
// generated StyleSheet bindings a class to be claimed with, and its members forward to the CSSStyleSheet that the
// receiver really is (the receiver check is the wrapper's type chain, ARCHITECTURE.md section 6.2).
class StyleSheetBase : public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  css::CSSStyleSheet& sheet() { return static_cast<css::CSSStyleSheet&>(static_cast<ScriptWrappable&>(*this)); }
  const char* type() { return "text/css"; }
  String href() { return sheet().href(); }
  dom::Node* ownerNode() { return sheet().ownerNode(); }
  css::CSSStyleSheet* parentStyleSheet() { return sheet().parentStyleSheet(); }
  String title() { return sheet().title(); }
  css::MediaList* media() { return sheet().media(); }
  bool disabled() { return sheet().disabled(); }
  void setDisabled(bool v) { sheet().setDisabled(v); }
};

// CSSConditionRule (CSS Conditional 3 section 2): the parent of @media, @supports and @container. Like StyleSheetBase
// it is never instantiated; conditionText dispatches on the rule's real type.
class ConditionRuleBase : public css::CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  String conditionText() const;
};

// CSSKeyframesRule has an indexed getter and a `length`, which the generated legacy platform object code calls as
// member functions; css::CSSKeyframesRule (final) has neither. The interface is claimed with this never-instantiated
// forwarding class and css_style_properties.cpp points css::CSSKeyframesRule's WrapperTypeKey at the generated info.
class KeyframesRuleBase : public css::CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  css::CSSKeyframesRule& rule() { return static_cast<css::CSSKeyframesRule&>(static_cast<css::CSSRule&>(*this)); }
  const AtomicString& name() { return rule().name(); }
  void setName(const AtomicString& n) { rule().setName(n); }
  css::CSSRuleList* cssRules() { return rule().cssRules(); }
  unsigned length() { return static_cast<unsigned>(rule().keyframes().size()); }
  css::CSSKeyframeRule* item(unsigned i) {
    return i < rule().keyframes().size() ? static_cast<css::CSSKeyframeRule*>(rule().keyframes()[i].get()) : nullptr;
  }
  void appendRule(const String& text) { rule().appendRule(text); }
  void deleteRule(const String& keyText) { rule().deleteRule(keyText); }
  css::CSSKeyframeRule* findRule(const String& keyText) { return rule().findRule(keyText); }
};

// The CSS*Descriptors interfaces (CSSPageDescriptors, CSSFontFaceDescriptors, CSSPositionTryDescriptors,
// CSSFunctionDescriptors) subclass CSSStyleDeclaration in the IDL, but the engine represents every declaration block
// with css::CSSStyleDeclaration, whose wrappers are CSSStyleProperties (css_style_properties.cpp). These are
// the never-instantiated classes the interfaces are claimed with; the interface objects exist so that `rule.style`
// has a declared type, and `style instanceof CSSStyleDeclaration` holds.
#define CSS_DESCRIPTORS_MARKER(Name) \
  class Name : public css::CSSStyleDeclaration { DEFINE_WRAPPERTYPEINFO_AS(CSSStyleDeclaration); }
CSS_DESCRIPTORS_MARKER(FontFaceDescriptors);
CSS_DESCRIPTORS_MARKER(PageDescriptors);
CSS_DESCRIPTORS_MARKER(PositionTryDescriptors);
CSS_DESCRIPTORS_MARKER(FunctionDescriptors);
#undef CSS_DESCRIPTORS_MARKER

// CSSOM section 6.4: setting CSSRule.cssText does nothing.
inline void ignoreRuleText(css::CSSRule&, const String&) {}

// ---- CSSStyleSheet --------------------------------------------------------------------------------------------
// CSSOM section 6.1 addRule()/removeRule() (legacy): insertRule(selector + " { " + style + " }", index), result -1.
int addRule(css::CSSStyleSheet&, const String& selector, const String& style, std::optional<uint32_t> index,
            ExceptionState&);
void removeRule(css::CSSStyleSheet&, uint32_t index, ExceptionState&);

// ---- rules ----------------------------------------------------------------------------------------------------
bool mediaRuleMatches(const css::CSSMediaRule&);
String scopeStart(const css::CSSScopeRule&);   // null String when the @scope has no <scope-start>
String scopeEnd(const css::CSSScopeRule&);
inline void ignoreFontFamily(css::CSSFontFeatureValuesRule&, const String&) {}
// CSSCounterStyleRule attributes (Counter Styles 3 section 6.1): see the note in css_glue.cpp.
void setCounterStyleDescriptor(css::CSSCounterStyleRule&, const String&);

// ---- mixins ---------------------------------------------------------------------------------------------------
// ElementCSSInlineStyle.style (CSSOM section 6.6.1): the element's style="" declaration block, [SameObject].
css::CSSStyleDeclaration* inlineStyle(dom::Element&);
// LinkStyle.sheet (CSSOM section 6.3): the sheet of an HTMLLinkElement/HTMLStyleElement; null for the other includers.
template <class T>
css::CSSStyleSheet* linkSheet(T& self) {
  if constexpr (requires { self.sheet(); }) return self.sheet();
  else return nullptr;   // ProcessingInstruction (xml-stylesheet) does not load style sheets in this engine
}

// ---- the CSS namespace (CSSOM section 9, Conditional 3 section 6, Properties and Values section 3.1) ---------
struct PropertyDefinition {
  String name;
  String syntax = String("*");
  bool inherits = true;
  std::optional<String> initialValue;
};
String cssEscape(dom::ExecutionContext&, const String& ident);
bool cssSupports(dom::ExecutionContext&, const String& property, const String& value);
bool cssSupports(dom::ExecutionContext&, const String& conditionText);
void registerProperty(dom::ExecutionContext&, const PropertyDefinition&, ExceptionState&);

}  // namespace web::bindings::csscustom
