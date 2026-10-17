// Selector parsing (Selectors 4 §17 grammar, CSS Nesting 1 §3, CSS Paged
// Media 3 §4.2). Wave-0 implementation (css-selectors replaces it): compound
// selectors with every simple-selector kind, the four combinators, logical
// and nth pseudo-classes with their arguments, pseudo-elements, namespaces and
// nesting. Storage is right-to-left, as selector.h documents.
#include "css/selectors/selector_parser.h"

#include <algorithm>

#include "base/string_utils.h"

namespace web::css {

namespace {

// ARCHITECTURE.md §2.4: selector arguments (:is(), :not(), :nth-child(of S), :host(), ::slotted(), ...) nest at
// most this deep. Deliberate deviation: Chrome 155 has no limit (tests/probes/w0-css/deep_nesting.chrome.json keeps
// a 10,000-deep :is() rule); past the cap the whole selector is invalid, even inside a forgiving list, so the rule
// is dropped instead of overflowing the stack.
constexpr int kMaxSelectorArgumentNesting = 64;

struct Compound {
  std::vector<SimpleSelector> simples;   // written order
  Combinator leading = Combinator::Descendant;   // combinator to the compound on its left
  bool hasLeading = false;
};

class SelectorParser {
 public:
  explicit SelectorParser(const SelectorParserContext& c) : ctx_(c), tooDeep_(&ownTooDeep_) {}

  RefPtr<const SelectorList> parseList(TokenRange r) {
    std::vector<SimpleSelector> simples;
    std::vector<uint32_t> starts;
    bool any = false;
    while (true) {
      TokenRange item = untilComma(r);
      size_t mark = simples.size();
      starts.push_back(static_cast<uint32_t>(mark));
      if (!parseComplex(item, simples)) {
        if (!ctx_.forgiving || *tooDeep_) return nullptr;
        simples.resize(mark);   // Selectors 4 §3.4 forgiving: drop the item
        starts.pop_back();
      }
      any = true;
      if (r.atEnd()) break;
      r.consume();   // ','
    }
    if (!any || (starts.empty() && !ctx_.forgiving) || *tooDeep_) return nullptr;
    return SelectorList::create(std::move(simples), std::move(starts));
  }

 private:
  static TokenRange untilComma(TokenRange& r) {
    const Token* start = r.begin();
    while (!r.atEnd() && r.peek().type != TokenType::Comma) r.consumeComponentValue();
    return TokenRange(r.base(), start, r.begin());
  }

  static std::optional<Combinator> combinatorAt(TokenRange& r) {
    const Token& t = r.peek();
    if (t.isDelim('>')) return Combinator::Child;
    if (t.isDelim('+')) return Combinator::NextSibling;
    if (t.isDelim('~')) return Combinator::SubsequentSibling;
    return std::nullopt;
  }

  // <complex-selector> (or <relative-selector> when ctx_.relative).
  bool parseComplex(TokenRange r, std::vector<SimpleSelector>& out) {
    r = r.trimmed();
    if (r.atEnd()) return false;
    std::vector<Compound> compounds;
    Compound first;
    if (auto c = combinatorAt(r)) {   // leading combinator: relative or nested selectors only
      if (!ctx_.relative && !ctx_.nested) return false;
      first.leading = *c;
      first.hasLeading = true;
      r.consumeIncludingWhitespace();
    }
    compounds.push_back(std::move(first));
    while (true) {
      if (!parseCompound(r, compounds.back().simples)) return false;
      bool sawSpace = r.peek().type == TokenType::Whitespace;
      r.consumeWhitespace();
      if (r.atEnd()) break;
      Compound next;
      next.hasLeading = true;
      if (auto c = combinatorAt(r)) {
        next.leading = *c;
        r.consumeIncludingWhitespace();
      } else if (!sawSpace) {
        return false;   // e.g. "a::before.b" leftovers
      }
      if (sawPseudoElement_) return false;   // pseudo-elements end the selector (Selectors 4 §3.6)
      compounds.push_back(std::move(next));
    }
    bool hasAmpersand = false;
    for (const Compound& c : compounds)
      for (const SimpleSelector& s : c.simples) hasAmpersand |= s.match == SelectorMatch::Nesting || (s.argument && s.argument->hasNesting());
    // CSS Nesting 1 §3.1: a nested selector without '&' is relative to an implicit "& ".
    if (ctx_.nested && !ctx_.relative && !hasAmpersand) {
      Compound amp;
      SimpleSelector s;
      s.match = SelectorMatch::Nesting;
      amp.simples.push_back(s);
      compounds.insert(compounds.begin(), std::move(amp));
      compounds[1].hasLeading = true;
    } else if (compounds.front().hasLeading && !ctx_.relative) {
      return false;
    }
    // Emit right-to-left: compounds from the subject leftwards, simples reversed.
    for (size_t k = compounds.size(); k-- > 0;) {
      const Compound& c = compounds[k];
      for (size_t i = c.simples.size(); i-- > 0;) {
        SimpleSelector s = c.simples[i];
        s.relation = Combinator::SubSelector;
        if (i == 0 && k > 0) s.relation = c.leading;
        if (i == 0 && k == 0 && ctx_.relative) s.relation = relativeOf(c.hasLeading ? c.leading : Combinator::Descendant);
        out.push_back(std::move(s));
      }
    }
    return true;
  }

