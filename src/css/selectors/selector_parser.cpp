// Selector parsing: Selectors 4 §17 grammar (<selector-list>, <relative-selector-list>, <compound-selector-list>,
// the forgiving lists of §3.4), every pseudo-class and pseudo-element argument grammar, CSS Nesting 1 §3 (`&`,
// absolutizing nested selectors), CSS Namespaces 3 §4 (prefixes, the default namespace), CSS Scoping 1 (:host(),
// :host-context(), ::slotted()), CSS Shadow Parts 1 (::part()), CSS Pseudo 4 and CSS Overflow 5 pseudo-elements,
// View Transitions 1/2 (<pt-name-and-class-selector>), and CSS Paged Media 3 §4.2 @page selectors.
//
// Chrome 156 parity (tests/probes/css-selectors/selectors.chrome.json) where it differs from the specs; each is a
// deliberate deviation:
// - which simple selectors may follow a pseudo-element is Blink's IsSimpleSelectorValidAfterPseudoElement (see
//   validAfterPseudoElement), stricter than Selectors 4 §3.6.3 (no :hover after ::before) except in UA sheets;
// - :is()/:where()/:not()/:has() after a pseudo-element parse their arguments under the same restriction;
// - pseudo-elements are dropped from :is()/:where() and invalid in :not()/:has(), but accepted in
//   :nth-child(An+B of S) where the enclosing list accepts them;
// - :has() is invalid inside :has() (also through :not() and :nth-child(of)), dropped inside forgiving lists, and
//   invalid inside :host()/:host-context()/::slotted();
// - the attribute flag `s` is rejected (Selectors 4 §6.3 defines it; Chrome does not ship it);
// - :lang() takes a single identifier (no strings, lists or "*-" ranges, Selectors 4 §7.2);
// - "of" in :nth-child() is matched case-sensitively;
// - ::view-transition-*() class lists may have whitespace between the classes.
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

// What a selector list being parsed may contain.
struct ListRules {
  bool forgiving = false;            // Selectors 4 §3.4: invalid items are dropped
  bool relative = false;             // <relative-selector-list> (:has())
  bool nested = false;               // a nested style rule's selector (CSS Nesting 1 §3.1)
  bool allowPseudoElements = true;
  bool compoundOnly = false;         // <compound-selector-list> (:-webkit-any(), ::cue(), :host(), ::slotted())
  bool disallowHas = false;          // inside :has(), :host(), :host-context(), ::slotted()
  bool ignoreDefaultNamespace = false;   // :host() / :host-context() arguments
  // Arguments of :is()/:where()/:not()/:has() that follow this pseudo-element: every simple selector must be
  // valid after it (Blink's restricting_pseudo_element_).
  PseudoElement restricting = PseudoElement::Unknown;
};

struct Compound {
  std::vector<SimpleSelector> simples;           // written order
  Combinator leading = Combinator::Descendant;   // combinator to the compound on its left
  bool hasLeading = false;
  bool hasPseudoElement = false;
  bool hasNesting = false;
};

bool isScrollbarPseudoElement(PseudoElement p) {
  switch (p) {
    case PseudoElement::WebkitScrollbar: case PseudoElement::WebkitScrollbarButton:
    case PseudoElement::WebkitScrollbarCorner: case PseudoElement::WebkitScrollbarThumb:
    case PseudoElement::WebkitScrollbarTrack: case PseudoElement::WebkitScrollbarTrackPiece:
    case PseudoElement::WebkitResizer:
      return true;
    default: return false;
  }
}

// Blink's IsScrollbarPseudoClass: the states ::-webkit-scrollbar* may be qualified with.
bool isScrollbarPseudoClass(PseudoClass p) {
  switch (p) {
    case PseudoClass::Enabled: case PseudoClass::Disabled: case PseudoClass::Hover: case PseudoClass::Active:
    case PseudoClass::Horizontal: case PseudoClass::Vertical: case PseudoClass::Decrement:
    case PseudoClass::Increment: case PseudoClass::Start: case PseudoClass::End: case PseudoClass::DoubleButton:
    case PseudoClass::SingleButton: case PseudoClass::NoButton: case PseudoClass::CornerPresent:
    case PseudoClass::WindowInactive:
      return true;
    default: return false;
  }
}

