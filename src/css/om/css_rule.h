// CSSRule and every rule subclass (CSSOM §6.4, CSS Conditional, Cascade 5/6,
// Nesting, Fonts 4, Counter Styles 3, Properties and Values, Animations,
// Paged Media, Anchor Positioning, View Transitions, Mixins), and CSSRuleList.
// These objects are the engine's internal rule representation too.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "css/conditional/container_query.h"
#include "css/conditional/media_query.h"
#include "css/om/css_style_declaration.h"
#include "css/om/media_list.h"
#include "css/om/property_value_set.h"
#include "css/selectors/selector.h"

namespace web::css {

class CSSRule;
class CSSStyleSheet;
class CSSStyleDeclaration;
class MediaList;
class PropertySetCSSStyleDeclaration;

// Descriptors of at-rules that are not property declarations (@font-face src, @property syntax, ...),
// kept as written (unparsed) until their consumer interprets them.
struct CSSDescriptor { AtomicString name; RefPtr<const CSSValue> value; bool important = false; };
struct CSSDescriptors {
  std::vector<CSSDescriptor> items;
  // Stores a descriptor: a repeat replaces the earlier one, which moves it to the end (Blink's property-set order).
  void set(CSSDescriptor);
  // Reorders to the rule's canonical order (descriptors.h descriptorOrder); unlisted names keep their order after.
  void sortBy(std::span<const std::string_view> order);
  const CSSValue* find(std::string_view lowercaseName) const;
  String text(std::string_view lowercaseName) const;   // cssText of the value, or empty
  String cssText() const;                               // "name: value; ..."
};

// Chrome accepts <page-selector> = <ident>? [:first | :left | :right]? (no :blank, no pseudo-class chains) given the
// serialized selector.
bool isChromePageSelector(const String&);

class CSSRuleList final : public RefCounted<CSSRuleList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSRuleList(const std::vector<RefPtr<CSSRule>>* rules, const ScriptWrappable* owner) : rules_(rules), owner_(owner) {}
  unsigned length() const { return rules_ ? static_cast<unsigned>(rules_->size()) : 0; }
  CSSRule* item(unsigned i) const { return i < length() ? (*rules_)[i].get() : nullptr; }
  const ScriptWrappable* wrapperOwner() const override { return owner_; }
  void detach() { rules_ = nullptr; owner_ = nullptr; }   // the owner was destroyed (the list may outlive it in JS)

 private:
  const std::vector<RefPtr<CSSRule>>* rules_;
  const ScriptWrappable* owner_;
};

class CSSRule : public RefCounted<CSSRule>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Type : uint8_t { Style = 1, Import = 3, Media = 4, FontFace = 5, Page = 6, Keyframes = 7,
    Keyframe = 8, Margin = 9, Namespace = 10, CounterStyle = 11, Supports = 12, FontFeatureValues = 14,
    Container = 100, LayerBlock, LayerStatement, Scope, StartingStyle, Property, FontPaletteValues, PositionTry,
    ViewTransition, NestedDeclarations, Function, FunctionDeclarations };
  Type type() const { return type_; }
  uint16_t legacyType() const { return static_cast<uint8_t>(type_) < 100 ? static_cast<uint8_t>(type_) : 0; }
  virtual String cssText() const = 0;
  CSSRule* parentRule() const { return parentRule_; }
  CSSStyleSheet* parentStyleSheet() const { return parentSheet_; }
  // Wrapper owner: the parent style sheet (ARCHITECTURE.md §6.3).
  const ScriptWrappable* wrapperOwner() const override;
  // Tree bookkeeping (raw parent pointers); also re-parents descendants.
  virtual void setParent(CSSRule* parentRule, CSSStyleSheet* sheet);
  // Bumps the owning sheet's version and marks its document's style sheets dirty.
  void didMutate() const;

 protected:
  explicit CSSRule(Type t) : type_(t) {}

 private:
  Type type_;
  CSSRule* parentRule_ = nullptr;
  CSSStyleSheet* parentSheet_ = nullptr;
};

class CSSGroupingRule : public CSSRule {   // rules with child rules
  DEFINE_WRAPPERTYPEINFO();