  static Combinator relativeOf(Combinator c) {
    switch (c) {
      case Combinator::Child: return Combinator::RelativeChild;
      case Combinator::NextSibling: return Combinator::RelativeNextSibling;
      case Combinator::SubsequentSibling: return Combinator::RelativeSubsequentSibling;
      default: return Combinator::RelativeDescendant;
    }
  }

  // <compound-selector>: [ <type-selector>? <subclass-selector>* [ <pseudo-element> <pseudo-class>* ]* ].
  bool parseCompound(TokenRange& r, std::vector<SimpleSelector>& out) {
    size_t start = out.size();
    sawPseudoElement_ = false;
    if (!parseTypeSelector(r, out)) return false;
    while (!r.atEnd()) {
      const Token& t = r.peek();
      if (t.type == TokenType::Whitespace || t.type == TokenType::Comma || combinatorAt(r)) break;
      SimpleSelector s;
      if (t.isDelim('&')) {
        r.consume();
        s.match = SelectorMatch::Nesting;
      } else if (t.type == TokenType::Colon) {
        if (!parsePseudo(r, s)) return false;
      } else if (sawPseudoElement_ && !elementBackedPseudo_) {
        return false;   // only pseudo-classes may follow a pseudo-element (Selectors 4 §3.6)
      } else if (t.type == TokenType::Hash) {
        if (t.hashType != HashType::Id) return false;
        s.match = SelectorMatch::Id;
        s.value = AtomicString(r.consume().value);
      } else if (t.isDelim('.')) {
        r.consume();
        if (r.peek().type != TokenType::Ident) return false;
        s.match = SelectorMatch::Class;
        s.value = AtomicString(r.consume().value);
      } else if (t.type == TokenType::LeftBracket) {
        if (!parseAttribute(r.consumeBlock(), s)) return false;
      } else {
        return false;
      }
      out.push_back(std::move(s));
    }
    return out.size() > start;
  }

  // [ <ns-prefix>? ] ( <ident> | '*' ), with <ns-prefix> = [ <ident> | '*' ]? '|'.
  // Returns false only on a malformed or undeclared prefix; absent type selectors are fine.
  bool parseNamespacedName(TokenRange& r, AtomicString& ns, AtomicString& name, bool& hasNamespace, bool attribute) {
    hasNamespace = false;
    const Token& a = r.peek();
    const Token& b = r.peek(1);
    auto prefixFor = [&](const AtomicString& prefix) -> bool {
      hasNamespace = true;
      if (prefix.isNull()) { ns = AtomicString::empty(); return true; }       // "|x": no namespace
      if (prefix == "*") { ns = AtomicString(); return true; }               // "*|x": any namespace
      AtomicString uri = ctx_.namespaces ? ctx_.namespaces->lookup(prefix) : AtomicString();
      if (uri.isNull()) return false;
      ns = uri;
      return true;
    };
    if ((a.type == TokenType::Ident || a.isDelim('*')) && b.isDelim('|') && !r.peek(2).isDelim('=')) {
      AtomicString prefix = a.type == TokenType::Ident ? AtomicString(a.value) : AtomicString("*");
      r.consume();
      r.consume();
      if (!prefixFor(prefix)) return false;
    } else if (a.isDelim('|') && !b.isDelim('=')) {
      r.consume();
      prefixFor(AtomicString());
    }
    const Token& n = r.peek();
    if (n.type == TokenType::Ident) {
      name = AtomicString(r.consume().value);
    } else if (n.isDelim('*') && !attribute) {
      r.consume();
      name = AtomicString("*");
    } else {
      return !hasNamespace;   // a prefix needs a name
    }
    return true;
  }