// Which pseudo-element may follow `pe` in one compound (Selectors 4 §3.6.3 sub-pseudo-elements; CSS Lists 3
// ::before::marker; CSS Overflow 5 ::column::scroll-marker; CSS Scoping ::slotted() + tree-abiding pseudo-elements;
// CSS Shadow Parts ::part() + any pseudo-element but ::part()/::slotted()), as Chrome 156 accepts them.
bool pseudoElementValidAfter(PseudoElement next, PseudoElement pe) {
  switch (pe) {
    case PseudoElement::Before:
    case PseudoElement::After: return next == PseudoElement::Marker;
    case PseudoElement::Column: return next == PseudoElement::ScrollMarker;
    case PseudoElement::Slotted:
      switch (next) {
        case PseudoElement::Before: case PseudoElement::After: case PseudoElement::Marker:
        case PseudoElement::Placeholder: case PseudoElement::FileSelectorButton: case PseudoElement::Backdrop:
        case PseudoElement::DetailsContent: case PseudoElement::Picker: case PseudoElement::Checkmark:
        case PseudoElement::PickerIcon: case PseudoElement::ViewTransition: case PseudoElement::ViewTransitionGroup:
        case PseudoElement::ViewTransitionImagePair: case PseudoElement::ViewTransitionOld:
        case PseudoElement::ViewTransitionNew: case PseudoElement::ViewTransitionGroupChildren:
          return true;
        default: return false;
      }
    case PseudoElement::Part: return next != PseudoElement::Part && next != PseudoElement::Slotted;
    default: return false;
  }
}

// Which pseudo-class may follow pseudo-element `pe` (Blink's IsPseudoClassValidAfterPseudoElement).
bool pseudoClassValidAfter(PseudoClass pc, PseudoElement pe) {
  if (isScrollbarPseudoElement(pe)) return isScrollbarPseudoClass(pc);
  switch (pe) {
    case PseudoElement::Selection: return pc == PseudoClass::WindowInactive;
    case PseudoElement::WebkitCustom: case PseudoElement::InternalCustom:
    case PseudoElement::WebkitInputPlaceholder: case PseudoElement::WebkitFileUploadButton:
    case PseudoElement::FileSelectorButton: case PseudoElement::DetailsContent: case PseudoElement::PermissionIcon:
    case PseudoElement::Cue:   // ::cue only without an argument
      return isUserActionPseudoClass(pc);
    case PseudoElement::ScrollMarkerGroup: return pc == PseudoClass::Hover || pc == PseudoClass::FocusWithin;
    case PseudoElement::ScrollMarker:
      return isUserActionPseudoClass(pc) || pc == PseudoClass::TargetCurrent || pc == PseudoClass::TargetBefore ||
             pc == PseudoClass::TargetAfter;
    case PseudoElement::ScrollButton:
      return isUserActionPseudoClass(pc) || pc == PseudoClass::Enabled || pc == PseudoClass::Disabled;
    case PseudoElement::Picker:
      return isUserActionPseudoClass(pc) || pc == PseudoClass::Open || pc == PseudoClass::PopoverOpen;
    case PseudoElement::ViewTransitionGroup: case PseudoElement::ViewTransitionImagePair:
    case PseudoElement::ViewTransitionOld: case PseudoElement::ViewTransitionNew:
    case PseudoElement::ViewTransitionGroupChildren:
      return pc == PseudoClass::OnlyChild;   // CSS View Transitions 1 §3.2
    case PseudoElement::SearchText: return pc == PseudoClass::Current;
    case PseudoElement::Part: return !isStructuralPseudoClass(pc);   // CSS Shadow Parts 1 §4.2
    default: return false;
  }
}

// Blink's IsSimpleSelectorValidAfterPseudoElement: the logical combinations are always allowed (their arguments
// are parsed under the same restriction).
bool validAfterPseudoElement(const SimpleSelector& s, PseudoElement pe) {
  if (s.match == SelectorMatch::PseudoElement) return pseudoElementValidAfter(s.pseudoElement, pe);
  if (s.match != SelectorMatch::PseudoClass) return false;
  switch (s.pseudoClass) {
    case PseudoClass::Is: case PseudoClass::Where: case PseudoClass::Not: case PseudoClass::Has: return true;
    default: return pseudoClassValidAfter(s.pseudoClass, pe);
  }
}

