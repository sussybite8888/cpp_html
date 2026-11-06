// RuleFeatureSet (docs/design/style.md §7, §7.1), Blink's RuleInvalidationData: for every id, class, attribute and
// pseudo-class in a selector, which elements a change of it can restyle.
//
// A selector is read right to left, keeping the position of the compound in hand relative to the subject:
//   Self         the compound is the subject (.a in `.a`): the feature's set restyles the element itself;
//   Descendants  a tree combinator lies on the way (.a in `.a .b + .c`): the subject is below; the set lists the
//                subject's features;
//   Siblings     only sibling combinators lie next to it (.a in `.a + .b .c`): the set walks following siblings
//                filtered by the next compound (.b), and applies what is below (.c) to those.
// :is()/:where()/:not() arguments are read with the position of the compound they sit in. A list shared by nested
// rules (the expansion of `&`) is read once per position, which keeps deep nesting of one position linear. Sibling
// combinators on every level still multiply the positions, and every nested rule rereads its parents, so reading has a
// budget per sheet: past it the sheet counts as unreadable and any change restyles the document.
#include "style/invalidation/rule_features.h"

#include <algorithm>
#include <set>
#include <tuple>

#include "css/selectors/selector.h"
#include "dom/document.h"

namespace web::style {

using css::Combinator;
using css::PseudoClass;
using css::PseudoElement;
using css::SelectorMatch;
using css::SimpleSelector;

namespace {

uint64_t gEpoch = 1;

constexpr int kMaxExtractionDepth = 200;  // past it the selector is not read, and any change restyles everything

// The budget, in simple selectors read and list items looked at. Every selector brings its share, and a sheet starts with
// plenty for its costly ones; only nested rules that combine sibling combinators and long lists over many levels reach
// the limit. A unit takes about 0.25 µs, so a few KB of hostile CSS cost about 100 ms here, not minutes.
constexpr int64_t kInitialReadCredit = 1 << 19;
constexpr int64_t kReadCreditPerSelector = 64;
constexpr int kFilterBudget = 64;  // list items one compound's filter looks at; universal beyond that

// Enough of a compound's features to find its elements: the most selective kind it has. Empty and `universal` when
// none (or a :not(), which an element matches by not having the feature).
struct Filter {
  std::vector<AtomicString> ids, classes, attributes, tags;
  bool universal = true;
  bool keyed() const { return !ids.empty() || !classes.empty() || !attributes.empty(); }
  void addTo(InvalidationSet& set) const {
    if (universal) return;
    for (const AtomicString& v : ids) set.addId(v);
    for (const AtomicString& v : classes) set.addClass(v);
    for (const AtomicString& v : attributes) set.addAttribute(v);
    for (const AtomicString& v : tags) set.addTagName(v);
  }
};

bool isAttributeMatch(SelectorMatch m) {
  switch (m) {
    case SelectorMatch::AttributeExists: case SelectorMatch::AttributeEquals: case SelectorMatch::AttributeIncludes:
    case SelectorMatch::AttributeDashMatch: case SelectorMatch::AttributePrefix: case SelectorMatch::AttributeSuffix:
    case SelectorMatch::AttributeSubstring: return true;
    default: return false;
  }
}

uint32_t compoundEnd(const SimpleSelector* s, uint32_t i, uint32_t n) {
  uint32_t end = i;
  while (end + 1 < n && !s[end].isLastInComplex && s[end].relation == Combinator::SubSelector) ++end;
  return end;
}

// The union of the filters of a list's subject compounds; universal when any has none. The budget bounds shared lists.
Filter compoundFilter(const SimpleSelector* c, uint32_t n, int& budget);

Filter listFilter(const css::SelectorList& list, int& budget) {
  Filter out;
  out.universal = false;
  if (list.empty()) out.universal = true;
  for (size_t i = 0; i < list.size() && !out.universal; ++i) {
    const css::ComplexSelectorView v = list.at(i);
    if (--budget < 0) {
      out.universal = true;
      break;
    }
    Filter f = compoundFilter(v.rightmost, compoundEnd(v.rightmost, 0, v.length) + 1, budget);
    if (f.universal) {
      out.universal = true;
      break;
    }
    out.ids.insert(out.ids.end(), f.ids.begin(), f.ids.end());
    out.classes.insert(out.classes.end(), f.classes.begin(), f.classes.end());
    out.attributes.insert(out.attributes.end(), f.attributes.begin(), f.attributes.end());
    out.tags.insert(out.tags.end(), f.tags.begin(), f.tags.end());
  }
  return out;
}

Filter compoundFilter(const SimpleSelector* c, uint32_t n, int& budget) {
  Filter out;
  int rank = 0;  // 1 tag, 2 :is(), 3 attribute, 4 class or a shadow part, 5 id
  auto take = [&](int r, Filter f) {
    if (r <= rank) return;
    rank = r;
    out = std::move(f);
    out.universal = false;
  };
  for (uint32_t i = 0; i < n; ++i) {
    const SimpleSelector& s = c[i];
    Filter f;
    if (s.match == SelectorMatch::Id) {
      f.ids.push_back(s.value);
      take(5, std::move(f));
    } else if (s.match == SelectorMatch::Class) {
      f.classes.push_back(s.value);
      take(4, std::move(f));
    } else if (isAttributeMatch(s.match)) {
      f.attributes.push_back(s.lowerName);
      take(3, std::move(f));
    } else if (s.match == SelectorMatch::Tag) {
      f.tags.push_back(s.lowerName);
      take(1, std::move(f));
    } else if (s.match == SelectorMatch::PseudoClass && s.argument &&
               (s.pseudoClass == PseudoClass::Is || s.pseudoClass == PseudoClass::Where || s.pseudoClass == PseudoClass::WebkitAny)) {
      Filter l = listFilter(*s.argument, budget);
      if (!l.universal) take(2, std::move(l));
    } else if (s.match == SelectorMatch::PseudoElement) {
      // The elements in the shadow tree: they name themselves with an attribute.
      if (s.pseudoElement == PseudoElement::Slotted && s.argument) {
        Filter l = listFilter(*s.argument, budget);
        if (!l.universal) take(4, std::move(l));
      } else if (s.pseudoElement == PseudoElement::Part) {
        f.attributes.push_back(AtomicString("part"));
        take(4, std::move(f));
      } else if (css::isShadowCrossingPseudoElement(s.pseudoElement)) {
        f.attributes.push_back(AtomicString("pseudo"));
        take(4, std::move(f));
      }
    }
  }
  return out;
}

struct Position {
  enum class Kind : uint8_t { Self, Siblings, Descendants } kind = Kind::Self;
  const Filter* subject = nullptr;      // the subject compound
  const Filter* siblingTarget = nullptr;  // Siblings: the compound the sibling run lands on
  const void* targetSource = nullptr;   // ... and the simple selectors it came from (stable across shared lists)
  bool targetIsSubject = false;
  unsigned distance = 0;                // Siblings: length of the run (0: unbounded)
  bool crossesShadow = false, crossesSlots = false, nthSiblings = false;
};

// Adds to a Siblings set what a change of a feature at a `Siblings` position must do.
void applyToSiblings(InvalidationSet& siblings, const Position& pos) {
  siblings.widenSiblingDistance(pos.distance);
  if (pos.siblingTarget->universal) siblings.setMatchesAll();
  else pos.siblingTarget->addTo(siblings);
  if (pos.targetIsSubject) {
    siblings.setInvalidatesSelf();
  } else {
    InvalidationSet& below = siblings.ensureDescendants();
    if (pos.subject->universal) below.setWholeSubtreeInvalid();
    else pos.subject->addTo(below);
    if (pos.crossesShadow) below.setCrossesShadowBoundary();
    if (pos.crossesSlots) below.setCrossesSlots();
  }
}

// Adds to `set` what a change of a feature at `pos` must do.
void apply(InvalidationSet& set, const Position& pos) {
  if (pos.nthSiblings) set.setInvalidatesNthSiblings();
  switch (pos.kind) {
    case Position::Kind::Self:
      set.setInvalidatesSelf();
      break;
    case Position::Kind::Descendants:
      if (pos.subject->universal) set.setWholeSubtreeInvalid();
      else pos.subject->addTo(set);
      if (pos.crossesShadow) set.setCrossesShadowBoundary();
      if (pos.crossesSlots) set.setCrossesSlots();
      break;
    case Position::Kind::Siblings:
      applyToSiblings(set.ensureSiblings(), pos);
      break;
  }
}

// The compound on the left of `combinator`, given the position of the compound on its right.
Position extend(const Position& right, Combinator combinator, const Filter& rightFilter, const void* rightSource) {
  Position p = right;
  switch (combinator) {
    case Combinator::NextSibling:
    case Combinator::SubsequentSibling: {
      const unsigned step = combinator == Combinator::NextSibling ? 1 : 0;
      if (right.kind == Position::Kind::Self) {
        p.kind = Position::Kind::Siblings;
        p.distance = step;
        p.siblingTarget = right.subject;
        p.targetSource = right.subject;
        p.targetIsSubject = true;
      } else if (right.kind == Position::Kind::Siblings) {
        p.distance = step && right.distance ? right.distance + step : 0;
      } else {
        p.kind = Position::Kind::Siblings;
        p.distance = step;
        p.siblingTarget = &rightFilter;
        p.targetSource = rightSource;
        p.targetIsSubject = false;
      }
      break;
    }
    default:  // descendant, child; ShadowPseudo: the right compound is in a tree below (or assigned to a slot here)
      p.kind = Position::Kind::Descendants;
      p.targetIsSubject = false;
      break;
  }
  return p;
}

bool isStructural(PseudoClass p) {
  switch (p) {
    case PseudoClass::Empty: case PseudoClass::FirstChild: case PseudoClass::LastChild: case PseudoClass::OnlyChild:
    case PseudoClass::FirstOfType: case PseudoClass::LastOfType: case PseudoClass::OnlyOfType:
    case PseudoClass::NthChild: case PseudoClass::NthLastChild: case PseudoClass::NthOfType:
    case PseudoClass::NthLastOfType: return true;
    default: return false;
  }
}

}  // namespace

int invalidationKeyFor(PseudoClass p) {
  using S = dom::PseudoState;
  auto key = [](S s) { return static_cast<int>(s); };
  switch (p) {
    case PseudoClass::Hover: return key(S::Hover);
    case PseudoClass::Active: return key(S::Active);
    case PseudoClass::Focus: return key(S::Focus);
    case PseudoClass::FocusVisible: return key(S::FocusVisible);
    case PseudoClass::FocusWithin: return key(S::FocusWithin);
    case PseudoClass::Target: return key(S::Target);
    case PseudoClass::TargetWithin: return kTargetWithinKey;
    case PseudoClass::TargetCurrent: return key(S::TargetCurrent);
    case PseudoClass::Defined: return key(S::Defined);
    case PseudoClass::Checked: return key(S::Checked);
    case PseudoClass::Indeterminate: return key(S::Indeterminate);
    case PseudoClass::Default: return key(S::Default);
    case PseudoClass::Disabled: return key(S::Disabled);
    case PseudoClass::Enabled: return key(S::Enabled);
    case PseudoClass::Valid: return key(S::Valid);
    case PseudoClass::Invalid: return key(S::Invalid);
    case PseudoClass::UserValid: return key(S::UserValid);
    case PseudoClass::UserInvalid: return key(S::UserInvalid);
    case PseudoClass::InRange: return key(S::InRange);
    case PseudoClass::OutOfRange: return key(S::OutOfRange);
    case PseudoClass::Required: return key(S::Required);
    case PseudoClass::Optional: return key(S::Optional);
    case PseudoClass::ReadOnly: return key(S::ReadOnly);
    case PseudoClass::ReadWrite: return key(S::ReadWrite);
    case PseudoClass::PlaceholderShown: return key(S::PlaceholderShown);
    case PseudoClass::Autofill: case PseudoClass::WebkitAutofill: return key(S::Autofill);
    case PseudoClass::Open: case PseudoClass::Closed: return key(S::Open);
    case PseudoClass::PopoverOpen: case PseudoClass::InternalPopoverInTopLayer: return key(S::PopoverOpen);
    case PseudoClass::Modal: case PseudoClass::InternalDialogInTopLayer: return key(S::Modal);
    case PseudoClass::Fullscreen: case PseudoClass::WebkitFullScreen: case PseudoClass::WebkitFullScreenAncestor:
    case PseudoClass::WebkitFullScreenDocument: return key(S::Fullscreen);
    case PseudoClass::PictureInPicture: return key(S::PictureInPicture);
    case PseudoClass::Playing: return key(S::Playing);
    case PseudoClass::Paused: return key(S::Paused);
    case PseudoClass::Seeking: return key(S::Seeking);
    case PseudoClass::Buffering: return key(S::Buffering);
    case PseudoClass::Stalled: return key(S::Stalled);
    case PseudoClass::Muted: return key(S::Muted);
    case PseudoClass::VolumeLocked: return key(S::VolumeLocked);
    case PseudoClass::Link: case PseudoClass::AnyLink: case PseudoClass::WebkitAnyLink: case PseudoClass::LocalLink: return key(S::Link);
    case PseudoClass::Visited: return key(S::Visited);
    case PseudoClass::State: return key(S::CustomState);
    case PseudoClass::Dir: return key(S::Dir);
    case PseudoClass::Lang: return key(S::Lang);
    case PseudoClass::HasSlotted: return key(S::HasSlotted);
    case PseudoClass::ActiveViewTransition: case PseudoClass::ActiveViewTransitionType: return key(S::ActiveViewTransition);
    default: return -1;
  }
}

// The reader described at the top of the file, for one selector.
class FeatureExtractor {
 public:
  explicit FeatureExtractor(RuleFeatureSet& set) : set_(set) {}

