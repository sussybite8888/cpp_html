// Naive right-to-left selector matching (Selectors 4 §3, §4-§15). Created by w0-style; owned by
// style-selectors-invalidation, which replaces this with the cached, flag-recording matcher of style.md §6 (CSS
// Scoping rules, UA shadow pseudo-elements, :has() argument-shape limits). :visited never matches (ARCHITECTURE.md
// §15).
#include "style/selector/selector_checker.h"

#include <string_view>

#include "dom/document.h"
#include "dom/node_traversal.h"

namespace web::style {

namespace {

using css::Combinator;
using css::PseudoClass;
using css::SelectorMatch;
using css::SimpleSelector;

bool htmlCaseRules(const dom::Element& e) { return e.isHTMLElement() && e.document().isHTMLDocument(); }

bool equalsMaybeIgnoringCase(StringView a, StringView b, bool ignoreCase) {
  if (a.size() != b.size()) return false;
  if (!ignoreCase) return a == b;
  for (size_t i = 0; i < a.size(); ++i) {
    char16_t x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = static_cast<char16_t>(x + 32);
    if (y >= 'A' && y <= 'Z') y = static_cast<char16_t>(y + 32);
    if (x != y) return false;
  }
  return true;
}

bool isWhitespace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// Selectors 4 §6.1-§6.3 attribute value comparisons.
bool attributeValueMatches(const SimpleSelector& s, StringView value) {
  const bool ic = s.attributeCase == css::AttributeCase::Insensitive;
  StringView want = s.value.view();
  switch (s.match) {
    case SelectorMatch::AttributeExists: return true;
    case SelectorMatch::AttributeEquals: return equalsMaybeIgnoringCase(value, want, ic);
    case SelectorMatch::AttributeIncludes: {
      if (want.empty()) return false;
      size_t i = 0;
      while (i < value.size()) {
        while (i < value.size() && isWhitespace(value[i])) ++i;
        size_t start = i;
        while (i < value.size() && !isWhitespace(value[i])) ++i;
        if (i > start && equalsMaybeIgnoringCase(value.substr(start, i - start), want, ic)) return true;
      }
      return false;
    }
    case SelectorMatch::AttributeDashMatch:
      if (equalsMaybeIgnoringCase(value, want, ic)) return true;
      return value.size() > want.size() && value[want.size()] == '-' &&
             equalsMaybeIgnoringCase(value.substr(0, want.size()), want, ic);
    case SelectorMatch::AttributePrefix:
      return !want.empty() && value.size() >= want.size() &&
             equalsMaybeIgnoringCase(value.substr(0, want.size()), want, ic);
    case SelectorMatch::AttributeSuffix:
      return !want.empty() && value.size() >= want.size() &&
             equalsMaybeIgnoringCase(value.substr(value.size() - want.size()), want, ic);
    case SelectorMatch::AttributeSubstring: {
      if (want.empty() || value.size() < want.size()) return false;
      for (size_t i = 0; i + want.size() <= value.size(); ++i) {
        if (equalsMaybeIgnoringCase(value.substr(i, want.size()), want, ic)) return true;
      }
      return false;
    }
    default: return false;
  }
}

bool matchAttribute(const SimpleSelector& s, const dom::Element& e) {
  const bool html = htmlCaseRules(e);
  for (const dom::Attribute& attr : e.attributes()) {
    const AtomicString& local = attr.name.localName();
    if (!(local == (html ? s.lowerName : s.name))) continue;
    if (!s.namespaceURI.isNull() && !(attr.name.namespaceURI().view() == s.namespaceURI.view())) continue;
    if (attributeValueMatches(s, attr.value.view())) return true;
  }
  return false;
}

bool namespaceMatches(const SimpleSelector& s, const dom::Element& e) {
  return s.namespaceURI.isNull() || e.namespaceURI().view() == s.namespaceURI.view();
}

bool inclusiveFlatAncestor(const dom::Element* descendant, const dom::Element& ancestor) {
  for (const dom::Element* n = descendant; n; n = dom::FlatTreeTraversal::parentElement(*n)) {
    if (n == &ancestor) return true;
  }
  return false;
}

// Selectors 4 §14.4 :nth-*(): 1-based index among (optionally same-type, optionally "of S") siblings.
int nthIndex(const SimpleSelector& s, const dom::Element& e, bool fromEnd, bool ofType, MatchContext& ctx) {
  int index = 1;
  for (const dom::Element* sib = fromEnd ? e.nextElementSibling() : e.previousElementSibling(); sib;
       sib = fromEnd ? sib->nextElementSibling() : sib->previousElementSibling()) {
    if (ofType && !sib->hasTagName(e.tagQName())) continue;
    if (s.nth && s.nth->of && !SelectorChecker::matchList(*s.nth->of, *sib, ctx)) continue;
    ++index;
  }
  return index;
}

bool matchFrom(const SimpleSelector* sel, uint32_t remaining, const dom::Element& e, MatchContext& ctx);

bool matchPseudoClass(const SimpleSelector& s, const dom::Element& e, MatchContext& ctx) {
  dom::Document& doc = e.document();
  switch (s.pseudoClass) {
    case PseudoClass::Root: return doc.documentElement() == &e;
    case PseudoClass::Scope:
    case PseudoClass::Is: case PseudoClass::Where: case PseudoClass::WebkitAny:
    case PseudoClass::Not:
      break;  // below
    case PseudoClass::Empty: {
      for (dom::Node* c = e.firstChild(); c; c = c->nextSibling()) {
        if (c->isElementNode()) return false;
        if (c->isTextNode() && !c->textContent().isEmpty()) return false;
      }
      return true;
    }
    case PseudoClass::FirstChild: return !e.previousElementSibling();
    case PseudoClass::LastChild: return !e.nextElementSibling();
    case PseudoClass::OnlyChild: return !e.previousElementSibling() && !e.nextElementSibling();
    case PseudoClass::FirstOfType: return nthIndex(s, e, false, true, ctx) == 1;
    case PseudoClass::LastOfType: return nthIndex(s, e, true, true, ctx) == 1;
    case PseudoClass::OnlyOfType: return nthIndex(s, e, false, true, ctx) == 1 && nthIndex(s, e, true, true, ctx) == 1;
    case PseudoClass::NthChild:
    case PseudoClass::NthLastChild:
    case PseudoClass::NthOfType:
    case PseudoClass::NthLastOfType: {
      if (!s.nth) return false;
      const bool fromEnd = s.pseudoClass == PseudoClass::NthLastChild || s.pseudoClass == PseudoClass::NthLastOfType;
      const bool ofType = s.pseudoClass == PseudoClass::NthOfType || s.pseudoClass == PseudoClass::NthLastOfType;
      if (s.nth->of && !SelectorChecker::matchList(*s.nth->of, e, ctx)) return false;
      return s.nth->matchesIndex(nthIndex(s, e, fromEnd, ofType, ctx));
    }
    case PseudoClass::AnyLink: case PseudoClass::WebkitAnyLink: case PseudoClass::Link: return e.isLink();
    case PseudoClass::Visited: return false;  // every link is unvisited (privacy and determinism)
    case PseudoClass::Hover: return inclusiveFlatAncestor(doc.hoverElement(), e);
    case PseudoClass::Active: return inclusiveFlatAncestor(doc.activeHoverElement(), e);
    case PseudoClass::Focus: return doc.focusedElement() == &e;
    case PseudoClass::FocusWithin: return inclusiveFlatAncestor(doc.focusedElement(), e);
    case PseudoClass::Target: return doc.cssTarget() == &e;
    case PseudoClass::TargetWithin: return inclusiveFlatAncestor(doc.cssTarget(), e);
    case PseudoClass::Enabled: return e.isFormControl() && !e.isDisabledFormControl();
    case PseudoClass::Disabled: return e.isDisabledFormControl();
    case PseudoClass::ReadWrite: return e.matchesReadWritePseudo();
    case PseudoClass::ReadOnly: return !e.matchesReadWritePseudo();
    case PseudoClass::Valid: return e.isFormControl() && e.matchesValidityPseudo(true);
    case PseudoClass::Invalid: return e.isFormControl() && e.matchesValidityPseudo(false);
    case PseudoClass::Defined: return e.isDefined();
    case PseudoClass::InternalIsHtml: case PseudoClass::InternalHtmlDocument: return doc.isHTMLDocument();
    default: return false;  // :has(), :lang(), :dir(), :host, checked, open, ...: style-selectors-invalidation
  }
  switch (s.pseudoClass) {
    case PseudoClass::Scope: return ctx.scope ? ctx.scope == &e : doc.documentElement() == &e;
    case PseudoClass::Not: return s.argument && !SelectorChecker::matchList(*s.argument, e, ctx);
    default: return s.argument && SelectorChecker::matchList(*s.argument, e, ctx);  // :is() :where() :-webkit-any()
  }
}

bool matchSimple(const SimpleSelector& s, const dom::Element& e, MatchContext& ctx) {
  switch (s.match) {
    case SelectorMatch::Universal: return namespaceMatches(s, e);
    case SelectorMatch::Tag:
      return namespaceMatches(s, e) && e.localName() == (htmlCaseRules(e) ? s.lowerName : s.name);
    case SelectorMatch::Id:
      return e.hasID() && equalsMaybeIgnoringCase(e.idAttribute().view(), s.value.view(), e.document().inQuirksMode());
    case SelectorMatch::Class: {
      if (!e.hasClass()) return false;
      const bool quirks = e.document().inQuirksMode();  // Selectors 4 §6.6: quirks mode classes ignore ASCII case
      for (const auto& c : e.classNames()) {
        if (equalsMaybeIgnoringCase(c.view(), s.value.view(), quirks)) return true;
      }
      return false;
    }
    case SelectorMatch::PseudoClass: return matchPseudoClass(s, e, ctx);
    case SelectorMatch::PseudoElement: return ctx.forPseudoElement && s.pseudoElement == ctx.pseudoElement;
    case SelectorMatch::Nesting:  // CSS Nesting 1 §5: a top-level & is :scope
      return ctx.scope ? ctx.scope == &e : e.document().documentElement() == &e;
    default: return matchAttribute(s, e);
  }
}

// Right-to-left over one complex selector (Selectors 4 §16: entries are stored subject compound first; `relation`
// links an entry to the one on its left).
bool matchFrom(const SimpleSelector* sel, uint32_t remaining, const dom::Element& e, MatchContext& ctx) {
  for (uint32_t i = 0;; ++i) {
    if (!matchSimple(sel[i], e, ctx)) return false;
    const Combinator rel = sel[i].relation;
    if (sel[i].isLastInComplex || i + 1 == remaining) return true;
    if (rel == Combinator::SubSelector) continue;
    const SimpleSelector* next = sel + i + 1;
    const uint32_t rest = remaining - i - 1;
    MatchContext outer = ctx;
    outer.forPseudoElement = false;  // pseudo-elements only appear in the subject compound
    switch (rel) {
      case Combinator::Descendant:
        for (const dom::Element* p = e.parentElement(); p; p = p->parentElement()) {
          if (matchFrom(next, rest, *p, outer)) return true;
        }
        return false;
      case Combinator::Child: {
        const dom::Element* p = e.parentElement();
        return p && matchFrom(next, rest, *p, outer);
      }
      case Combinator::NextSibling: {
        const dom::Element* s = e.previousElementSibling();
        return s && matchFrom(next, rest, *s, outer);
      }
      case Combinator::SubsequentSibling:
        for (const dom::Element* s = e.previousElementSibling(); s; s = s->previousElementSibling()) {
          if (matchFrom(next, rest, *s, outer)) return true;
        }
        return false;
      default:
        return false;  // ShadowPseudo (::part, ::slotted, UA shadow pseudo-elements): style-selectors-invalidation
    }
  }
}

}  // namespace

bool SelectorChecker::match(const css::ComplexSelectorView& selector, const dom::Element& element, MatchContext& ctx) {
  return selector.length && matchFrom(selector.rightmost, selector.length, element, ctx);
}

bool SelectorChecker::matchList(const css::SelectorList& list, const dom::Element& element, MatchContext& ctx) {
  for (size_t i = 0; i < list.size(); ++i) {
    if (match(list.at(i), element, ctx)) return true;
  }
  return false;
}

}  // namespace web::style
