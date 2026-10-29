// PresentationalHintCollector implementation (HTML §15.3). Created by w0-style; owned by style-cascade.
#include "style/presentational_hints.h"

#include "css/properties/property_registry.h"
#include "dom/document.h"

namespace web::style {

namespace {

class HintCollector final : public dom::PresentationalHintCollector {
 public:
  explicit HintCollector(const dom::Element& element) : element_(element) {}
  // HTML §15.3: each hint is a declaration of the named property; values that do not parse are dropped.
  void add(const char* property, const String& value) override {
    css::PropertyId id = css::propertyIdFromName(std::string_view(property));
    if (id == css::PropertyId::Invalid || id == css::PropertyId::Variable) return;
    if (!set_) {
      // Most elements add no hint: the parser context (and the base URL lookup) is built on the first one.
      ctx_.mode = css::ParserMode::PresentationAttribute;
      ctx_.baseURL = element_.document().baseURL();
      set_ = css::CSSPropertyValueSet::create(css::ParserMode::PresentationAttribute);
    }
    set_->setFromString(id, AtomicString(), value.view(), false, ctx_);
  }
  RefPtr<css::CSSPropertyValueSet> take() { return std::move(set_); }

 private:
  const dom::Element& element_;
  css::ParserContext ctx_;
  RefPtr<css::CSSPropertyValueSet> set_;
};

}  // namespace

RefPtr<css::CSSPropertyValueSet> collectPresentationalHints(const dom::Element& element) {
  // No hasAttributes() shortcut: some hints come from an ancestor or the tag alone (td padding, bdi direction, marquee).
  HintCollector collector(element);
  element.collectPresentationalHints(collector);
  auto set = collector.take();
  return set && set->size() ? set : nullptr;
}

}  // namespace web::style
