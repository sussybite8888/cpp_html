// getComputedStyle (CSSOM §9 "resolved values", CSSOM §6.6 CSSStyleDeclaration). Created by w0-style; owned by
// style-cascade.
#include "style/computed/computed_style_declaration.h"

#include <algorithm>
#include <string>
#include <vector>

#include "css/om/property_value_set.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "style/cascade.h"
#include "style/computed/computed_value.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

#include "generated/style/computed_enumeration.inc"

// Chrome 156 lists these pseudo-elements in getComputedStyle without a box but reports no values (they need a
// scroll container to exist).
bool valuesNeedRules(dom::PseudoId id) {
  return id == dom::PseudoId::ScrollMarker || id == dom::PseudoId::ScrollMarkerGroup;
}

std::string lowerAscii(std::string s);

// Chrome 156 resolves the element-backed pseudo-elements (a UA shadow element styled by the pseudo's rules) only
// where that element exists: ::placeholder of an <input> that takes one or a <textarea> with a placeholder
// attribute, ::file-selector-button of a file <input>, ::details-content of <details>. Elsewhere getComputedStyle
// reports a style no rule applies to (inherited values and initial ones).
bool hasBackingElement(const dom::Element& e, dom::PseudoId id) {
  if (id != dom::PseudoId::Placeholder && id != dom::PseudoId::FileSelectorButton && id != dom::PseudoId::DetailsContent) {
    return true;
  }
  if (!e.isHTMLElement()) return false;
  auto inputType = [&e] {
    const AtomicString& type = e.getAttribute(dom::QualifiedName::attribute("type"));
    return type.isNull() ? std::string("text") : lowerAscii(type.string().toUtf8());
  };
  switch (id) {
    case dom::PseudoId::Placeholder: {
      if (!e.hasAttribute(dom::QualifiedName::attribute("placeholder"))) return false;
      if (e.localName() == "textarea") return true;
      if (!(e.localName() == "input")) return false;
      static const char* const kTypes[] = {"text", "search", "url", "tel", "email", "password", "number"};
      const std::string type = inputType();
      for (const char* t : kTypes) {
        if (type == t) return true;
      }
      // An unknown type is the text state (HTML §4.10.5).
      static const char* const kOther[] = {"hidden", "checkbox", "radio", "file", "submit", "image", "reset",
                                           "button", "color", "date", "datetime-local", "month", "time", "week",
                                           "range"};
      for (const char* t : kOther) {
        if (type == t) return false;
      }
      return true;
    }
    case dom::PseudoId::FileSelectorButton: return e.localName() == "input" && inputType() == "file";
    default: return e.localName() == "details";  // DetailsContent
  }
}

std::string lowerAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return s;
}

}  // namespace

const std::vector<String>& ComputedStyleDeclaration::enumeratedNames() {
  static const std::vector<String>* names = [] {
    auto* out = new std::vector<String>();
    out->reserve(kComputedEnumerationCount);
    for (size_t i = 0; i < kComputedEnumerationCount; ++i) out->push_back(String::fromUtf8(kComputedEnumeration[i]));
    return out;
  }();
  return *names;
}

ComputedStyleDeclaration::ComputedStyleDeclaration(dom::Element& element, dom::Element::PseudoId pseudo,
                                                   const AtomicString& argument)
    : element_(&element), pseudo_(pseudo), pseudoArgument_(argument) {}

RefPtr<ComputedStyleDeclaration> ComputedStyleDeclaration::createEmpty(dom::Element& element) {
  RefPtr<ComputedStyleDeclaration> d = makeRef<ComputedStyleDeclaration>(element, dom::PseudoId::None, AtomicString());
  d->empty_ = true;
  return d;
}

const ScriptWrappable* ComputedStyleDeclaration::wrapperOwner() const { return element_.get(); }

ComputedStyleDeclaration::Availability ComputedStyleDeclaration::availability() const {
  if (empty_ || !element_->isConnected() || !element_->document().renderingHost()) return Availability::None;
  return dom::FlatTreeTraversal::isInFlatTree(*element_) ? Availability::Values : Availability::NamesOnly;
}

std::shared_ptr<const ComputedStyle> ComputedStyleDeclaration::computedStyle() const {
  if (availability() != Availability::Values) return nullptr;
  dom::Document& doc = element_->document();
  doc.updateStyleAndLayoutIfNeeded();  // CSSOM §9 step: update style (and layout for resolved values)
  if (!element_->isConnected()) return nullptr;  // script run by the update may have removed it
  StyleEngine& engine = StyleEngine::from(doc);
  if (!hasBackingElement(*element_, pseudo_)) {
    std::shared_ptr<const ComputedStyle> style = engine.ensureComputedStyle(*element_);
    return style ? ComputedStyleBuilder::inheriting(*style).build() : nullptr;
  }
  if (pseudo_ != dom::PseudoId::None && valuesNeedRules(pseudo_)) {
    std::shared_ptr<const ComputedStyle> style = engine.ensureComputedStyle(*element_);
    if (!style) return nullptr;
    if (const auto& stored = element_->pseudoElementStyle(dom::PseudoKey(pseudo_, pseudoArgument_))) return stored;
    return engine.resolvePseudoStyle(*element_, dom::PseudoKey(pseudo_, pseudoArgument_), *style);
  }
  return engine.ensureComputedStyle(*element_, dom::PseudoKey(pseudo_, pseudoArgument_));
}

