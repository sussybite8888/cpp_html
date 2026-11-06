// Free functions behind the css manifests (css_glue.h): legacy CSSStyleSheet members, rule attributes the css classes
// expose in another shape, ElementCSSInlineStyle.style, and the CSS namespace.
#include "bindings/custom/css/css_glue.h"

#include "css/conditional/supports.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/values/css_value.h"
#include "style/style_engine.h"

namespace web::bindings::csscustom {

String ConditionRuleBase::conditionText() const {
  switch (type()) {
    case Type::Media: return static_cast<const css::CSSMediaRule&>(static_cast<const css::CSSRule&>(*this)).conditionText();
    case Type::Supports: return static_cast<const css::CSSSupportsRule&>(static_cast<const css::CSSRule&>(*this)).conditionText();
    case Type::Container: return static_cast<const css::CSSContainerRule&>(static_cast<const css::CSSRule&>(*this)).conditionText();
    default: return String::emptyString();
  }
}

// CSSOM section 6.1 (legacy): addRule(selector, style, index) is insertRule(selector + " { " + style + " }", index) and
// returns -1. Blink's default index is the end of the rule list (the IDL leaves the argument without a default).
int addRule(css::CSSStyleSheet& sheet, const String& selector, const String& style, std::optional<uint32_t> index,
            ExceptionState& es) {
  StringBuilder b;
  b.append(selector.view());
  b.append(" { ");
  b.append(style.view());
  b.append(u' ');
  b.append(u'}');
  unsigned at = index ? *index : static_cast<unsigned>(sheet.rules().size());
  sheet.insertRule(b.toString(), at, es);
  return -1;
}

void removeRule(css::CSSStyleSheet& sheet, uint32_t index, ExceptionState& es) { sheet.deleteRule(index, es); }

namespace {

// The document a rule's style sheet belongs to: through @import owners to the top sheet, then its owner node or, for a
// constructed sheet, its constructor document.
dom::Document* documentOf(const css::CSSRule& rule) {
  const css::CSSStyleSheet* sheet = rule.parentStyleSheet();
  for (int depth = 0; sheet && sheet->ownerRule() && depth < 64; ++depth) sheet = sheet->ownerRule()->parentStyleSheet();
  if (!sheet) return nullptr;
  if (sheet->ownerNode()) return &sheet->ownerNode()->document();
  return sheet->constructorDocument();
}

}  // namespace

// CSS Conditional 3 section 2.2: CSSMediaRule.matches is whether the rule's media query list currently matches, in the
// media environment of the document the sheet belongs to (the default environment for a detached sheet).
bool mediaRuleMatches(const css::CSSMediaRule& rule) {
  dom::Document* doc = documentOf(rule);
  if (doc && doc->renderingHost()) {
    return rule.mediaQueries().evaluate(style::StyleEngine::from(*doc).mediaEnvironment());
  }
  return rule.mediaQueries().evaluate(css::MediaEnvironment());
}

// CSS Cascade 6 section 2.3: start/end are the serialized <scope-start>/<scope-end> selector lists, or null.
String scopeStart(const css::CSSScopeRule& rule) { return rule.start() ? rule.start()->serialize() : String(); }
String scopeEnd(const css::CSSScopeRule& rule) { return rule.end() ? rule.end()->serialize() : String(); }

// The counter-style attributes are writable in the IDL (Counter Styles 3 section 6.1), but css::CSSCounterStyleRule
// keeps its descriptors immutable (css/om/css_rule.h is not this package's); a write is accepted and ignored.
// Contract change request: a mutable descriptor setter on CSSDescriptorRule.
void setCounterStyleDescriptor(css::CSSCounterStyleRule&, const String&) {}

// CSSOM section 6.6.1: the declaration block is created from the style attribute the first time it is asked for
// (css::InlineStyle parses attribute changes only once it exists).
css::CSSStyleDeclaration* inlineStyle(dom::Element& element) {
  bool existed = css::InlineStyle::from(element) != nullptr;
  css::InlineStyle& inlineStyle = css::InlineStyle::ensure(element);
  if (!existed) {
    const AtomicString& text = element.getAttribute(dom::QualifiedName::attribute("style"));
    if (!text.isNull()) inlineStyle.attributeChanged(element, text.string());
  }
  return &inlineStyle.declaration(element);
}

// CSSOM section 9 CSS.escape(): "serialize an identifier".
String cssEscape(dom::ExecutionContext&, const String& ident) { return css::serializeIdentifier(ident.view()); }

// CSSOM section 9 CSS.supports(property, value).
bool cssSupports(dom::ExecutionContext&, const String& property, const String& value) {
  return css::supportsDeclaration(property.view(), value.view());
}

// CSS Conditional 3 section 6.3 CSS.supports(conditionText).
bool cssSupports(dom::ExecutionContext&, const String& conditionText) {
  return css::supportsConditionText(conditionText.view());
}

// CSS Properties and Values API 1 section 3.1 registerProperty(): the StyleEngine checks the name, the syntax and the
// initial value (computational independence), and throws the SyntaxError / InvalidModificationError.
void registerProperty(dom::ExecutionContext& context, const PropertyDefinition& definition, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  if (!document || !document->renderingHost()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, String("The document has no style engine."));
    return;
  }
  style::PropertyRegistration reg;
  reg.name = AtomicString(definition.name);
  reg.syntax = definition.syntax;
  reg.inherits = definition.inherits;
  if (definition.initialValue) {
    RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(definition.initialValue->view());
    reg.initialValue = css::parseCustomPropertyValue(tokens->range(), css::ParserContext());
  }
  style::StyleEngine::from(*document).registerProperty(reg, es);
}

}  // namespace web::bindings::csscustom
