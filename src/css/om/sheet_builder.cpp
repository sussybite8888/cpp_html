// The production ParserHandler: builds CSSOM rules from CSS Syntax 3 §5
// events, applying each at-rule's prelude grammar and the rule-order
// constraints (CSS Cascade 5 §2.1 @import, Namespaces 3 §3 @namespace, CSS
// Nesting 1 §3 nested rules and nested declarations).
#include <optional>

#include "base/string_utils.h"
#include "css/conditional/supports.h"
#include "css/om/descriptors.h"
#include "css/om/serialize.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/selectors/selector_parser.h"

namespace web::css {

namespace {

bool isIdent(const Token& t, std::string_view lower) { return t.type == TokenType::Ident && identEquals(t.value, lower); }
bool isDashed(const Token& t) { return t.type == TokenType::Ident && t.value.size() > 2 && t.value[0] == '-' && t.value[1] == '-'; }

// <url> or <string> at the cursor (an @import / @namespace target).
std::optional<String> consumeUrlOrString(TokenRange& r) {
  const Token& t = r.peek();
  if (t.type == TokenType::Url || t.type == TokenType::String) return String(r.consumeIncludingWhitespace().value);
  if (t.type == TokenType::Function && identEquals(t.value, "url")) {
    TokenRange args = r.consumeBlock().trimmed();
    r.consumeWhitespace();
    if (args.size() == 1 && args.peek().type == TokenType::String) return String(args.peek().value);
  }
  return std::nullopt;
}

// <layer-name> = <ident> [ '.' <ident> ]* (CSS Cascade 5 §6.4.2), no whitespace inside.
std::optional<AtomicString> consumeLayerName(TokenRange& r) {
  StringBuilder b;
  if (r.peek().type != TokenType::Ident) return std::nullopt;
  b.append(serializeIdentifier(r.consume().value));   // names are kept in their CSSOM (escaped) form
  while (r.peek().isDelim('.') && r.peek(1).type == TokenType::Ident) {
    r.consume();
    b.append(u'.');
    b.append(serializeIdentifier(r.consume().value));
  }
  return AtomicString(b.releaseString());
}

// True when a comma-separated selector list has an item that starts with a combinator (`> .a`, `+ b`, `~ c`).
bool hasLeadingCombinator(TokenRange r) {
  r = r.trimmed();
  bool itemStart = true;
  while (!r.atEnd()) {
    if (itemStart && (r.peek().isDelim('>') || r.peek().isDelim('+') || r.peek().isDelim('~'))) return true;
    itemStart = r.peek().type == TokenType::Comma;
    r.consumeComponentValue();
    r.consumeWhitespace();
  }
  return false;
}

class SheetBuilder final : public ParserHandler {
 public:
  enum class Kind : uint8_t { Root, Group, Style, Keyframes, Declarations, Descriptors, Page, FontFeatureValues, Function, Ignored };
  // Which declarations a Declarations block keeps: keyframes drop !important (Animations 1 §3.2), page margin rules
  // drop custom properties, @position-try keeps the anchor-positioning set without !important.
  enum class Filter : uint8_t { None, Keyframe, Margin, PositionTry };
  struct Frame {
    Kind kind;
    RefPtr<CSSRule> rule;                  // the rule being built (null for Root / Ignored)
    RefPtr<CSSPropertyValueSet> props;     // Declarations / Page: the block; Style: the rule's own block
    CSSDescriptors descriptors;            // Descriptors / Page
    std::vector<CSSFontFeatureValuesRule::Block> blocks;   // FontFeatureValues
    String atName;                         // Descriptors: which at-rule (lowercase)
    RefPtr<CSSPropertyValueSet> nestedDecls;   // Style / nested Group: current CSSNestedDeclarations target
    bool sawChildRule = false;
    bool inStyle = false;                  // a style rule encloses this frame (nested context)
    bool inFunction = false;               // an @function body: declarations become CSSFunctionDeclarations
    Filter filter = Filter::None;          // Declarations: which declarations the block accepts
    RefPtr<CSSFunctionDeclarations> fnDecls;   // Function / in-function Group: the open declarations rule
    bool prefixed = false;                 // @-webkit-keyframes
    bool isFeatureBlock = false;           // a Descriptors frame for @styleset { } etc. inside @font-feature-values
    String blockType;                      // ... which feature type
    RefPtr<const TokenizedText> initialTokens;   // @property: the initial-value tokens (kept alive for validation)
    TokenRange initialRange;
    // @font-feature-values: a block of an already seen type extends it (a repeated name replaces its value).
    void mergeBlock(const String& type, CSSDescriptors values) {
      for (auto& b : blocks)
        if (b.featureType == type) {
          for (CSSDescriptor& d : values.items) {
            bool found = false;
            for (CSSDescriptor& e : b.values.items)
              if (e.name == d.name) { e.value = d.value; found = true; }
            if (!found) b.values.items.push_back(d);
          }
          return;
        }
      blocks.push_back({AtomicString(type), std::move(values)});
    }
  };