  bool parseTypeSelector(TokenRange& r, std::vector<SimpleSelector>& out) {
    AtomicString ns, name;
    bool hasNamespace = false;
    if (!parseNamespacedName(r, ns, name, hasNamespace, false)) return false;
    if (name.isNull()) return true;
    SimpleSelector s;
    s.match = name == "*" ? SelectorMatch::Universal : SelectorMatch::Tag;
    // CSS Namespaces 3 §4: without a prefix the default namespace applies.
    s.namespaceURI = hasNamespace ? ns : (ctx_.namespaces && ctx_.namespaces->hasDefault() ? ctx_.namespaces->defaultNamespace() : AtomicString());
    if (s.match == SelectorMatch::Tag) {
      s.name = name;
      s.lowerName = name.toLowerASCII();
    } else if (!hasNamespace && s.namespaceURI.isNull()) {
      return true;   // a plain "*" adds nothing
    }
    out.push_back(std::move(s));
    return true;
  }

  // Selectors 4 §6: [ name ], [ name op value modifier? ].
  bool parseAttribute(TokenRange r, SimpleSelector& s) {
    r.consumeWhitespace();
    AtomicString ns, name;
    bool hasNamespace = false;
    if (!parseNamespacedName(r, ns, name, hasNamespace, true) || name.isNull()) return false;
    s.name = name;
    s.lowerName = name.toLowerASCII();
    s.namespaceURI = hasNamespace ? ns : AtomicString::empty();   // attributes default to no namespace
    r.consumeWhitespace();
    if (r.atEnd()) {
      s.match = SelectorMatch::AttributeExists;
      return true;
    }
    const Token& op = r.consume();
    if (op.type != TokenType::Delim) return false;
    if (op.delim == '=') {
      s.match = SelectorMatch::AttributeEquals;
    } else {
      const Token& eq = r.consume();
      if (!eq.isDelim('=') || eq.offset != op.offset + op.length) return false;
      switch (op.delim) {
        case '~': s.match = SelectorMatch::AttributeIncludes; break;
        case '|': s.match = SelectorMatch::AttributeDashMatch; break;
        case '^': s.match = SelectorMatch::AttributePrefix; break;
        case '$': s.match = SelectorMatch::AttributeSuffix; break;
        case '*': s.match = SelectorMatch::AttributeSubstring; break;
        default: return false;
      }
    }
    r.consumeWhitespace();
    const Token& v = r.consumeIncludingWhitespace();
    if (v.type != TokenType::Ident && v.type != TokenType::String) return false;
    s.value = AtomicString(v.value);
    if (r.peek().type == TokenType::Ident) {
      StringView m = r.consumeIncludingWhitespace().value;
      if (identEquals(m, "i")) s.attributeCase = AttributeCase::Insensitive;
      else if (identEquals(m, "s")) s.attributeCase = AttributeCase::Sensitive;
      else return false;
    }
    return r.atEnd();
  }

  // A parser for a selector argument one level deeper; false (and the whole selector invalid) past the cap.
  bool enterArgument(SelectorParser& child) {
    child.depth_ = depth_ + 1;
    child.tooDeep_ = tooDeep_;
    if (child.depth_ > kMaxSelectorArgumentNesting) *tooDeep_ = true;
    return !*tooDeep_;
  }

  RefPtr<const SelectorList> nestedList(TokenRange r, bool forgiving, bool relative, bool allowPseudo) {
    SelectorParserContext c = ctx_;
    c.forgiving = forgiving;
    c.relative = relative;
    c.nested = false;
    c.allowPseudoElements = allowPseudo;
    SelectorParser p(c);
    if (!enterArgument(p)) return nullptr;
    p.insideHas_ = insideHas_ || relative;
    return p.parseList(r);
  }

  // One compound selector as a one-item list (:host(), :host-context(), ::slotted()).
  RefPtr<const SelectorList> compoundArgument(TokenRange r) {
    r = r.trimmed();
    std::vector<SimpleSelector> simples;
    SelectorParser p(ctx_);
    if (!enterArgument(p)) return nullptr;
    if (r.atEnd() || !p.parseCompound(r, simples) || !r.atEnd() || p.sawPseudoElement_) return nullptr;
    std::reverse(simples.begin(), simples.end());
    return SelectorList::create(std::move(simples), {0});
  }