 public:
  const std::vector<RefPtr<CSSRule>>& childRules() const { return children_; }
  CSSRuleList* cssRules();
  unsigned insertRule(const String& rule, unsigned index, ExceptionState&);
  void deleteRule(unsigned index, ExceptionState&);
  void appendChild(RefPtr<CSSRule>);            // parsing
  void setParent(CSSRule* parentRule, CSSStyleSheet* sheet) override;
  ~CSSGroupingRule() override;

 protected:
  using CSSRule::CSSRule;
  String childrenText() const;                  // " {\n  child\n  child\n}"
  std::vector<RefPtr<CSSRule>> children_;
  RefPtr<CSSRuleList> list_;
};

class CSSStyleRule final : public CSSGroupingRule {      // selectorText, style, nested rules (Nesting)
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CSSStyleRule> create(RefPtr<const SelectorList>, RefPtr<CSSPropertyValueSet>);
  const SelectorList& selectors() const { return *selectors_; }
  String selectorText() const;
  void setSelectorText(const String&);
  // A rule directly in a @scope body whose selectors begin with a combinator (`> .c`): the parser prefixed `&`, which
  // is not serialized (Chrome keeps the written form).
  void markWrittenRelative() { writtenRelative_ = true; }
  CSSPropertyValueSet& properties() const { return *properties_; }
  CSSStyleDeclaration* style();
  String cssText() const override;
  ~CSSStyleRule() override;

 private:
  CSSStyleRule() : CSSGroupingRule(Type::Style) {}
  RefPtr<const SelectorList> selectors_;
  RefPtr<CSSPropertyValueSet> properties_;
  RefPtr<PropertySetCSSStyleDeclaration> style_;
  bool writtenRelative_ = false;
};

// Internal base (no IDL interface) of rules whose body is one property declaration block.
class CSSDeclarationsRule : public CSSRule {
  DEFINE_WRAPPERTYPEINFO_AS(CSSRule);

 public:
  CSSPropertyValueSet& properties() const { return *properties_; }
  CSSStyleDeclaration* style();
  ~CSSDeclarationsRule() override;

 protected:
  CSSDeclarationsRule(Type t, RefPtr<CSSPropertyValueSet> p) : CSSRule(t), properties_(std::move(p)) {}
  RefPtr<CSSPropertyValueSet> properties_;
  RefPtr<PropertySetCSSStyleDeclaration> style_;
};

class CSSImportRule final : public CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSImportRule(String href, RefPtr<const MediaQuerySet> media, std::optional<AtomicString> layerName, String supportsText)
      : CSSRule(Type::Import), href_(std::move(href)), media_(std::move(media)), layer_(std::move(layerName)),
        supportsText_(std::move(supportsText)) {}
  const String& href() const { return href_; }
  MediaList* media();
  const MediaQuerySet& mediaQueries() const { return *media_; }
  std::optional<AtomicString> layerName() const { return layer_; }   // "" for an anonymous layer()
  const String& supportsText() const { return supportsText_; }       // null when no supports()
  CSSStyleSheet* styleSheet() const { return sheet_.get(); }
  void setStyleSheet(RefPtr<CSSStyleSheet>);                          // the loader, after fetching
  String cssText() const override;
  ~CSSImportRule() override;

 private:
  String href_;
  RefPtr<const MediaQuerySet> media_;
  RefPtr<MediaList> mediaList_;
  std::optional<AtomicString> layer_;
  String supportsText_;
  RefPtr<CSSStyleSheet> sheet_;
};

class CSSMediaRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSMediaRule(RefPtr<const MediaQuerySet> m) : CSSGroupingRule(Type::Media), media_(std::move(m)) {}
  MediaList* media();
  const MediaQuerySet& mediaQueries() const { return *media_; }
  void setMediaQueries(RefPtr<const MediaQuerySet> m) { media_ = std::move(m); didMutate(); }
  String conditionText() const { return media_->serialize(); }
  String cssText() const override;
  ~CSSMediaRule() override;

 private:
  RefPtr<const MediaQuerySet> media_;
  RefPtr<MediaList> mediaList_;
};

class CSSSupportsRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSSupportsRule(String condition, bool matches)
      : CSSGroupingRule(Type::Supports), condition_(std::move(condition)), matches_(matches) {}
  const String& conditionText() const { return condition_; }
  bool matches() const { return matches_; }
  String cssText() const override;

 private:
  String condition_;
  bool matches_;
};

class CSSContainerRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSContainerRule(RefPtr<const ContainerQuery> q) : CSSGroupingRule(Type::Container), query_(std::move(q)) {}
  String containerName() const;   // the container name list as written ("a, b"); empty when none
  String containerQuery() const;
  String conditionText() const { return query_->serialize(); }
  const ContainerQuery& query() const { return *query_; }
  String cssText() const override;

 private:
  RefPtr<const ContainerQuery> query_;
};

class CSSLayerBlockRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSLayerBlockRule(AtomicString name) : CSSGroupingRule(Type::LayerBlock), name_(std::move(name)) {}
  const AtomicString& name() const { return name_; }   // "" for an anonymous layer; dotted names as written
  String cssText() const override;

 private:
  AtomicString name_;
};

class CSSLayerStatementRule final : public CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSLayerStatementRule(std::vector<AtomicString> names) : CSSRule(Type::LayerStatement), names_(std::move(names)) {}
  const std::vector<AtomicString>& nameList() const { return names_; }
  String cssText() const override;

 private:
  std::vector<AtomicString> names_;
};

class CSSScopeRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSScopeRule(RefPtr<const SelectorList> start, RefPtr<const SelectorList> end)
      : CSSGroupingRule(Type::Scope), start_(std::move(start)), end_(std::move(end)) {}
  const SelectorList* start() const { return start_.get(); }   // null: the scoping root is the owner's parent
  const SelectorList* end() const { return end_.get(); }
  // The prelude was written with a leading combinator (`(> .r)`): serialized as written, without the parser's `&`.
  void markWrittenRelative(bool start, bool end) { startRelative_ = start, endRelative_ = end; }
  String cssText() const override;

 private:
  RefPtr<const SelectorList> start_, end_;
  bool startRelative_ = false, endRelative_ = false;
};

class CSSStartingStyleRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSStartingStyleRule() : CSSGroupingRule(Type::StartingStyle) {}
  String cssText() const override;
};

class CSSFontFaceRule final : public CSSRule {    // descriptors: font-family, src, unicode-range, ...
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSFontFaceRule(CSSDescriptors d) : CSSRule(Type::FontFace), descriptors_(std::move(d)) {}
  const CSSDescriptors& descriptors() const { return descriptors_; }
  CSSStyleDeclaration* style();   // CSSFontFaceRule.style: reads and writes the descriptors
  String cssText() const override;
  ~CSSFontFaceRule() override;

 private:
  CSSDescriptors descriptors_;
  RefPtr<class DescriptorStyleDeclaration> style_;
};

class CSSKeyframeRule final : public CSSDeclarationsRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // CSS Animations 1 §3 / Scroll-driven Animations §4.4: "<percentage>", from/to, or "<range-name> <percentage>".
  struct Offset { AtomicString rangeName; double percent = 0; };
  CSSKeyframeRule(std::vector<Offset> offsets, RefPtr<CSSPropertyValueSet> p)
      : CSSDeclarationsRule(Type::Keyframe, std::move(p)), offsets_(std::move(offsets)) {}
  const std::vector<Offset>& offsets() const { return offsets_; }
  String keyText() const;
  void setKeyText(const String&, ExceptionState&);   // CSSOM / Animations 1 §6.3: SyntaxError when invalid
  String cssText() const override;
  static std::optional<std::vector<Offset>> parseKeyText(TokenRange);

 private:
  std::vector<Offset> offsets_;
};

