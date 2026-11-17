# style module design

Namespace `web::style`, library `web_style`, depends on base, css, dom, html, fonts, gfx (loader through dom).
Implements CSS Cascade 5/6 (origins, importance, layers, scoping, `revert`, `revert-layer`), CSS Values 4/5
computed values, CSS Variables and Properties and Values API, CSS Logical, selector matching (Selectors 4/5 incl.
`:has`), style invalidation, the computed style object, `getComputedStyle` (CSSOM §9), `@font-face` loading (CSS
Fonts 4, CSS Font Loading 3), CSS Animations 1/2, CSS Transitions 1/2, Web Animations 1/2, Scroll-driven Animations,
and container query evaluation glue. Main thread only.

## 1. Files

```
src/style/
  computed_style.h/.cpp        ComputedStyle, ComputedStyleBuilder (on top of the generated base)
  style_types.h/.cpp           core value types: Length, CalculationValue, LengthSize/Box/Point, StyleColor,
                               StyleImage (base), StyleDifference, enums not generated
  types/<group>.h/.cpp         group value types (owned by the property group packages)
  fields/<group>.json          field definitions (input of tools/gen/gen_style_fields.py), one file per group package
  style_engine.h/.cpp          StyleEngine (per Document): RenderingHost + SelectorEngine, sheet collection, recalc
  style_sheet_collection.h/.cpp  per TreeScope active sheets, StyleSheetList objects
  rule_set.h/.cpp              RuleSet, RuleData, CascadeLayerMap, nesting expansion
  style_resolver.h/.cpp        StyleResolver, StyleResolverState, ElementRuleCollector, MatchResult
  cascade.h/.cpp               StyleCascade, CascadePriority, var() substitution, registered custom properties
  style_adjuster.cpp           post-cascade fixups (blockification, display rules, zoom, form controls)
  length_resolution.h/.cpp     CSSToLengthConversionData (implements css::CalcResolver)
  font_builder.h/.cpp          FontBuilder: font properties -> fonts::FontDescription
  presentational_hints.cpp     PresentationalHintCollector implementation
  ua_stylesheets.h/.cpp        UA sheets from generated/style/ua_stylesheets.inc
  ua/*.css                     in-tree UA fragments (mac.css, fullscreen.css)
  builder/style_builder.h/.cpp builder dispatch (generated table) + CSS-wide keyword handling
  builder/converters.h/.cpp    StyleBuilderConverter functions
  builder/<group>_builder.cpp  custom apply functions per group package
  computed/computed_style_declaration.h/.cpp  getComputedStyle object
  computed/computed_value.h/.cpp              computedValueForProperty dispatch (generated defaults)
  computed/<group>_computed.cpp               custom computed-value serializers per group package
  selector/selector_checker.h/.cpp, selector_filter.h/.cpp, selector_query.h/.cpp, has_cache.cpp
  invalidation/rule_features.h/.cpp, invalidation_set.h/.cpp, style_invalidator.h/.cpp
  fonts/font_face_set.h/.cpp, fonts/font_face.h/.cpp
  animation/*.h/.cpp           timelines, effects, animations, CSS animations/transitions, interpolation
  animation/scroll_timeline_source.h  ScrollTimelineSource (installed by layout, §10)
  container/*.h/.cpp           container query evaluation glue (with layout)
  container/container_query_evaluator.h  recalcStyleForContainer, ContainerSize (§9; declared in wave 0)
  highlight/*.h/.cpp           CSS Custom Highlight registry
  manifests/*.json             bindings: getComputedStyle declaration, FontFace(Set), Web Animations, Highlight
```

## 2. ComputedStyle and its generator

`ComputedStyle` holds computed values (CSS Cascade §4.4) for every longhand, grouped into copy-on-write field groups
so a child shares unchanged groups with its parent and siblings. It is immutable once built and shared as
`std::shared_ptr<const ComputedStyle>` (stored on `dom::Node` and `layout::LayoutObject`).

### 2.1 Field definition files (`src/style/fields/*.json`)

```jsonc
{
  "group": "box",                      // C++ group struct "BoxData"; one DataRef<BoxData> member
  "inherited": false,                  // inherited groups are shared from the parent by default
  "rare": false,                       // rare groups start as a shared default instance
  "includes": ["style/style_types.h"],
  "enums": { "EBoxSizing": ["content-box", "border-box"] },   // enum class EBoxSizing { ContentBox, BorderBox }
  "fields": [
    { "name": "width", "property": "width", "type": "Length", "initial": "Length::autoLength()",
      "converter": "lengthSizing", "computed": "default", "diff": "layout" },
    { "name": "boxSizing", "property": "box-sizing", "type": "EBoxSizing", "initial": "EBoxSizing::ContentBox",
      "converter": "keyword", "diff": "layout" },
    { "name": "affectedByHover", "type": "bool", "initial": "false", "internal": true, "diff": "none" }
  ]
}
```

- `converter`: `keyword` (generated mapping from css::Keyword to the enum), `length`, `lengthSizing` (auto, min/max/
  fit-content, stretch, calc-size), `lengthMaxSizing` (none), `lengthOrAuto`, `lengthSize`, `borderWidth`, `number`,
  `integer`, `time`, `angle`, `color`, `image`, `customIdent`, `string`, `float`, `custom`. For `custom` the
  generator declares `void applyValue<Property>(StyleResolverState&, const css::CSSValue&)` (and, with
  `"customInherit": true`, `applyInherit<Property>`/`applyInitial<Property>`) which the owning package implements in
  `builder/<group>_builder.cpp`.
- `computed`: `default` (serializer generated from the converter type) or `custom` (declares
  `RefPtr<const css::CSSValue> computedValue<Property>(const ComputedStyle&, const ComputedValueContext&)` implemented
  in `computed/<group>_computed.cpp`).
- `diff`: `reattach`, `layout`, `positioned`, `paint`, `composite`, `overflow`, `text`, `none`; drives
  `ComputedStyle::diff`.
- `internal`: not a CSS property (style-affected-by flags, cached derived bits).
- A property with no field anywhere is stored generically: its computed `css::CSSValue` (lengths absolutized,
  colors resolved, URLs absolute) goes into the rare `GenericProperties` map, so every registry property cascades,
  inherits (per `propertyMeta(id).inherited`) and serializes through `getComputedStyle` even before a package gives
  it a typed field.

### 2.2 Generated and hand-written API

`gen_style_fields.py` emits `generated/style/computed_style_base.h/.cpp` with: the enums; one struct per group with
`operator==`; `ComputedStyleBase` with getters (`const Length& width() const`), group accessors and
`copyNonInheritedFrom`; `ComputedStyleBuilderBase` with setters (`void setWidth(Length)`) that copy-on-write the group;
`StyleDifference diffFields(const ComputedStyleBase&, const ComputedStyleBase&)`; `initialValues()`; and
`generated/style/style_builder_generated.inc` (per longhand `applyInitial/applyInherit/applyValue`) plus
`generated/style/computed_value_generated.inc`.

