// StyleEngine: one per Document; implements dom::RenderingHost and dom::SelectorEngine (docs/design/style.md §3,
// §11). Created by w0-style as the stub engine (document <style> sheets + UA sheets, naive matching, generated
// dispatch); later owned by style-cascade.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "css/conditional/media_query.h"
#include "dom/document.h"
#include "style/cascade.h"
#include "style/computed_style.h"
#include "style/container/container_query_evaluator.h"
#include "style/style_resolver.h"

namespace web::css {
class CSSCounterStyleRule;
class CSSKeyframesRule;
class CSSPositionTryRule;
class CSSPropertyRule;
class CSSPropertyValueSet;
class CSSStyleSheet;
class StyleSheetList;
}  // namespace web::css

namespace web::style {

class AnimationEngine;
class FontFaceSet;
class RuleSet;
class ScrollTimelineSource;
class StyleSheetCollection;

class LayoutDetachClient {
 public:
  virtual ~LayoutDetachClient() = default;
  virtual void detachSubtree(dom::Node&) = 0;
};

// Collected during recalcStyle(), consumed by layout::LayoutTreeBuilder::update.
struct StyleRecalcChange {
  dom::Element* element = nullptr;
  dom::PseudoKey pseudo;
  StyleDifference diff;
  bool reattach = false;  // display/content/pseudo-element presence changed: rebuild the element's boxes
};

class StyleEngine final : public dom::RenderingHost, public dom::SelectorEngine {
 public:
  explicit StyleEngine(dom::Document&);  // browser::Frame creates it and calls document.setRenderingHost(this) and
                                         // setSelectorEngine(this)
  ~StyleEngine() override;
  static StyleEngine& from(dom::Document&);  // static_cast of document.renderingHost()
  dom::Document& document() const { return document_; }
  void setMediaEnvironment(const css::MediaEnvironment&);  // viewport, DSF, preferences (browser)
  const css::MediaEnvironment& mediaEnvironment() const { return media_; }

  // Pipeline
  void updateActiveStyleSheets();  // when Document::styleSheetsDirty()
  void recalcStyle();              // leaves computedStyle() on every element in the flat tree that is rendered or is
                                   // the root of a display:none subtree
  bool needsStyleRecalc() const;
  std::vector<StyleRecalcChange> takeRecalcChanges();  // moves the list out after each recalc

  // Queries
  std::shared_ptr<const ComputedStyle> ensureComputedStyle(dom::Element&, const dom::PseudoKey& = {});
  // Highlight pseudos take the parent element's same pseudo as parent style; nested pseudos the outer pseudo's.
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, const dom::PseudoKey&,
                                                          const ComputedStyle& parentStyle);
  // One @position-try attempt (try rule's declarations as the try origin, plus flip/swap tactics); layout's
  // OutOfFlowLayoutPart calls it.
  std::shared_ptr<const ComputedStyle> styleForPositionTry(dom::Element&, const css::CSSPositionTryRule*, TryTactics);
  // Container queries (§9): re-run style for a size container's subtree with its laid-out size.
  std::vector<StyleRecalcChange> recalcStyleForContainer(dom::Element& container, const ContainerSize&);
  void setScrollTimelineSource(ScrollTimelineSource* source) { scrollTimelineSource_ = source; }
  ScrollTimelineSource* scrollTimelineSource() const { return scrollTimelineSource_; }
  const ComputedStyle& initialStyle() const;  // initial style with the document's root font size
  css::StyleSheetList& styleSheetsFor(dom::TreeScope&);
  FontFaceSet& fontFaceSet();
  AnimationEngine& animations();
  const css::CSSKeyframesRule* keyframesRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSCounterStyleRule* counterStyleRule(const AtomicString& name) const;  // layout counters
  const css::CSSPositionTryRule* positionTryRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSPropertyRule* propertyRegistration(const AtomicString& name) const;  // @property + registerProperty
  void registerProperty(const PropertyRegistration&, ExceptionState&);               // CSS.registerProperty
  const PropertyRegistration* registeredProperty(const AtomicString& name) const;
  void setLayoutDetachClient(LayoutDetachClient* client) { layoutDetachClient_ = client; }

  // Rule sets the resolver matches (UA sheets per process, the document's author sheets).
  const RuleSet& userAgentRules() const;
  const RuleSet& authorRules() const;
  // The style="" declarations of `element`, parsed in the element's context (cached until the attribute changes).
  const css::CSSPropertyValueSet* inlineStyle(const dom::Element&);
  // Presentational hints (HTML §15) collected through Element::collectPresentationalHints, cached per element.
  const css::CSSPropertyValueSet* presentationalHints(const dom::Element&);

  // dom::RenderingHost
  void nodeWillBeDestroyed(dom::Node&) override;
  void nodeWillBeRemoved(dom::Node& child) override;
  void subtreeRemoved(dom::Node&) override;
  void childrenChanged(dom::ContainerNode& parent, const dom::ChildChange&) override;
  void styleInvalidated(dom::Node&, dom::StyleChangeType) override;
  void attributeChanged(dom::Element&, const dom::QualifiedName&) override;
  void classAttributeChanged(dom::Element&, const std::vector<AtomicString>&,
                             const std::vector<AtomicString>&) override;
  void idChanged(dom::Element&, const AtomicString& oldId, const AtomicString& newId) override;
  void pseudoStateChanged(dom::Element&, dom::PseudoState) override;
  void textChanged(dom::CharacterData&) override;
  void styleSheetsChanged(dom::Document&) override;

  // dom::SelectorEngine (implemented by selector/selector_query.cpp)
  RefPtr<Compiled> compile(const String&, dom::Document&, ExceptionState&) override;
  bool matches(const Compiled&, dom::Element&, const dom::Node* scope) override;
  void queryAll(const Compiled&, dom::ContainerNode&, std::vector<dom::Element*>&, bool firstOnly) override;

 private:
  struct CachedDeclarations {
    AtomicString source;
    RefPtr<css::CSSPropertyValueSet> set;
  };
  void recalcElement(dom::Element&, const ComputedStyle* parent, const ComputedStyle* layoutParent, bool force);
  void updatePseudoStyles(dom::Element&, const ComputedStyle&, StyleRecalcChange&);
  void clearSubtreeStyles(dom::Element&);
  void markSheetsDirtyIfStyleElement(const dom::Node&);
  void invalidateForSelectorChange(dom::Element&);

  dom::Document& document_;
  css::MediaEnvironment media_;
  std::unique_ptr<StyleResolver> resolver_;
  std::unique_ptr<RuleSet> authorRules_;
  std::unordered_map<const dom::TreeScope*, std::unique_ptr<StyleSheetCollection>> collections_;
  std::unordered_map<const dom::Element*, CachedDeclarations> inlineStyles_;
  std::unordered_map<const dom::Element*, RefPtr<css::CSSPropertyValueSet>> hintCache_;
  std::unordered_map<AtomicString, PropertyRegistration> registrations_;
  std::shared_ptr<const ComputedStyle> initialStyle_;
  RefPtr<FontFaceSet> fontFaceSet_;
  std::unique_ptr<AnimationEngine> animations_;
  std::vector<StyleRecalcChange> recalcChanges_;
  ScrollTimelineSource* scrollTimelineSource_ = nullptr;
  LayoutDetachClient* layoutDetachClient_ = nullptr;
  bool sheetsDirty_ = true;
};

}  // namespace web::style