  SheetBuilder(CSSStyleSheet* sheet, ParserContext ctx, bool allowImports, SheetBuildStats* stats)
      : sheet_(sheet), ctx_(std::move(ctx)), allowImports_(allowImports), stats_(stats) {
    frames_.push_back(Frame{.kind = Kind::Root});
  }
  // parseRuleText: a context frame without a rule; what attaches to it is collected instead.
  void pushContext(Kind kind, bool inStyle, bool inFunction = false) {
    frames_.push_back(Frame{.kind = kind, .inStyle = inStyle, .inFunction = inFunction});
    collectRoot_ = true;
  }
  void collectAtRoot() { collectRoot_ = true; }
  std::vector<RefPtr<CSSRule>> collected;

  AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool hasBlock, bool) override {
    Frame& parent = frames_.back();
    Frame f{.kind = Kind::Ignored, .atName = String(name).toLowerASCII(), .inStyle = parent.inStyle};
    AtRuleBlock mode = parent.kind == Kind::Ignored ? AtRuleBlock::Ignore : atRule(parent, f, prelude.trimmed(), hasBlock);
    if (mode == AtRuleBlock::Ignore && parent.kind != Kind::Ignored && f.atName != "charset") drop(prelude, name);
    if (mode == AtRuleBlock::Ignore) f.kind = Kind::Ignored;
    frames_.push_back(std::move(f));
    return mode;
  }

  void endAtRule() override {
    Frame f = std::move(frames_.back());
    frames_.pop_back();
    RefPtr<CSSRule> rule = finish(f);
    if (rule) attach(std::move(rule));
  }

  bool startQualifiedRule(TokenRange prelude, bool) override {
    Frame& parent = frames_.back();
    if (parent.kind == Kind::Keyframes) {
      auto offsets = CSSKeyframeRule::parseKeyText(prelude);
      if (!offsets) return drop(prelude, u"keyframe");
      auto props = CSSPropertyValueSet::create(ctx_.mode);
      frames_.push_back(Frame{.kind = Kind::Declarations, .rule = makeRef<CSSKeyframeRule>(std::move(*offsets), props), .props = props,
                              .filter = Filter::Keyframe});
      return true;
    }
    if (parent.kind != Kind::Root && parent.kind != Kind::Group && parent.kind != Kind::Style && parent.kind != Kind::Function)
      return drop(prelude, u"rule");
    bool nested = parent.inStyle || parent.kind == Kind::Style;
    // Directly in a @scope body a leading combinator is relative to the scoping root (`> .c` is `:scope > .c`); the
    // parser reads it as nested (`& > .c`), which RuleSet treats as :scope there.
    const bool writtenRelative = !nested && parent.kind == Kind::Group && parent.rule && parent.rule->type() == CSSRule::Type::Scope &&
                                 hasLeadingCombinator(prelude);
    SelectorParserContext sc{ctx_.mode, ctx_.namespaces, nested || writtenRelative, false, false, true};
    RefPtr<const SelectorList> selectors = parseSelectorList(prelude, sc);
    if (!selectors) return drop(prelude, u"selector");
    auto props = CSSPropertyValueSet::create(ctx_.mode);
    auto styleRule = CSSStyleRule::create(std::move(selectors), props);
    if (writtenRelative) styleRule->markWrittenRelative();
    frames_.push_back(Frame{.kind = Kind::Style, .rule = std::move(styleRule), .props = props, .inStyle = true});
    return true;
  }

  void endQualifiedRule() override {
    Frame f = std::move(frames_.back());
    frames_.pop_back();
    attach(std::move(f.rule));
  }

  void declaration(StringView name, TokenRange value, bool important, uint32_t) override {
    Frame& f = frames_.back();
    switch (f.kind) {
      case Kind::Style:
      case Kind::Group: {
        if (f.inFunction) return functionDeclaration(f, name, value, important);
        // CSS Cascade 6 §2.1: a top-level @scope body takes declarations too (they style the scoping root, as
        // :where(:scope) { ... }, through CSSNestedDeclarations); other group rules outside a style rule do not.
        if (f.kind == Kind::Group && !f.inStyle && !(f.rule && f.rule->type() == CSSRule::Type::Scope)) return dropDeclaration(name);
        std::vector<CSSPropertyValue> values;
        if (!parseProperty(name, value, important, values)) return dropDeclaration(name, value);
        if (stats_) ++stats_->declarations;
        if (f.sawChildRule || f.kind == Kind::Group) {   // CSS Nesting 1 §3.3: CSSNestedDeclarations
          if (!f.nestedDecls) {   // created by the first valid declaration after a child rule
            f.nestedDecls = CSSPropertyValueSet::create(ctx_.mode);
            static_cast<CSSGroupingRule*>(f.rule.get())->appendChild(makeRef<CSSNestedDeclarations>(f.nestedDecls));
          }
          f.nestedDecls->addParsed(std::move(values));
        } else {
          f.props->addParsed(std::move(values));
        }
        return;
      }
      case Kind::Declarations: {
        if (f.filter != Filter::None && important && f.filter != Filter::Margin) return dropDeclaration(name, value);
        bool custom = name.size() > 2 && name[0] == '-' && name[1] == '-';
        if (f.filter == Filter::Margin && custom) return dropDeclaration(name, value);
        if (f.filter == Filter::PositionTry) {
          PropertyId id = parsablePropertyId(name, ctx_.isUA());
          if (id == PropertyId::Invalid || !allowedInPositionTry(propertyName(id))) return dropDeclaration(name, value);
        }
        addProperty(*f.props, name, value, important);
        return;
      }
      case Kind::Page: {
        if (identEquals(name, "page-orientation")) {   // @page descriptor (Paged Media 3 §7.2 / Chrome)
          TokenRange v = value.trimmed();
          if (important || v.size() != 1 || v.peek().type != TokenType::Ident ||
              !(identEquals(v.peek().value, "upright") || identEquals(v.peek().value, "rotate-left") || identEquals(v.peek().value, "rotate-right")))
            return dropDeclaration(name, value);
          f.descriptors.set({AtomicString("page-orientation"), descriptorValue(String(v.peek().value).toLowerASCII()), false});
          return;
        }
        if (name.size() > 1 && name[0] == '-' && name[1] == '-') return dropDeclaration(name, value);   // not in @page
        addProperty(*f.props, name, value, important);
        return;
      }
      case Kind::Function: functionDeclaration(f, name, value, important); return;
      case Kind::Descriptors: addDescriptor(f, name, value, important); return;
      default: dropDeclaration(name); return;
    }
  }