```cpp
class ComputedStyle final : public ComputedStyleBase {
 public:
  static const std::shared_ptr<const ComputedStyle>& initialStyle();        // process-wide
  StyleDifference diff(const ComputedStyle& other) const;
  // Derived helpers used by layout/paint (hand-written):
  bool isDisplayNone() const; bool isDisplayContents() const; bool isFloating() const;
  bool hasOutOfFlowPosition() const; bool isInlineLevel() const; bool establishesStackingContext() const;
  WritingDirectionMode writingDirection() const; bool isHorizontalWritingMode() const;
  const fonts::FontDescription& fontDescription() const; fonts::FontList& fontList() const;  // cached per style
  const fonts::ScaledMetrics& primaryFontMetrics() const;
  gfx::Color visitedDependentColor(css::PropertyId) const;   // currentcolor resolution for paint
  const css::CSSValue* genericValue(css::PropertyId) const;  // properties without typed fields
  const CustomPropertyMap& customProperties() const;         // computed --* values (inherited + non-inherited)
  bool hasViewportUnits() const; bool hasContainerUnits() const; bool hasRemUnits() const;
};
class ComputedStyleBuilder final : public ComputedStyleBuilderBase {
 public:
  explicit ComputedStyleBuilder(const ComputedStyle& base);           // copy of base
  static ComputedStyleBuilder inheriting(const ComputedStyle& parent); // inherited groups shared, others initial
  void setGenericValue(css::PropertyId, RefPtr<const css::CSSValue>);
  void setCustomProperty(const AtomicString& name, RefPtr<const css::CSSValue>, bool inherited);
  std::shared_ptr<const ComputedStyle> build();
};
struct StyleDifference { bool reattach = false, layout = false, positionedMovementOnly = false, paint = false,
  composite = false, visualOverflow = false, textOrColor = false, zIndex = false;
  bool isEmpty() const; void merge(const StyleDifference&); };
```

### 2.3 Core value types (`style_types.h`)

```cpp
class CalculationValue final : public RefCounted<CalculationValue> {   // computed calc(): px and % leaves (+anchors)
 public:
  static RefPtr<const CalculationValue> create(RefPtr<const css::CalcNode> expression, css::ValueRange clamp);
  static RefPtr<const CalculationValue> pixelsAndPercent(float px, float percent);
  float evaluate(float percentBase) const; bool hasPercent() const; bool hasAnchor() const;
  const css::CalcNode& expression() const;
};
class Length {
 public:
  enum class Type : uint8_t { Auto, Fixed, Percent, Calculated, MinContent, MaxContent, FitContent, Stretch,
                              Content, None, MinIntrinsic, CalcSize, Normal };
  static Length autoLength(); static Length fixed(float px); static Length percent(float p);
  static Length calculated(RefPtr<const CalculationValue>); static Length keyword(Type);
  static Length fitContent(Length argument);   // fit-content(<length-percentage>)
  Type type() const; float value() const; const CalculationValue& calculation() const;
  bool isAuto() const; bool isFixed() const; bool isPercent() const; bool isCalculated() const;
  bool isSpecified() const;                    // Fixed, Percent or Calculated
  bool isIntrinsic() const;                    // min/max/fit-content, stretch, calc-size, content
  bool hasPercent() const;
  gfx::LayoutUnit resolve(gfx::LayoutUnit percentBase) const;    // DCHECK isSpecified()
  float resolveFloat(float percentBase) const;
  bool operator==(const Length&) const;
};
struct LengthSize { Length width, height; };  struct LengthBox { Length top, right, bottom, left; };
struct LengthPoint { Length x, y; };
class UnresolvedColor final : public RefCounted<UnresolvedColor> {   // color-mix()/relative color containing currentcolor
 public:                  // (or light-dark() with system colors): kept unresolved until used-value time, as Chrome does
  static RefPtr<const UnresolvedColor> create(RefPtr<const css::CSSValue> colorValue);   // the computed CSSColor tree
  gfx::Color resolve(gfx::Color currentColor, css::MediaEnvironment::ColorScheme) const;
  String serialize() const;            // getComputedStyle form (currentcolor kept inside the function)
  bool operator==(const UnresolvedColor&) const;
};
class StyleColor {        // computed <color>: absolute, currentcolor (kept for inheritance), or an unresolved mix
 public:
  static StyleColor currentColor(); static StyleColor absolute(gfx::Color);
  static StyleColor unresolvedMix(RefPtr<const UnresolvedColor>);
  bool isCurrentColor() const; bool isUnresolved() const;
  gfx::Color resolve(gfx::Color currentColor) const;
  bool operator==(const StyleColor&) const;
};
class StyleImage : public RefCounted<StyleImage> {   // computed <image>; subclasses in types/image.h
 public:
  enum class Kind : uint8_t { Fetched, Gradient, ImageSet, CrossFade, Paint, Invalid };
  virtual gfx::IntrinsicSize intrinsicSize(float zoom) const = 0;
  virtual RefPtr<const gfx::Image> imageForSize(gfx::Size concreteSize, const ComputedStyle&) const = 0;
  virtual bool isLoaded() const = 0; virtual bool errorOccurred() const = 0;
  virtual RefPtr<const css::CSSValue> computedValue() const = 0;
  void addObserver(class StyleImageObserver*); void removeObserver(StyleImageObserver*);
};
```

Group packages add their own types in `types/<group>.h` (ShadowList, FilterOperations, TransformOperations,
BasicShape, ContentData, CounterDirectives, QuotesData, GridTrackList, GridPosition, AnimationList, TransitionList,
TimingFunction, FontVariantSettings, TextDecorationData, ...). The font group stores `fonts::FontDescription` plus a
`RefPtr<fonts::FontList>` resolved at build time through `fonts::FontCache::fontList(desc, &document.fontFaceSet())`
(excluded from equality; equality compares description and font generation).

## 3. StyleEngine (one per Document)