  static bool identList(TokenRange r, std::vector<AtomicString>& out, bool commas, bool allowStrings) {
    r = r.trimmed();
    while (!r.atEnd()) {
      const Token& t = r.consumeIncludingWhitespace();
      if (t.type != TokenType::Ident && !(allowStrings && t.type == TokenType::String)) return false;
      out.push_back(AtomicString(t.value));
      if (commas && !r.atEnd() && r.consumeIncludingWhitespace().type != TokenType::Comma) return false;
    }
    return !out.empty();
  }

  static bool singleIdent(TokenRange r, AtomicString& out) {
    r = r.trimmed();
    const Token& t = r.consume();
    if ((t.type != TokenType::Ident && !t.isDelim('*')) || !r.atEnd()) return false;
    out = t.type == TokenType::Ident ? AtomicString(t.value) : AtomicString("*");
    return true;
  }

  bool parsePseudo(TokenRange& r, SimpleSelector& s) {
    r.consume();   // ':'
    bool element = false;
    if (r.peek().type == TokenType::Colon) {
      r.consume();
      element = true;
    }
    const Token& t = r.peek();
    if (t.type != TokenType::Ident && t.type != TokenType::Function) return false;
    bool function = t.type == TokenType::Function;
    StringView name = t.value;
    TokenRange args;
    if (function) {
      args = r.consumeBlock();
    } else {
      r.consume();
    }
    if (!element && !function && isLegacyPseudoElementName(name)) element = true;   // CSS 2 ':before'
    if (element) {
      if (!ctx_.allowPseudoElements || sawPseudoElement_) return false;
      auto pe = pseudoElementFromName(name, function, ctx_.mode);
      if (!pe) return false;
      s.match = SelectorMatch::PseudoElement;
      s.pseudoElement = *pe;
      sawPseudoElement_ = true;
      // Blink: UA shadow pseudo-elements are real elements, so any simple selector may follow them
      // (input::-webkit-datetime-edit-year-field[disabled]).
      switch (*pe) {
        case PseudoElement::WebkitCustom: case PseudoElement::InternalCustom: case PseudoElement::Placeholder:
        case PseudoElement::WebkitInputPlaceholder: case PseudoElement::FileSelectorButton:
        case PseudoElement::WebkitFileUploadButton: case PseudoElement::DetailsContent: case PseudoElement::SliderTrack:
        case PseudoElement::SliderFill: case PseudoElement::SliderThumb: case PseudoElement::PermissionIcon:
          elementBackedPseudo_ = true;
          break;
        default: elementBackedPseudo_ = false;
      }
      return function ? pseudoElementArgs(args, s) : (s.value = AtomicString(name).toLowerASCII(), true);
    }
    auto pc = pseudoClassFromName(name, function, ctx_.mode);
    if (!pc) return false;
    s.match = SelectorMatch::PseudoClass;
    s.pseudoClass = *pc;
    return !function || pseudoClassArgs(args, s);
  }

  bool pseudoElementArgs(TokenRange args, SimpleSelector& s) {
    switch (s.pseudoElement) {
      case PseudoElement::Part: return identList(args, s.identList, false, false);
      case PseudoElement::Slotted: return (s.argument = compoundArgument(args)) != nullptr;
      case PseudoElement::CueFunction: return (s.argument = nestedList(args, false, false, false)) != nullptr;
      default: {
        // ::highlight(), ::picker(), ::scroll-button(), ::view-transition-*(): one name (or '*').
        AtomicString v;
        if (!singleIdent(args, v)) return false;
        s.value = v;
        return true;
      }
    }
  }

