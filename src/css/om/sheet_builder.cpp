// The production ParserHandler: builds CSSOM rules from CSS Syntax 3 §5
// events, applying each at-rule's prelude grammar and the rule-order
// constraints (CSS Cascade 5 §2.1 @import, Namespaces 3 §3 @namespace, CSS
// Nesting 1 §3 nested rules and nested declarations).
#include <optional>

#include "base/string_utils.h"
#include "css/conditional/supports.h"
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
  b.append(r.consume().value);
  while (r.peek().isDelim('.') && r.peek(1).type == TokenType::Ident) {
    r.consume();
    b.append(u'.');
    b.append(r.consume().value);
  }
  return AtomicString(b.releaseString());
}

class SheetBuilder final : public ParserHandler {
 public:
  enum class Kind : uint8_t { Root, Group, Style, Keyframes, Declarations, Descriptors, Page, FontFeatureValues, Function, Ignored };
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
  };

  SheetBuilder(CSSStyleSheet* sheet, ParserContext ctx, bool allowImports, SheetBuildStats* stats)
      : sheet_(sheet), ctx_(std::move(ctx)), allowImports_(allowImports), stats_(stats) {
    frames_.push_back(Frame{Kind::Root, nullptr, nullptr, {}, {}, {}, nullptr, false, false});
  }
  // parseRuleText: a context frame without a rule; what attaches to it is collected instead.
  void pushContext(Kind kind, bool inStyle) {
    frames_.push_back(Frame{kind, nullptr, nullptr, {}, {}, {}, nullptr, false, inStyle});
    collectRoot_ = true;
  }
  void collectAtRoot() { collectRoot_ = true; }
  std::vector<RefPtr<CSSRule>> collected;

  AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool hasBlock, bool) override {
    Frame& parent = frames_.back();
    Frame f{Kind::Ignored, nullptr, nullptr, {}, {}, String(name).toLowerASCII(), nullptr, false, parent.inStyle};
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
      frames_.push_back(Frame{Kind::Declarations, makeRef<CSSKeyframeRule>(std::move(*offsets), props), props, {}, {}, {}, nullptr, false, false});
      return true;
    }
    if (parent.kind != Kind::Root && parent.kind != Kind::Group && parent.kind != Kind::Style) return drop(prelude, u"rule");
    bool nested = parent.inStyle || parent.kind == Kind::Style;
    SelectorParserContext sc{ctx_.mode, ctx_.namespaces, nested, false, false, true};
    RefPtr<const SelectorList> selectors = parseSelectorList(prelude, sc);
    if (!selectors) return drop(prelude, u"selector");
    auto props = CSSPropertyValueSet::create(ctx_.mode);
    frames_.push_back(Frame{Kind::Style, CSSStyleRule::create(std::move(selectors), props), props, {}, {}, {}, nullptr, false, true});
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
      case Kind::Group:
        if (f.kind == Kind::Group && !f.inStyle) return dropDeclaration(name);
        if (f.sawChildRule || f.kind == Kind::Group) {   // CSS Nesting 1 §3.3: CSSNestedDeclarations
          if (!f.nestedDecls) {
            f.nestedDecls = CSSPropertyValueSet::create(ctx_.mode);
            static_cast<CSSGroupingRule*>(f.rule.get())->appendChild(makeRef<CSSNestedDeclarations>(f.nestedDecls));
          }
          addProperty(*f.nestedDecls, name, value, important);
        } else {
          addProperty(*f.props, name, value, important);
        }
        return;
      case Kind::Declarations: addProperty(*f.props, name, value, important); return;
      case Kind::Page:
        if (parsablePropertyId(name, ctx_.isUA()) != PropertyId::Invalid) {
          addProperty(*f.props, name, value, important);
          return;
        }
        [[fallthrough]];
      case Kind::Function:   // CSS Mixins 1 §2.3: local custom properties, then the result descriptor
        if (name.size() > 2 && name[0] == '-' && name[1] == '-') {
          if (!f.props) f.props = CSSPropertyValueSet::create(ctx_.mode);
          addProperty(*f.props, name, value, important);
          return;
        }
        if (!identEquals(name, "result")) return dropDeclaration(name, value);
        addDescriptor(f, name, value, important);
        return;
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

  void addProperty(CSSPropertyValueSet& set, StringView name, TokenRange value, bool important) {
    PropertyId id = parsablePropertyId(name, ctx_.isUA());
    std::vector<CSSPropertyValue> values;
    if (id == PropertyId::Invalid ||
        !parseDeclarationValue(id, id == PropertyId::Variable ? AtomicString(name) : AtomicString(), value, important, ctx_, values))
      return dropDeclaration(name, value);
    if (stats_) ++stats_->declarations;
    set.addParsed(std::move(values));
  }

  void addDescriptor(Frame& f, StringView name, TokenRange value, bool important) {
    TokenRange v = value.trimmed();
    RefPtr<const CSSValue> parsed;
    if (v.size() == 1 && v.peek().type == TokenType::String) parsed = CSSStringValue::create(String(v.peek().value));
    else parsed = CSSUnparsedValue::create(TokenizedText::owning(v), v, containsSubstitutionFunction(v), ctx_.baseURL);
    bool dashed = name.size() > 2 && name[0] == '-' && name[1] == '-';
    AtomicString n = dashed ? AtomicString(name) : AtomicString(String(name).toLowerASCII());
    for (CSSDescriptor& d : f.descriptors.items)
      if (d.name == n) {
        d = {n, parsed, important};
        return;
      }
    if (stats_) ++stats_->declarations;
    f.descriptors.items.push_back({n, std::move(parsed), important});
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
        return;
      default: return;
    }
  }

  // Builds descriptor-based rules once their block is complete; validates @property (CSS Properties and Values 1 §3).
  RefPtr<CSSRule> finish(Frame& f) {
    switch (f.kind) {
      case Kind::Ignored: return nullptr;
      case Kind::FontFeatureValues:
        return makeRef<CSSFontFeatureValuesRule>(static_cast<CSSFontFeatureValuesRule*>(f.rule.get())->fontFamily(), std::move(f.blocks));
      case Kind::Descriptors: {
        if (!frames_.empty() && frames_.back().kind == Kind::FontFeatureValues) {
          frames_.back().blocks.push_back({AtomicString(f.atName), std::move(f.descriptors)});
          return nullptr;
        }
        if (f.atName == "font-face") return makeRef<CSSFontFaceRule>(std::move(f.descriptors));
        if (f.atName == "view-transition") return makeRef<CSSViewTransitionRule>(std::move(f.descriptors));
        AtomicString name = static_cast<CSSDescriptorRule*>(f.rule.get())->name();
        if (f.atName == "counter-style") return makeRef<CSSCounterStyleRule>(name, std::move(f.descriptors));
        if (f.atName == "font-palette-values") return makeRef<CSSFontPaletteValuesRule>(name, std::move(f.descriptors));
        if (f.atName == "property") {
          const CSSValue* syntax = f.descriptors.find("syntax");
          bool universal = syntax && syntax->kind() == CSSValue::Kind::String && syntax->to<CSSStringValue>().value() == "*";
          if (!syntax || !f.descriptors.find("inherits") || (!universal && !f.descriptors.find("initial-value"))) {
            if (stats_) ++stats_->droppedRules;
            return nullptr;
          }
          return makeRef<CSSPropertyRule>(name, std::move(f.descriptors));
        }
        return nullptr;
      }
      case Kind::Function:
        if (f.props || !f.descriptors.items.empty()) {
          if (!f.props) f.props = CSSPropertyValueSet::create(ctx_.mode);
          static_cast<CSSGroupingRule*>(f.rule.get())->appendChild(makeRef<CSSFunctionDeclarations>(f.props, std::move(f.descriptors)));
        }
        return f.rule;
      case Kind::Page:
        static_cast<CSSPageRule*>(f.rule.get())->setDescriptors(std::move(f.descriptors));
        return f.rule;
      default: return f.rule;
    }
  }

  // Applies the at-rule's prelude grammar; fills `f` (kind, rule) and returns how to consume the block.
  AtRuleBlock atRule(Frame& parent, Frame& f, TokenRange p, bool hasBlock) {
    const String& n = f.atName;
    bool inStyle = parent.inStyle || parent.kind == Kind::Style;
    bool groupContext = parent.kind == Kind::Root || parent.kind == Kind::Group || parent.kind == Kind::Style;
    auto group = [&](RefPtr<CSSRule> rule) {
      if (!hasBlock || !groupContext || !rule) return AtRuleBlock::Ignore;
      f.kind = Kind::Group;
      f.rule = std::move(rule);
      f.inStyle = inStyle;
      return inStyle ? AtRuleBlock::StyleBlock : AtRuleBlock::RuleList;
    };
    auto descriptors = [&](RefPtr<CSSRule> placeholder) {
      if (!hasBlock || inStyle) return AtRuleBlock::Ignore;
      f.kind = Kind::Descriptors;
      f.rule = std::move(placeholder);
      return AtRuleBlock::DeclarationList;
    };
    if (parent.kind == Kind::FontFeatureValues) {   // @swash { ... } etc. (CSS Fonts 4 §6.9.1)
      static const char* const kTypes[] = {"stylistic", "historical-forms", "styleset", "character-variant", "swash", "ornaments", "annotation"};
      for (const char* t : kTypes)
        if (n == t && p.atEnd()) return descriptors(nullptr);
      return AtRuleBlock::Ignore;
    }
    if (parent.kind == Kind::Page) {   // margin rules (CSS Paged Media 3 §5.1)
      static const char* const kMargins[] = {"top-left-corner", "top-left", "top-center", "top-right", "top-right-corner",
          "bottom-left-corner", "bottom-left", "bottom-center", "bottom-right", "bottom-right-corner", "left-top",
          "left-middle", "left-bottom", "right-top", "right-middle", "right-bottom"};
      for (const char* m : kMargins)
        if (n == m && p.atEnd() && hasBlock) {
          f.kind = Kind::Declarations;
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
    if (n == "scope") return group(scopeRule(p));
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
      if (names.empty() || (!groupContext)) return AtRuleBlock::Ignore;
      f.kind = Kind::Group;   // finished as-is by endAtRule
      f.rule = makeRef<CSSLayerStatementRule>(std::move(names));
      return AtRuleBlock::Statement;
    }
    if (inStyle || parent.kind != Kind::Root) return AtRuleBlock::Ignore;   // the rest are top-level only
    if (n == "charset") return AtRuleBlock::Ignore;   // CSS Syntax §8.3: only an encoding hint
    if (n == "import") return hasBlock || !allowImports_ || seenOther_ ? AtRuleBlock::Ignore : importRule(f, p);
    if (n == "namespace") {
      if (hasBlock || seenNonNamespace_) return AtRuleBlock::Ignore;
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
      bool ok = p.size() == 1 && t.type == TokenType::Ident && (n == "counter-style" ? !isIdent(t, "none") : isDashed(t));
      return ok ? descriptors(makeRef<CSSCounterStyleRule>(AtomicString(t.value), CSSDescriptors())) : AtRuleBlock::Ignore;
    }
    if (n == "keyframes" || n == "-webkit-keyframes") {
      const Token& t = p.peek();
      if (!hasBlock || p.size() != 1 || (t.type != TokenType::String && t.type != TokenType::Ident) || isIdent(t, "none"))
        return AtRuleBlock::Ignore;
      f.kind = Kind::Keyframes;
      f.rule = makeRef<CSSKeyframesRule>(AtomicString(t.value));
      return AtRuleBlock::KeyframeList;
    }
    if (n == "page") {
      RefPtr<const SelectorList> selectors = p.atEnd() ? nullptr : parsePageSelectors(p);
      if (!hasBlock || (!p.atEnd() && !selectors)) return AtRuleBlock::Ignore;
      f.kind = Kind::Page;
      f.props = CSSPropertyValueSet::create(ctx_.mode);
      f.rule = makeRef<CSSPageRule>(selectors, f.props, CSSDescriptors());
      return AtRuleBlock::DeclarationList;
    }
    if (n == "position-try") {
      if (!hasBlock || p.size() != 1 || !isDashed(p.peek())) return AtRuleBlock::Ignore;
      f.kind = Kind::Declarations;
      f.props = CSSPropertyValueSet::create(ctx_.mode);
      f.rule = makeRef<CSSPositionTryRule>(AtomicString(p.peek().value), f.props);
      return AtRuleBlock::DeclarationList;
    }
    if (n == "font-feature-values") {
      if (!hasBlock || p.atEnd()) return AtRuleBlock::Ignore;
      f.kind = Kind::FontFeatureValues;
      f.rule = makeRef<CSSFontFeatureValuesRule>(p.serialize(), std::vector<CSSFontFeatureValuesRule::Block>());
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
      supports = args.serialize();
    }
    f.kind = Kind::Group;
    f.rule = makeRef<CSSImportRule>(*href, MediaQuerySet::parse(p, ctx_), layer, supports);
    return AtRuleBlock::Statement;
  }

  // @scope [(<scope-start>)]? [to (<scope-end>)]? (CSS Cascade 6 §2.1).
  RefPtr<CSSRule> scopeRule(TokenRange p) {
    SelectorParserContext sc{ctx_.mode, ctx_.namespaces, false, false, false, false};
    RefPtr<const SelectorList> start, end;
    if (p.peek().type == TokenType::LeftParen) {
      if (!(start = parseSelectorList(p.consumeBlock(), sc))) return nullptr;
      p.consumeWhitespace();
    }
    if (isIdent(p.peek(), "to")) {
      p.consumeIncludingWhitespace();
      if (p.peek().type != TokenType::LeftParen) return nullptr;
      if (!(end = parseSelectorList(p.consumeBlock(), sc))) return nullptr;
      p.consumeWhitespace();
    }
    return p.atEnd() ? makeRef<CSSScopeRule>(std::move(start), std::move(end)) : nullptr;
  }

  // @function <dashed-function> [<function-parameter>#]? ) [returns <css-type>]? (CSS Mixins 1 §2.1).
  AtRuleBlock functionRule(Frame& f, TokenRange p) {
    const Token& fn = p.peek();
    if (fn.type != TokenType::Function || fn.value.size() < 3 || fn.value[0] != '-' || fn.value[1] != '-') return AtRuleBlock::Ignore;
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
  SheetBuilder builder(sheet, ctx, true, nullptr);
  builder.collectAtRoot();
  bool inStyle = false;
  for (CSSRule* r = parent; r; r = r->parentRule()) inStyle |= r->type() == CSSRule::Type::Style;
  if (parent) {
    using K = SheetBuilder::Kind;
    CSSRule::Type t = parent->type();
    builder.pushContext(t == CSSRule::Type::Keyframes ? K::Keyframes : t == CSSRule::Type::Style ? K::Style : K::Group, inStyle);
  }
  RefPtr<CSSRule> rule;
  if (parseSingleRule(tokens->range(), builder) && builder.collected.size() == 1) rule = builder.collected[0];
  if (!rule) es.throwDOMException(DOMExceptionCode::SyntaxError, "Failed to parse the rule.");
  return rule;
}

}  // namespace web::css