```cpp
class StyleEngine final : public dom::RenderingHost, public dom::SelectorEngine {
 public:
  explicit StyleEngine(dom::Document&);               // browser::Frame creates it and calls
                                                      // document.setRenderingHost(this); setSelectorEngine(this)
  static StyleEngine& from(dom::Document&);           // static_cast of document.renderingHost()
  dom::Document& document() const;
  void setMediaEnvironment(const css::MediaEnvironment&);   // viewport, DSF, preferences (browser)
  const css::MediaEnvironment& mediaEnvironment() const;
  // Pipeline
  void updateActiveStyleSheets();                     // when Document::styleSheetsDirty()
  void recalcStyle();                                 // leaves computedStyle() on every element in the flat tree
                                                      // that is rendered or is the root of a display:none subtree
  bool needsStyleRecalc() const;
  // Queries
  std::shared_ptr<const ComputedStyle> ensureComputedStyle(dom::Element&, const dom::PseudoKey& = {});
  // Pseudo styles are keyed by dom::PseudoKey (id + argument + parent key for nested pseudos). The parent style is
  // the originating element's style, except for highlight pseudos (::selection, ::highlight(name), ::target-text,
  // ::spelling-error, ::grammar-error), whose parent is the PARENT element's same highlight pseudo (CSS Pseudo 4
  // highlight inheritance, shipped by Chrome), and nested pseudos, whose parent is the outer pseudo's style.
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, const dom::PseudoKey&,
                                                          const ComputedStyle& parentStyle);
  // Anchor positioning: the style of `element` for one @position-try attempt (try rule's declarations cascaded as the
  // try origin, plus flip/swap tactics), called by layout's OutOfFlowLayoutPart.
  std::shared_ptr<const ComputedStyle> styleForPositionTry(dom::Element&, const css::CSSPositionTryRule*, TryTactics);
  // Container queries (§9): re-run style for a size container's subtree with its laid-out size.
  std::vector<StyleRecalcChange> recalcStyleForContainer(dom::Element& container, const ContainerSize&);
  void setScrollTimelineSource(ScrollTimelineSource*);   // installed by layout (§10)
  const ComputedStyle& initialStyle() const;          // initial style with the document's root font size
  css::StyleSheetList& styleSheetsFor(dom::TreeScope&);
  FontFaceSet& fontFaceSet();
  AnimationEngine& animations();
  const css::CSSKeyframesRule* keyframesRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSCounterStyleRule* counterStyleRule(const AtomicString& name) const;   // layout counters
  const css::CSSPositionTryRule* positionTryRule(const AtomicString& name, const dom::TreeScope&) const;
  const css::CSSPropertyRule* propertyRegistration(const AtomicString& name) const;     // @property + CSS.registerProperty
  void registerProperty(const PropertyRegistration&, ExceptionState&);                  // CSS.registerProperty
  void setLayoutDetachClient(class LayoutDetachClient*);   // installed by layout (sync detach on removal)
  // dom::RenderingHost
  void nodeWillBeDestroyed(dom::Node&) override; void nodeWillBeRemoved(dom::Node& child) override;
  void subtreeRemoved(dom::Node&) override;
  void childrenChanged(dom::ContainerNode& parent, const dom::ChildChange&) override;
  void styleInvalidated(dom::Node&, dom::StyleChangeType) override;
  void attributeChanged(dom::Element&, const dom::QualifiedName&) override;
  void classAttributeChanged(dom::Element&, const std::vector<AtomicString>&, const std::vector<AtomicString>&) override;
  void idChanged(dom::Element&, const AtomicString& oldId, const AtomicString& newId) override;
  void pseudoStateChanged(dom::Element&, dom::PseudoState) override;
  void textChanged(dom::CharacterData&) override; void styleSheetsChanged(dom::Document&) override;
  // dom::SelectorEngine (implemented by selector/selector_query.cpp)
  RefPtr<Compiled> compile(const String&, dom::Document&, ExceptionState&) override;
  bool matches(const Compiled&, dom::Element&, const dom::Node* scope) override;
  void queryAll(const Compiled&, dom::ContainerNode&, std::vector<dom::Element*>&, bool firstOnly) override;
};
class LayoutDetachClient { public: virtual ~LayoutDetachClient() = default; virtual void detachSubtree(dom::Node&) = 0; };
struct StyleRecalcChange {      // collected during recalcStyle(), consumed by layout::LayoutTreeBuilder::update
  dom::Element* element; dom::PseudoKey pseudo; StyleDifference diff;
  bool reattach;                // display/content/pseudo-element presence changed: rebuild the element's boxes
};
// StyleEngine::takeRecalcChanges() -> std::vector<StyleRecalcChange> (moves the list out after each recalc)
```

Sheet collection: per TreeScope, in tree order, the sheets of `<style>`, `<link rel=stylesheet>` (enabled, matching
media, not alternate unless selected), SVG `<style>`, then `adoptedStyleSheets`; plus the UA sheets
(`ua_stylesheets.cpp`: html.css, input_multiple_fields.css, capability_element.css, mac.css, fullscreen.css,
svg.css, mathml.css always; quirks.css when the document is in quirks mode; parsed once per process in UserAgent
mode). `RuleSet`s are rebuilt for a scope when its collection changes; `@media` inside sheets is evaluated at RuleSet
build time and the RuleSet records which media results it depended on (re-evaluated on environment change).

## 4. Rule sets and the cascade

```cpp
struct RuleData { const css::CSSStyleRule* rule; uint32_t selectorIndex; uint32_t position; uint32_t specificity;
  uint16_t layerOrder; uint16_t scopeIndex; const css::ContainerQuery* container; bool startingStyle;
  uint8_t linkMatchType; uint32_t descendantHashes[4];   // ancestor bloom filter keys
};
class RuleSet {
 public:
  void addSheet(const css::CSSStyleSheet&, const css::MediaEnvironment&, CascadeLayerMap&, uint16_t treeOrder);
  // Buckets keyed by the rightmost compound: id, class, attribute name, tag, universal, plus special lists for
  // :host, ::slotted, ::part, ::cue, UA shadow pseudo-elements, :focus/:focus-visible, :link/:visited, :root, and
  // pseudo-element rules (::before, ::after, ::marker, ::first-line, ::first-letter, ::selection, ::placeholder, ...)
  const std::vector<RuleData>* idRules(const AtomicString&) const; ... 
  const std::vector<const css::CSSFontFaceRule*>& fontFaceRules() const;   // also keyframes, counter-style,
  // property, page, position-try, view-transition, font-feature-values, font-palette-values
  const RuleFeatureSet& features() const;
};
```

Nested style rules are flattened at index time: a nested rule's `&` becomes `:is(<parent selectors>)` and its
declarations (and `CSSNestedDeclarations`) become separate RuleData with the parent's order.
`@layer` order is computed per tree scope (`CascadeLayerMap`), unlayered styles last; `@scope` rules record the scope
root/limit selectors and the matcher computes proximity; `@starting-style` rules are only used for the before-change
style of transitions.