 private:
  bool drop(TokenRange prelude, StringView what) {
    if (!stats_) return false;
    ++stats_->droppedRules;
    for (const Frame& f : frames_)
      if (f.rule && f.rule->type() == CSSRule::Type::Supports && !static_cast<CSSSupportsRule*>(f.rule.get())->matches()) {
        ++stats_->droppedInFalseSupports;
        break;
      }
    if (stats_->dropped.size() < 64) stats_->dropped.push_back(String(what) + ": " + prelude.trimmed().serialize());
    return false;
  }
  void dropDeclaration(StringView name, TokenRange value = TokenRange()) {
    if (!stats_) return;
    ++stats_->droppedDeclarations;
    if (stats_->dropped.size() < 64) stats_->dropped.push_back("declaration " + String(name) + ": " + value.trimmed().serialize());
  }

  bool parseProperty(StringView name, TokenRange value, bool important, std::vector<CSSPropertyValue>& values) {
    PropertyId id = parsablePropertyId(name, ctx_.isUA());
    if (id == PropertyId::Variable && name.size() <= 2) return false;   // `--` alone is not a custom property name
    return id != PropertyId::Invalid &&
           parseDeclarationValue(id, id == PropertyId::Variable ? AtomicString(name) : AtomicString(), value, important, ctx_, values);
  }

  void addProperty(CSSPropertyValueSet& set, StringView name, TokenRange value, bool important) {
    std::vector<CSSPropertyValue> values;
    if (!parseProperty(name, value, important, values)) return dropDeclaration(name, value);
    if (stats_) ++stats_->declarations;
    set.addParsed(std::move(values));
  }

  // The source text of a (non-empty) token range, as written.
  static String sourceText(TokenRange r) {
    RefPtr<const TokenizedText> text = TokenizedText::owning(r);
    return text ? String(text->sourceText(*r.begin(), *(r.end() - 1))) : r.serialize();
  }

  // The text of a descriptor, kept as tokens so a consumer can re-parse it with the descriptor's grammar.
  RefPtr<const CSSValue> descriptorValue(const String& text) {
    if (text.isEmpty()) return CSSStringValue::create(text);
    RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text.view());
    return CSSUnparsedValue::create(tokens, tokens->range(), false, ctx_.baseURL);
  }

  // CSS Mixins 1 §2.3: local custom properties and `result` go into a CSSFunctionDeclarations, which a following
  // child rule closes (the next declaration then opens a new one).
  void functionDeclaration(Frame& f, StringView name, TokenRange value, bool important) {
    bool custom = name.size() > 2 && name[0] == '-' && name[1] == '-';
    if (!custom && !identEquals(name, "result")) return dropDeclaration(name, value);
    if (important) return dropDeclaration(name, value);
    std::vector<CSSPropertyValue> values;
    if (custom && !parseProperty(name, value, false, values)) return dropDeclaration(name, value);
    if (!f.fnDecls) {
      f.fnDecls = makeRef<CSSFunctionDeclarations>(CSSPropertyValueSet::create(ctx_.mode), CSSDescriptors());
      static_cast<CSSGroupingRule*>(f.rule.get())->appendChild(f.fnDecls);
    }
    if (stats_) ++stats_->declarations;
    if (custom) {
      f.fnDecls->properties().addParsed(std::move(values));
    } else {
      TokenRange v = value.trimmed();
      f.fnDecls->mutableDescriptors().set({AtomicString("result"), CSSUnparsedValue::create(TokenizedText::owning(v), v, containsSubstitutionFunction(v), ctx_.baseURL), false});
    }
  }