  void top(const css::ComplexSelectorView& v) {
    const Filter subject = filterOf(v.rightmost, compoundEnd(v.rightmost, 0, v.length) + 1);
    Position pos;
    pos.subject = &subject;
    complex(v.rightmost, v.length, pos, 0);
  }

  void wholeSubtree(const css::ComplexSelectorView& v) {
    if (!v.length) return;
    Filter all;
    Position pos;
    pos.kind = Position::Kind::Descendants;
    pos.subject = &all;
    complex(v.rightmost, v.length, pos, 0);
  }

 private:
  // Takes `cost` from the sheet's budget; false once the budget is gone and there is no point in reading further.
  bool spend(int64_t cost) {
    if (set_.everything_) return false;
    set_.readCredit_ -= cost;
    if (set_.readCredit_ >= 0) return true;
    giveUp();
    return false;
  }

  void giveUp() {
    set_.everything_ = true;
    set_.usesDir_ = true;
    set_.firstLine_ = true;
  }

  Filter filterOf(const SimpleSelector* c, uint32_t n) {
    int budget = kFilterBudget;
    Filter f = compoundFilter(c, n, budget);
    spend(kFilterBudget - budget);
    return f;
  }

  void complex(const SimpleSelector* s, uint32_t n, Position pos, int depth) {
    if (!spend(n)) return;
    std::vector<std::unique_ptr<Filter>> filters;
    uint32_t i = 0;
    for (;;) {
      const uint32_t end = compoundEnd(s, i, n);
      filters.push_back(std::make_unique<Filter>(filterOf(s + i, end - i + 1)));
      const Filter& filter = *filters.back();
      compound(s + i, end - i + 1, filter, pos, depth);
      if (set_.everything_ || end + 1 >= n || s[end].isLastInComplex) break;
      const Combinator relation = s[end].relation;
      if (relation == Combinator::ShadowPseudo) {
        // A ::part() or UA pseudo-element is in a tree below the left compound; ::slotted() is assigned to a slot.
        pos.crossesShadow |= s[end].pseudoElement != PseudoElement::Slotted;
        pos.crossesSlots |= s[end].pseudoElement == PseudoElement::Slotted;
      }
      pos = extend(pos, relation, filter, s + i);
      i = end + 1;
    }
  }