```cpp
enum class CascadeOrigin : uint8_t { UserAgent, User, PresentationalHint, Author, Animation, Transition };
// Blink's model: specificity is NOT a field. Matched rules are sorted by (specificity, source order) before the
// cascade, and `position` is the index in that order, so specificity is folded into position (Cascade 5 §6.1 steps
// Specificity and Order of Appearance). `a < b` means b wins; compare `high`, then `position`.
struct CascadePriority {
  uint64_t high;      // MSB first: originImportance (4) | treeContextOrder (16) | isInlineStyle (1) | isTryStyle (1) |
                      //            isTryTacticsStyle (1) | layerOrder (16) | scopeProximity (16)   = 55 bits
  uint32_t position;  // specificity-then-source-order rank among the element's matched declarations
  static CascadePriority make(CascadeOrigin, bool important, uint16_t treeContextOrder, bool isInlineStyle,
                              bool isTryStyle, bool isTryTacticsStyle, uint16_t layerOrder, uint16_t scopeDistance,
                              uint32_t position);
  bool operator<(const CascadePriority&) const;   // lexicographic (high, position)
  CascadeOrigin origin() const; bool isImportant() const;   // for revert / revert-layer
};
class StyleResolverState {
 public:
  dom::Element& element() const; dom::Element::PseudoId pseudoId() const; dom::Document& document() const;
  const ComputedStyle* parentStyle() const; const ComputedStyle* layoutParentStyle() const;  // flat-tree parent
  const ComputedStyle& rootStyle() const;
  ComputedStyleBuilder& style();
  const CSSToLengthConversionData& lengthConversion() const;
  FontBuilder& fontBuilder();
  const css::ParserContext& parserContext() const;         // base URL for url() in custom properties
  StyleImageLoader& imageLoader();                         // StyleImage creation (fetched through the document)
  bool isInsideLink() const; bool usesContainerUnits() const;
};
class StyleResolver {
 public:
  explicit StyleResolver(StyleEngine&);
  std::shared_ptr<const ComputedStyle> resolveStyle(dom::Element&, const StyleRecalcContext&,
                                                    const ComputedStyle* parent, const ComputedStyle* layoutParent);
  std::shared_ptr<const ComputedStyle> resolvePseudoStyle(dom::Element&, dom::Element::PseudoId,
                                                          const AtomicString& argument, const ComputedStyle& elementStyle,
                                                          const StyleRecalcContext&);
  std::shared_ptr<const ComputedStyle> styleForPage(int pageIndex, const AtomicString& pageName);
  std::shared_ptr<const ComputedStyle> styleForKeyframe(dom::Element&, const ComputedStyle& base,
                                                        const css::CSSPropertyValueSet& keyframe);
};
class StyleCascade {
 public:
  explicit StyleCascade(StyleResolverState&);
  void addMatchResult(const MatchResult&);
  void addInterpolations(const ActiveInterpolations&, CascadeOrigin origin);   // Animation / Transition
  void apply();
};
```

Encoding rules (each field is stored so that a larger value wins, then inverted where the spec reverses it):

| Field | Normal declarations | Important declarations | Spec |
|---|---|---|---|
| originImportance | UA 1 < User 2 < Author 3 (presentational hints are Author with layerOrder 0 and the lowest positions) < Animation 4 | Author 5 < User 6 < UA 7 < Transition 8 (transitions always win) | Cascade 5 §6.2 |
| treeContextOrder | outer encapsulation context wins: value = 0xFFFF - shadow depth of the rule's tree scope | inverted (`~v`): inner context wins | Cascade 5 §6.1 Context |
| isInlineStyle | style attribute (element-attached) beats every rule-based declaration of the same origin and context, layered or not | same (important inline beats important rule declarations of the same context) | Cascade 5 §6.1 Element-Attached Styles |
| isTryStyle / isTryTacticsStyle | `@position-try` declarations (and flip tactics) beat ordinary author declarations | same | CSS Anchor Positioning §5 |
| layerOrder | declared layers 0..n-1 in layer order, unlayered = 0xFFFE (unlayered wins) | inverted (`~v`): earlier layers win, unlayered loses | Cascade 5 §6.4 |
| scopeProximity | stored as 0xFFFF - min(distance to scoping root, 0xFFFF): nearer wins; unscoped = 0 | not inverted | Cascade 6 §2.4 |
| position | (specificity, source order) rank | same | Cascade 5 §6.1 |

Required tests: a layered `!important` declaration beats an unlayered `!important` one, which beats inline normal
style; inline normal style beats a layered and an unlayered normal rule with higher specificity; an important
declaration in an inner shadow context beats an important outer one, and the reverse for normal declarations;
`revert-layer` falls back to the previous layer and `revert` to the previous origin.

`StyleCascade::apply` order: (1) substitution: custom properties' winners per name, then **one substitution pass for
`var()`, `attr()` (Values 5), `if()` (with `style()`, `media()` and `supports()` conditions, Chrome 137), `env()` and
custom-function calls (`--name(args)` defined by `@function`, Chrome 139: typed parameters with defaults, local
`--vars`, `result` descriptor parsed against the return type)** with cycle detection across all of them (cycles make
the property guaranteed-invalid); registered properties (`@property`/`CSS.registerProperty`) parsed against their
syntax and computed, inheritance flags honoured; (2) high-priority longhands: `color-scheme`, `writing-mode`,
`direction`, `text-orientation`, `-webkit-locale`, `zoom`, `appearance` (so the UA sheet's `-internal-auto-base(a,
b)` values can resolve: `a` when appearance computes to `auto` or `none`, `b` for `base`/`base-select`), then `font-*`
(FontBuilder resolves the font), then `line-height`; (3) logical properties mapped to physical using the resolved
writing mode and direction (CSS
Logical §4, last-declared wins between a logical and its physical counterpart by cascade order); (4) every other
longhand, resolving `CSSPendingSubstitutionValue` by re-parsing the substituted shorthand; `revert` rolls back to the
previous origin's value, `revert-layer` to the previous layer. Values invalid at computed-value time become `unset`.
After the cascade `StyleAdjuster` applies: blockification (root, floats, absolute positioning, flex/grid items),
`display: contents` on elements that cannot have it, `float`/`position` interactions, form-control and `<legend>`
special cases, `text-decoration` propagation bits, `overflow` visible/clip promotion rules, `zoom` multiplication,
`content-visibility` containment, `writing-mode` of the root propagated to the ICB.

A matched-properties cache (key: matched declaration blocks + parent inherited-data identity) skips the cascade for
elements with identical matches, like Blink's MPC.

## 5. Builder, conversions and computed values

```cpp
namespace builder {
void applyProperty(css::PropertyId, StyleResolverState&, const css::CSSValue&);   // generated dispatch
Length convertLength(StyleResolverState&, const css::CSSValue&);
Length convertLengthSizing(StyleResolverState&, const css::CSSValue&);
Length convertLengthMaxSizing(StyleResolverState&, const css::CSSValue&);
LengthSize convertLengthSize(StyleResolverState&, const css::CSSValue&);
float convertBorderWidth(StyleResolverState&, const css::CSSValue&);  // thin/medium/thick = 1/3/5 px; values > 0 and < 1
                                                                       // become 1 device px, larger floor to device px (Chrome)
StyleColor convertColor(StyleResolverState&, const css::CSSValue&, bool forVisited = false);
RefPtr<StyleImage> convertImage(StyleResolverState&, const css::CSSValue&);
float convertNumber(...); int convertInteger(...); double convertTime(...); double convertAngle(...);
AtomicString convertCustomIdent(...); String convertString(...);
template <class E> E convertKeyword(const css::CSSValue&);             // generated tables
}
class CSSToLengthConversionData final : public css::CalcResolver {
 public:
  struct FontSizes { float em, rem, ex, rex, ch, rch, ic, ric, cap, rcap, lh, rlh; float quirkyEm; };
  CSSToLengthConversionData(const FontSizes&, gfx::SizeT<double> viewport, const ContainerSizes*, float zoom);
  double lengthToPx(double value, css::Unit) const override;            // zoom applied; QuirkyEm as em, but the
                                                                         // resulting Length is marked isQuirky()
  std::optional<double> percentageBase() const override;                 // none at computed-value time
};
class ComputedStyleDeclaration final : public css::CSSStyleDeclaration { // getComputedStyle(el, pseudo)
 public:
  ComputedStyleDeclaration(dom::Element&, dom::Element::PseudoId, const AtomicString& pseudoArgument);
  // read-only: setProperty/removeProperty/setCssText throw NoModificationAllowedError
};
RefPtr<const css::CSSValue> computedValueForProperty(css::PropertyId, const ComputedStyle&,
                                                     const struct ComputedValueContext&);