Combinator relativeOf(Combinator c) {
  switch (c) {
    case Combinator::Child: return Combinator::RelativeChild;
    case Combinator::NextSibling: return Combinator::RelativeNextSibling;
    case Combinator::SubsequentSibling: return Combinator::RelativeSubsequentSibling;
    default: return Combinator::RelativeDescendant;
  }
}

std::optional<Combinator> combinatorAt(const TokenRange& r) {
  const Token& t = r.peek();
  if (t.isDelim('>')) return Combinator::Child;
  if (t.isDelim('+')) return Combinator::NextSibling;
  if (t.isDelim('~')) return Combinator::SubsequentSibling;
  return std::nullopt;
}

TokenRange untilComma(TokenRange& r) {
  const Token* start = r.begin();
  while (!r.atEnd() && r.peek().type != TokenType::Comma) r.consumeComponentValue();
  return TokenRange(r.base(), start, r.begin());
}

bool isIdent(const Token& t) { return t.type == TokenType::Ident; }

class SelectorParser {
 public:
  SelectorParser(ParserMode mode, const NamespaceMap* namespaces) : mode_(mode), namespaces_(namespaces) {}

  // Selectors 4 §17 <selector-list> / <relative-selector-list> / <compound-selector-list>, and §3.4 forgiving.
  RefPtr<const SelectorList> parseList(TokenRange r, const ListRules& rules) {
    std::vector<SimpleSelector> simples;
    std::vector<uint32_t> starts;
    while (true) {
      TokenRange item = untilComma(r);
      size_t mark = simples.size();
      if (parseComplex(item, rules, simples)) {
        starts.push_back(static_cast<uint32_t>(mark));
      } else {
        if (!rules.forgiving || tooDeep_) return nullptr;
        simples.resize(mark);   // forgiving: drop the item (an empty item too: ":is(a,,b)")
      }
      if (r.atEnd()) break;
      r.consume();   // ','
    }
    if (tooDeep_ || (starts.empty() && !rules.forgiving)) return nullptr;
    return SelectorList::create(std::move(simples), std::move(starts));
  }

 private:
  bool uaMode() const { return mode_ == ParserMode::UserAgent; }

  // <complex-selector> (or <relative-selector> when rules.relative), appended right-to-left to `out`.
  bool parseComplex(TokenRange r, const ListRules& rules, std::vector<SimpleSelector>& out) {
    r = r.trimmed();
    if (r.atEnd()) return false;
    std::vector<Compound> compounds(1);
    if (auto c = combinatorAt(r)) {   // a leading combinator: relative selectors and nested rules only
      if (!rules.relative && !rules.nested) return false;
      compounds[0].leading = *c;
      compounds[0].hasLeading = true;
      r.consumeIncludingWhitespace();
    }
    while (true) {
      if (!parseCompound(r, rules, compounds.back())) return false;
      bool sawSpace = r.peek().type == TokenType::Whitespace;
      r.consumeWhitespace();
      if (r.atEnd()) break;
      // Selectors 4 §3.6: a pseudo-element ends the complex selector; compound lists take one compound.
      if (compounds.back().hasPseudoElement || rules.compoundOnly) return false;
      Compound next;
      next.hasLeading = true;
      if (auto c = combinatorAt(r)) {
        next.leading = *c;
        r.consumeIncludingWhitespace();
      } else if (!sawSpace) {
        return false;
      }
      compounds.push_back(std::move(next));
    }
    // CSS Nesting 1 §3.1: a nested rule's relative selector is absolutized by prefixing "&" (and a descendant
    // combinator when it does not start with one), unless it contains "&" and does not start with a combinator.
    if (rules.nested) {
      bool hasNesting = false;
      for (const Compound& c : compounds) hasNesting |= c.hasNesting;
      if (!hasNesting || compounds[0].hasLeading) {
        Compound amp;
        SimpleSelector s;
        s.match = SelectorMatch::Nesting;
        amp.simples.push_back(std::move(s));
        compounds[0].hasLeading = true;
        compounds.insert(compounds.begin(), std::move(amp));
      }
    }
    for (size_t k = compounds.size(); k-- > 0;) emitCompound(compounds[k], k > 0, rules.relative && k == 0, out);
    return true;
  }