  // Each list is read once per position (a nested rule's `&` shares its parent's list).
  bool firstVisit(const css::SelectorList& list, const Position& pos) {
    return visited_.emplace(&list, pos.kind, pos.distance, pos.targetSource, pos.crossesShadow, pos.crossesSlots, pos.nthSiblings).second;
  }

  void list(const css::SelectorList& l, const Position& pos, int depth) {
    if (!firstVisit(l, pos)) return;
    for (size_t i = 0; i < l.size() && !set_.everything_; ++i) {
      const css::ComplexSelectorView v = l.at(i);
      if (v.length) complex(v.rightmost, v.length, pos, depth + 1);
    }
  }

  InvalidationSet& keyed(std::unordered_map<AtomicString, RefPtr<InvalidationSet>>& map, const AtomicString& key) {
    RefPtr<InvalidationSet>& slot = map[key];
    if (!slot) slot = InvalidationSet::create(InvalidationSet::Type::Descendants);
    return *slot;
  }

  InvalidationSet& pseudoSet(int key) {
    RefPtr<InvalidationSet>& slot = set_.pseudos_[key];
    if (!slot) slot = InvalidationSet::create(InvalidationSet::Type::Descendants);
    return *slot;
  }

  static InvalidationSet& ensure(RefPtr<InvalidationSet>& slot, InvalidationSet::Type type) {
    if (!slot) slot = InvalidationSet::create(type);
    return *slot;
  }