  void addDescriptor(Frame& f, StringView name, TokenRange value, bool important) {
    const std::string at = f.atName.toUtf8();
    if (at == "property") return addPropertyDescriptor(f, name, value, important);
    String text;
    AtomicString stored;
    if (f.isFeatureBlock) {   // @font-feature-values blocks: `<ident>: <integer>+`, names are case-sensitive
      auto values = important ? std::nullopt : normalizeFeatureValues(f.blockType.toUtf8(), value);
      if (!values) return dropDeclaration(name, value);
      text = *values;
      stored = AtomicString(name);
    } else {
      auto d = normalizeDescriptor(at, name, value, important, ctx_);
      if (!d) return dropDeclaration(name, value);
      text = d->text;
      stored = d->name;
    }
    if (stats_) ++stats_->declarations;
    if (f.isFeatureBlock) {   // a repeated name replaces the earlier value where it stood
      for (CSSDescriptor& existing : f.descriptors.items)
        if (existing.name == stored) {
          existing.value = descriptorValue(text);
          return;
        }
      f.descriptors.items.push_back({stored, descriptorValue(text), false});
      return;
    }
    f.descriptors.set({stored, descriptorValue(text), false});
  }

  // @property descriptors (Properties and Values 1 §2): syntax (a string), inherits, initial-value (any tokens).
  void addPropertyDescriptor(Frame& f, StringView name, TokenRange value, bool important) {
    TokenRange v = value.trimmed();
    String n = String(name).toLowerASCII();
    if (important) return dropDeclaration(name, value);
    if (n == "syntax") {
      if (v.size() != 1 || v.peek().type != TokenType::String) return dropDeclaration(name, value);
      f.descriptors.set({AtomicString("syntax"), CSSStringValue::create(String(v.peek().value)), false});
    } else if (n == "inherits") {
      if (v.size() != 1 || v.peek().type != TokenType::Ident || !(identEquals(v.peek().value, "true") || identEquals(v.peek().value, "false")))
        return dropDeclaration(name, value);
      f.descriptors.set({AtomicString("inherits"), descriptorValue(String(v.peek().value).toLowerASCII()), false});
    } else if (n == "initial-value") {
      String source = v.atEnd() ? String() : sourceText(v);
      f.descriptors.set({AtomicString("initial-value"), descriptorValue(source), false});
      f.initialTokens = TokenizedText::owning(v);
      f.initialRange = v;
    } else {
      return dropDeclaration(name, value);
    }
    if (stats_) ++stats_->declarations;
  }

  void attach(RefPtr<CSSRule> rule) {
    Frame& parent = frames_.back();
    if (stats_) ++stats_->rules;
    if (collectRoot_ && (parent.kind == Kind::Root || !parent.rule)) {
      collected.push_back(std::move(rule));
      return;
    }
    switch (parent.kind) {
      case Kind::Root:
        if (rule->type() != CSSRule::Type::Import && rule->type() != CSSRule::Type::LayerStatement) {
          seenOther_ = true;
          if (rule->type() != CSSRule::Type::Namespace) seenNonNamespace_ = true;
        }
        if (sheet_) sheet_->appendParsedRule(std::move(rule));
        return;
      case Kind::Keyframes:
        static_cast<CSSKeyframesRule*>(parent.rule.get())->appendKeyframe(RefPtr<CSSKeyframeRule>(static_cast<CSSKeyframeRule*>(rule.get())));
        return;
      case Kind::Style:
      case Kind::Group:
      case Kind::Page:
      case Kind::Function:
        static_cast<CSSGroupingRule*>(parent.rule.get())->appendChild(std::move(rule));
        parent.sawChildRule = true;
        parent.nestedDecls = nullptr;
        parent.fnDecls = nullptr;
        return;
      default: return;
    }
  }

  // Builds descriptor-based rules once their block is complete; validates @property (CSS Properties and Values 1 §2.1).
  RefPtr<CSSRule> finish(Frame& f) {
    switch (f.kind) {
      case Kind::Ignored: return nullptr;
      case Kind::FontFeatureValues: return finishFeatureValues(f);
      case Kind::Descriptors: {
        if (f.isFeatureBlock) {
          if (!f.descriptors.items.empty() && !frames_.empty() && frames_.back().kind == Kind::FontFeatureValues)
            frames_.back().mergeBlock(f.blockType, std::move(f.descriptors));
          return nullptr;
        }
        f.descriptors.sortBy(descriptorOrder(f.atName.toUtf8()));
        if (f.atName == "font-face") return makeRef<CSSFontFaceRule>(std::move(f.descriptors));
        if (f.atName == "view-transition") return makeRef<CSSViewTransitionRule>(std::move(f.descriptors));
        AtomicString name = static_cast<CSSDescriptorRule*>(f.rule.get())->name();
        if (f.atName == "counter-style") return makeRef<CSSCounterStyleRule>(name, std::move(f.descriptors));
        if (f.atName == "font-palette-values") return makeRef<CSSFontPaletteValuesRule>(name, std::move(f.descriptors));
        if (f.atName == "property") return finishProperty(f, name);
        return nullptr;
      }
      case Kind::Page:
        static_cast<CSSPageRule*>(f.rule.get())->setDescriptors(std::move(f.descriptors));
        return f.rule;
      default: return f.rule;
    }
  }