class CSSKeyframesRule final : public CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSKeyframesRule(AtomicString name, bool prefixed = false) : CSSRule(Type::Keyframes), name_(std::move(name)), prefixed_(prefixed) {}
  bool prefixed() const { return prefixed_; }   // written @-webkit-keyframes (kept in cssText)
  const AtomicString& name() const { return name_; }
  void setName(const AtomicString& n) { name_ = n; didMutate(); }
  const std::vector<RefPtr<CSSRule>>& keyframes() const { return keyframes_; }   // CSSKeyframeRule each
  CSSRuleList* cssRules();
  CSSKeyframeRule* findRule(const String& keyText) const;
  void appendRule(const String& rule);
  void deleteRule(const String& keyText);
  void appendKeyframe(RefPtr<CSSKeyframeRule>);
  void setParent(CSSRule* parentRule, CSSStyleSheet* sheet) override;
  String cssText() const override;
  ~CSSKeyframesRule() override;

 private:
  AtomicString name_;
  bool prefixed_ = false;
  std::vector<RefPtr<CSSRule>> keyframes_;
  RefPtr<CSSRuleList> list_;
};

class CSSMarginRule final : public CSSDeclarationsRule {   // @top-left etc. inside @page
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSMarginRule(AtomicString name, RefPtr<CSSPropertyValueSet> p) : CSSDeclarationsRule(Type::Margin, std::move(p)), name_(std::move(name)) {}
  const AtomicString& name() const { return name_; }
  String cssText() const override;

 private:
  AtomicString name_;
};

class CSSPageRule final : public CSSGroupingRule {   // selectorText, style, margin rules
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSPageRule(RefPtr<const SelectorList> s, RefPtr<CSSPropertyValueSet> p, CSSDescriptors d)
      : CSSGroupingRule(Type::Page), selectors_(std::move(s)), properties_(std::move(p)), descriptors_(std::move(d)) {}
  String selectorText() const { return selectors_ ? selectors_->serialize() : String::emptyString(); }
  const SelectorList* selectors() const { return selectors_.get(); }
  void setSelectorText(const String&);   // invalid text leaves the selector unchanged (CSSOM §6.4.4)
  CSSPropertyValueSet& properties() const { return *properties_; }
  const CSSDescriptors& descriptors() const { return descriptors_; }   // size, page-orientation, marks, bleed
  void setDescriptors(CSSDescriptors d) { descriptors_ = std::move(d); }
  CSSStyleDeclaration* style();
  String cssText() const override;
  ~CSSPageRule() override;

 private:
  RefPtr<const SelectorList> selectors_;
  RefPtr<CSSPropertyValueSet> properties_;
  CSSDescriptors descriptors_;
  RefPtr<PropertySetCSSStyleDeclaration> style_;
};

class CSSNamespaceRule final : public CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSNamespaceRule(AtomicString prefix, AtomicString uri) : CSSRule(Type::Namespace), prefix_(std::move(prefix)), uri_(std::move(uri)) {}
  const AtomicString& prefix() const { return prefix_; }
  const AtomicString& namespaceURI() const { return uri_; }
  String cssText() const override;

 private:
  AtomicString prefix_, uri_;
};

// @counter-style, @property, @font-palette-values, @view-transition: a name plus descriptors.
class CSSDescriptorRule : public CSSRule {
  DEFINE_WRAPPERTYPEINFO_AS(CSSRule);

 public:
  const AtomicString& name() const { return name_; }
  const CSSDescriptors& descriptors() const { return descriptors_; }
  String cssText() const override;

 protected:
  CSSDescriptorRule(Type t, AtomicString name, CSSDescriptors d) : CSSRule(t), name_(std::move(name)), descriptors_(std::move(d)) {}
  AtomicString name_;
  CSSDescriptors descriptors_;
};

class CSSCounterStyleRule final : public CSSDescriptorRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSCounterStyleRule(AtomicString name, CSSDescriptors d) : CSSDescriptorRule(Type::CounterStyle, std::move(name), std::move(d)) {}
  // The IDL attributes (CSS Counter Styles 3 §6.1): each returns its descriptor's text, or "" when unset.
  String system() const { return descriptors_.text("system"); }
  String symbols() const { return descriptors_.text("symbols"); }
  String additiveSymbols() const { return descriptors_.text("additive-symbols"); }
  String negative() const { return descriptors_.text("negative"); }
  String prefix() const { return descriptors_.text("prefix"); }
  String suffix() const { return descriptors_.text("suffix"); }
  String range() const { return descriptors_.text("range"); }
  String pad() const { return descriptors_.text("pad"); }
  String speakAs() const { return descriptors_.text("speak-as"); }
  String fallback() const { return descriptors_.text("fallback"); }
};