  void applyKeyed(InvalidationSet& set, const Position& pos) {
    apply(set, pos);
    if (pos.kind == Position::Kind::Siblings) noteSiblings(pos);
  }

  // Adds what `pos` wrote to the union (not the whole set it went into: rereads would cost that set's size each time).
  void noteSiblings(const Position& pos) {
    applyToSiblings(ensure(set_.allSiblings_, InvalidationSet::Type::Siblings), pos);
    set_.maxDirectAdjacent_ = std::max(set_.maxDirectAdjacent_, pos.distance);
  }

  // A structural pseudo-class at `pos`: the children a structural change reaches are filtered by this compound.
  void structural(const Filter& filter, const Position& pos) {
    InvalidationSet& set = ensure(set_.structural_, InvalidationSet::Type::Siblings);
    if (filter.universal) set.setMatchesAll();
    else filter.addTo(set);
    switch (pos.kind) {
      case Position::Kind::Self:
        set.setInvalidatesSelf();
        break;
      case Position::Kind::Descendants: {
        InvalidationSet& below = set.ensureDescendants();
        if (pos.subject->universal) below.setWholeSubtreeInvalid();
        else pos.subject->addTo(below);
        if (pos.crossesShadow) below.setCrossesShadowBoundary();
        if (pos.crossesSlots) below.setCrossesSlots();
        break;
      }
      case Position::Kind::Siblings:
        apply(set, pos);
        noteSiblings(pos);
        break;
    }
  }

