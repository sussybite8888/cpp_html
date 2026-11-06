// The SelectorInvalidationHandler (docs/design/style.md §7, §7.1): StyleEngine forwards every DOM notification that can
// change selector matching here; each looks up what the rules say about the change and schedules it on the document's
// StyleInvalidator. Blink's StyleEngine::*ChangedForElement, CheckForSiblingStyleChanges and the :has() walks of
// InvalidateAncestorsOrSiblingsAffectedByHas.
//
// The features of every sheet are looked up together (Blink's global RuleFeatureSet): the UA sheets' as they are, the
// user and author sheets of every tree scope merged per document. A rule of one tree scope can only over-invalidate in
// another, and rules can legitimately reach across (:host(), ::part(), ::slotted(), :host-context()).
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/forms/html_form_element.h"
#include "html/forms/listed_element.h"
#include "style/invalidation/rule_features.h"
#include "style/invalidation/style_invalidator.h"
#include "style/rule_set.h"
#include "style/selector/selector_checker.h"
#include "style/style_engine.h"

namespace web::style {

namespace {

constexpr int kMaxPreviousSiblingsLookedAt = 64;  // a structural change among more uses the union of all sibling sets

struct DocumentState final : RefCountedBase {
  StyleInvalidator invalidator;
  RuleFeatureSet authors;
  uint64_t epoch = 0;
};

const void* documentStateKey() {
  static const char key = 0;
  return &key;
}

// The document's state with up-to-date features. A sheet change restyles the whole tree anyway (updateActiveStyleSheets),
// so features that lag until it runs miss nothing.
void mergeAuthorFeatures(RuleFeatureSet& to, const RuleSet& rules) {
  to.merge(rules.features());
  for (uint32_t i = 1; i <= 0xFFFF; ++i) {
    const StyleScope* scope = rules.scope(static_cast<uint16_t>(i));
    if (!scope) break;
    if (scope->start) to.addScopeSelectors(*scope->start);
    if (scope->end) to.addScopeSelectors(*scope->end);
  }
}

DocumentState& stateFor(StyleEngine& engine) {
  dom::Document& document = engine.document();
  auto* state = static_cast<DocumentState*>(document.supplement(documentStateKey()));
  if (!state) {
    RefPtr<DocumentState> created = adoptRef(new DocumentState());
    state = created.get();
    document.setSupplement(documentStateKey(), std::move(created));
  }
  engine.userAgentRules();  // built on first use: it moves the epoch
  if (state->epoch != RuleFeatureSet::epoch()) {
    state->authors.clear();
    if (const RuleSet* user = engine.userRules()) mergeAuthorFeatures(state->authors, *user);
    if (const RuleSet* rules = engine.authorRules(document)) mergeAuthorFeatures(state->authors, *rules);
    for (dom::Node* n = dom::ShadowIncludingTraversal::next(document, &document); n; n = dom::ShadowIncludingTraversal::next(*n, &document)) {
      if (!n->isShadowRoot()) continue;
      if (const RuleSet* rules = engine.authorRules(*static_cast<dom::ShadowRoot*>(n))) mergeAuthorFeatures(state->authors, *rules);
    }
    state->epoch = RuleFeatureSet::epoch();  // after addScopeSelectors, which moves it
  }
  return *state;
}

dom::Element* previousElement(dom::Node* n) {
  while (n && !n->isElementNode()) n = n->previousSibling();
  return static_cast<dom::Element*>(n);
}

dom::Element* nextElement(dom::Node* n) {
  while (n && !n->isElementNode()) n = n->nextSibling();
  return static_cast<dom::Element*>(n);
}

// One notification.
class Change {
 public:
  explicit Change(StyleEngine& engine)
      : document_(engine.document()), state_(stateFor(engine)), invalidator_(state_.invalidator),
        sets_{&engine.userAgentRules().features(), &state_.authors}, quirks_(document_.inQuirksMode()) {
    // A selector too deep to read: nothing can be ruled out.
    if (sets_[0]->invalidatesEverything() || sets_[1]->invalidatesEverything()) {
      if (dom::Element* root = document_.documentElement()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
    }
  }

  ~Change() {
    // Pending sets are not dirty bits yet: something must make the next rendering update run recalc (and beforeRecalc).
    if (invalidator_.hasPendingInvalidations()) document_.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }

  void classChanged(dom::Element& e, const AtomicString& name) {
    const AtomicString& key = quirks_ ? lowered(name) : name;
    for (const RuleFeatureSet* f : sets_) {
      if (const InvalidationSet* set = f->classInvalidation(name)) schedule(e, *set, *f);
    }
    hasFeatureChanged(e, [&](const HasInvalidationFeatures& h) { return h.hasClass(key); });
  }

  void idChanged(dom::Element& e, const AtomicString& id) {
    const AtomicString& key = quirks_ ? lowered(id) : id;
    for (const RuleFeatureSet* f : sets_) {
      if (const InvalidationSet* set = f->idInvalidation(id)) schedule(e, *set, *f);
    }
    hasFeatureChanged(e, [&](const HasInvalidationFeatures& h) { return h.hasId(key); });
    // HTML §4.10.18.3: a control's `form` attribute names the form by id, so this form's controls can change.
    if (isNamed(e, "form") && usesValidity()) validityOfOwnerChanged(e);
  }

  void attributeChanged(dom::Element& e, const dom::QualifiedName& name) {
    const AtomicString lower = name.localName().toLowerASCII();
    for (const RuleFeatureSet* f : sets_) {
      if (const InvalidationSet* set = f->attributeInvalidation(lower)) schedule(e, *set, *f);
    }
    hasFeatureChanged(e, [&](const HasInvalidationFeatures& h) { return h.hasAttribute(lower); });
    static const AtomicString contenteditable("contenteditable"), form("form");
    if (lower == contenteditable) {
      inheritedStateChangedForHas(e, dom::PseudoState::ReadWrite);
      inheritedStateChangedForHas(e, dom::PseudoState::ReadOnly);
    } else if (lower == form && html::listedElementOf(e) && usesValidity()) {
      // HTML §4.10.18.3: the old form owner is not known any more; any form of the tree can have lost this control.
      dom::Node& root = e.treeScope().rootNode();
      for (dom::Element* d = dom::ElementTraversal::firstWithin(root); d; d = dom::ElementTraversal::next(*d, &root)) {
        if (isNamed(*d, "form")) validityOfOwnerChanged(*d);
      }
    }
  }

  void pseudoStateChanged(dom::Element& e, dom::PseudoState state) {
    using S = dom::PseudoState;
    switch (state) {
      case S::Focus:  // dom reports the focused element only; the states derived from it are worked out here
        pseudoKeyChanged(e, static_cast<int>(S::Focus), state);
        pseudoKeyChanged(e, static_cast<int>(S::FocusVisible), S::FocusVisible);
        for (dom::Element* a = &e; a; a = dom::FlatTreeTraversal::parentElement(*a)) {
          pseudoKeyChanged(*a, static_cast<int>(S::FocusWithin), S::FocusWithin);
          if (a != &e && a->authorShadowRoot() && a->authorShadowRoot()->delegatesFocus()) {
            pseudoKeyChanged(*a, static_cast<int>(S::Focus), S::Focus);
          }
        }
        return;
      case S::Target:
        pseudoKeyChanged(e, static_cast<int>(S::Target), state);
        for (dom::Element* a = &e; a; a = dom::FlatTreeTraversal::parentElement(*a)) {
          pseudoKeyChanged(*a, kTargetWithinKey, S::Target);
        }
        return;
      case S::Dir:
      case S::Lang:  // inherited through the subtree
        for (const RuleFeatureSet* f : sets_) {
          if (f->pseudoInvalidation(state)) e.setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
        }
        pseudoKeyChanged(e, static_cast<int>(state), state);
        inheritedStateChangedForHas(e, state);
        return;
      case S::Valid:
      case S::Invalid:
        pseudoKeyChanged(e, static_cast<int>(state), state);
        if (usesValidity()) ownersOfControlChanged(e, state);
        return;
      default:
        pseudoKeyChanged(e, static_cast<int>(state), state);
    }
  }

  // Selectors 4 §14 and §15 over a changed child list. `changed` still has its attributes after a removal.
  void childListChanged(dom::ContainerNode& parent, const dom::ChildChange& change) {
    dom::Element* holder = flagsHolder(parent);
    dom::Node* changed = change.changed;
    const bool element = changed && changed->isElementNode();
    if (holder) {
      const uint32_t flags = holder->styleAffectedFlags();
      if (parent.isElementNode() && (flags & kAffectedByEmpty) && emptinessMayHaveChanged(parent, changed, change.type == dom::ChildChange::Type::Inserted)) applyStructural(*holder);
      if (element) {
        dom::Element* before = previousElement(change.previousSibling);
        dom::Element* after = nextElement(change.nextSibling);
        const bool inserted = change.type == dom::ChildChange::Type::Inserted;
        if ((flags & kChildrenAffectedByFirstChild) && after && (inserted ? mayHaveBeenFirst(*after, parent, *changed) : !before)) applyStructural(*after);
        if ((flags & kChildrenAffectedByLastChild) && before && (inserted ? mayHaveBeenLast(*before, parent, *changed) : !after)) applyStructural(*before);
        for (const RuleFeatureSet* f : sets_) {
          const InvalidationSet* structural = f->structuralInvalidation();
          if (!structural) continue;
          if ((flags & kChildrenAffectedByForwardPositional) && after) invalidator_.scheduleChildren(parent, *structural, after, nullptr);
          if ((flags & kChildrenAffectedByBackwardPositional) && before) invalidator_.scheduleChildren(parent, *structural, nullptr, before);
        }
        if ((flags & (kChildrenAffectedByDirectAdjacent | kChildrenAffectedByIndirectAdjacent)) && after) {
          siblingRelationsChanged(parent, static_cast<dom::Element&>(*changed), before, *after, flags & kChildrenAffectedByIndirectAdjacent);
        }
      }
    }
    if (changed && change.type == dom::ChildChange::Type::Inserted && element) {
      invalidator_.nodeInserted(static_cast<dom::Element&>(*changed));
      ancestorStatesChanged(*changed);
      controlsMoved(*changed);
    }
    if (usesDir() && changed && (element || changed->isTextNode())) directionalityMayHaveChanged(parent);
  }

  // An element arriving in a :has() argument's scope was not there when the traversal left its flags, and a later change
  // of it must still find the anchors (Blink sets them on the inserted subtree too).
  static void inheritHasFlags(dom::Element* parent, bool parentFlagged, dom::Element* before, bool beforeFlagged, dom::Element& root) {
    uint32_t flags = 0;
    if (parentFlagged) flags |= kAncestorsOrAncestorSiblingsAffectedByHas | (parent->styleAffectedFlags() & kAffectedByPseudoInHas);
    uint32_t rootFlags = flags;
    if (beforeFlagged) rootFlags |= kSiblingsAffectedByHas | (before->styleAffectedFlags() & kAffectedByPseudoInHas);
    // A subject below a following sibling (:has(~ .x .y)) walks up from below the new element.
    if (rootFlags & kSiblingsAffectedByHas) flags |= kAncestorsOrAncestorSiblingsAffectedByHas | (rootFlags & kAffectedByPseudoInHas);
    root.setStyleAffectedFlags(root.styleAffectedFlags() | rootFlags);
    for (dom::Element* d = dom::ElementTraversal::firstWithin(root); d; d = dom::ElementTraversal::next(*d, &root)) {
      d->setStyleAffectedFlags(d->styleAffectedFlags() | flags);
    }
  }

  // Selectors 4 §9.5, §8.2: :focus-within and :target-within hold for the flat ancestors of one element. A subtree holding
  // it that arrives or leaves changes those ancestors' state with no notification from dom.
  void ancestorStatesChanged(dom::Node& root) {
    using S = dom::PseudoState;
    auto inside = [&](const dom::Element* e) { return e && root.isShadowIncludingInclusiveAncestorOf(*e); };
    const bool focus = inside(document_.focusedElement()), target = inside(document_.cssTarget());
    if (!focus && !target) return;
    for (dom::Element* a = dom::FlatTreeTraversal::parentElement(root); a; a = dom::FlatTreeTraversal::parentElement(*a)) {
      if (focus) {
        pseudoKeyChanged(*a, static_cast<int>(S::FocusWithin), S::FocusWithin);
        if (a->authorShadowRoot() && a->authorShadowRoot()->delegatesFocus()) pseudoKeyChanged(*a, static_cast<int>(S::Focus), S::Focus);
      }
      if (target) pseudoKeyChanged(*a, kTargetWithinKey, S::Target);
    }
  }

  // HTML §4.16.3: a subtree that arrives or leaves takes its controls to or from their fieldsets and form owners. The
  // tree is intact on both occasions (a removal is announced before it happens).
  void controlsMoved(dom::Node& root) {
    if (!root.isElementNode() || !usesValidity()) return;
    auto& top = static_cast<dom::Element&>(root);
    bool anyControl = false;
    html::HTMLFormElement* lastOwner = nullptr;
    for (dom::Element* d = &top; d; d = dom::ElementTraversal::next(*d, &top)) {
      html::ListedElement* listed = html::listedElementOf(*d);
      if (!listed) continue;
      anyControl = true;
      html::HTMLFormElement* owner = listed->formOwner();
      if (owner && owner != lastOwner) validityOfOwnerChanged(*owner);
      lastOwner = owner;
    }
    if (!anyControl) return;
    for (dom::Element* a = top.parentElement(); a; a = a->parentElement()) {
      if (isNamed(*a, "fieldset")) validityOfOwnerChanged(*a);
    }
  }

  // Selectors 4 §4.5, style.md §7.1: an element or text arrives (after the fact) or leaves (still in place).
  void hasPositionChanged(dom::ContainerNode& parent, dom::Node& changed, dom::Node* previous) {
    if (!changed.isElementNode() && !changed.isTextNode()) return;
    // :has(:is(.x + * .y)): an element's arrival or departure moves what stands after it, whatever the flags above say.
    if (changed.isElementNode() && changed.parentNode() == &parent && (sets_[0]->hasOutsideSiblingRelations() || sets_[1]->hasOutsideSiblingRelations())) {
      invalidateAnchorsOfFollowingSiblings(static_cast<dom::Element&>(changed));
    }
    dom::Element* parentElement = flagsHolder(parent);
    dom::Element* before = previousElement(previous);
    const uint32_t relevant = kAffectedBySubjectHas | kAffectedByNonSubjectHas | kAncestorsOrAncestorSiblingsAffectedByHas | kSiblingsAffectedByHas;
    const bool parentFlagged = parentElement && (parentElement->styleAffectedFlags() & relevant);
    const bool beforeFlagged = before && (before->styleAffectedFlags() & relevant);
    if (!parentFlagged && !beforeFlagged) return;
    if (changed.isElementNode() && changed.parentNode() == &parent) inheritHasFlags(parentElement, parentFlagged, before, beforeFlagged, static_cast<dom::Element&>(changed));
    bool affects = false;
    for (const RuleFeatureSet* f : sets_) {
      affects |= f->hasDependsOnStructure();
      if (!changed.isElementNode() || affects) continue;
      affects |= f->hasMatchesAnyElement();
      if (affects || f->hasFeatures().empty()) continue;
      auto& root = static_cast<dom::Element&>(changed);
      for (dom::Element* d = &root; d && !affects; d = dom::ElementTraversal::next(*d, &root)) affects = f->hasFeatures().touches(*d);
    }
    if (!affects) return;
    for (dom::Element* s = before; s; s = s->previousElementSibling()) {
      invalidateAnchor(*s, false);
      if (!(s->styleAffectedFlags() & kSiblingsAffectedByHas)) break;
    }
    if (parentElement) {
      invalidateAnchor(*parentElement, false);
      walkFrom(*parentElement, false);
    }
  }

 private:
  const AtomicString& lowered(const AtomicString& name) {
    lowered_ = name.toLowerASCII();
    return lowered_;
  }

  bool usesDir() const {
    return sets_[0]->usesDir() || sets_[1]->usesDir();
  }

  static bool isNamed(const dom::Element& e, const char* name) { return e.isHTMLElement() && e.localName() == name; }

  bool usesValidity() const {
    using S = dom::PseudoState;
    for (const RuleFeatureSet* f : sets_) {
      if (f->pseudoInvalidation(S::Valid) || f->pseudoInvalidation(S::Invalid) || f->hasFeatures().hasPseudoState(S::Valid) || f->hasFeatures().hasPseudoState(S::Invalid)) return true;
    }
    return false;
  }

  // HTML §4.16.3: :valid and :invalid on a form or fieldset follow the controls it holds, and dom reports the control.
  void ownersOfControlChanged(dom::Element& control, dom::PseudoState state) {
    html::ListedElement* listed = html::listedElementOf(control);
    if (!listed) return;
    for (dom::Element* a = control.parentElement(); a; a = a->parentElement()) {
      if (isNamed(*a, "fieldset")) pseudoKeyChanged(*a, static_cast<int>(state), state);
    }
    if (html::HTMLFormElement* form = listed->formOwner()) pseudoKeyChanged(*form, static_cast<int>(state), state);
  }

  void validityOfOwnerChanged(dom::Element& owner) {
    using S = dom::PseudoState;
    pseudoKeyChanged(owner, static_cast<int>(S::Valid), S::Valid);
    pseudoKeyChanged(owner, static_cast<int>(S::Invalid), S::Invalid);
  }

  void schedule(dom::Element& e, const InvalidationSet& set, const RuleFeatureSet& features, bool includeSelf = true) {
    invalidator_.schedule(e, set, includeSelf);
    // :nth-child(An+B of S): every sibling's index can move.
    if (set.invalidatesNthSiblings() && features.structuralInvalidation()) {
      if (dom::ContainerNode* parent = e.parentNode()) {
        invalidator_.scheduleChildren(*parent, *features.structuralInvalidation(), nullptr, nullptr);
      }
    }
  }

  // Whether a rule has asked this element itself about the user action. Other states always restyle where a rule names
  // them: the UA rules that do (input:checked, ...) are narrow by element type, while `:hover` applies everywhere.
  static bool selfDependsOn(const dom::Element& e, int key) {
    using S = dom::PseudoState;
    switch (static_cast<S>(key)) {
      case S::Hover: return e.styleAffectedFlags() & kSelfAffectedByHover;
      case S::Active: return e.styleAffectedFlags() & kSelfAffectedByActive;
      case S::Focus: return e.styleAffectedFlags() & kSelfAffectedByFocus;
      case S::FocusVisible: return e.styleAffectedFlags() & kSelfAffectedByFocusVisible;
      case S::FocusWithin: return e.styleAffectedFlags() & kSelfAffectedByFocusWithin;
      default: return true;
    }
  }

  void pseudoKeyChanged(dom::Element& e, int key, dom::PseudoState state) {
    for (const RuleFeatureSet* f : sets_) {
      if (const InvalidationSet* set = f->pseudoInvalidationForKey(key)) schedule(e, *set, *f, selfDependsOn(e, key));
    }
    if (key >= static_cast<int>(dom::PseudoState::Count)) return;
    bool inHas = false, outside = false;
    for (const RuleFeatureSet* f : sets_) {
      inHas |= f->hasFeatures().hasPseudoState(state);
      outside |= f->hasOutsideFeatures().hasPseudoState(state);
    }
    // §7.1: pseudo-state changes start a walk only where a :has() that reads state has been.
    if (inHas && (e.styleAffectedFlags() & kAffectedByPseudoInHas)) walkFrom(e, true);
    if (outside) invalidateAnchorsAround(e);
  }

  // A state that inherits (:dir(), :lang(), :read-write through contenteditable) can change for a subject of a :has()
  // whose anchor is `e` itself or anywhere below it, where no walk up from `e` finds it.
  void inheritedStateChangedForHas(dom::Element& e, dom::PseudoState state) {
    if (!sets_[0]->hasFeatures().hasPseudoState(state) && !sets_[1]->hasFeatures().hasPseudoState(state)) return;
    for (dom::Element* d = &e; d; d = dom::ElementTraversal::next(*d, &e)) {
      if (d->styleAffectedFlags() & kAffectedByPseudoInHas) invalidateAnchor(*d, true);
    }
  }

  // §7.1: a feature inside some :has() argument changed on `e`.
  template <class Test>
  void hasFeatureChanged(dom::Element& e, Test&& inFeatures) {
    bool hit = false, outside = false;
    for (const RuleFeatureSet* f : sets_) {
      hit |= inFeatures(f->hasFeatures());
      outside |= inFeatures(f->hasOutsideFeatures());
    }
    if (hit) walkFrom(e, false);
    if (outside) invalidateAnchorsAround(e);
  }

  // From the changed element up the ancestors, and across the previous siblings of each, while the flags the argument
  // traversals left say an anchor can be there.
  void walkFrom(dom::Element& start, bool forPseudo) {
    for (dom::Element* e = &start; e;) {
      const uint32_t flags = e->styleAffectedFlags();
      if (flags & kSiblingsAffectedByHas) {
        for (dom::Element* s = e->previousElementSibling(); s; s = s->previousElementSibling()) {
          invalidateAnchor(*s, forPseudo);
          if (!(s->styleAffectedFlags() & kSiblingsAffectedByHas)) break;
        }
      }
      if (!(flags & kAncestorsOrAncestorSiblingsAffectedByHas)) return;
      dom::ContainerNode* parent = e->parentNode();
      e = parent ? flagsHolder(*parent) : nullptr;  // `:host:has()` anchors the host of a shadow tree's top
      if (e) invalidateAnchor(*e, forPseudo);
    }
  }

  void invalidateAnchor(dom::Element& anchor, bool forPseudo) {
    const uint32_t flags = anchor.styleAffectedFlags();
    if (!(flags & (kAffectedBySubjectHas | kAffectedByNonSubjectHas))) return;
    if (forPseudo && !(flags & kAffectedByPseudoInHas)) return;
    if (flags & kAffectedBySubjectHas) anchor.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
    if (flags & kAffectedByNonSubjectHas) {
      for (const RuleFeatureSet* f : sets_) {
        if (const InvalidationSet* set = f->hasInvalidation()) schedule(anchor, *set, *f);
      }
    }
  }

  // :has(:is(.x .y)): .x can be on the anchor or above it, so the anchors are found at the change and below it.
  void invalidateAnchorsAround(dom::Element& changed) {
    invalidateLogicalAnchorsIn(changed);
    if (sets_[0]->hasOutsideSiblingRelations() || sets_[1]->hasOutsideSiblingRelations()) invalidateAnchorsOfFollowingSiblings(changed);
  }

  // :has(:is(.x + * .y)), :has(+ .y:is(.x ~ *)): .x can be left of the anchor or of an ancestor of it.
  void invalidateAnchorsOfFollowingSiblings(dom::Element& changed) {
    for (dom::Element* s = changed.nextElementSibling(); s; s = s->nextElementSibling()) invalidateLogicalAnchorsIn(*s);
  }

  void invalidateLogicalAnchorsIn(dom::Element& root) {
    for (dom::Element* d = &root; d; d = dom::ElementTraversal::next(*d, &root)) {
      if (d->styleAffectedFlags() & kAffectedByLogicalCombinationsInHas) invalidateAnchor(*d, false);
    }
  }

  static dom::Element* flagsHolder(dom::ContainerNode& parent) {
    if (parent.isElementNode()) return static_cast<dom::Element*>(static_cast<dom::Node*>(&parent));
    return parent.isShadowRoot() ? static_cast<dom::ShadowRoot*>(static_cast<dom::Node*>(&parent))->hostElement() : nullptr;
  }

  void applyStructural(dom::Element& e) {
    for (const RuleFeatureSet* f : sets_) {
      const InvalidationSet* structural = f->structuralInvalidation();
      if (structural && structural->invalidatesElement(e)) schedule(e, *structural, *f);
    }
  }

  // dom links a whole fragment and then notifies per node with the real neighbours (DOM §4.2.3 steps 7, 9), so the old
  // first or last child can stand next to a node other than the end one. Whatever was put in front of the old first
  // child is subtree-dirty until the next recalc, so looking at the first element alone is enough, in constant time: a
  // page building a list node by node pays nothing here. An old element that happens to be subtree-dirty costs one
  // restyle more. A neighbour that is itself subtree-dirty needs nothing.
  static bool fullyDirty(const dom::Node& n) { return n.styleChangeType() >= dom::StyleChangeType::SubtreeChange; }
  static bool mayHaveBeenFirst(const dom::Element& after, const dom::ContainerNode& parent, const dom::Node& changed) {
    if (fullyDirty(after)) return false;
    const dom::Element* first = nextElement(parent.firstChild());
    return first == &changed || (first && fullyDirty(*first));
  }
  static bool mayHaveBeenLast(const dom::Element& before, const dom::ContainerNode& parent, const dom::Node& changed) {
    if (fullyDirty(before)) return false;
    const dom::Element* last = previousElement(parent.lastChild());
    return last == &changed || (last && fullyDirty(*last));
  }

  // Selectors 4 §14.2: does the parent still have content other than `changed`? (Whether `changed` counted is known by
  // looking at it; a change of an empty text node or a comment moves nothing.) An insertion can bring more of it at once;
  // as above, the first of the others tells in constant time.
  static bool emptinessMayHaveChanged(const dom::ContainerNode& parent, const dom::Node* changed, bool inserted) {
    if (!changed || !(changed->isElementNode() || changed->isTextNode())) return false;
    for (const dom::Node* c = parent.firstChild(); c; c = c->nextSibling()) {
      if (c != changed && (c->isElementNode() || (c->isTextNode() && !static_cast<const dom::CharacterData*>(c)->data().isEmpty()))) return inserted && fullyDirty(*c);
    }
    return true;
  }

  // A sibling combinator's left compound may have been `changed` or one of the siblings before the change, and the
  // elements after it have new neighbours. Blink's ScheduleInvalidationsForInsertedSibling / RemovedSibling.
  void siblingRelationsChanged(dom::ContainerNode& parent, dom::Element& changed, dom::Element* before, dom::Element& after, bool indirect) {
    auto schedule = [&](const InvalidationSet& set) {
      invalidator_.scheduleChildren(parent, set, &after, nullptr, set.siblingDistance());
    };
    auto featuresOf = [&](dom::Element& e, int distance) {
      auto consider = [&](const InvalidationSet* set) {
        if (!set || !set->siblings()) return;
        const unsigned reach = set->siblings()->siblingDistance();
        if (!reach || reach >= static_cast<unsigned>(distance)) schedule(*set->siblings());
      };
      for (const RuleFeatureSet* f : sets_) {
        if (e.hasID()) consider(f->idInvalidation(e.idAttribute()));
        if (e.hasClass()) {
          for (const AtomicString& c : e.classNames()) consider(f->classInvalidation(c));
        }
        for (const dom::Attribute& a : e.attributes()) consider(f->attributeInvalidation(a.name.localName().toLowerASCII()));
        consider(f->universalSiblingInvalidation());
      }
    };
    featuresOf(changed, 1);
    unsigned limit = 0;
    for (const RuleFeatureSet* f : sets_) limit = std::max(limit, f->maxDirectAdjacent());
    // Subtree-dirty siblings are not counted: the rest of a fragment was not there, and `.x + .y` held across it.
    int distance = 1, looked = 0;
    for (dom::Element* b = before; b && (indirect || static_cast<unsigned>(distance) <= limit); b = b->previousElementSibling()) {
      if (++looked > kMaxPreviousSiblingsLookedAt) {
        for (const RuleFeatureSet* f : sets_) {
          if (const InvalidationSet* all = f->allSiblingsInvalidation()) schedule(*all);
        }
        break;
      }
      featuresOf(*b, distance);
      if (!fullyDirty(*b)) ++distance;
    }
  }

  // HTML §3.2.6.4: dir=auto (and <bdi>) resolve from the text below.
  static void directionalityMayHaveChanged(dom::ContainerNode& parent) {
    if (!parent.isElementNode()) return;
    for (dom::Element* a = static_cast<dom::Element*>(static_cast<dom::Node*>(&parent)); a; a = a->parentElement()) {
      const AtomicString& dir = a->getAttribute(dom::QualifiedName::attribute("dir"));
      if (dir.isNull() && !(a->isHTMLElement() && a->localName() == "bdi")) continue;
      if (dir.isNull() || dir.equalsIgnoringASCIICase(u"auto")) a->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
      return;
    }
  }

  dom::Document& document_;
  DocumentState& state_;
  StyleInvalidator& invalidator_;
  const RuleFeatureSet* sets_[2];
  AtomicString lowered_;
  const bool quirks_;
};

// True when no selector can depend on this subtree yet: it is not in the document, or the document has no style.
bool notStyled(const dom::Node& n) { return !n.isConnected(); }

class Handler final : public SelectorInvalidationHandler {
 public:
  bool classChanged(StyleEngine& engine, dom::Element& e, const std::vector<AtomicString>& oldClasses,
                    const std::vector<AtomicString>& newClasses) override {
    SelectorChecker::beginPass();
    if (notStyled(e)) return true;
    Change change(engine);
    auto in = [](const std::vector<AtomicString>& list, const AtomicString& c) { return std::find(list.begin(), list.end(), c) != list.end(); };
    // dom computes the old list after the attribute was written when it had none cached, which is when the element had
    // no class the last time anything asked: equal lists then mean every class is new.
    const bool oldListKnown = oldClasses != newClasses;
    for (const AtomicString& c : oldClasses) {
      if (!in(newClasses, c)) change.classChanged(e, c);
    }
    for (const AtomicString& c : newClasses) {
      if (!oldListKnown || !in(oldClasses, c)) change.classChanged(e, c);
    }
    return true;
  }