  RefPtr<CSSRule> finishProperty(Frame& f, const AtomicString& name) {
    const CSSValue* syntax = f.descriptors.find("syntax");
    const CSSValue* inherits = f.descriptors.find("inherits");
    bool ok = syntax && inherits && syntax->kind() == CSSValue::Kind::String;
    String syntaxText = ok ? syntax->to<CSSStringValue>().value() : String();
    ok = ok && validPropertySyntax(syntaxText.view());
    if (ok) {
      bool universal = syntaxText.toUtf8().find_first_not_of(" \t\n\r\f") != std::string::npos && syntaxText.toUtf8().find_first_not_of(" \t\n\r\f") == syntaxText.toUtf8().find_last_not_of(" \t\n\r\f") && syntaxText.contains(u'*');
      const CSSValue* initial = f.descriptors.find("initial-value");
      if (initial && f.initialRange.atEnd() && !universal) ok = false;
      else if (!universal) ok = initial && validPropertyInitialValue(syntaxText.view(), f.initialRange, ctx_);
      else if (initial && f.initialRange.atEnd()) {   // `initial-value:` with nothing is as if absent
        auto& items = f.descriptors.items;
        for (size_t i = 0; i < items.size(); ++i)
          if (items[i].name == "initial-value") { items.erase(items.begin() + i); break; }
      }
    }
    if (!ok) {
      if (stats_) ++stats_->droppedRules;
      return nullptr;
    }
    f.descriptors.sortBy(descriptorOrder("property"));
    return makeRef<CSSPropertyRule>(name, std::move(f.descriptors));
  }

  RefPtr<CSSRule> finishFeatureValues(Frame& f) {
    static const char* const kOrder[] = {"annotation", "ornaments", "stylistic", "swash", "character-variant", "styleset"};
    std::vector<CSSFontFeatureValuesRule::Block> sorted;
    for (const char* t : kOrder)
      for (auto& b : f.blocks)
        if (b.featureType == t && !b.values.items.empty()) sorted.push_back(b);
    return makeRef<CSSFontFeatureValuesRule>(static_cast<CSSFontFeatureValuesRule*>(f.rule.get())->fontFamily(), std::move(sorted));
  }