  void compound(const SimpleSelector* c, uint32_t n, const Filter& filter, const Position& outer, int depth) {
    if (depth > kMaxExtractionDepth) {
      giveUp();
      return;
    }
    // :host(.a) .b, :host:has(.a) .b: what stands right of a compound on the host is in the shadow tree below it.
    Position pos = outer;
    for (uint32_t i = 0; i < n; ++i) {
      if (c[i].match == SelectorMatch::PseudoClass &&
          (c[i].pseudoClass == PseudoClass::Host || c[i].pseudoClass == PseudoClass::HostFunction || c[i].pseudoClass == PseudoClass::HostContext)) {
        pos.crossesShadow = true;
      }
    }
    // Structural changes look a sibling's features up; a compound without one can be any sibling.
    if (pos.kind == Position::Kind::Siblings && !filter.keyed()) {
      applyUniversalSibling(pos);
    }
    for (uint32_t i = 0; i < n; ++i) simple(c[i], filter, pos, depth);
  }

  void applyUniversalSibling(const Position& pos) {
    apply(ensure(set_.universalSiblings_, InvalidationSet::Type::Descendants), pos);
    noteSiblings(pos);
  }

  void attribute(const AtomicString& lowerName, const Position& pos) { applyKeyed(keyed(set_.attributes_, lowerName), pos); }

  void simple(const SimpleSelector& s, const Filter& filter, const Position& pos, int depth) {
    switch (s.match) {
      case SelectorMatch::Id: applyKeyed(keyed(set_.ids_, s.value.toLowerASCII()), pos); return;
      case SelectorMatch::Class: applyKeyed(keyed(set_.classes_, s.value.toLowerASCII()), pos); return;
      case SelectorMatch::PseudoClass: pseudoClass(s, filter, pos, depth); return;
      case SelectorMatch::PseudoElement: pseudoElement(s, pos, depth); return;
      default:
        if (isAttributeMatch(s.match)) attribute(s.lowerName, pos);
        return;
    }
  }

  void pseudoElement(const SimpleSelector& s, const Position& pos, int depth) {
    if (s.pseudoElement == PseudoElement::FirstLine) set_.firstLine_ = true;
    if (s.pseudoElement == PseudoElement::Slotted && s.argument) {
      list(*s.argument, pos, depth);
    } else if (s.pseudoElement == PseudoElement::Part) {
      attribute(AtomicString("part"), pos);
      // CSS Shadow Parts 1 §5.1: exportparts renames what rules outside see in the tree below.
      Position below;
      Filter parts;
      parts.universal = false;
      parts.attributes.push_back(AtomicString("part"));
      below.kind = Position::Kind::Descendants;
      below.subject = &parts;
      below.crossesShadow = true;
      applyKeyed(keyed(set_.attributes_, AtomicString("exportparts")), below);
    }
  }