  // Appends one compound right-to-left, split before each shadow-crossing pseudo-element (selector.h).
  void emitCompound(Compound& c, bool hasLeft, bool relativeFirst, std::vector<SimpleSelector>& out) {
    std::vector<SimpleSelector>& v = c.simples;
    if (isShadowCrossingAt(v, 0)) {   // nothing in front of the pseudo-element: an implicit universal selector
      SimpleSelector u;
      u.match = SelectorMatch::Universal;
      v.insert(v.begin(), std::move(u));
    }
    for (size_t i = v.size(); i-- > 0;) {
      SimpleSelector s = std::move(v[i]);
      s.relation = Combinator::SubSelector;
      if (i > 0 && isShadowCrossingAt(v, i)) s.relation = Combinator::ShadowPseudo;
      if (i == 0 && hasLeft) s.relation = c.leading;
      if (i == 0 && relativeFirst) s.relation = relativeOf(c.hasLeading ? c.leading : Combinator::Descendant);
      out.push_back(std::move(s));
    }
  }

  static bool isShadowCrossingAt(const std::vector<SimpleSelector>& v, size_t i) {
    return i < v.size() && v[i].match == SelectorMatch::PseudoElement && isShadowCrossingPseudoElement(v[i].pseudoElement);
  }

  // <compound-selector> = [ <type-selector>? <subclass-selector>* [ <pseudo-element-selector> <pseudo-class>* ]* ]!
  bool parseCompound(TokenRange& r, const ListRules& rules, Compound& c) {
    bool hasType = false;
    if (!parseTypeSelector(r, c.simples, hasType)) return false;
    if (hasType && rules.restricting != PseudoElement::Unknown) return false;   // only pseudo-classes may follow
    PseudoElement current = PseudoElement::Unknown;   // the last pseudo-element of this compound
    while (!r.atEnd()) {
      const Token& t = r.peek();
      if (t.type == TokenType::Whitespace || t.type == TokenType::Comma || combinatorAt(r)) break;
      SimpleSelector s;
      if (t.isDelim('&')) {   // CSS Nesting 1 §2: <subclass-selector> position; a type selector may precede it
        r.consume();
        s.match = SelectorMatch::Nesting;
        c.hasNesting = true;
      } else if (t.type == TokenType::Colon) {
        // UA sheets qualify pseudo-elements freely, :not() arguments included (Blink's html.css does).
        PseudoElement restricting = current != PseudoElement::Unknown && !uaMode() ? current : rules.restricting;
        if (!parsePseudo(r, rules, restricting, s)) return false;
        if (s.match == SelectorMatch::PseudoElement) {
          if (!rules.allowPseudoElements) return false;
          c.hasPseudoElement = true;
        }
        if ((s.argument && s.argument->hasNesting()) || (s.nth && s.nth->of && s.nth->of->hasNesting()))
          c.hasNesting = true;
      } else if (t.type == TokenType::Hash) {   // Selectors 4 §6.7: the hash must be a valid identifier
        if (t.hashType != HashType::Id) return false;
        s.match = SelectorMatch::Id;
        s.value = AtomicString(r.consume().value);
      } else if (t.isDelim('.')) {   // §6.6
        r.consume();
        if (!isIdent(r.peek())) return false;
        s.match = SelectorMatch::Class;
        s.value = AtomicString(r.consume().value);
      } else if (t.type == TokenType::LeftBracket) {   // §6
        if (!parseAttribute(r.consumeBlock(), s)) return false;
      } else {
        return false;
      }
      if (current != PseudoElement::Unknown && !uaMode() && !validAfterPseudoElement(s, current)) return false;
      if (rules.restricting != PseudoElement::Unknown && !validAfterPseudoElement(s, rules.restricting)) return false;
      if (s.match == SelectorMatch::PseudoElement) current = s.pseudoElement;
      c.simples.push_back(std::move(s));
    }
    if (c.simples.empty()) return false;
    // CSS Namespaces 3 §4: with a default namespace, a compound without a type selector only matches elements in
    // it (an implicit universal selector; not serialized).
    if (!hasType && namespaces_ && namespaces_->hasDefault() && !rules.ignoreDefaultNamespace &&
        rules.restricting == PseudoElement::Unknown) {
      SimpleSelector u;
      u.match = SelectorMatch::Universal;
      u.namespaceURI = namespaces_->defaultNamespace();
      c.simples.insert(c.simples.begin(), std::move(u));
    }
    return true;
  }