class ResolvedValueProvider {     // installed by layout: resolved values that need layout (CSSOM §9)
 public:
  virtual ~ResolvedValueProvider() = default;
  virtual std::optional<String> resolvedValue(dom::Element&, dom::Element::PseudoId, css::PropertyId,
                                              const ComputedStyle&) = 0;   // width, height, margin-*, padding-*,
                                              // inset properties of positioned boxes, transform (matrix()),
                                              // grid-template-rows/columns (used track sizes)
};
void setResolvedValueProvider(ResolvedValueProvider*);
```

Every number in a computed or resolved value is serialized with `css::serializeNumber` (Chrome's 6 significant
digits with trailing zeros removed: a LayoutUnit width of 85.328125 reads `"85.3281px"`, `rotate(45deg)` resolves to
`"matrix(0.707107, 0.707107, -0.707107, 0.707107, 0, 0)"`), never with `ecmaScriptNumberToString`.
`getComputedStyle` forces style (and layout when the provider is consulted) through `Document::host()->
updateStyleAndLayout()` before reading. Enumeration order (`length`/`item()`) follows Chrome: enabled unprefixed
longhands alphabetically, then `-webkit-`-prefixed longhands alphabetically (the style-cascade package verifies this
and custom-property enumeration against Chrome and records the result in a test). The property group packages
implement custom serializers where the generated default differs from Chrome's resolved value.

## 6. Selector matching (`selector/`)

```cpp
struct SelectorCaches;            // nth-index cache per parent, :has() result cache keyed by (element, argument)
struct ElementStyleFlags;         // affectedBy{Hover,Active,Focus,FocusWithin,FocusVisible,Drag,Has,...},
                                  // childrenAffectedBy{FirstChild,LastChild,Nth,Empty,...}: written while matching,
                                  // stored in the internal field group of the element's ComputedStyle
struct MatchContext {
  const dom::Element* scope = nullptr;            // :scope (querySelector root, @scope root)
  const dom::Element* scopeLimit = nullptr;
  const dom::TreeScope* sheetScope = nullptr;     // scope of the matched sheet (shadow DOM rules)
  css::PseudoElement pseudoElement{}; bool forPseudoElement = false;
  bool forQuery = false;                          // querySelector/matches/closest: no flags, no visited
  SelectorCaches* caches = nullptr;
  ElementStyleFlags* flags = nullptr;
};
class SelectorChecker {
 public:
  static bool match(const css::ComplexSelectorView&, const dom::Element&, MatchContext&);
  static bool matchList(const css::SelectorList&, const dom::Element&, MatchContext&);
};
class SelectorFilter {           // ancestor bloom filter (ids, classes, tags, attributes) for descendant combinators
 public:
  void pushParent(const dom::Element&); void popParent(const dom::Element&);
  bool fastReject(const RuleData&) const;
};
```

Matching walks right-to-left over the flat tree with the shadow DOM rules of CSS Scoping (`:host`, `:host()`,
`:host-context()`, `::slotted()`, `::part()`, UA shadow pseudo-elements crossing with `ShadowPseudo`), case rules for
HTML documents, `:has()` with relative selector traversal limited by argument shape (child, descendant, sibling) and
cached per (subject, argument). Element state for pseudo-classes comes from dom/html virtuals (`isLink`, `hovered`,
`focused`, `isDisabledFormControl`, `matchesValidityPseudo`, `isDefined`, ...) and `Document` (`cssTarget`,
`focusedElement`, `fullscreenElement`, top layer). `:visited` never matches (privacy and determinism). The query
engine compiles selector strings with an LRU cache and fast paths for `#id` (TreeScope id map when connected), single
class, single tag and simple compounds.

## 7. Invalidation (`invalidation/`)

