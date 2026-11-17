// StyleEngine: one per Document; implements dom::RenderingHost and dom::SelectorEngine (docs/design/style.md §3,
// §11). Owns the per-tree-scope sheet collections and rule sets, the registered custom properties, the resolver and
// the recalc walk. Created by w0-style; owned by style-cascade.
#pragma once

#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "css/conditional/media_query.h"
#include "dom/document.h"
#include "style/cascade.h"
#include "style/computed_style.h"
#include "style/container/container_query_evaluator.h"
#include "style/rule_set.h"
#include "style/style_resolver.h"

namespace web::css {
class CSSCounterStyleRule;
class CSSFunctionRule;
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
class ScrollTimelineSource;
class StyleEngine;
class StyleSheetCollection;

class LayoutDetachClient {
 public:
  virtual ~LayoutDetachClient() = default;
  virtual void detachSubtree(dom::Node&) = 0;
};

// Selector-driven invalidation (docs/design/style.md §7): StyleEngine forwards the dom::RenderingHost notifications
// that can change selector matching to the installed handler (style-selectors-invalidation's RuleFeatureSet-based
// one, installed from src/style/invalidation/**). Each hook returns true when it scheduled the invalidation
// itself; false (or no handler) makes the engine mark the narrowest subtree that is always correct.
class SelectorInvalidationHandler {
 public:
  virtual ~SelectorInvalidationHandler() = default;
  virtual bool classChanged(StyleEngine&, dom::Element&, const std::vector<AtomicString>& oldClasses,
                            const std::vector<AtomicString>& newClasses) = 0;
  virtual bool idChanged(StyleEngine&, dom::Element&, const AtomicString& oldId, const AtomicString& newId) = 0;
  virtual bool attributeChanged(StyleEngine&, dom::Element&, const dom::QualifiedName&) = 0;
  virtual bool pseudoStateChanged(StyleEngine&, dom::Element&, dom::PseudoState) = 0;
  virtual bool childrenChanged(StyleEngine&, dom::ContainerNode& parent, const dom::ChildChange&) = 0;
  virtual void nodeWillBeRemoved(StyleEngine&, dom::Node& child) = 0;
  virtual void beforeRecalc(StyleEngine&) = 0;  // StyleInvalidator::invalidate
};
void setSelectorInvalidationHandler(SelectorInvalidationHandler*);
SelectorInvalidationHandler* selectorInvalidationHandler();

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
  // Highlight pseudos follow highlight inheritance (CSS Pseudo 4 §3.5 as Chrome ships it); nested pseudos inherit from
  // the outer pseudo's style. Null when no rule targets the pseudo-element (for highlights: none in the chain).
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
  AnimationEngine* animationsIfCreated() const { return animations_.get(); }
  const css::CSSKeyframesRule* keyframesRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSCounterStyleRule* counterStyleRule(const AtomicString& name) const;  // layout counters
  const css::CSSPositionTryRule* positionTryRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSPropertyRule* propertyRegistration(const AtomicString& name) const;  // @property + registerProperty
  void registerProperty(const PropertyRegistration&, ExceptionState&);               // CSS.registerProperty
  // The effective registration of a custom property: CSS.registerProperty() first, else the winning @property rule
  // (CSS Properties and Values API 1 §2.1, §3.1). Null when unregistered.
  const PropertyRegistration* registeredProperty(const AtomicString& name) const;
  const std::unordered_map<AtomicString, PropertyRegistration>& registeredProperties() const;
  // CSS Mixins 1 §2.1: custom function names are tree-scoped (the declaration's scope, then outer scopes).
  const css::CSSFunctionRule* functionRule(const AtomicString& name, const dom::TreeScope*) const;
  void setLayoutDetachClient(LayoutDetachClient* client) { layoutDetachClient_ = client; }
  // A web font load changed the fonts of `element` (FontFaceSet::invalidate): its style and its descendants' get the
  // new font generation at the next recalc, without the cascade where no value depends on font metrics.
  void scheduleFontRefresh(dom::Element&);