  // CSS Namespaces 3 §4 / Selectors 4 §5: [ <ns-prefix>? ] ( <ident> | '*' ), <ns-prefix> = [ <ident> | '*' ]? '|'.
  // Returns false only for a malformed or undeclared prefix; an absent name leaves `name` null.
  bool parseNamespacedName(TokenRange& r, AtomicString& prefix, AtomicString& ns, AtomicString& name, bool& hasPrefix,
                           bool attribute) {
    const Token& a = r.peek();
    const Token& b = r.peek(1);
    hasPrefix = false;
    if ((isIdent(a) || a.isDelim('*')) && b.isDelim('|') && !r.peek(2).isDelim('=')) {
      hasPrefix = true;
      prefix = isIdent(a) ? AtomicString(a.value) : AtomicString("*");
      r.consume();
      r.consume();
    } else if (a.isDelim('|') && !b.isDelim('=')) {
      hasPrefix = true;
      prefix = AtomicString::empty();
      r.consume();
    }
    if (hasPrefix) {
      const Token& n = r.peek();
      if (n.offset != r.begin()[-1].offset + r.begin()[-1].length) return false;   // "ns| a"
      if (prefix.isEmpty()) {
        ns = AtomicString::empty();          // "|x": no namespace
      } else if (prefix == "*") {
        ns = AtomicString();                 // "*|x": any namespace
        // Without a default namespace "*|x" means "x": record no prefix so it serializes the same way.
        if (!attribute && !(namespaces_ && namespaces_->hasDefault())) prefix = AtomicString();
      } else {
        ns = namespaces_ ? namespaces_->lookup(prefix) : AtomicString();
        if (ns.isNull()) return false;       // §4: an undeclared prefix makes the selector invalid
      }
    }
    const Token& n = r.peek();
    if (isIdent(n)) {
      name = AtomicString(r.consume().value);
    } else if (n.isDelim('*') && !attribute) {
      r.consume();
      name = AtomicString("*");
    } else {
      return !hasPrefix;   // a prefix needs a name
    }
    return true;
  }

  bool parseTypeSelector(TokenRange& r, std::vector<SimpleSelector>& out, bool& hasType) {
    AtomicString prefix, ns, name;
    bool explicitPrefix = false;
    if (!parseNamespacedName(r, prefix, ns, name, explicitPrefix, false)) return false;
    if (name.isNull()) return true;
    hasType = true;
    SimpleSelector s;
    s.match = name == "*" ? SelectorMatch::Universal : SelectorMatch::Tag;
    s.namespacePrefix = prefix;
    // CSS Namespaces 3 §4: without a prefix the default namespace (if any) applies; "*|" and no default = any.
    s.namespaceURI = explicitPrefix ? ns : (namespaces_ && namespaces_->hasDefault() ? namespaces_->defaultNamespace() : AtomicString());
    if (s.match == SelectorMatch::Tag) {
      s.name = name;
      s.lowerName = name.toLowerASCII();
    }
    out.push_back(std::move(s));
    return true;
  }

  // Selectors 4 §6: '[' <wq-name> ']' | '[' <wq-name> <attr-matcher> [ <string> | <ident> ] <attr-modifier>? ']'.
  bool parseAttribute(TokenRange r, SimpleSelector& s) {
    r.consumeWhitespace();
    AtomicString prefix, ns, name;
    bool hasPrefix = false;
    if (!parseNamespacedName(r, prefix, ns, name, hasPrefix, true) || name.isNull()) return false;
    s.name = name;
    s.lowerName = name.toLowerASCII();
    s.namespacePrefix = prefix;
    // §6.4 / CSS Namespaces 3 §4: attributes without a prefix are in no namespace; "*|" = any namespace.
    s.namespaceURI = prefix.isNull() ? AtomicString::empty() : ns;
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
    if (isIdent(r.peek())) {
      // §6.3: <attr-modifier> = i | s. Chrome 156 implements only `i` (deliberate deviation: `s` is invalid).
      if (!identEquals(r.consumeIncludingWhitespace().value, "i")) return false;
      s.attributeCase = AttributeCase::Insensitive;
    }
    return r.atEnd();
  }