  void pseudoClass(const SimpleSelector& s, const Filter& filter, const Position& pos, int depth) {
    const PseudoClass p = s.pseudoClass;
    if (isStructural(p)) structural(filter, pos);
    if (s.nth && s.nth->of) {
      Position inNth = pos;
      inNth.nthSiblings = true;
      list(*s.nth->of, inNth, depth);
      return;
    }
    switch (p) {
      case PseudoClass::Is: case PseudoClass::Where: case PseudoClass::WebkitAny: case PseudoClass::Not:
        if (s.argument) list(*s.argument, pos, depth);
        return;
      case PseudoClass::Has:
        applyKeyedHas(pos);
        if (s.argument) collectHas(*s.argument, 0, false);
        return;
      case PseudoClass::HostFunction:
        if (s.argument) list(*s.argument, pos, depth);
        return;
      case PseudoClass::HostContext: {
        // The feature can be on any shadow-including ancestor of the host: restyle everything below that element.
        if (!s.argument) return;
        Position anywhere;
        Filter all;
        anywhere.kind = Position::Kind::Descendants;
        anywhere.subject = &all;
        anywhere.crossesShadow = true;
        list(*s.argument, anywhere, depth);
        return;
      }
      case PseudoClass::ReadWrite:
      case PseudoClass::ReadOnly: {
        // HTML §6.8.1: being editable inherits from the nearest contenteditable.
        Position below = pos;
        if (below.kind == Position::Kind::Self) {
          below.kind = Position::Kind::Descendants;
          below.subject = &filter;
        }
        InvalidationSet& set = keyed(set_.attributes_, AtomicString("contenteditable"));
        set.setInvalidatesSelf();
        applyKeyed(set, below);
        break;
      }
      case PseudoClass::Link: case PseudoClass::AnyLink: case PseudoClass::WebkitAnyLink: case PseudoClass::LocalLink:
        attribute(AtomicString("href"), pos);  // not every link element reports PseudoState::Link
        break;
      case PseudoClass::InternalListBox:
        attribute(AtomicString("multiple"), pos);
        attribute(AtomicString("size"), pos);
        return;
      case PseudoClass::InternalTextField:
        attribute(AtomicString("type"), pos);
        return;
      case PseudoClass::InternalHasDatalist:
        attribute(AtomicString("list"), pos);
        return;
      case PseudoClass::Dir:
        set_.usesDir_ = true;
        break;
      default: break;
    }
    const int key = invalidationKeyFor(p);
    if (key < 0) return;
    InvalidationSet& set = pseudoSet(key);
    applyKeyed(set, pos);
  }

  void applyKeyedHas(const Position& pos) {
    applyKeyed(ensure(set_.hasSet_, InvalidationSet::Type::Descendants), pos);
  }

  // Style.md §7.1: everything inside a :has() argument. `outside`: inside a logical combination, in a compound left of
  // a combinator, so it can match above the anchor.
  void collectHas(const css::SelectorList& l, int depth, bool nestedInLogical) {
    if (!hasVisited_.insert(&l).second) return;
    if (depth > kMaxExtractionDepth) {
      giveUp();
      return;
    }
    for (size_t i = 0; i < l.size(); ++i) {
      const css::ComplexSelectorView v = l.at(i);
      if (!spend(v.length)) return;
      bool anyFeature = false;
      uint32_t compounds = 1;
      for (uint32_t k = 0; k < v.length; ++k) {
        const SimpleSelector& s = v.rightmost[k];
        const bool last = k + 1 == v.length || s.isLastInComplex;
        const bool outside = nestedInLogical && compounds > 1;
        collectHasSimple(s, depth, outside, anyFeature);
        if (!last && s.relation != Combinator::SubSelector) {
          // Sibling relations depend on positions no feature of the changed element tells about.
          if (s.relation == Combinator::NextSibling || s.relation == Combinator::SubsequentSibling) {
            set_.hasStructure_ = true;
            set_.hasOutsideSiblings_ |= nestedInLogical;
          }
          ++compounds;
        }
        if (last && (s.relation == Combinator::RelativeNextSibling || s.relation == Combinator::RelativeSubsequentSibling)) {
          set_.hasStructure_ = true;
        }
      }
      if (!anyFeature) set_.hasAnyElement_ = true;
    }
  }