std::vector<AtomicString> ComputedStyleDeclaration::customPropertyNames(const ComputedStyle& style) const {
  std::vector<AtomicString> names = style.customProperties().names();
  dom::Document& doc = element_->document();
  if (doc.renderingHost()) {
    // Registered properties always have a value (their initial value when not declared).
    for (const auto& [name, reg] : StyleEngine::from(doc).registeredProperties()) {
      if (reg.initialValue && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
  }
  std::sort(names.begin(), names.end());
  return names;
}

unsigned ComputedStyleDeclaration::length() const {
  const Availability a = availability();
  if (a == Availability::None) return 0;
  unsigned n = static_cast<unsigned>(kComputedEnumerationCount);
  if (a == Availability::NamesOnly) return n;
  if (auto style = computedStyle()) n += static_cast<unsigned>(customPropertyNames(*style).size());
  return n;
}

String ComputedStyleDeclaration::item(unsigned index) const {
  if (availability() == Availability::None) return String::emptyString();
  const auto& list = enumeratedNames();
  if (index < list.size()) return list[index];
  auto style = computedStyle();
  if (!style) return String::emptyString();
  std::vector<AtomicString> custom = customPropertyNames(*style);
  index -= static_cast<unsigned>(list.size());
  return index < custom.size() ? custom[index].string() : String::emptyString();
}

// CSSOM §9 "resolved value": the used value for the layout-dependent properties of a rendered box (through the
// ResolvedValueProvider layout installs), else the computed value.
String ComputedStyleDeclaration::valueFor(css::PropertyId id, const String& name, const ComputedStyle& style) const {
  // CSS Logical 1 §4: a flow-relative longhand reads the physical property it maps to in the element's writing mode.
  if (css::propertyMeta(id).logical) id = logicalToPhysical(id, style.writingDirection());
  // Chrome treats text-align as a longhand: its value is text-align-all's (text-align-last is separate).
  if (id == css::PropertyId::TextAlign) id = css::PropertyId::TextAlignAll;
  if (css::isShorthand(id)) {
    if (id == css::PropertyId::All) return String::emptyString();
    // The shorthand serializes from its longhands' resolved values, as for a declaration block.
    RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
    for (css::PropertyId longhand : css::longhandsOf(id)) {
      String text = valueFor(longhand, String::fromUtf8(css::propertyName(longhand)), style);
      // Chrome omits a text-decoration-color that is currentcolor from the shorthand (it resolves to a color only in
      // the longhand's own value).
      if (id == css::PropertyId::TextDecoration && longhand == css::PropertyId::TextDecorationColor &&
          style.textDecorationColor().isCurrentColor()) {
        text = String("currentcolor");
      }
      css::CSSPropertyValue v;
      v.id = longhand;
      RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
      css::ParserContext ctx;
      ctx.mode = css::ParserMode::UserAgent;
      v.value = text.isEmpty() ? nullptr : css::parseLonghandValue(longhand, tokens->range(), ctx);
      if (!v.value) return String::emptyString();
      set->setValue(std::move(v));
    }
    String serialized = css::serializeShorthandValue(id, *set);
    // The declaration-block serializer omits the initial pair (auto, 0px); the computed value of vertical-align is
    // `baseline` there (alignment-baseline auto/baseline with a zero baseline-shift).
    if (serialized.isEmpty() && id == css::PropertyId::VerticalAlign) {
      const css::CSSPropertyValue* shift = set->find(css::PropertyId::BaselineShift);
      const css::CSSPropertyValue* base = set->find(css::PropertyId::AlignmentBaseline);
      if (shift && base && shift->value && base->value && shift->value->cssText() == String("0px") &&
          (base->value->isKeyword(css::Keyword::Auto) || base->value->isKeyword(css::Keyword::Baseline))) {
        return String("baseline");
      }
    }
    return serialized;
  }
  if (ResolvedValueProvider* provider = resolvedValueProvider()) {
    if (auto resolved = provider->resolvedValue(*element_, pseudo_, id, style)) return *resolved;
  }
  ComputedValueContext ctx;
  ctx.element = element_.get();
  ctx.pseudo = dom::PseudoKey(pseudo_, pseudoArgument_);
  ctx.zoom = style.effectiveZoom();
  ctx.forResolvedValue = true;
  (void)name;
  auto value = computedValueForProperty(id, style, ctx);
  // CSS Content 3 §2: `normal` computes to `none` on ::before and ::after.
  if (id == css::PropertyId::Content && value && value->isKeyword(css::Keyword::Normal) &&
      (pseudo_ == dom::PseudoId::Before || pseudo_ == dom::PseudoId::After)) {
    return String("none");
  }
  return value ? value->cssText() : String::emptyString();
}

String ComputedStyleDeclaration::getPropertyValue(const String& name) const {
  if (empty_) return String::emptyString();
  css::PropertyId id = css::propertyIdFromName(name.view());
  if (id == css::PropertyId::Invalid) return String::emptyString();
  auto style = computedStyle();
  if (!style) return String::emptyString();
  if (id == css::PropertyId::Variable) {
    AtomicString custom(name);
    if (const css::CSSValue* v = style->customProperties().get(custom)) return v->cssText();
    if (const auto* reg = StyleEngine::from(element_->document()).registeredProperty(custom); reg && reg->initialValue) {
      return reg->initialValue->cssText();
    }
    return String::emptyString();
  }
  if (!css::isEnabled(id) || css::isInternal(id)) return String::emptyString();
  return valueFor(id, name, *style);
}

void ComputedStyleDeclaration::setProperty(const String&, const String&, const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
}

String ComputedStyleDeclaration::removeProperty(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
  return String::emptyString();
}

void ComputedStyleDeclaration::setCssText(const String&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, String("Computed styles are read-only."));
}

std::optional<dom::PseudoKey> parseComputedStylePseudo(const String& pseudo) {
  using D = dom::PseudoId;
  std::string p = pseudo.toUtf8();
  if (p.empty()) return dom::PseudoKey();
  auto legacy = [](const std::string& n) -> std::optional<D> {
    if (n == "before") return D::Before;
    if (n == "after") return D::After;
    if (n == "first-line") return D::FirstLine;
    if (n == "first-letter") return D::FirstLetter;
    return std::nullopt;
  };
  if (p[0] != ':') {
    // Chrome accepts the four legacy names without a colon; anything else styles the element itself.
    if (auto id = legacy(lowerAscii(p))) return dom::PseudoKey(*id);
    return dom::PseudoKey();
  }
  const bool doubleColon = p.size() > 1 && p[1] == ':';
  std::string rest = lowerAscii(p.substr(doubleColon ? 2 : 1));
  if (!doubleColon) {
    if (auto id = legacy(rest)) return dom::PseudoKey(*id);
    return std::nullopt;
  }
  if (auto id = legacy(rest)) return dom::PseudoKey(*id);
  static const struct { const char* name; D id; } kPlain[] = {
      {"marker", D::Marker}, {"selection", D::Selection}, {"placeholder", D::Placeholder},
      {"backdrop", D::Backdrop}, {"file-selector-button", D::FileSelectorButton}, {"target-text", D::TargetText},
      {"spelling-error", D::SpellingError}, {"grammar-error", D::GrammarError}, {"scroll-marker", D::ScrollMarker},
      {"scroll-marker-group", D::ScrollMarkerGroup}, {"column", D::Column}, {"details-content", D::DetailsContent},
      {"checkmark", D::Checkmark}, {"picker-icon", D::PickerIcon}, {"view-transition", D::ViewTransition}};
  for (const auto& e : kPlain) {
    if (rest == e.name) return dom::PseudoKey(e.id);
  }
  if (rest == "cue") return dom::PseudoKey();  // Chrome styles the element for ::cue
  // Functional pseudo-elements with one identifier argument (case kept as written).
  size_t open = rest.find('(');
  if (open == std::string::npos || rest.back() != ')') return std::nullopt;
  std::string fn = rest.substr(0, open);
  std::string original = p.substr(2);
  std::string arg = original.substr(open + 1, original.size() - open - 2);
  auto trim = [](std::string s) {
    size_t b = s.find_first_not_of(" \t\n\r\f"), e = s.find_last_not_of(" \t\n\r\f");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
  };
  arg = trim(arg);
  if (arg.empty() || arg.find_first_of(" \t\n\r\f(),") != std::string::npos) return std::nullopt;
  static const struct { const char* name; D id; } kFunctional[] = {
      {"highlight", D::Highlight}, {"picker", D::Picker}, {"view-transition-group", D::ViewTransitionGroup},
      {"view-transition-image-pair", D::ViewTransitionImagePair}, {"view-transition-old", D::ViewTransitionOld},
      {"view-transition-new", D::ViewTransitionNew}, {"scroll-button", D::ScrollButton}};
  for (const auto& e : kFunctional) {
    if (fn == e.name) {
      if (e.id == D::Picker && lowerAscii(arg) != "select") return std::nullopt;
      return dom::PseudoKey(e.id, AtomicString::fromUtf8(arg));
    }
  }
  return std::nullopt;
}

RefPtr<css::CSSStyleDeclaration> getComputedStyle(dom::Element& element, const String& pseudo) {
  std::optional<dom::PseudoKey> key = parseComputedStylePseudo(pseudo);
  if (!key) return ComputedStyleDeclaration::createEmpty(element);
  return makeRef<ComputedStyleDeclaration>(element, key->id, key->argument);
}

}  // namespace web::style