  // Applies the at-rule's prelude grammar; fills `f` (kind, rule) and returns how to consume the block.
  AtRuleBlock atRule(Frame& parent, Frame& f, TokenRange p, bool hasBlock) {
    const String& n = f.atName;
    bool inStyle = parent.inStyle || parent.kind == Kind::Style;
    bool inFunction = parent.inFunction || parent.kind == Kind::Function;
    bool groupContext = parent.kind == Kind::Root || parent.kind == Kind::Group || parent.kind == Kind::Style || parent.kind == Kind::Function;
    // The conditional group rules may appear anywhere rules do; everything else needs a rule list that is neither
    // a style rule nor a function body (CSS Nesting 1 §3.2, CSS Mixins 1 §2.3).
    bool plainContext = !inStyle && !inFunction && (parent.kind == Kind::Root || parent.kind == Kind::Group);
    auto group = [&](RefPtr<CSSRule> rule, bool takesDeclarations = false) {
      if (!hasBlock || !groupContext || !rule) return AtRuleBlock::Ignore;
      f.kind = Kind::Group;
      f.rule = std::move(rule);
      f.inStyle = inStyle;
      f.inFunction = inFunction;
      return inStyle || inFunction || takesDeclarations ? AtRuleBlock::StyleBlock : AtRuleBlock::RuleList;
    };
    // The body of an enclosing top-level @scope: relative selectors (a leading combinator) are scoped to its root.
    const bool inScope = parent.kind == Kind::Group && parent.rule && parent.rule->type() == CSSRule::Type::Scope;
    auto descriptors = [&](RefPtr<CSSRule> placeholder) {
      if (!hasBlock || !(plainContext || parent.kind == Kind::FontFeatureValues)) return AtRuleBlock::Ignore;
      f.kind = Kind::Descriptors;
      f.rule = std::move(placeholder);
      return AtRuleBlock::DeclarationList;
    };
    if (parent.kind == Kind::FontFeatureValues) {   // @swash { ... } etc. (CSS Fonts 4 §6.9.1; Chrome has no @historical-forms)
      static const char* const kTypes[] = {"stylistic", "styleset", "character-variant", "swash", "ornaments", "annotation"};
      for (const char* t : kTypes)
        if (n == t && p.atEnd()) {
          AtRuleBlock mode = descriptors(nullptr);
          if (mode != AtRuleBlock::Ignore) f.isFeatureBlock = true, f.blockType = n;
          return mode;
        }
      return AtRuleBlock::Ignore;
    }
    if (parent.kind == Kind::Page) {   // margin rules (CSS Paged Media 3 §5.1)
      static const char* const kMargins[] = {"top-left-corner", "top-left", "top-center", "top-right", "top-right-corner",
          "bottom-left-corner", "bottom-left", "bottom-center", "bottom-right", "bottom-right-corner", "left-top",
          "left-middle", "left-bottom", "right-top", "right-middle", "right-bottom"};
      for (const char* m : kMargins)
        if (n == m && p.atEnd() && hasBlock) {
          f.kind = Kind::Declarations;
          f.filter = Filter::Margin;
          f.props = CSSPropertyValueSet::create(ctx_.mode);
          f.rule = makeRef<CSSMarginRule>(AtomicString(n), f.props);
          return AtRuleBlock::DeclarationList;
        }
      return AtRuleBlock::Ignore;
    }
    if (n == "media") return group(makeRef<CSSMediaRule>(MediaQuerySet::parse(p, ctx_)));
    if (n == "supports") {
      auto matches = parseSupportsCondition(p, ctx_);
      return matches ? group(makeRef<CSSSupportsRule>(p.serialize(), *matches)) : AtRuleBlock::Ignore;
    }
    if (n == "container") {
      auto q = ContainerQuery::parse(p, ctx_);
      return q ? group(makeRef<CSSContainerRule>(std::move(q))) : AtRuleBlock::Ignore;
    }
    if (n == "starting-style") return p.atEnd() ? group(makeRef<CSSStartingStyleRule>()) : AtRuleBlock::Ignore;
    if (n == "scope") return group(scopeRule(p, inStyle, inScope), true);
    if (n == "layer") {
      if (hasBlock) {
        AtomicString name = AtomicString::empty();
        if (!p.atEnd()) {
          auto layer = consumeLayerName(p);
          if (!layer || !p.trimmed().atEnd()) return AtRuleBlock::Ignore;
          name = *layer;
        }
        return group(makeRef<CSSLayerBlockRule>(name));
      }
      std::vector<AtomicString> names;
      while (!p.atEnd()) {
        auto layer = consumeLayerName(p);
        p.consumeWhitespace();
        if (!layer || (!p.atEnd() && p.consumeIncludingWhitespace().type != TokenType::Comma)) return AtRuleBlock::Ignore;
        names.push_back(*layer);
      }
      if (names.empty() || !groupContext || inStyle || inFunction) return AtRuleBlock::Ignore;   // not inside a style rule
      f.kind = Kind::Group;   // finished as-is by endAtRule
      f.rule = makeRef<CSSLayerStatementRule>(std::move(names));
      return AtRuleBlock::Statement;
    }
    if (n == "view-transition" && inStyle && !inFunction && hasBlock && p.atEnd()) {   // Blink also keeps it nested
      f.kind = Kind::Descriptors;
      return AtRuleBlock::DeclarationList;
    }
    if (!plainContext) return AtRuleBlock::Ignore;   // the rest need a plain rule list
    if (n == "charset") return AtRuleBlock::Ignore;   // CSS Syntax §8.3: only an encoding hint
    bool atRoot = parent.kind == Kind::Root;
    if (n == "import") return hasBlock || !atRoot || !allowImports_ || seenOther_ ? AtRuleBlock::Ignore : importRule(f, p);
    if (n == "namespace") {
      if (hasBlock || !atRoot || seenNonNamespace_) return AtRuleBlock::Ignore;
      AtomicString prefix = AtomicString::empty();
      if (p.peek().type == TokenType::Ident) prefix = AtomicString(p.consumeIncludingWhitespace().value);
      auto uri = consumeUrlOrString(p);
      if (!uri || !p.atEnd()) return AtRuleBlock::Ignore;
      if (sheet_) sheet_->mutableNamespaces().add(prefix, AtomicString(*uri));
      f.kind = Kind::Group;
      f.rule = makeRef<CSSNamespaceRule>(prefix, AtomicString(*uri));
      return AtRuleBlock::Statement;
    }
    if (n == "font-face") return p.atEnd() ? descriptors(nullptr) : AtRuleBlock::Ignore;
    if (n == "view-transition") return p.atEnd() ? descriptors(nullptr) : AtRuleBlock::Ignore;
    if (n == "counter-style" || n == "property" || n == "font-palette-values") {
      const Token& t = p.peek();
      bool ok = p.size() == 1 && t.type == TokenType::Ident && (n == "counter-style" ? validCounterStyleRuleName(t.value) : isDashed(t));
      return ok ? descriptors(makeRef<CSSCounterStyleRule>(AtomicString(t.value), CSSDescriptors())) : AtRuleBlock::Ignore;
    }
    if (n == "keyframes" || n == "-webkit-keyframes") {
      const Token& t = p.peek();
      if (!hasBlock || p.size() != 1 || (t.type != TokenType::String && t.type != TokenType::Ident) ||
          !validKeyframesName(t.value, t.type == TokenType::String))
        return AtRuleBlock::Ignore;
      f.kind = Kind::Keyframes;
      f.rule = makeRef<CSSKeyframesRule>(AtomicString(t.value), n == "-webkit-keyframes");
      return AtRuleBlock::KeyframeList;
    }
    if (n == "page") {
      RefPtr<const SelectorList> selectors = p.atEnd() ? nullptr : parsePageSelectors(p);
      // Chrome takes a single page selector (`@page :left, :right` is dropped).
      if (!hasBlock || (!p.atEnd() && (!selectors || selectors->size() != 1 || !isChromePageSelector(selectors->serialize())))) return AtRuleBlock::Ignore;
      f.kind = Kind::Page;
      f.props = CSSPropertyValueSet::create(ctx_.mode);
      f.rule = makeRef<CSSPageRule>(selectors, f.props, CSSDescriptors());
      return AtRuleBlock::DeclarationList;
    }
    if (n == "position-try") {
      if (!hasBlock || p.size() != 1 || !isDashed(p.peek())) return AtRuleBlock::Ignore;
      f.kind = Kind::Declarations;
      f.filter = Filter::PositionTry;
      f.props = CSSPropertyValueSet::create(ctx_.mode);
      f.rule = makeRef<CSSPositionTryRule>(AtomicString(p.peek().value), f.props);
      return AtRuleBlock::DeclarationList;
    }
    if (n == "font-feature-values") {
      String families = hasBlock ? normalizeFontFamilyList(p) : String();
      if (families.isEmpty()) return AtRuleBlock::Ignore;
      f.kind = Kind::FontFeatureValues;
      f.rule = makeRef<CSSFontFeatureValuesRule>(families, std::vector<CSSFontFeatureValuesRule::Block>());
      return AtRuleBlock::RuleList;
    }
    if (n == "function") return hasBlock ? functionRule(f, p) : AtRuleBlock::Ignore;
    return AtRuleBlock::Ignore;
  }