  void collectHasSimple(const SimpleSelector& s, int depth, bool outside, bool& anyFeature) {
    HasInvalidationFeatures& out = set_.has_;
    auto note = [&](auto add) {
      add(out);
      if (outside) add(set_.hasOutside_);
    };
    auto bothCases = [](FeatureNames& names, const AtomicString& name) {
      names.add(name);
      names.add(name.toLowerASCII());
    };
    if (s.match == SelectorMatch::Id) {
      note([&](HasInvalidationFeatures& f) { bothCases(f.ids, s.value); });
      anyFeature = true;
    } else if (s.match == SelectorMatch::Class) {
      note([&](HasInvalidationFeatures& f) { bothCases(f.classes, s.value); });
      anyFeature = true;
    } else if (s.match == SelectorMatch::Tag) {
      note([&](HasInvalidationFeatures& f) { f.tags.add(s.lowerName); });
      anyFeature = true;
    } else if (isAttributeMatch(s.match)) {
      note([&](HasInvalidationFeatures& f) { f.attributes.add(s.lowerName); });
      anyFeature = true;
    } else if (s.match == SelectorMatch::PseudoClass) {
      if (isStructural(s.pseudoClass)) set_.hasStructure_ = true;
      const int key = invalidationKeyFor(s.pseudoClass);
      if (key >= 0 && key < static_cast<int>(dom::PseudoState::Count)) {
        const auto state = static_cast<dom::PseudoState>(key);
        note([&](HasInvalidationFeatures& f) {
          if (std::find(f.pseudoStates.begin(), f.pseudoStates.end(), state) == f.pseudoStates.end()) f.pseudoStates.push_back(state);
        });
      }
      // Attributes behind a pseudo-class, as pseudoClass() records them for rules outside :has().
      auto attribute = [&](const char* name) {
        note([&](HasInvalidationFeatures& f) { f.attributes.add(AtomicString(name)); });
      };
      switch (s.pseudoClass) {
        case PseudoClass::ReadWrite: case PseudoClass::ReadOnly: attribute("contenteditable"); break;
        case PseudoClass::Link: case PseudoClass::AnyLink: case PseudoClass::WebkitAnyLink: case PseudoClass::LocalLink: attribute("href"); break;
        case PseudoClass::InternalListBox:
          attribute("multiple");
          attribute("size");
          break;
        case PseudoClass::InternalTextField: attribute("type"); break;
        case PseudoClass::InternalHasDatalist: attribute("list"); break;
        default: break;
      }
      if (s.pseudoClass == PseudoClass::Is || s.pseudoClass == PseudoClass::Where || s.pseudoClass == PseudoClass::WebkitAny) {
        if (s.argument) {
          collectHas(*s.argument, depth + 1, true);
          anyFeature = true;  // the nested list's own items answered for themselves
        }
      } else if (s.pseudoClass == PseudoClass::Not) {
        if (s.argument) collectHas(*s.argument, depth + 1, true);
      }
      if (s.nth && s.nth->of) collectHas(*s.nth->of, depth + 1, true);
    }
  }

