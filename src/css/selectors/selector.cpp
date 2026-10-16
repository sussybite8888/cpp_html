// SelectorList storage, specificity (Selectors 4 §16) and serialization
// (CSSOM §6.7.1). Owned later by css-selectors.
#include "css/selectors/selector.h"

#include <algorithm>

#include "css/om/serialize.h"

namespace web::css {

RefPtr<const SelectorList> SelectorList::create(std::vector<SimpleSelector> simples, std::vector<uint32_t> starts) {
  RefPtr<SelectorList> l = adoptRef(new SelectorList());
  l->simples_ = std::move(simples);
  l->starts_ = std::move(starts);
  for (size_t i = 0; i < l->starts_.size(); ++i) {
    uint32_t end = i + 1 < l->starts_.size() ? l->starts_[i + 1] : static_cast<uint32_t>(l->simples_.size());
    if (end > l->starts_[i]) l->simples_[end - 1].isLastInComplex = true;
  }
  for (size_t i = 0; i < l->starts_.size(); ++i) {
    ComplexSelectorView v = l->at(i);
    l->specificities_.push_back(computeSpecificity(v.rightmost, v.length));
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

// Selectors 4 §16 "calculate a selector's specificity".
uint32_t computeSpecificity(const SimpleSelector* s, uint32_t length) {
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
      case SelectorMatch::Universal:
      case SelectorMatch::Nesting: break;
      case SelectorMatch::PseudoElement:
        ++c;
        if (x.argument) addPacked(x.argument->maximumSpecificity());   // ::slotted(), ::cue()
        break;
      case SelectorMatch::PseudoClass:
        switch (x.pseudoClass) {
          case PseudoClass::Where: break;
          case PseudoClass::Is:
          case PseudoClass::Not:
          case PseudoClass::Has:
            if (x.argument) addPacked(x.argument->maximumSpecificity());
            break;
          case PseudoClass::NthChild:
          case PseudoClass::NthLastChild:
            ++b;
            if (x.nth && x.nth->of) addPacked(x.nth->of->maximumSpecificity());
            break;
          case PseudoClass::HostFunction:
          case PseudoClass::HostContext:
            ++b;
            if (x.argument) addPacked(x.argument->maximumSpecificity());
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

void serializeArgumentList(const SelectorList& l, StringBuilder& b) { b.append(l.serialize()); }

void serializeSimple(const SimpleSelector& s, StringBuilder& b) {
  switch (s.match) {
    case SelectorMatch::Universal: b.append(u'*'); return;
    case SelectorMatch::Tag: serializeIdentifier(s.name.view(), b); return;
    case SelectorMatch::Id:
      b.append(u'#');
      serializeIdentifier(s.value.view(), b);
      return;
    case SelectorMatch::Class:
      b.append(u'.');
      serializeIdentifier(s.value.view(), b);
      return;
    case SelectorMatch::Nesting: b.append(u'&'); return;
    case SelectorMatch::PseudoElement: {
      b.append("::");
      if (s.pseudoElement == PseudoElement::WebkitCustom || s.pseudoElement == PseudoElement::InternalCustom) {
        serializeIdentifier(s.value.view(), b);
        return;
      }
      b.appendLatin1(pseudoElementName(s.pseudoElement));
      if (isPseudoElementFunctional(s.pseudoElement)) {
        b.append(u'(');
        if (s.argument) {
          serializeArgumentList(*s.argument, b);
        } else if (!s.identList.empty()) {
          for (size_t i = 0; i < s.identList.size(); ++i) {
            if (i) b.append(u' ');
            serializeIdentifier(s.identList[i].view(), b);
          }
        } else {
          serializeIdentifier(s.value.view(), b);
        }
        b.append(u')');
      }
      return;
    }
    case SelectorMatch::PseudoClass: {
      b.append(u':');
      b.appendLatin1(pseudoClassName(s.pseudoClass));
      if (!isPseudoClassFunctional(s.pseudoClass)) return;
      b.append(u'(');
      if (s.nth) {
        const NthData& n = *s.nth;
        if (n.a == 0) {
          b.appendNumber(n.b);
        } else {
          if (n.a == -1) {
            b.append(u'-');
          } else if (n.a != 1) {
            b.appendNumber(n.a);
          }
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
          serializeArgumentList(*n.of, b);
        }
      } else if (s.argument) {
        serializeArgumentList(*s.argument, b);
      } else if (!s.identList.empty()) {
        for (size_t i = 0; i < s.identList.size(); ++i) {
          if (i) b.append(", ");
          serializeIdentifier(s.identList[i].view(), b);
        }
      } else {
        serializeIdentifier(s.value.view(), b);
      }
      b.append(u')');
      return;
    }
    default: break;
  }
  // Attribute selectors.
  b.append(u'[');
  serializeIdentifier(s.name.view(), b);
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

}  // namespace

// CSSOM §6.7.1: compounds left to right, a universal selector omitted when
// other simple selectors follow it in the compound.
String serializeComplexSelector(const SimpleSelector* s, uint32_t length) {
  StringBuilder b;
  if (length == 0) return String::emptyString();
  // The leftmost entry's relation is the leading relative combinator (:has()).
  Combinator leading = s[length - 1].relation;
  if (isRelative(leading) && leading != Combinator::RelativeDescendant) {
    String t(combinatorText(leading));
    b.append(t.substring(1));   // "> " without the leading space
  }
  // Walk compounds from the left (highest index) to the right.
  int64_t end = static_cast<int64_t>(length) - 1;
  while (end >= 0) {
    int64_t begin = end;
    while (begin > 0 && s[begin - 1].relation == Combinator::SubSelector) --begin;
    // Entries [begin, end] form one compound in reverse written order.
    bool onlyUniversal = begin == end;
    for (int64_t i = end; i >= begin; --i) {
      if (s[i].match == SelectorMatch::Universal && !onlyUniversal && s[i].namespaceURI.isNull()) continue;
      serializeSimple(s[i], b);
    }
    if (begin > 0) {
      Combinator c = s[begin - 1].relation;
      if (c != Combinator::ShadowPseudo) b.append(combinatorText(c));
    }
    end = begin - 1;
  }
  return b.releaseString();
}

}  // namespace web::css