`RuleFeatureSet` is built with each RuleSet: for every id, class, attribute and pseudo-class appearing in a selector it
records an `InvalidationSet` describing which elements may change (self, descendants with given features, whole
subtree, siblings at a distance, `:has()` subjects among ancestors/previous siblings). `StyleEngine`'s RenderingHost
methods look up the sets and schedule them on the element; `StyleInvalidator::invalidate(Document&)` runs before
recalc and turns pending sets into `setNeedsStyleRecalc(Local|Subtree)`. Structural changes consult the `childrenAffectedBy*` flags of the parent's style through the RenderingHost hooks:
`childrenChanged(parent, {type, previousSibling, nextSibling, changed})` drives `:nth-*`, `:first/last/only-child`,
`:empty`, `+` and `~` invalidation (Blink's `CheckForChildrenAdjacentRuleChanges` / sibling invalidation sets);
`nodeWillBeRemoved(child)` runs while the parent is still set; `idChanged(element, oldId, newId)` invalidates rules
keyed on either id; `pseudoStateChanged(element, dom::PseudoState)` looks up the pseudo-class's sets. Changes that
cannot be analysed fall back to SubtreeChange on the narrowest element.

### 7.1 `:has()` invalidation (modelled on Blink's)

- **Flags** (per element, in `dom::Element::styleAffectedFlags()`, an opaque `uint32_t` that dom stores and style
  owns, so they exist for elements without a ComputedStyle too): `affectedBySubjectHas` (the element is the anchor of a
  `:has()` in subject position, e.g. `.a:has(.b)`), `affectedByNonSubjectHas` (`.a:has(.b) .c`),
  `ancestorsOrAncestorSiblingsAffectedByHas` (set on elements that a descendant/child `:has()` argument walked),
  `siblingsAffectedByHas` (following siblings walked by `:has(+ x)` / `:has(~ x)`), `affectedByPseudoInHas`
  (`:has(:hover)`), `affectedByLogicalCombinationsInHas` (`:has(:is(...))`), `affectedByMultipleHas`.
- **Features**: `RuleFeatureSet` collects, for every `:has()` argument, the ids, classes, attribute names, tag names
  and pseudo-classes inside it into a `HasInvalidationFeatures` set, and records for each `:has()` whether it is in
  subject position and which invalidation set its subject needs (self, descendants with features, siblings).
- **Matching** sets the flags as it evaluates `:has()` (only during style recalc, never for `forQuery`), marking the
  elements the argument traversal visited.
- **Mutation**: when a change on element M (attribute, class, id, pseudo state, insertion or removal of M) touches a
  feature in `HasInvalidationFeatures`, walk from M up the ancestors, and for sibling relations across previous
  siblings (and their ancestors), while `ancestorsOrAncestorSiblingsAffectedByHas` / `siblingsAffectedByHas` are set;
  every anchor reached with `affectedBySubjectHas` gets Local recalc; with `affectedByNonSubjectHas` its recorded
  invalidation set is scheduled. Insertions use `childrenChanged` (siblings known), removals `nodeWillBeRemoved`
  (parent still set). Pseudo-state changes only start a walk when `affectedByPseudoInHas` is set on M's ancestors.
- **Caches**: the `:has()` result cache (`SelectorCaches`) lives for one recalc pass or one query call and is reset at
  its start; nothing about `:has()` is cached across mutations.
- Test (style-selectors-invalidation): toggling a class inside a 10k-element tree under `.a:has(.b)` recalculates
  only the anchors and their dependents (count asserted), never the whole subtree.

## 8. Fonts (`fonts/`)

```cpp
class FontBuilder {   // used by the cascade for the font-* properties; every setter fills a fonts::FontDescription field
 public:
  void setFamilies(std::vector<String>);                 // -> families (generic keywords kept as names)
  void setSize(FontSizeSpec);                            // -> specifiedSize, computedSize (keywords, %, math, monospace rule)
  void setWeight(int); void setStyle(fonts::FontStyle, float obliqueAngle); void setWidth(float);
  void setVariantLigatures(fonts::FontVariantLigatures); void setVariantCaps(fonts::FontVariantCaps);
  void setVariantNumeric(fonts::FontVariantNumeric); void setVariantEastAsian(fonts::FontVariantEastAsian);
  void setVariantAlternates(fonts::FontVariantAlternates); void setVariantPosition(fonts::FontVariantPosition);
  void setVariantEmoji(fonts::FontVariantEmoji);
  void setFeatureSettings(std::vector<fonts::Feature>); void setVariationSettings(std::vector<std::pair<uint32_t, float>>);
  void setKerning(fonts::FontKerning); void setOpticalSizing(bool auto_); void setPalette(const AtomicString& name);
  void setSizeAdjust(std::optional<float>);              // font-size-adjust (property)
  void setSynthesis(bool weight, bool style, bool smallCaps, bool position);
  void setTextRendering(fonts::TextRendering); void setOrientation(fonts::FontOrientation);
  void setLocale(const String&);                         // lang / -webkit-locale
  fonts::FontDescription build(const ComputedStyle* parent, const dom::Document&) const;
  static float keywordSize(css::Keyword, bool fixedPitchBase /* monospace-only family list */, dom::DocumentMode);
};
class FontFaceSet final : public dom::EventTarget, public fonts::WebFontProvider {   // document.fonts
 public:
  explicit FontFaceSet(dom::Document&);
  void rebuildFromRules(const std::vector<const css::CSSFontFaceRule*>&);   // StyleEngine on sheet changes
  RefPtr<fonts::FontData> matchWebFont(const fonts::FontDescription&, const String& family, bool& stillLoading) override;
  // CSS Font Loading API: add, delete, clear, has, size, iteration, load(font, text) -> Promise, check, ready,
  // status ("loading" | "loaded"), onloading/onloadingdone/onloadingerror
  RefPtr<Promise> load(const String& font, const String& text, ExceptionState&);
  bool check(const String& font, const String& text, ExceptionState&);
  RefPtr<Promise> ready();
  uint32_t generation() const;
  bool hasPendingActivity() const override;
};
class FontFace final : public RefCounted<FontFace>, public ScriptWrappable;   // FontFace(family, source, descriptors)
```

## 9. Container queries (`container/`)

`@container` rules attach a `css::ContainerQuery` to their RuleData. During recalc, the subtree of a size container
(`container-type: size | inline-size`) whose matching depends on its size is skipped and marked. Layout drives the
interleaving; style never calls layout:

```cpp
// container/container_query_evaluator.h (declared in wave 0; body by style-layout-container-queries)
struct ContainerSize { std::optional<double> width, height, inlineSize, blockSize; gfx::WritingMode writingMode; };
// StyleEngine::recalcStyleForContainer(dom::Element& container, const ContainerSize&) -> std::vector<StyleRecalcChange>
// re-runs style for the container's subtree with the size in StyleRecalcContext::container and returns the changes,
// which layout::ContainerLayoutHook applies with LayoutTreeBuilder::update (layout.md §11) before laying out children.
class ContainerQueryEvaluator {   // one per container element, kept in ElementRareData through style's opaque slot
 public:
  bool evaluate(const css::ContainerQuery&, const ContainerSize&, const ContainerInfo::ScrollState&) const;
  bool dependsOnSize() const; bool dependsOnStyle() const; bool dependsOnScrollState() const;
  ContainerSize lastSize() const;    // skip the re-cascade when the size did not change
};
```

Style queries (`style(--x: y)`) and scroll-state queries are evaluated without layout re-entry (scroll state comes
from the last frame's snapshot). Container-relative units (`cq*`) resolve through `ContainerSizes` in
`CSSToLengthConversionData`.

## 10. Animations (`animation/`)

```cpp
class AnimationTimeline : public RefCounted<AnimationTimeline>, public ScriptWrappable {
 public: virtual std::optional<double> currentTime() const = 0; };
class DocumentTimeline final : public AnimationTimeline;    // document.timeline, originTime; time scale (freeze)
class ScrollTimeline; class ViewTimeline;                   // scroll(), view(), scroll-timeline/view-timeline props
// animation/scroll_timeline_source.h: scroll and view timelines read layout data through this interface, which
// layout installs (StyleEngine::setScrollTimelineSource); style never depends on layout.
struct ScrollTimelineData { double scrollOffset, scrollRange; bool isActive; gfx::WritingMode writingMode; };
struct ViewTimelineData { double subjectStart, subjectEnd, viewportStart, viewportEnd;   // in the scroller's axis
                          double startInset, endInset; bool isActive; };
enum class Axis : uint8_t { Block, Inline, X, Y };
class ScrollTimelineSource {
 public:
  virtual ~ScrollTimelineSource() = default;
  virtual std::optional<ScrollTimelineData> scrollData(const dom::Element& scroller, Axis) = 0;
  virtual std::optional<ViewTimelineData> viewData(const dom::Element& subject, const dom::Element& scroller, Axis) = 0;
};
struct EffectTiming { double delay = 0, endDelay = 0, iterationStart = 0, iterations = 1;
  std::optional<double> duration; FillMode fill = FillMode::Auto; PlaybackDirection direction{};
  RefPtr<const TimingFunction> easing; };
struct Keyframe { std::optional<double> offset; RefPtr<const TimingFunction> easing; CompositeOperation composite{};
                  std::vector<css::CSSPropertyValue> properties; };
class KeyframeEffect final : public RefCounted<KeyframeEffect>, public ScriptWrappable {
 public: dom::Element* target() const; dom::Element::PseudoId pseudo() const;
  std::vector<Keyframe> keyframes() const; void setKeyframes(..., ExceptionState&);
  EffectTiming timing() const; struct ComputedTiming computedTiming() const; };
class Animation : public dom::EventTarget {     // Web Animations §4.4
 public:
  void play(ExceptionState&); void pause(ExceptionState&); void finish(ExceptionState&); void cancel();
  void reverse(ExceptionState&); void updatePlaybackRate(double); void persist(); void commitStyles(ExceptionState&);
  std::optional<double> currentTime() const; void setCurrentTime(std::optional<double>, ExceptionState&);
  std::optional<double> startTime() const; double playbackRate() const; String playState() const;
  String replaceState() const; bool pending() const;
  RefPtr<Promise> ready(); RefPtr<Promise> finished();
  KeyframeEffect* effect() const; AnimationTimeline* timeline() const;
  bool hasPendingActivity() const override;
};
class CSSAnimation final : public Animation;   // animationName, owning element; driven by animation-* properties
class CSSTransition final : public Animation;  // transitionProperty; created on before/after-change style diffs
class AnimationEngine {
 public:
  explicit AnimationEngine(StyleEngine&);
  void updateAnimations(double timelineTimeMs);           // HTML "update animations and send events"
  void updateCSSAnimations(dom::Element&, dom::Element::PseudoId, const ComputedStyle* oldStyle,
                           const ComputedStyle& newStyle);  // called from recalc
  void updateCSSTransitions(dom::Element&, dom::Element::PseudoId, const ComputedStyle& beforeChange,
                            const ComputedStyle& afterChange);
  const ActiveInterpolations* interpolationsFor(dom::Element&, dom::Element::PseudoId, CascadeOrigin) const;
  bool hasRunningAnimations() const; std::optional<double> nextServiceTime() const;
  // --freeze-animations: scales the DocumentTimeline's time (0 freezes); NOT visible as any animation.playbackRate,
  // matching CDP Animation.setPlaybackRate, which scales the timeline.
  void setTimelineTimeScale(double);
  // Frame model (ARCHITECTURE.md §8.4 steps 7 and 11): scroll timelines use the snapshot taken at the start of the
  // frame; after layout, snapshotScrollTimelines() returns true if any snapshot changed, and the browser then updates
  // animations and re-runs style and layout once.
  bool snapshotScrollTimelines();
  std::vector<RefPtr<Animation>> getAnimations(dom::Document&) / getAnimations(dom::Element&, bool subtree);
};
// Interpolation: per animation type from the registry (discrete, by computed value, length, number, color in
// OKLab per CSS Color 4 for non-legacy, sRGB premultiplied for legacy, transform lists via gfx::Transform
// decomposition, filters, shadows, basic shapes, custom properties by registered syntax).
std::optional<RefPtr<const css::CSSValue>> interpolate(css::PropertyId, const css::CSSValue& from,
    const css::CSSValue& to, double progress, StyleResolverState&);
```

Animated values enter the cascade as the Animation and Transition origins. `Element.animate()`,
`getAnimations()`, `document.getAnimations()` and `document.timeline` are bound through `src/style/manifests/`.

## 11. Recalc algorithm

`recalcStyle()` walks the flat tree (`dom::flat_tree` traversal from node_traversal.h) from the document element,
visiting elements with `needsStyleRecalc` or `childNeedsStyleRecalc`. For each element: resolve style (parent = flat-
tree parent's style; `display: contents` parents pass through), compute the StyleDifference against the old style,
run CSS animation/transition updates, store the new style (`Node::setComputedStyle`), resolve `::before`/`::after`/
`::marker`/`::backdrop` styles when the element generates them (stored with `Element::setPseudoElementStyle`), and
descend when the change is Subtree, the inherited data changed, or children are dirty. Display:none subtrees are not
descended (their styles are computed on demand by `ensureComputedStyle`). Text nodes have no styles of their own (layout
uses the parent's). `content-visibility: hidden|auto` (skipped) subtrees are not recalculated until relevant. The diff
of each element is handed to the layout tree builder through `StyleRecalcChange` records collected during the walk.

## 12. Interfaces

- **dom/html**: RenderingHost and SelectorEngine implementations; presentational hints from
  `Element::collectPresentationalHints`; inline style from `Element::inlineStyleData()`; element state predicates.
- **layout**: reads `ComputedStyle` (typed fields and helpers), installs `LayoutDetachClient` and
  `ResolvedValueProvider`, drives container-query recalcs, resolves `StyleImage`s and fonts.
- **paint**: reads paint fields, `visitedDependentColor`, `StyleImage::imageForSize`.
- **browser**: creates the StyleEngine per document, feeds `MediaEnvironment`, calls `updateActiveStyleSheets`/
  `recalcStyle` from the lifecycle, `AnimationEngine::updateAnimations` from the rendering steps, `MediaQueryList`
  evaluation through `css::MediaQuerySet::evaluate`.

## 13. Declared types (wave 0)

These types are named above and declared in wave 0 (w0-style) so same-wave packages agree:

```cpp
struct StyleRecalcContext {             // carried down the recalc walk
  const dom::Element* container = nullptr; std::optional<ContainerSize> containerSize;   // container queries
  const ComputedStyle* oldStyle = nullptr; bool isOutsideFlatTree = false;
  const css::CSSPositionTryRule* tryRule = nullptr; TryTactics tactics{};               // anchor fallbacks
};
struct TryTactics { bool flipBlock = false, flipInline = false, flipStart = false; };
struct MatchedDeclarations { const css::CSSPropertyValueSet* properties; CascadePriority priority;
                             uint8_t linkMatchType; bool isInline; };
struct MatchResult { std::vector<MatchedDeclarations> declarations; bool isCacheable = true;
                     void addMatched(const css::CSSPropertyValueSet&, CascadeOrigin, ...); };
struct ActiveInterpolation { css::PropertyId id; AtomicString customName; RefPtr<const css::CSSValue> underlying;
                             std::function<RefPtr<const css::CSSValue>(StyleResolverState&)> sample; };
using ActiveInterpolations = std::vector<ActiveInterpolation>;
struct PropertyRegistration { AtomicString name; String syntax; bool inherits; RefPtr<const css::CSSValue> initialValue;
                              RefPtr<const css::ValueGrammar> grammar; };
struct ContainerSizes { std::optional<double> width, height, inlineSize, blockSize; };   // nearest containers per axis
struct ComputedValueContext { const dom::Element* element; dom::PseudoKey pseudo; float zoom;
                              bool forResolvedValue; };                  // getComputedStyle vs internal uses
class CustomPropertyMap {               // computed --* values, inherited and non-inherited, copy-on-write
 public:
  const css::CSSValue* get(const AtomicString& name) const; void set(const AtomicString&, RefPtr<const css::CSSValue>);
  std::vector<AtomicString> names() const;   // enumeration order = Chrome's (sorted by name)
  bool operator==(const CustomPropertyMap&) const;
};
class StyleImageObserver { public: virtual ~StyleImageObserver() = default;
  virtual void styleImageChanged(const StyleImage&) = 0; virtual void styleImageFinished(const StyleImage&) = 0; };
class StyleImageLoader {                // creates StyleImages, fetching through the document's fetcher (CORS per spec)
 public: RefPtr<StyleImage> load(const css::CSSValue&, const ComputedStyle& forZoom); };
struct FontSizeSpec { enum class Kind : uint8_t { Keyword, Length, Percentage, Larger, Smaller, Math } kind;
                      css::Keyword keyword{}; float value = 0; bool isQuirky = false; };
enum class FillMode : uint8_t { None, Forwards, Backwards, Both, Auto };
enum class PlaybackDirection : uint8_t { Normal, Reverse, Alternate, AlternateReverse };
enum class CompositeOperation : uint8_t { Replace, Add, Accumulate, Auto };
class TimingFunction : public RefCounted<TimingFunction> {   // linear(), cubic-bezier(), steps(), keywords
 public: enum class Type : uint8_t { Linear, LinearPoints, CubicBezier, Steps };
  virtual double evaluate(double fraction, bool beforeFlag) const = 0; virtual String serialize() const = 0; };
struct ComputedTiming { std::optional<double> localTime, progress, currentIteration; double endTime, activeDuration;
                        enum class Phase : uint8_t { Before, Active, After, Idle } phase; };
```

## As built (w3-followups)

`css::StyleSheetList` is built with `makeRef<StyleSheetList>()` and `setSheets(...)`. `CalcNode::leaf(value, unit)` and
`CalcNode::create(op, children, rounding, extra)` are the factories; `MatchedDeclarations::importantPriority`;
`MatchResult::addMatched(set, origin, treeContextOrder, isInline, layerOrder, scopeDistance, linkMatchType, isTryStyle,
isTryTacticsStyle)`. Field schema keys: converters `integerOrAuto`, `value`; keys `virtual`, `customInherit`,
`equality:false`, `range`, `externalType`. Adjuster (Chrome 156): only flex and grid containers blockify their children
(`-webkit-box` does not), `overflow: clip` stays clip beside a scrolling axis, `lh` and `rlh` read the parent's (root's)
computed line-height inside font-size and line-height declarations, a flow-relative shorthand written with `var()` is
mapped to physical longhands after substitution, `attr(ns|name)` is invalid and `attr(x string)` is the string form.

## As built (perf-load): load performance

Measured with `tools/bench_load.py` (record/replay of real sites, `html_render --perf-stats`, `style::PerfStats`) and
guarded by CTest `perf_load_counts` (tests/perf: counts of restyled elements, rule set builds and pseudo-element styles,
never timings).

- **Rule index.** Pseudo-element rules are also indexed by their subject compound's id, class, attribute name or tag
  (`RuleSet::pseudoElementIndex`), UA shadow pseudo-element rules by the pseudo-elements their subject names
  (`shadowPseudoRulesFor`), and rules whose subject has `:root` (and no better key) have their own bucket, consulted
  only for the document element. Outside quirks mode (`RuleSet::setExactIdsAndClasses`), `:is()`/`:where()` with one
  one-compound argument (nesting's `&:hover` under `.a` is `:is(.a):hover`) are indexed under the argument's key, and
  `RuleData::descendantHashes` hold ids and classes too. The resolver asks the pass's ancestor filter
  (`selectorFilterForPass`) before running the checker on a rule; the order rules are considered in never matters
  (`sortAndTransferMatchedRules` orders them).
- **::before / ::after.** `StyleResolver::resolveGeneratedContentStyle`: when none of the matched declaration blocks
  declares `content` (or `all`), nothing animates the pseudo-element and it had no style, `content` computes to `normal`
  (no box), so the cascade is skipped. Chrome gets the same from its per-element "has pseudo style" bits.
- **Style sheet changes.** `StyleEngine::updateScopeRules` keeps a tree scope's `ScopeRules` (rule set, layer map, the
  sheets and versions it was built from, the media epoch) while nothing changed, indexes sheets appended without
  `@layer` in place (`RuleSet::appendSheet`), shares one rule set between shadow trees with the same active sheets
  (`ruleCache_`, weak), and otherwise rebuilds. When sheets were only added (anywhere in the list, old ones unchanged),
  `SheetInvalidation` records what the new rules can match (Blink's StyleSheetInvalidationAnalysis): the subject's id,
  class, attribute or tag key, the subtree of an id or class further left (`.menu > :first-child`; the parent's subtree
  across a sibling combinator), the root for `:root`, the elements animating a new `@keyframes` name; universal subjects,
  shadow-crossing rules and name-defining at-rules restyle the scope (the document, or a shadow host's flat subtree).
  `@font-face` and `@property` changes invalidate through FontFaceSet and `rebuildRegistrations`.
- **Recalc.** Equal custom property maps keep the old map's nodes (`adoptCustomProperties`; map equality compares the
  treaps node by node, so shared subtrees are equal at once). The matched properties cache serves the root element (its
  cache parent is the initial style) and elements with presentational hints (each element keeps one hints block while
  its hints stay the same). A web font load (`FontFaceSet::invalidate(family)`, `scheduleFontRefresh`) gives the
  elements naming the family and their descendants the new font generation and a fresh FontList by copying their styles
  (`refreshFonts`), unless a value read the primary font's metrics (internal field `usesFontMetrics`: ex, ch, ic, cap, lh
  and their root forms), `font-size-adjust` is set or an animation runs; a restyle that changes only the font generation
  passes the refresh, not a forced restyle, to its children.