  // A selector-list argument one level deeper; null past the nesting cap (and the whole selector invalid).
  RefPtr<const SelectorList> argumentList(TokenRange r, const ListRules& rules) {
    if (++depth_ > kMaxSelectorArgumentNesting) tooDeep_ = true;
    RefPtr<const SelectorList> l = tooDeep_ ? nullptr : parseList(r, rules);
    --depth_;
    return tooDeep_ ? nullptr : l;
  }

  // One <compound-selector> (:host(), :host-context(), ::slotted()); CSS Scoping 1 §3.
  RefPtr<const SelectorList> compoundArgument(TokenRange r, bool ignoreDefaultNamespace) {
    ListRules rules;
    rules.compoundOnly = true;
    rules.allowPseudoElements = false;
    rules.disallowHas = true;
    rules.ignoreDefaultNamespace = ignoreDefaultNamespace;
    TokenRange probe = r;
    untilComma(probe);
    if (!probe.atEnd()) return nullptr;   // a single compound, not a list
    return argumentList(r, rules);
  }

  // <ident>+ (::part()) or <ident># (:active-view-transition-type(), :heading() integers aside).
  static bool identList(TokenRange r, std::vector<AtomicString>& out, bool commas) {
    r = r.trimmed();
    while (!r.atEnd()) {
      const Token& t = r.consumeIncludingWhitespace();
      if (!isIdent(t)) return false;
      out.push_back(AtomicString(t.value));
      if (commas && !r.atEnd()) {
        if (r.consumeIncludingWhitespace().type != TokenType::Comma || r.atEnd()) return false;
      }
    }
    return !out.empty();
  }

  static bool singleIdent(TokenRange r, AtomicString& out) {
    r = r.trimmed();
    const Token& t = r.consume();
    if (!isIdent(t) || !r.atEnd()) return false;
    out = AtomicString(t.value);
    return true;
  }

  bool parsePseudo(TokenRange& r, const ListRules& rules, PseudoElement restricting, SimpleSelector& s) {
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
    // CSS Pseudo 4 §7.1 / Selectors 4 §3.6.1: the CSS 2 pseudo-elements also take a single colon.
    if (!element && !function && isLegacyPseudoElementName(name)) element = true;
    if (element) {
      auto pe = pseudoElementFromName(name, function, mode_);
      if (!pe) return false;
      s.match = SelectorMatch::PseudoElement;
      s.pseudoElement = *pe;
      if (!function) {
        if (*pe == PseudoElement::WebkitCustom || *pe == PseudoElement::InternalCustom)
          s.value = AtomicString(name).toLowerASCII();
        return true;
      }
      return pseudoElementArgs(args, rules, s);
    }
    auto pc = pseudoClassFromName(name, function, mode_);
    if (!pc) return false;
    s.match = SelectorMatch::PseudoClass;
    s.pseudoClass = *pc;
    return !function || pseudoClassArgs(args, rules, restricting, s);
  }

