// CSSStyleDeclaration (CSSOM §6.6), its implementation over a
// CSSPropertyValueSet, and the element inline style (style="" attribute).
// style::ComputedStyleDeclaration (getComputedStyle) is the other implementation.
#pragma once

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"

namespace web::dom {
class Element;
}

namespace web::css {

class CSSRule;
struct CSSDescriptors;

class CSSStyleDeclaration : public RefCounted<CSSStyleDeclaration>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:   // CSSOM §6.6 (camelCase/dashed attributes are generated bindings that call get/setPropertyValue)
  virtual unsigned length() const = 0;
  virtual String item(unsigned) const = 0;
  virtual String getPropertyValue(const String& name) const = 0;
  virtual String getPropertyPriority(const String& name) const = 0;
  virtual void setProperty(const String& name, const String& value, const String& priority, ExceptionState&) = 0;
  virtual String removeProperty(const String& name, ExceptionState&) = 0;
  virtual String cssText() const = 0;
  virtual void setCssText(const String&, ExceptionState&) = 0;
  virtual CSSRule* parentRule() const = 0;
  String cssFloat() const;
  void setCssFloat(const String&, ExceptionState&);
};

// Over a CSSPropertyValueSet; the owner is a rule or an element (inline style: writes update the style
// attribute without re-parsing, and invalidate).
class PropertySetCSSStyleDeclaration final : public CSSStyleDeclaration {
  DEFINE_WRAPPERTYPEINFO_AS(CSSStyleDeclaration);

 public:
  static RefPtr<PropertySetCSSStyleDeclaration> forRule(CSSPropertyValueSet&, CSSRule&);
  static RefPtr<PropertySetCSSStyleDeclaration> forElement(CSSPropertyValueSet&, dom::Element&);
  unsigned length() const override;
  String item(unsigned) const override;
  String getPropertyValue(const String& name) const override;
  String getPropertyPriority(const String& name) const override;
  void setProperty(const String& name, const String& value, const String& priority, ExceptionState&) override;
  String removeProperty(const String& name, ExceptionState&) override;
  String cssText() const override { return set_->cssText(); }
  void setCssText(const String&, ExceptionState&) override;
  CSSRule* parentRule() const override { return rule_; }
  const ScriptWrappable* wrapperOwner() const override;
  CSSPropertyValueSet& properties() const { return *set_; }
  void clearOwner() { rule_ = nullptr; element_ = nullptr; }   // the owner went away

 private:
  PropertySetCSSStyleDeclaration(CSSPropertyValueSet& s, CSSRule* r, dom::Element* e) : set_(&s), rule_(r), element_(e) {}
  ParserContext context() const;
  void didMutate();

  RefPtr<CSSPropertyValueSet> set_;
  CSSRule* rule_;
  dom::Element* element_;
};

// CSSFontFaceRule.style (and the descriptor lists of other at-rules): a CSSStyleDeclaration over a rule's
// descriptors. Reads return the normalized descriptor text; writes go through the same validation as parsing.
class DescriptorStyleDeclaration final : public CSSStyleDeclaration {
  DEFINE_WRAPPERTYPEINFO_AS(CSSStyleDeclaration);

 public:
  DescriptorStyleDeclaration(CSSDescriptors& descriptors, CSSRule& owner, std::string_view atRule)
      : descriptors_(&descriptors), rule_(&owner), atRule_(atRule) {}
  unsigned length() const override;
  String item(unsigned) const override;
  String getPropertyValue(const String& name) const override;
  String getPropertyPriority(const String&) const override { return String::emptyString(); }
  void setProperty(const String& name, const String& value, const String& priority, ExceptionState&) override;
  String removeProperty(const String& name, ExceptionState&) override;
  String cssText() const override;
  void setCssText(const String&, ExceptionState&) override;
  CSSRule* parentRule() const override { return rule_; }
  const ScriptWrappable* wrapperOwner() const override;
  void clearOwner();   // the rule was destroyed: this reads as empty and ignores writes

 private:
  CSSDescriptors* descriptors_;
  CSSRule* rule_;
  std::string atRule_;
};

// The style="" declaration block of one element, stored in dom::Element::inlineStyleData().
class InlineStyle final : public RefCounted<InlineStyle> {
 public:
  static InlineStyle* from(const dom::Element&);
  static InlineStyle& ensure(dom::Element&);
  // The style attribute changed: re-parse, unless the change was written by CSSOM (synchronizing()).
  void attributeChanged(dom::Element&, const String& value);
  CSSPropertyValueSet& properties() { return *properties_; }
  CSSStyleDeclaration& declaration(dom::Element&);   // element.style ([SameObject])
  bool synchronizing() const { return synchronizing_; }
  // Writes the serialized block back to the style attribute (CSSOM §6.6.1 "update style attribute").
  void synchronizeAttribute(dom::Element&);
  ~InlineStyle() override;

 private:
  InlineStyle();
  RefPtr<CSSPropertyValueSet> properties_;
  RefPtr<PropertySetCSSStyleDeclaration> declaration_;
  bool synchronizing_ = false;
};

}  // namespace web::css