  // @import <url> [ layer | layer(<layer-name>) ]? [ supports( <supports-condition> | <declaration> ) ]? <media-query-list>?
  AtRuleBlock importRule(Frame& f, TokenRange p) {
    auto href = consumeUrlOrString(p);
    if (!href) return AtRuleBlock::Ignore;
    std::optional<AtomicString> layer;
    if (isIdent(p.peek(), "layer")) {
      p.consumeIncludingWhitespace();
      layer = AtomicString::empty();
    } else if (p.peek().type == TokenType::Function && identEquals(p.peek().value, "layer")) {
      TokenRange args = p.consumeBlock().trimmed();
      p.consumeWhitespace();
      layer = consumeLayerName(args);
      if (!layer || !args.atEnd()) return AtRuleBlock::Ignore;
    }
    String supports;
    if (p.peek().type == TokenType::Function && identEquals(p.peek().value, "supports")) {
      TokenRange args = p.consumeBlock().trimmed();
      p.consumeWhitespace();
      if (args.atEnd()) return AtRuleBlock::Ignore;   // supports() needs a condition
      supports = args.serialize();
    }
    f.kind = Kind::Group;
    f.rule = makeRef<CSSImportRule>(*href, MediaQuerySet::parse(p, ctx_), layer, supports);
    return AtRuleBlock::Statement;
  }

  // @scope [(<scope-start>)]? [to (<scope-end>)]? (CSS Cascade 6 §2.1).
  RefPtr<CSSRule> scopeRule(TokenRange p, bool nested, bool inScope) {
    // Inside a style rule the scope selectors are relative to it: `@scope (.b)` serializes as `@scope (& .b)`. Inside an
    // outer @scope (outside style rules) only a selector with a leading combinator is relative, to the outer root:
    // Chrome reads `@scope (.s) { @scope (> .r) {} }` as `:scope > .r`.
    // <scope-end> is relative to the scope's own root, so a leading combinator is always allowed there.
    bool startRelative = false, endRelative = false;
    auto selectors = [&](TokenRange block, bool isEnd) {
      const bool leading = (inScope || isEnd) && hasLeadingCombinator(block);
      (isEnd ? endRelative : startRelative) = leading;
      SelectorParserContext sc{ctx_.mode, ctx_.namespaces, nested || leading, false, false, false};
      return parseSelectorList(block, sc);
    };
    RefPtr<const SelectorList> start, end;
    if (p.peek().type == TokenType::LeftParen) {
      if (!(start = selectors(p.consumeBlock(), false))) return nullptr;
      p.consumeWhitespace();
    }
    if (isIdent(p.peek(), "to")) {
      p.consumeIncludingWhitespace();
      if (p.peek().type != TokenType::LeftParen) return nullptr;
      if (!(end = selectors(p.consumeBlock(), true))) return nullptr;
      p.consumeWhitespace();
    }
    if (!p.atEnd()) return nullptr;
    auto rule = makeRef<CSSScopeRule>(std::move(start), std::move(end));
    rule->markWrittenRelative(startRelative && !nested, endRelative && !nested);
    return rule;
  }