  bool pseudoElementArgs(TokenRange args, const ListRules& rules, SimpleSelector& s) {
    switch (s.pseudoElement) {
      case PseudoElement::Part: return identList(args, s.identList, false);   // CSS Shadow Parts 1 §4: <ident>+
      case PseudoElement::Slotted:   // CSS Scoping 1 §3.2.1: ::slotted(<compound-selector>)
        return (s.argument = compoundArgument(args, false)) != nullptr;
      case PseudoElement::CueFunction: {   // WebVTT §8.2.1: ::cue(<compound-selector-list>)
        ListRules l;
        l.compoundOnly = true;
        l.allowPseudoElements = false;
        l.disallowHas = rules.disallowHas;
        return (s.argument = argumentList(args, l)) != nullptr;
      }
      case PseudoElement::ViewTransitionGroup:
      case PseudoElement::ViewTransitionImagePair:
      case PseudoElement::ViewTransitionOld:
      case PseudoElement::ViewTransitionNew:
      case PseudoElement::ViewTransitionGroupChildren: return viewTransitionArgs(args, s);
      case PseudoElement::ScrollButton: {   // CSS Overflow 5 §3.3: '*' | <direction> (kept as written)
        TokenRange r = args.trimmed();
        const Token& t = r.consume();
        if (!r.atEnd()) return false;
        if (t.isDelim('*')) {
          s.value = AtomicString("*");
          return true;
        }
        if (!isIdent(t)) return false;
        for (const char* d : {"up", "down", "left", "right", "block-start", "block-end", "inline-start", "inline-end"}) {
          if (identEquals(t.value, d)) {
            s.value = AtomicString(t.value);
            return true;
          }
        }
        return false;
      }
      case PseudoElement::Picker:   // CSS Forms: ::picker(select)
        if (!singleIdent(args, s.value) || !identEquals(s.value.view(), "select")) return false;
        s.value = AtomicString("select");
        return true;
      default:   // ::highlight(<custom-ident>) (CSS Highlight API 1 §3)
        return singleIdent(args, s.value);
    }
  }

  // CSS View Transitions 2 §3: <pt-name-and-class-selector> = <pt-name-selector> <pt-class-selector>? |
  // <pt-class-selector>, <pt-name-selector> = '*' | <custom-ident>, <pt-class-selector> = ['.' <custom-ident>]+.
  static bool viewTransitionArgs(TokenRange r, SimpleSelector& s) {
    r = r.trimmed();
    const Token& first = r.peek();
    if (first.isDelim('*')) {
      s.value = AtomicString("*");
      r.consume();
    } else if (isIdent(first)) {
      s.value = AtomicString(r.consume().value);
    } else if (first.isDelim('.')) {
      s.value = AtomicString("*");   // classes only: "*" implied (Chrome serializes it)
    } else {
      return false;
    }
    r.consumeWhitespace();
    while (!r.atEnd()) {
      if (!r.consume().isDelim('.') || !isIdent(r.peek())) return false;
      s.identList.push_back(AtomicString(r.consume().value));
      r.consumeWhitespace();
    }
    return true;
  }

  bool pseudoClassArgs(TokenRange args, const ListRules& rules, PseudoElement restricting, SimpleSelector& s) {
    ListRules l;
    l.allowPseudoElements = false;
    l.disallowHas = rules.disallowHas;
    l.restricting = restricting;
    switch (s.pseudoClass) {
      case PseudoClass::Is:
      case PseudoClass::Where:   // Selectors 4 §4.2/§4.4: <forgiving-selector-list>
        l.forgiving = true;
        return (s.argument = argumentList(args, l)) != nullptr;
      case PseudoClass::Not:   // §4.3: <complex-real-selector-list>
        return (s.argument = argumentList(args, l)) != nullptr;
      case PseudoClass::WebkitAny:   // Blink: <compound-selector-list>
        l.compoundOnly = true;
        return (s.argument = argumentList(args, l)) != nullptr;
      case PseudoClass::Has:   // §4.5: <relative-selector-list>; :has() does not nest
        if (rules.disallowHas) return false;
        l.relative = true;
        l.disallowHas = true;
        return (s.argument = argumentList(args, l)) != nullptr;
      case PseudoClass::HostFunction:
      case PseudoClass::HostContext: return (s.argument = compoundArgument(args, true)) != nullptr;
      case PseudoClass::NthChild:
      case PseudoClass::NthLastChild:
      case PseudoClass::NthOfType:
      case PseudoClass::NthLastOfType:
        // Chrome: "of S" may hold pseudo-elements where the enclosing list may (top level, not inside :not()).
        l.allowPseudoElements = rules.allowPseudoElements;
        return nthArgs(args, l, s);
      case PseudoClass::Lang: {   // Selectors 4 §7.2, Chrome: one <ident> (see the file comment)
        AtomicString v;
        if (!singleIdent(args, v)) return false;
        s.identList.push_back(v);
        return true;
      }
      case PseudoClass::ActiveViewTransitionType: {   // View Transitions 2 §3.4: <custom-ident>#, not "*"
        return identList(args, s.identList, true);
      }
      case PseudoClass::HeadingFunction: {   // HTML/Selectors 5 :heading(<integer>#)
        TokenRange r = args.trimmed();
        while (!r.atEnd()) {
          const Token& t = r.consumeIncludingWhitespace();
          if (t.type != TokenType::Number || t.numericKind != NumericKind::Integer || t.number < 1 || t.number > 1e9)
            return false;
          s.identList.push_back(AtomicString(String::number(static_cast<int>(t.number))));
          if (!r.atEnd() && (r.consumeIncludingWhitespace().type != TokenType::Comma || r.atEnd())) return false;
        }
        return !s.identList.empty();
      }
      default:   // :dir(<ident>) (§7.1, any identifier, kept as written), :state(<ident>) (CSS Custom States)
        return singleIdent(args, s.value);
    }
  }

