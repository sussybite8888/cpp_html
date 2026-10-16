// Selectors (Selectors 4/5, CSS Nesting, CSS Scoping, CSS Pseudo 4): the
// parsed representation, specificity and serialization. Owned later by
// css-selectors.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/an_plus_b.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/selectors/pseudo.h"

namespace web::css {

enum class SelectorMatch : uint8_t { Universal, Tag, Id, Class, AttributeExists, AttributeEquals,
  AttributeIncludes, AttributeDashMatch, AttributePrefix, AttributeSuffix, AttributeSubstring, PseudoClass,
  PseudoElement, Nesting /* & */ };
enum class Combinator : uint8_t { SubSelector /* same compound */, Descendant, Child, NextSibling,
  SubsequentSibling, ShadowPseudo /* into a shadow tree: ::part, ::slotted, UA shadow pseudo */,
  RelativeDescendant, RelativeChild, RelativeNextSibling, RelativeSubsequentSibling /* :has() arguments */ };
enum class AttributeCase : uint8_t { Default, Insensitive, Sensitive };

struct SimpleSelector {                // stored right-to-left (subject compound first), as Blink does
  SelectorMatch match = SelectorMatch::Universal;
  Combinator relation = Combinator::SubSelector;  // relation to the NEXT entry (the one further left)
  bool isLastInComplex = false;
  AttributeCase attributeCase = AttributeCase::Default;
  PseudoClass pseudoClass{};
  PseudoElement pseudoElement{};
  AtomicString namespaceURI;           // Tag/Attribute: null = any namespace, empty = no namespace
  AtomicString name;                   // tag or attribute local name as written
  AtomicString lowerName;              // ASCII-lowercased (HTML elements in HTML documents match this)
  AtomicString value;                  // id, class, attribute value, ident argument (:dir, :state, ::highlight)
  std::vector<AtomicString> identList; // :lang() ranges, ::part() names, :active-view-transition-type() types
  std::shared_ptr<const NthData> nth;  // :nth-child/... (with optional "of S")
  RefPtr<const class SelectorList> argument; // :is/:where/:not/:has/:host()/:host-context()/::slotted()/::cue()
};

struct ComplexSelectorView { const SimpleSelector* rightmost; uint32_t length; uint32_t specificity; };

// Selectors 4 §16: (a, b, c) packed as a << 20 | b << 10 | c, each saturating at 1023.
inline constexpr uint32_t packSpecificity(uint32_t a, uint32_t b, uint32_t c) {
  auto sat = [](uint32_t v) { return v > 1023u ? 1023u : v; };
  return sat(a) << 20 | sat(b) << 10 | sat(c);
}

class SelectorList final : public RefCounted<SelectorList> {
 public:
  size_t size() const { return starts_.size(); }               // number of complex selectors
  ComplexSelectorView at(size_t) const;
  uint32_t maximumSpecificity() const;       // for :is()/:not()/:has() and nesting
  bool empty() const { return starts_.empty(); }   // valid but empty forgiving list (":is()")
  bool hasNesting() const;
  String serialize() const;                  // CSSOM §6.7.1
  // `simples` holds every complex selector right-to-left; `starts` the index
  // of each complex selector's rightmost simple selector.
  static RefPtr<const SelectorList> create(std::vector<SimpleSelector> simples, std::vector<uint32_t> starts);
  const std::vector<SimpleSelector>& simples() const { return simples_; }

 private:
  SelectorList() = default;
  std::vector<SimpleSelector> simples_;
  std::vector<uint32_t> starts_;
  std::vector<uint32_t> specificities_;
};

// Specificity of one complex selector (Selectors 4 §16, with :is/:not/:has
// taking their most specific argument, :where zero, and nth-child "of S").
uint32_t computeSpecificity(const SimpleSelector* rightmost, uint32_t length);

// Serializes one complex selector (CSSOM §6.7.1 "serialize a selector").
String serializeComplexSelector(const SimpleSelector* rightmost, uint32_t length);

}  // namespace web::css