  // Rule sets the resolver matches: the UA sheets (per process), the document's author sheets, and each shadow
  // tree's (null when the scope has no active rules). There are no user style sheets in this engine.
  const RuleSet& userAgentRules() const;
  const RuleSet& authorRules() const;
  const RuleSet* authorRules(const dom::TreeScope&) const;
  // CSS Cascade 5 §6.2 user origin: sheets the embedder adds (none in headless Chrome parity runs).
  void addUserStyleSheet(RefPtr<css::CSSStyleSheet>);
  const RuleSet* userRules() const { return userRules_.get(); }
  // The laid-out size layout reported for a size container (recalcStyleForContainer), for @container evaluation.
  const ContainerSize* containerSize(const dom::Element&) const;
  // The shadow depth of a tree scope (CSS Scoping 1 §3.3 context order): 0 for the document.
  static uint16_t shadowDepth(const dom::TreeScope&);
  // The style="" declarations of `element` (css::InlineStyle, parsed in the element's context).
  const css::CSSPropertyValueSet* inlineStyle(const dom::Element&);
  // Presentational hints (HTML §15) collected through Element::collectPresentationalHints (null when none).
  RefPtr<css::CSSPropertyValueSet> presentationalHints(const dom::Element&);
  StyleResolver& resolver() { return *resolver_; }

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
  // One tree scope's active sheets indexed (updateScopeRules), with what it was built from.
  struct ScopeRules {
    RuleSet rules;
    CascadeLayerMap layers;  // CSS Cascade 5 §6.4: one layer order per tree scope
    std::vector<RefPtr<css::CSSStyleSheet>> sheets;
    std::vector<uint64_t> versions;
    uint64_t mediaEpoch = 0;
    bool shared = false;  // in ruleCache_: never changed in place
  };
  struct ScopedStyle {
    dom::TreeScope* scope = nullptr;
    std::unique_ptr<StyleSheetCollection> collection;
    std::shared_ptr<ScopeRules> rules;  // null when the scope has no active sheets
  };
  struct RecalcFlags {
    bool force = false;     // restyle this element and its descendants
    bool visitAll = false;  // descend into every flat-tree child (slotted dirt hides behind the host)
    bool fonts = false;     // a web font load: refresh the font generation of this element and its descendants
  };
  ScopedStyle& scopedStyle(dom::TreeScope&);
  void collectTreeScopes(std::vector<dom::TreeScope*>&);
  void rebuildRegistrations();
  void updateScopeRules(ScopedStyle&, SheetInvalidation&);
  void invalidateForSheetChange(dom::TreeScope&, const SheetInvalidation&);
  void recalcElement(dom::Element&, const ComputedStyle* parent, const ComputedStyle* layoutParent, RecalcFlags);
  void updatePseudoStyles(dom::Element&, const ComputedStyle&, StyleRecalcChange&);
  void clearSubtreeStyles(dom::Element&);
  bool canRefreshFonts(const dom::Element&) const;
  void refreshFonts(dom::Element&);
  void markSheetsDirtyIfStyleElement(const dom::Node&);
  void invalidateForSelectorChange(dom::Element&);
  std::shared_ptr<const ComputedStyle> highlightStyle(dom::Element&, const dom::PseudoKey&,
                                                      const std::shared_ptr<const ComputedStyle>& elementStyle);
  // CSS Pseudo 4 §2.3: the ::first-line style of a block container (its own rules, else those of the ancestor whose
  // first formatted line it continues), null when none applies.
  std::shared_ptr<const ComputedStyle> firstLineStyle(dom::Element&, const std::shared_ptr<const ComputedStyle>&);
  std::shared_ptr<const ComputedStyle> parentStyleForPseudo(dom::Element&, const dom::PseudoKey&,
                                                            const std::shared_ptr<const ComputedStyle>& elementStyle);
  std::shared_ptr<const ComputedStyle> firstLetterStyle(dom::Element&);
  RefPtr<css::CSSPropertyValueSet> collectHints(const dom::Element&);

  dom::Document& document_;
  css::MediaEnvironment media_;
  std::unique_ptr<StyleResolver> resolver_;
  std::unique_ptr<RuleSet> emptyRules_;
  std::unordered_map<const dom::TreeScope*, std::unique_ptr<ScopedStyle>> scopes_;
  // Rule sets of shadow trees by their (media epoch, active sheets and versions): instances of one component share.
  std::map<std::vector<std::pair<const void*, uint64_t>>, std::weak_ptr<ScopeRules>> ruleCache_;
  uint64_t mediaEpoch_ = 1;
  std::vector<RefPtr<css::CSSStyleSheet>> userSheets_;
  std::unique_ptr<RuleSet> userRules_;
  std::unordered_map<AtomicString, PropertyRegistration> registrations_;   // CSS.registerProperty
  std::unordered_map<AtomicString, PropertyRegistration> effectiveRegistrations_;
  std::shared_ptr<const ComputedStyle> initialStyle_;
  RefPtr<FontFaceSet> fontFaceSet_;
  std::unique_ptr<AnimationEngine> animations_;
  std::vector<StyleRecalcChange> recalcChanges_;
  ScrollTimelineSource* scrollTimelineSource_ = nullptr;
  LayoutDetachClient* layoutDetachClient_ = nullptr;
  std::unordered_map<const dom::Element*, ContainerSize> containerSizes_;
  std::unordered_map<const dom::Element*, RefPtr<css::CSSPropertyValueSet>> hintsMemo_;  // presentationalHints()
  std::unordered_set<const dom::Element*> fontRefresh_;  // scheduleFontRefresh
  css::MediaQueryResultFlags mediaFlags_;
  bool sheetsDirty_ = true;
  bool inRecalc_ = false;
};

}  // namespace web::style