  // Selectors 4 §14.4: :nth-child(<an+b> [of <complex-real-selector-list>]?); the of-form only for the -child
  // variants. An+B itself is CSS Syntax 3 §6 (parser/an_plus_b).
  bool nthArgs(TokenRange args, ListRules l, SimpleSelector& s) {
    TokenRange r = args;
    auto nth = parseAnPlusB(r);
    if (!nth) return false;
    bool ofAllowed = s.pseudoClass == PseudoClass::NthChild || s.pseudoClass == PseudoClass::NthLastChild;
    r.consumeWhitespace();
    if (r.atEnd()) {
      s.nth = std::make_shared<const NthData>(std::move(*nth));
      return true;
    }
    // Chrome compares "of" case-sensitively.
    const Token& of = r.peek();
    if (!ofAllowed || !isIdent(of) || !(of.value == StringView(u"of"))) return false;
    r.consumeIncludingWhitespace();
    nth->of = argumentList(r, l);
    if (!nth->of) return false;
    s.nth = std::make_shared<const NthData>(std::move(*nth));
    return true;
  }

  ParserMode mode_;
  const NamespaceMap* namespaces_;
  int depth_ = 0;          // selector-argument nesting depth
  bool tooDeep_ = false;   // set once any argument passes the cap: the whole selector is invalid
};

}  // namespace

RefPtr<const SelectorList> parseSelectorList(TokenRange range, const SelectorParserContext& ctx) {
  ListRules rules;
  rules.forgiving = ctx.forgiving;
  rules.relative = ctx.relative;
  rules.nested = ctx.nested && !ctx.relative;
  rules.allowPseudoElements = ctx.allowPseudoElements;
  rules.disallowHas = ctx.relative;
  SelectorParser p(ctx.mode, ctx.namespaces);
  return p.parseList(range, rules);
}

// CSS Paged Media 3 §4.2: <page-selector-list> = <page-selector>#, <page-selector> = [ <ident-token>? <pseudo-page>* ]!
// (no whitespace inside one page selector), <pseudo-page> = : [ left | right | first | blank ] (ASCII
// case-insensitive). An empty prelude is an empty list.
RefPtr<const SelectorList> parsePageSelectors(TokenRange range) {
  std::vector<SimpleSelector> simples;
  std::vector<uint32_t> starts;
  range = range.trimmed();
  if (range.atEnd()) return SelectorList::createPageSelectors({}, {});
  while (true) {
    range.consumeWhitespace();
    std::vector<SimpleSelector> compound;
    if (isIdent(range.peek())) {
      SimpleSelector s;
      s.match = SelectorMatch::Tag;
      s.name = AtomicString(range.consume().value);
      s.lowerName = s.name;   // page names are case-sensitive
      compound.push_back(std::move(s));
    }
    while (range.peek().type == TokenType::Colon) {
      range.consume();
      const Token& t = range.consume();
      if (!isIdent(t)) return nullptr;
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
    simples.insert(simples.end(), std::make_move_iterator(compound.rbegin()), std::make_move_iterator(compound.rend()));
    if (range.atEnd()) break;
    if (range.consume().type != TokenType::Comma) return nullptr;
  }
  return SelectorList::createPageSelectors(std::move(simples), std::move(starts));
}

}  // namespace web::css