  // @function <dashed-function> [<function-parameter>#]? ) [returns <css-type>]? (CSS Mixins 1 §2.1).
  AtRuleBlock functionRule(Frame& f, TokenRange p) {
    const Token& fn = p.peek();
    if (fn.type != TokenType::Function || fn.value.empty()) return AtRuleBlock::Ignore;
    AtomicString name(fn.value);
    TokenRange args = p.consumeBlock();
    p.consumeWhitespace();
    std::vector<CSSFunctionRule::Parameter> params;
    while (!args.trimmed().atEnd()) {
      args.consumeWhitespace();
      const Token& pn = args.consumeIncludingWhitespace();
      if (!isDashed(pn)) return AtRuleBlock::Ignore;
      CSSFunctionRule::Parameter param{AtomicString(pn.value), String("*"), String()};
      const Token* typeStart = args.begin();
      while (!args.atEnd() && args.peek().type != TokenType::Colon && args.peek().type != TokenType::Comma) args.consumeComponentValue();
      TokenRange type = TokenRange(args.base(), typeStart, args.begin()).trimmed();
      if (type.size() > 0 && type.peek().type == TokenType::Function && identEquals(type.peek().value, "type")) {
        TokenRange whole = type;   // type(<syntax>) serializes as the bare syntax
        TokenRange inner = whole.consumeBlock().trimmed();
        whole.consumeWhitespace();
        if (whole.atEnd()) type = inner;
      }
      if (!type.atEnd()) param.syntax = type.serialize();
      if (args.peek().type == TokenType::Colon) {
        args.consume();
        const Token* valueStart = args.begin();
        while (!args.atEnd() && args.peek().type != TokenType::Comma) args.consumeComponentValue();
        param.defaultValue = TokenRange(args.base(), valueStart, args.begin()).trimmed().serialize();
      }
      if (!args.atEnd()) args.consume();   // ','
      params.push_back(std::move(param));
    }
    String returns("*");
    if (isIdent(p.peek(), "returns")) {
      p.consumeIncludingWhitespace();
      if (p.atEnd()) return AtRuleBlock::Ignore;
      returns = p.serialize();
    } else if (!p.atEnd()) {
      return AtRuleBlock::Ignore;
    }
    f.kind = Kind::Function;
    f.inFunction = true;
    f.rule = makeRef<CSSFunctionRule>(name, std::move(params), returns);
    return AtRuleBlock::StyleBlock;
  }

 private:
  bool collectRoot_ = false;
  CSSStyleSheet* sheet_;
  ParserContext ctx_;
  bool allowImports_;
  SheetBuildStats* stats_;
  std::vector<Frame> frames_;
  bool seenOther_ = false, seenNonNamespace_ = false;
};

}  // namespace

void buildStyleSheet(CSSStyleSheet& sheet, StringView text, bool allowImports, SheetBuildStats* stats) {
  if (text.empty()) return;
  ParserContext ctx = sheet.parserContext();
  ctx.namespaces = &sheet.namespaces();
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text);
  SheetBuilder builder(&sheet, ctx, allowImports, stats);
  parseStylesheet(*tokens, builder);
}

// CSSOM §6.4.1 "parse a CSS rule" in the context of `parent`.
RefPtr<CSSRule> parseRuleText(const String& text, CSSStyleSheet* sheet, CSSRule* parent, ExceptionState& es) {
  ParserContext ctx = sheet ? sheet->parserContext() : ParserContext();
  if (sheet) ctx.namespaces = &sheet->namespaces();
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text.view());
  // @import and @namespace parse but can only live at the top level of a sheet: inside a rule that is a
  // HierarchyRequestError, not a SyntaxError (CSSOM "insert a CSS rule" step 7; Chrome agrees).
  if (parent) {
    TokenRange probe = tokens->range();
    probe.consumeWhitespace();
    if (probe.peek().type == TokenType::AtKeyword && (identEquals(probe.peek().value, "import") || identEquals(probe.peek().value, "namespace"))) {
      SheetBuilder rootBuilder(nullptr, ctx, true, nullptr);
      rootBuilder.collectAtRoot();
      bool parsed = parseSingleRule(tokens->range(), rootBuilder) && rootBuilder.collected.size() == 1;
      es.throwDOMException(parsed ? DOMExceptionCode::HierarchyRequestError : DOMExceptionCode::SyntaxError,
                           parsed ? "This rule cannot be inserted here." : "Failed to parse the rule.");
      return nullptr;
    }
  }
  SheetBuilder builder(sheet, ctx, true, nullptr);
  builder.collectAtRoot();
  bool inStyle = false, inFunction = false;
  for (CSSRule* r = parent; r; r = r->parentRule()) {
    inStyle |= r->type() == CSSRule::Type::Style;
    inFunction |= r->type() == CSSRule::Type::Function;
  }
  if (parent) {
    using K = SheetBuilder::Kind;
    CSSRule::Type t = parent->type();
    K kind = t == CSSRule::Type::Keyframes ? K::Keyframes : t == CSSRule::Type::Style ? K::Style : t == CSSRule::Type::Page ? K::Page : K::Group;
    // Chrome parses the rule of an inserted @media inside @function without the function-body context (its
    // `result:` is dropped); only a style rule can be inserted into the function itself.
    builder.pushContext(kind, inStyle, false);
  }
  RefPtr<CSSRule> rule;
  if (parseSingleRule(tokens->range(), builder) && builder.collected.size() == 1) rule = builder.collected[0];
  // Inside a style rule the text may also be declarations (CSS Nesting 1 §3.3: a CSSNestedDeclarations rule).
  if (!rule && inStyle && parent && parent->type() != CSSRule::Type::Keyframes) {
    RefPtr<CSSPropertyValueSet> declarations = CSSPropertyValueSet::parseDeclarations(text.view(), ctx);
    if (declarations->size() > 0) rule = makeRef<CSSNestedDeclarations>(declarations);
  }
  if (!rule) es.throwDOMException(DOMExceptionCode::SyntaxError, "Failed to parse the rule.");
  return rule;
}

}  // namespace web::css