  RuleFeatureSet& set_;
  std::set<std::tuple<const css::SelectorList*, Position::Kind, unsigned, const void*, bool, bool, bool>> visited_;
  std::set<const css::SelectorList*> hasVisited_;
};

void HasInvalidationFeatures::merge(const HasInvalidationFeatures& other) {
  ids.merge(other.ids);
  classes.merge(other.classes);
  attributes.merge(other.attributes);
  tags.merge(other.tags);
  for (dom::PseudoState s : other.pseudoStates) {
    if (!hasPseudoState(s)) pseudoStates.push_back(s);
  }
}

bool HasInvalidationFeatures::hasPseudoState(dom::PseudoState s) const { return std::find(pseudoStates.begin(), pseudoStates.end(), s) != pseudoStates.end(); }

bool HasInvalidationFeatures::touches(const dom::Element& e) const {
  const bool quirks = e.document().inQuirksMode();
  if (!tags.empty() && hasTag(e.isHTMLElement() ? e.localName() : e.localName().toLowerASCII())) return true;
  if (!ids.empty() && e.hasID() && (hasId(e.idAttribute()) || (quirks && hasId(e.idAttribute().toLowerASCII())))) return true;
  if (!classes.empty() && e.hasClass()) {
    for (const AtomicString& c : e.classNames()) {
      if (hasClass(c) || (quirks && hasClass(c.toLowerASCII()))) return true;
    }
  }
  if (!attributes.empty()) {
    for (const dom::Attribute& a : e.attributes()) {
      if (hasAttribute(e.isHTMLElement() ? a.name.localName() : a.name.localName().toLowerASCII())) return true;
    }
  }
  return false;
}

RuleFeatureSet::RuleFeatureSet() : readCredit_(kInitialReadCredit) {}

void RuleFeatureSet::addScopeSelectors(const css::SelectorList& list) {
  ++gEpoch;
  if (everything_) return;
  readCredit_ += kReadCreditPerSelector;
  FeatureExtractor extractor(*this);
  for (size_t i = 0; i < list.size(); ++i) extractor.wholeSubtree(list.at(i));
}

void RuleFeatureSet::addSelector(const css::ComplexSelectorView& view) {
  ++gEpoch;
  if (!view.length || everything_) return;  // past the limit nothing is left to rule out
  readCredit_ += kReadCreditPerSelector;
  FeatureExtractor(*this).top(view);
}

uint64_t RuleFeatureSet::epoch() { return gEpoch; }

static const InvalidationSet* lookup(const std::unordered_map<AtomicString, RefPtr<InvalidationSet>>& map, const AtomicString& key) {
  auto it = map.find(key);
  return it == map.end() ? nullptr : it->second.get();
}
const InvalidationSet* RuleFeatureSet::idInvalidation(const AtomicString& v) const { return lookup(ids_, v.toLowerASCII()); }
const InvalidationSet* RuleFeatureSet::classInvalidation(const AtomicString& v) const { return lookup(classes_, v.toLowerASCII()); }
const InvalidationSet* RuleFeatureSet::attributeInvalidation(const AtomicString& v) const { return lookup(attributes_, v); }
const InvalidationSet* RuleFeatureSet::pseudoInvalidation(dom::PseudoState s) const { return pseudoInvalidationForKey(static_cast<int>(s)); }
const InvalidationSet* RuleFeatureSet::pseudoInvalidationForKey(int key) const {
  auto it = pseudos_.find(key);
  return it == pseudos_.end() ? nullptr : it->second.get();
}

static void mergeMap(std::unordered_map<AtomicString, RefPtr<InvalidationSet>>& to, const std::unordered_map<AtomicString, RefPtr<InvalidationSet>>& from) {
  for (const auto& [key, set] : from) {
    RefPtr<InvalidationSet>& slot = to[key];
    if (!slot) slot = InvalidationSet::create(InvalidationSet::Type::Descendants);
    slot->merge(*set);
  }
}

static void mergeInto(RefPtr<InvalidationSet>& to, const RefPtr<InvalidationSet>& from, InvalidationSet::Type type) {
  if (!from) return;
  if (!to) to = InvalidationSet::create(type);
  to->merge(*from);
}

void RuleFeatureSet::merge(const RuleFeatureSet& other) {
  mergeMap(ids_, other.ids_);
  mergeMap(classes_, other.classes_);
  mergeMap(attributes_, other.attributes_);
  for (const auto& [key, set] : other.pseudos_) {
    RefPtr<InvalidationSet>& slot = pseudos_[key];
    if (!slot) slot = InvalidationSet::create(InvalidationSet::Type::Descendants);
    slot->merge(*set);
  }
  mergeInto(hasSet_, other.hasSet_, InvalidationSet::Type::Descendants);
  mergeInto(universalSiblings_, other.universalSiblings_, InvalidationSet::Type::Descendants);
  mergeInto(allSiblings_, other.allSiblings_, InvalidationSet::Type::Siblings);
  mergeInto(structural_, other.structural_, InvalidationSet::Type::Siblings);
  has_.merge(other.has_);
  hasOutside_.merge(other.hasOutside_);
  maxDirectAdjacent_ = std::max(maxDirectAdjacent_, other.maxDirectAdjacent_);
  hasAnyElement_ |= other.hasAnyElement_;
  hasStructure_ |= other.hasStructure_;
  hasOutsideSiblings_ |= other.hasOutsideSiblings_;
  usesDir_ |= other.usesDir_;
  firstLine_ |= other.firstLine_;
  everything_ |= other.everything_;
}

void RuleFeatureSet::clear() { *this = RuleFeatureSet(); }

}  // namespace web::style