  bool idChanged(StyleEngine& engine, dom::Element& e, const AtomicString& oldId, const AtomicString& newId) override {
    SelectorChecker::beginPass();
    if (notStyled(e)) return true;
    Change change(engine);
    if (!oldId.isEmpty()) change.idChanged(e, oldId);
    if (!newId.isEmpty()) change.idChanged(e, newId);
    return true;
  }

  bool attributeChanged(StyleEngine& engine, dom::Element& e, const dom::QualifiedName& name) override {
    SelectorChecker::beginPass();
    if (notStyled(e)) return true;
    Change(engine).attributeChanged(e, name);
    return true;
  }

  bool pseudoStateChanged(StyleEngine& engine, dom::Element& e, dom::PseudoState state) override {
    SelectorChecker::beginPass();
    if (notStyled(e)) return true;
    Change(engine).pseudoStateChanged(e, state);
    return true;
  }

  bool childrenChanged(StyleEngine& engine, dom::ContainerNode& parent, const dom::ChildChange& change) override {
    SelectorChecker::beginPass();
    if (notStyled(parent)) return true;
    Change c(engine);
    c.childListChanged(parent, change);
    if (change.changed && change.type != dom::ChildChange::Type::Removed) c.hasPositionChanged(parent, *change.changed, change.previousSibling);
    return true;
  }

  void nodeWillBeRemoved(StyleEngine& engine, dom::Node& child) override {
    SelectorChecker::beginPass();
    dom::ContainerNode* parent = child.parentNode();
    if (!parent || notStyled(*parent)) return;
    Change change(engine);
    change.hasPositionChanged(*parent, child, child.previousSibling());
    change.ancestorStatesChanged(child);
    change.controlsMoved(child);
  }

  void beforeRecalc(StyleEngine& engine) override {
    SelectorChecker::beginPass();
    stateFor(engine).invalidator.invalidate(engine.document());
  }
};

}  // namespace

void installStyleInvalidation() {
  static Handler* handler = new Handler();
  setSelectorInvalidationHandler(handler);
}

}  // namespace web::style
