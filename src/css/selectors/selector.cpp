// SelectorList storage, specificity (Selectors 4 §16, CSS Scoping 1 §3.2.1/§3.3, CSS Nesting 1 §5, CSS Paged
// Media 3 §4.2) and serialization (CSSOM §6.7.1 "serialize a selector", with Chrome 156's choices: type selectors
// and attribute names lowercased, as Blink does at parse time in HTML documents; "*" omitted when other simple
// selectors share its compound, unless it carries an explicit namespace prefix).
#include "css/selectors/selector.h"

#include <algorithm>

#include "css/om/serialize.h"

namespace web::css {

namespace {

void markLastAndSpecificities(std::vector<SimpleSelector>& simples, const std::vector<uint32_t>& starts) {
  for (size_t i = 0; i < starts.size(); ++i) {
    uint32_t end = i + 1 < starts.size() ? starts[i + 1] : static_cast<uint32_t>(simples.size());
    if (end > starts[i]) simples[end - 1].isLastInComplex = true;
  }
}

}  // namespace

RefPtr<const SelectorList> SelectorList::create(std::vector<SimpleSelector> simples, std::vector<uint32_t> starts) {
  RefPtr<SelectorList> l = adoptRef(new SelectorList());
  markLastAndSpecificities(simples, starts);
  l->simples_ = std::move(simples);
  l->starts_ = std::move(starts);
  for (size_t i = 0; i < l->starts_.size(); ++i) {
    ComplexSelectorView v = l->at(i);
    l->specificities_.push_back(computeSpecificity(v.rightmost, v.length));
  }
  return l;
}

// CSS Paged Media 3 §4.2: "(f, g, h)": f = 1 for a page type name, g = the number of :first and :blank, h = the
// number of :left and :right.
RefPtr<const SelectorList> SelectorList::createPageSelectors(std::vector<SimpleSelector> simples,
                                                             std::vector<uint32_t> starts) {
  RefPtr<SelectorList> l = adoptRef(new SelectorList());
  markLastAndSpecificities(simples, starts);
  l->simples_ = std::move(simples);
  l->starts_ = std::move(starts);
  for (size_t i = 0; i < l->starts_.size(); ++i) {
    ComplexSelectorView v = l->at(i);
    uint32_t f = 0, g = 0, h = 0;
    for (uint32_t k = 0; k < v.length; ++k) {
      const SimpleSelector& s = v.rightmost[k];
      if (s.match == SelectorMatch::Tag) ++f;
      else if (s.pseudoClass == PseudoClass::PageFirst || s.pseudoClass == PseudoClass::PageBlank) ++g;
      else ++h;
    }
    l->specificities_.push_back(packSpecificity(f, g, h));
  }
  return l;
}

ComplexSelectorView SelectorList::at(size_t i) const {
  uint32_t start = starts_[i];
  uint32_t end = i + 1 < starts_.size() ? starts_[i + 1] : static_cast<uint32_t>(simples_.size());
  return ComplexSelectorView{simples_.data() + start, end - start, i < specificities_.size() ? specificities_[i] : 0};
}

uint32_t SelectorList::maximumSpecificity() const {
  uint32_t m = 0;
  for (uint32_t s : specificities_) m = std::max(m, s);
  return m;
}

bool SelectorList::hasNesting() const {
  for (const SimpleSelector& s : simples_) {
    if (s.match == SelectorMatch::Nesting) return true;
    if (s.argument && s.argument->hasNesting()) return true;
    if (s.nth && s.nth->of && s.nth->of->hasNesting()) return true;
  }
  return false;
}

String SelectorList::serialize() const {
  StringBuilder b;
  for (size_t i = 0; i < size(); ++i) {
    if (i) b.append(", ");
    ComplexSelectorView v = at(i);
    b.append(serializeComplexSelector(v.rightmost, v.length));
  }
  return b.releaseString();
}

namespace {

// Maximum specificity of an argument list, recomputed when `&` has a value (otherwise the stored one).
uint32_t listSpecificity(const SelectorList& l, uint32_t nesting) {
  if (!nesting) return l.maximumSpecificity();
  uint32_t m = 0;
  for (size_t i = 0; i < l.size(); ++i) {
    ComplexSelectorView v = l.at(i);
    m = std::max(m, computeSpecificity(v.rightmost, v.length, nesting));
  }
  return m;
}

}  // namespace

uint32_t computeSpecificity(const SimpleSelector* s, uint32_t length) { return computeSpecificity(s, length, 0); }

// Selectors 4 §16 "calculate a selector's specificity": a = ids, b = classes, attributes and pseudo-classes, c =
// type selectors and pseudo-elements; :is()/:not()/:has() count their most specific argument, :where() nothing,
// :nth-child(An+B of S) a pseudo-class plus S's most specific selector. CSS Scoping 1: :host() and :host-context()
// count a pseudo-class plus the argument, ::slotted() a pseudo-element plus the argument. CSS Nesting 1 §5: `&`
// counts the parent list's maximum (`nesting`). Blink: :-webkit-any() counts as one pseudo-class.
uint32_t computeSpecificity(const SimpleSelector* s, uint32_t length, uint32_t nesting) {
  uint32_t a = 0, b = 0, c = 0;
  auto addPacked = [&](uint32_t packed) {
    a += packed >> 20;
    b += (packed >> 10) & 1023;
    c += packed & 1023;
  };
  for (uint32_t i = 0; i < length; ++i) {
    const SimpleSelector& x = s[i];
    switch (x.match) {
      case SelectorMatch::Id: ++a; break;
      case SelectorMatch::Tag: ++c; break;
      case SelectorMatch::Universal: break;
      case SelectorMatch::Nesting: addPacked(nesting); break;
      case SelectorMatch::PseudoElement:
        ++c;
        if (x.pseudoElement == PseudoElement::Slotted && x.argument) addPacked(listSpecificity(*x.argument, nesting));
        break;
      case SelectorMatch::PseudoClass:
        switch (x.pseudoClass) {
          case PseudoClass::Where: break;
          case PseudoClass::Is:
          case PseudoClass::Not:
          case PseudoClass::Has:
            if (x.argument) addPacked(listSpecificity(*x.argument, nesting));
            break;
          case PseudoClass::NthChild:
          case PseudoClass::NthLastChild:
            ++b;
            if (x.nth && x.nth->of) addPacked(listSpecificity(*x.nth->of, nesting));
            break;
          case PseudoClass::HostFunction:
          case PseudoClass::HostContext:
            ++b;
            if (x.argument) addPacked(listSpecificity(*x.argument, nesting));
            break;
          default: ++b; break;
        }
        break;
      default: ++b; break;   // classes and attribute selectors
    }
  }
  return packSpecificity(a, b, c);
}

namespace {

void serializeIdentList(const std::vector<AtomicString>& list, const char* separator, StringBuilder& b) {
  for (size_t i = 0; i < list.size(); ++i) {
    if (i) b.append(separator);
    serializeIdentifier(list[i].view(), b);
  }
}

// An identifier argument, where a lone "*" (::scroll-button(*), ::view-transition-group(*)) stays unescaped.
void serializeNameOrStar(const AtomicString& v, StringBuilder& b) {
  if (v == "*") b.append(u'*');
  else serializeIdentifier(v.view(), b);
}

void serializePrefix(const AtomicString& prefix, bool attribute, StringBuilder& b) {
  if (prefix.isNull()) return;
  if (prefix.isEmpty()) {
    if (!attribute) b.append(u'|');   // "[|a]" is the same as "[a]"
    return;
  }
  serializeNameOrStar(prefix, b);
  b.append(u'|');
}

// CSS Syntax 3 §6 / CSSOM: An+B as "<a>n+<b>", with "n", "-n" and a bare <b> where they apply.
void serializeNth(const NthData& n, StringBuilder& b) {
  if (n.a == 0) {
    b.appendNumber(n.b);
  } else {
    if (n.a == -1) b.append(u'-');
    else if (n.a != 1) b.appendNumber(n.a);
    b.append(u'n');
    if (n.b > 0) {
      b.append(u'+');
      b.appendNumber(n.b);
    } else if (n.b < 0) {
      b.appendNumber(n.b);
    }
  }
  if (n.of) {
    b.append(" of ");
    b.append(n.of->serialize());
  }
}

void serializePseudoElement(const SimpleSelector& s, StringBuilder& b) {
  b.append("::");
  if (s.pseudoElement == PseudoElement::WebkitCustom || s.pseudoElement == PseudoElement::InternalCustom) {
    serializeIdentifier(s.value.view(), b);
    return;
  }
  b.appendLatin1(pseudoElementName(s.pseudoElement));
  if (!isPseudoElementFunctional(s.pseudoElement)) return;
  b.append(u'(');
  switch (s.pseudoElement) {
    case PseudoElement::Slotted:
    case PseudoElement::CueFunction:
      if (s.argument) b.append(s.argument->serialize());
      break;
    case PseudoElement::Part: serializeIdentList(s.identList, " ", b); break;
    case PseudoElement::ViewTransitionGroup:
    case PseudoElement::ViewTransitionImagePair:
    case PseudoElement::ViewTransitionOld:
    case PseudoElement::ViewTransitionNew:
    case PseudoElement::ViewTransitionGroupChildren:
      serializeNameOrStar(s.value, b);
      for (const AtomicString& c : s.identList) {
        b.append(u'.');
        serializeIdentifier(c.view(), b);
      }
      break;
    default: serializeNameOrStar(s.value, b); break;   // ::highlight(), ::scroll-button(), ::picker()
  }
  b.append(u')');
}

void serializePseudoClass(const SimpleSelector& s, StringBuilder& b) {
  b.append(u':');
  b.appendLatin1(pseudoClassName(s.pseudoClass));
  if (!isPseudoClassFunctional(s.pseudoClass)) return;
  b.append(u'(');
  if (s.nth) {
    serializeNth(*s.nth, b);
  } else if (s.argument) {
    b.append(s.argument->serialize());
  } else if (s.pseudoClass == PseudoClass::HeadingFunction) {
    for (size_t i = 0; i < s.identList.size(); ++i) {   // integers, kept as digits
      if (i) b.append(", ");
      b.append(s.identList[i].view());
    }
  } else if (!s.identList.empty()) {
    serializeIdentList(s.identList, ", ", b);   // :lang(), :active-view-transition-type()
  } else {
    serializeIdentifier(s.value.view(), b);     // :dir(), :state()
  }
  b.append(u')');
}

void serializeSimple(const SimpleSelector& s, StringBuilder& b) {
  switch (s.match) {
    case SelectorMatch::Universal:
      serializePrefix(s.namespacePrefix, false, b);
      b.append(u'*');
      return;
    case SelectorMatch::Tag:
      serializePrefix(s.namespacePrefix, false, b);
      serializeIdentifier(s.lowerName.view(), b);
      return;
    case SelectorMatch::Id:
      b.append(u'#');
      serializeIdentifier(s.value.view(), b);
      return;
    case SelectorMatch::Class:
      b.append(u'.');
      serializeIdentifier(s.value.view(), b);
      return;
    case SelectorMatch::Nesting: b.append(u'&'); return;
    case SelectorMatch::PseudoElement: serializePseudoElement(s, b); return;
    case SelectorMatch::PseudoClass: serializePseudoClass(s, b); return;
    default: break;
  }
  // Attribute selectors: CSSOM §6.7.1 step 3 (the value as a string, then " i" for the case flag).
  b.append(u'[');
  serializePrefix(s.namespacePrefix, true, b);
  serializeIdentifier(s.lowerName.view(), b);
  const char* op = nullptr;
  switch (s.match) {
    case SelectorMatch::AttributeEquals: op = "="; break;
    case SelectorMatch::AttributeIncludes: op = "~="; break;
    case SelectorMatch::AttributeDashMatch: op = "|="; break;
    case SelectorMatch::AttributePrefix: op = "^="; break;
    case SelectorMatch::AttributeSuffix: op = "$="; break;
    case SelectorMatch::AttributeSubstring: op = "*="; break;
    default: break;
  }
  if (op) {
    b.append(op);
    serializeString(s.value.view(), b);
    if (s.attributeCase == AttributeCase::Insensitive) b.append(" i");
    if (s.attributeCase == AttributeCase::Sensitive) b.append(" s");
  }
  b.append(u']');
}

const char* combinatorText(Combinator c) {
  switch (c) {
    case Combinator::Descendant:
    case Combinator::RelativeDescendant: return " ";
    case Combinator::Child:
    case Combinator::RelativeChild: return " > ";
    case Combinator::NextSibling:
    case Combinator::RelativeNextSibling: return " + ";
    case Combinator::SubsequentSibling:
    case Combinator::RelativeSubsequentSibling: return " ~ ";
    default: return "";
  }
}

bool isRelative(Combinator c) {
  return c == Combinator::RelativeDescendant || c == Combinator::RelativeChild ||
         c == Combinator::RelativeNextSibling || c == Combinator::RelativeSubsequentSibling;
}

bool joinsWrittenCompound(Combinator c) { return c == Combinator::SubSelector || c == Combinator::ShadowPseudo; }

}  // namespace

// CSSOM §6.7.1: compounds left to right with " ", " > ", " + ", " ~ " between them; a leading relative combinator
// (:has() arguments) without its leading space. A written compound spans the ShadowPseudo split.
String serializeComplexSelector(const SimpleSelector* s, uint32_t length) {
  if (length == 0) return String::emptyString();
  StringBuilder b;
  Combinator leading = s[length - 1].relation;
  if (isRelative(leading) && leading != Combinator::RelativeDescendant) b.append(combinatorText(leading) + 1);
  int64_t end = static_cast<int64_t>(length) - 1;
  while (end >= 0) {
    int64_t begin = end;
    while (begin > 0 && joinsWrittenCompound(s[begin - 1].relation)) --begin;
    // Entries [begin, end] form one written compound, in reverse written order.
    bool alone = begin == end;
    for (int64_t i = end; i >= begin; --i) {
      if (s[i].match == SelectorMatch::Universal && !alone && s[i].namespacePrefix.isNull()) continue;
      serializeSimple(s[i], b);
    }
    if (begin > 0) b.append(combinatorText(s[begin - 1].relation));
    end = begin - 1;
  }
  return b.releaseString();
}

}  // namespace web::css