class CSSPropertyRule final : public CSSDescriptorRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSPropertyRule(AtomicString name, CSSDescriptors d) : CSSDescriptorRule(Type::Property, std::move(name), std::move(d)) {}
  String syntax() const;                      // the syntax string's value ("<length>", "*")
  bool inherits() const;
  String initialValue() const;                // null when absent
};

class CSSFontPaletteValuesRule final : public CSSDescriptorRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSFontPaletteValuesRule(AtomicString name, CSSDescriptors d)
      : CSSDescriptorRule(Type::FontPaletteValues, std::move(name), std::move(d)) {}
  String fontFamily() const { return descriptors_.text("font-family"); }
  String basePalette() const { return descriptors_.text("base-palette"); }
  String overrideColors() const { return descriptors_.text("override-colors"); }
};

class CSSViewTransitionRule final : public CSSDescriptorRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSViewTransitionRule(CSSDescriptors d) : CSSDescriptorRule(Type::ViewTransition, AtomicString(), std::move(d)) {}
  String navigation() const { return descriptors_.text("navigation"); }
  std::vector<String> types() const;
};

class CSSFontFeatureValuesRule final : public CSSRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // @swash { name: 1; } and friends: one descriptor block per feature type.
  struct Block { AtomicString featureType; CSSDescriptors values; };
  CSSFontFeatureValuesRule(String familyList, std::vector<Block> blocks)
      : CSSRule(Type::FontFeatureValues), families_(std::move(familyList)), blocks_(std::move(blocks)) {}
  const String& fontFamily() const { return families_; }
  const std::vector<Block>& blocks() const { return blocks_; }
  String cssText() const override;

 private:
  String families_;
  std::vector<Block> blocks_;
};

class CSSPositionTryRule final : public CSSDeclarationsRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSPositionTryRule(AtomicString name, RefPtr<CSSPropertyValueSet> p)
      : CSSDeclarationsRule(Type::PositionTry, std::move(p)), name_(std::move(name)) {}
  const AtomicString& name() const { return name_; }   // <dashed-ident>
  String cssText() const override;

 private:
  AtomicString name_;
};

// Declarations that follow nested rules inside a style rule (CSS Nesting 1 §3.3).
class CSSNestedDeclarations final : public CSSDeclarationsRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CSSNestedDeclarations(RefPtr<CSSPropertyValueSet> p) : CSSDeclarationsRule(Type::NestedDeclarations, std::move(p)) {}
  String cssText() const override { return properties_->cssText(); }
};

// @function's local declarations (CSS Mixins 1 §2.3): local --custom properties in style, plus the
// `result` descriptor.
class CSSFunctionDeclarations final : public CSSDeclarationsRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSFunctionDeclarations(RefPtr<CSSPropertyValueSet> locals, CSSDescriptors d)
      : CSSDeclarationsRule(Type::FunctionDeclarations, std::move(locals)), descriptors_(std::move(d)) {}
  const CSSDescriptors& descriptors() const { return descriptors_; }   // `result`
  CSSDescriptors& mutableDescriptors() { return descriptors_; }       // the builder, while the block is open
  String result() const { return descriptors_.text("result"); }
  String cssText() const override;

 private:
  CSSDescriptors descriptors_;
};

// @function --name(<parameter>#?) [returns <css-type>]? { ... } (CSS Mixins 1, as shipped in Chrome 139).
class CSSFunctionRule final : public CSSGroupingRule {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Parameter { AtomicString name; String syntax /* "*" when untyped */; String defaultValue /* null if none */; };
  CSSFunctionRule(AtomicString name, std::vector<Parameter> params, String returnType)
      : CSSGroupingRule(Type::Function), name_(std::move(name)), params_(std::move(params)), returnType_(std::move(returnType)) {}
  const AtomicString& name() const { return name_; }
  const std::vector<Parameter>& parameters() const { return params_; }
  const String& returnType() const { return returnType_; }   // "*" when absent
  String cssText() const override;

 private:
  AtomicString name_;
  std::vector<Parameter> params_;
  String returnType_;
};

}  // namespace web::css