  bool pseudoClassArgs(TokenRange args, SimpleSelector& s) {
    switch (s.pseudoClass) {
      case PseudoClass::Is:
      case PseudoClass::Where: return (s.argument = nestedList(args, true, false, false)) != nullptr;
      case PseudoClass::WebkitAny:
      case PseudoClass::Not: return (s.argument = nestedList(args, false, false, false)) != nullptr;
      case PseudoClass::Has:
        if (insideHas_) return false;   // Selectors 4 §4.5: :has() does not nest
        return (s.argument = nestedList(args, false, true, false)) != nullptr;
      case PseudoClass::HostFunction:
      case PseudoClass::HostContext: return (s.argument = compoundArgument(args)) != nullptr;
      case PseudoClass::NthChild:
      case PseudoClass::NthLastChild:
      case PseudoClass::NthOfType:
      case PseudoClass::NthLastOfType: {
        TokenRange r = args;
        auto nth = parseAnPlusB(r);
        if (!nth) return false;
        r.consumeWhitespace();
        bool ofAllowed = s.pseudoClass == PseudoClass::NthChild || s.pseudoClass == PseudoClass::NthLastChild;
        if (ofAllowed && r.peek().type == TokenType::Ident && identEquals(r.peek().value, "of")) {
          r.consumeIncludingWhitespace();
          nth->of = nestedList(r, false, false, false);   // Selectors 4 §14.4: <complex-real-selector-list>
          if (!nth->of) return false;
        } else if (!r.atEnd()) {
          return false;
        }
        s.nth = std::make_shared<const NthData>(std::move(*nth));
        return true;
      }
      case PseudoClass::Lang: return identList(args, s.identList, true, true);
      case PseudoClass::ActiveViewTransitionType: return identList(args, s.identList, true, false);
      case PseudoClass::HeadingFunction: {   // :heading(<integer>#)
        TokenRange r = args.trimmed();
        while (!r.atEnd()) {
          const Token& t = r.consumeIncludingWhitespace();
          if (t.type != TokenType::Number || t.numericKind != NumericKind::Integer) return false;
          s.identList.push_back(AtomicString(String::number(static_cast<int>(t.number))));
          if (!r.atEnd() && r.consumeIncludingWhitespace().type != TokenType::Comma) return false;
        }
        return !s.identList.empty();
      }
      default: {   // :dir(), :state(): one ident
        AtomicString v;
        if (!singleIdent(args, v) || v == "*") return false;
        s.value = v;
        return true;
      }
    }
  }

  const SelectorParserContext& ctx_;
  bool sawPseudoElement_ = false, elementBackedPseudo_ = false;
  bool insideHas_ = false;
  int depth_ = 0;              // selector-argument nesting depth of this parser
  bool ownTooDeep_ = false;
  bool* tooDeep_;              // shared by the whole selector: set once any argument passes the cap
};

}  // namespace

RefPtr<const SelectorList> parseSelectorList(TokenRange range, const SelectorParserContext& ctx) {
  return SelectorParser(ctx).parseList(range);
}

// CSS Paged Media 3 §4.2: <page-selector-list> = <page-selector>#,
// <page-selector> = [ <ident-token>? <pseudo-page>* ]!, <pseudo-page> = : [ left | right | first | blank ].
RefPtr<const SelectorList> parsePageSelectors(TokenRange range) {
  std::vector<SimpleSelector> simples;
  std::vector<uint32_t> starts;
  range = range.trimmed();
  if (range.atEnd()) return SelectorList::create({}, {});
  while (true) {
    range.consumeWhitespace();
    std::vector<SimpleSelector> compound;
    if (range.peek().type == TokenType::Ident) {
      SimpleSelector s;
      s.match = SelectorMatch::Tag;
      s.name = AtomicString(range.consume().value);
      s.lowerName = s.name;
      compound.push_back(std::move(s));
    }
    while (range.peek().type == TokenType::Colon) {
      range.consume();
      const Token& t = range.consume();
      if (t.type != TokenType::Ident) return nullptr;
      SimpleSelector s;
      s.match = SelectorMatch::PseudoClass;
      if (identEquals(t.value, "first")) s.pseudoClass = PseudoClass::PageFirst;
      else if (identEquals(t.value, "left")) s.pseudoClass = PseudoClass::PageLeft;
      else if (identEquals(t.value, "right")) s.pseudoClass = PseudoClass::PageRight;
      else if (identEquals(t.value, "blank")) s.pseudoClass = PseudoClass::PageBlank;
      else return nullptr;
      compound.push_back(std::move(s));
    }
    range.consumeWhitespace();
    if (compound.empty()) return nullptr;
    starts.push_back(static_cast<uint32_t>(simples.size()));
    simples.insert(simples.end(), compound.rbegin(), compound.rend());
    if (range.atEnd()) break;
    if (range.consume().type != TokenType::Comma) return nullptr;
  }
  return SelectorList::create(std::move(simples), std::move(starts));
}

}  // namespace web::css
