// Selector matching (docs/design/style.md §6): Selectors 4/5, right to left, over the DOM tree with the rules of CSS
// Scoping 1 (a selector does not leave its tree except through :host, ::slotted() and ::part()). :visited never
// matches (ARCHITECTURE.md §15).
//
// Chrome 156 parity where it differs from the specs (tests/probes/style-selectors-invalidation/matching.js), each a
// deliberate deviation:
// - :lang() is prefix-and-dash matching of one identifier (Blink), not the extended filtering of Selectors 4 §7.2:
//   :lang(de-DE) does not match lang="de-Latn-DE";
// - in its own shadow tree the host is featureless to every simple selector except :host*, :scope, :has() and the
//   logical pseudo-classes around a :host* or :has(), so `*:host` and `:host:not(.x)` do not match it (Blink's CheckOne,
//   IsOrContainsHostPseudoClass); `:host:has()` looks in the shadow tree, not at the light children (has_cache.cpp);
// - :optional also matches buttons and the input types `required` does not apply to, :in-range number and date inputs
//   without limits, and :disabled option and optgroup elements of a disabled select (Blink's IsOptionalFormControl,
//   IsInRange, IsDisabledFormControl; style-side until html::forms::matchesFormPseudo says so);
// - walks up a shadow tree end at the host, so `.x :host` never matches (Blink's NextSelectorExceedsScope).
#include "style/selector/selector_checker.h"

#include <algorithm>
#include <unordered_set>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/embedded/html_media_element.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/popover.h"
#include "html/forms/form_pseudo.h"
#include "html/forms/input_types.h"
#include "style/computed_style.h"
#include "style/selector/selector_internal.h"

namespace web::style {

using css::Combinator;
using css::PseudoClass;
using css::PseudoElement;
using css::SelectorMatch;
using css::SimpleSelector;
using dom::PseudoState;
using selector_internal::Frame;
using selector_internal::Matcher;

namespace {

constexpr int kShortSiblingWalk = 32;     // Blink's NthIndexCache threshold: shorter walks are not cached
constexpr size_t kMemoLimit = 1u << 18;   // entries; a full table starts over, which only costs time

// --- pass caches -------------------------------------------------------------------------------------------------

uint64_t gPass = 1;
FocusVisiblePredicate gFocusVisible = nullptr;

// Style matching has no caller that spans a pass (ElementRuleCollector lives per element), so the caches are kept here
// and dropped when a new pass starts, the document changes or its tree version moves. They hold element pointers only
// as keys, and never dereference them.
struct PassCaches {
  const dom::Document* document = nullptr;
  uint64_t treeVersion = 0, pass = 0;
  SelectorCaches caches;
};

PassCaches& passCaches() {
  static PassCaches* caches = new PassCaches();  // main thread only; never destroyed
  return *caches;
}

SelectorCaches& cachesForPass(const dom::Document& document) {
  PassCaches& p = passCaches();
  if (p.document != &document || p.treeVersion != document.domTreeVersion() || p.pass != gPass) {
    p.caches.clear();
    p.document = &document;
    p.treeVersion = document.domTreeVersion();
    p.pass = gPass;
  }
  return p.caches;
}

// --- comparisons ---------------------------------------------------------------------------------------------------

bool isWhitespace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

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

// HTML §4.16.2 "Case-sensitivity of selectors": on HTML elements in HTML documents the values of these attributes
// compare ASCII case-insensitively unless the selector says otherwise.
bool isLegacyCaseInsensitiveAttribute(const AtomicString& lowerName) {
  static const std::unordered_set<AtomicString>* names = [] {
    auto* set = new std::unordered_set<AtomicString>();
    for (const char* n : {"accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked", "clear",
                          "codetype", "color", "compact", "declare", "defer", "dir", "direction", "disabled",
                          "enctype", "face", "frame", "hreflang", "http-equiv", "lang", "language", "link", "media",
                          "method", "multiple", "nohref", "noresize", "noshade", "nowrap", "readonly", "rel", "rev",
                          "rules", "scope", "scrolling", "selected", "shape", "target", "text", "type", "valign",
                          "valuetype", "vlink"}) {
      set->insert(AtomicString(n));
    }
    return set;
  }();
  return names->count(lowerName) > 0;
}

// Selectors 4 §6.1-§6.3 attribute value comparisons (empty values never match ~= ^= $= *=).
bool attributeValueMatches(const SimpleSelector& s, StringView value, bool ignoreCase) {
  StringView want = s.value.view();
  switch (s.match) {
    case SelectorMatch::AttributeExists: return true;
    case SelectorMatch::AttributeEquals: return equalsMaybeIgnoringCase(value, want, ignoreCase);
    case SelectorMatch::AttributeIncludes: {
      if (want.empty()) return false;
      size_t i = 0;
      while (i < value.size()) {
        while (i < value.size() && isWhitespace(value[i])) ++i;
        size_t start = i;
        while (i < value.size() && !isWhitespace(value[i])) ++i;
        if (i > start && equalsMaybeIgnoringCase(value.substr(start, i - start), want, ignoreCase)) return true;
      }
      return false;
    }
    case SelectorMatch::AttributeDashMatch:
      if (equalsMaybeIgnoringCase(value, want, ignoreCase)) return true;
      return value.size() > want.size() && value[want.size()] == '-' &&
             equalsMaybeIgnoringCase(value.substr(0, want.size()), want, ignoreCase);
    case SelectorMatch::AttributePrefix:
      return !want.empty() && value.size() >= want.size() &&
             equalsMaybeIgnoringCase(value.substr(0, want.size()), want, ignoreCase);
    case SelectorMatch::AttributeSuffix:
      return !want.empty() && value.size() >= want.size() &&
             equalsMaybeIgnoringCase(value.substr(value.size() - want.size()), want, ignoreCase);
    case SelectorMatch::AttributeSubstring: {
      if (want.empty() || value.size() < want.size()) return false;
      for (size_t i = 0; i + want.size() <= value.size(); ++i) {
        if (equalsMaybeIgnoringCase(value.substr(i, want.size()), want, ignoreCase)) return true;
      }
      return false;
    }
    default: return false;
  }
}

// Selectors 4 §6.1. Blink: a foreign element in an HTML document kept its camel-cased names while the selector's are
// lowercased at parse time, so they compare ASCII case-insensitively (viewBox, foreignObject).
bool matchAttribute(const SimpleSelector& s, const dom::Element& e, bool htmlRules, bool foreignInHtml) {
  const AtomicString& wanted = htmlRules ? s.lowerName : s.name;
  for (const dom::Attribute& attr : e.attributes()) {
    if (!(attr.name.localName() == wanted) && !(foreignInHtml && attr.name.localName().equalsIgnoringASCIICase(wanted.view()))) continue;
    if (!s.namespaceURI.isNull() && !(attr.name.namespaceURI().view() == s.namespaceURI.view())) continue;
    const bool ignoreCase = s.attributeCase == css::AttributeCase::Insensitive ||
                            (s.attributeCase == css::AttributeCase::Default && htmlRules &&
                             s.match != SelectorMatch::AttributeExists && isLegacyCaseInsensitiveAttribute(s.lowerName));
    if (attributeValueMatches(s, attr.value.view(), ignoreCase)) return true;
  }
  return false;
}

// --- tree helpers --------------------------------------------------------------------------------------------------

const dom::ShadowRoot* containingShadowRootOf(const dom::Element& e) {
  dom::TreeScope& scope = e.treeScope();
  return scope.rootNode().isShadowRoot() ? static_cast<const dom::ShadowRoot*>(&scope.rootNode()) : nullptr;
}

const dom::Element* hostOf(const dom::Element& e) {
  const dom::ShadowRoot* root = containingShadowRootOf(e);
  return root ? root->hostElement() : nullptr;
}

const dom::Element* parentOrHost(const dom::Element& e) {
  if (const dom::Element* p = e.parentElement()) return p;
  return e.parentNode() && e.parentNode()->isShadowRoot() ? static_cast<const dom::ShadowRoot*>(e.parentNode())->hostElement()
                                                          : nullptr;
}

bool inclusiveFlatAncestor(const dom::Element* descendant, const dom::Element& ancestor) {
  for (const dom::Element* n = descendant; n; n = dom::FlatTreeTraversal::parentElement(*n)) {
    if (n == &ancestor) return true;
  }
  return false;
}

bool inTopLayer(const dom::Element& e) {
  const auto& top = e.document().topLayerElements();
  return std::any_of(top.begin(), top.end(), [&](const RefPtr<dom::Element>& t) { return t.get() == &e; });
}

bool isHTMLNamed(const dom::Element& e, const AtomicString& name) { return e.isHTMLElement() && e.localName() == name; }

#define WEB_HTML_NAME(identifier, text)                       \
  const AtomicString& identifier() {                          \
    static const AtomicString* name = new AtomicString(text); \
    return *name;                                             \
  }
WEB_HTML_NAME(kAudio, "audio")
WEB_HTML_NAME(kBdi, "bdi")
WEB_HTML_NAME(kButton, "button")
WEB_HTML_NAME(kDetails, "details")
WEB_HTML_NAME(kDialog, "dialog")
WEB_HTML_NAME(kInput, "input")
WEB_HTML_NAME(kObject, "object")
WEB_HTML_NAME(kOptgroup, "optgroup")
WEB_HTML_NAME(kOption, "option")
WEB_HTML_NAME(kSelect, "select")
WEB_HTML_NAME(kVideo, "video")
#undef WEB_HTML_NAME

// SVG 2 §16: an `a` element with a target is a link (the SVG element classes do not exist yet).
bool isLinkForSelectors(const dom::Element& e) {
  if (e.isLink()) return true;
  if (e.isHTMLElement() || !(e.localName() == "a") || !(e.namespaceURI() == "http://www.w3.org/2000/svg")) return false;
  return e.hasAttribute(dom::QualifiedName::attribute("href")) ||
         !e.getAttributeNS(AtomicString("http://www.w3.org/1999/xlink"), AtomicString("href")).isNull();
}

// HTML §4.16.3 :disabled, with Chrome's option rule: an option or optgroup is disabled by its own attribute, by its
// optgroup, or by the select it is in.
bool isDisabledOptionOrOptgroup(const dom::Element& e) {
  const dom::QualifiedName disabled = dom::QualifiedName::attribute("disabled");
  for (const dom::Element* a = &e; a; a = a->parentElement()) {
    if (isHTMLNamed(*a, kSelect())) return a->isDisabledFormControl();
    if ((isHTMLNamed(*a, kOption()) || isHTMLNamed(*a, kOptgroup())) && a->hasAttribute(disabled)) return true;
  }
  return false;
}

const html::HTMLInputElement* asInput(const dom::Element& e) {
  return isHTMLNamed(e, kInput()) ? static_cast<const html::HTMLInputElement*>(static_cast<const html::HTMLElement*>(&e)) : nullptr;
}

const html::HTMLMediaElement* asMedia(const dom::Element& e) {
  return isHTMLNamed(e, kVideo()) || isHTMLNamed(e, kAudio())
             ? static_cast<const html::HTMLMediaElement*>(static_cast<const html::HTMLElement*>(&e))
             : nullptr;
}

// CSS Shadow Parts 1 §4: the part attribute is a whitespace-separated token list.
template <class F>
void forEachToken(StringView value, F&& visit) {
  size_t i = 0;
  while (i < value.size()) {
    while (i < value.size() && isWhitespace(value[i])) ++i;
    size_t start = i;
    while (i < value.size() && !isWhitespace(value[i])) ++i;
    if (i > start) visit(value.substr(start, i - start));
  }
}

// CSS Shadow Parts 1 §5.1 "exportparts": a comma-separated list of `name` or `inner: outer`. Returns what `names`
// (the part names an element has inside the host's shadow tree) are called outside it.
std::vector<String> exportedPartNames(const dom::Element& host, const std::vector<String>& names) {
  std::vector<String> out;
  const AtomicString& attr = host.getAttribute(dom::QualifiedName::attribute("exportparts"));
  if (attr.isNull()) return out;
  StringView list = attr.view();
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = start;
    while (end < list.size() && list[end] != ',') ++end;
    StringView item = list.substr(start, end - start);
    size_t colon = 0;
    while (colon < item.size() && item[colon] != ':') ++colon;
    auto trim = [](StringView v) {
      while (!v.empty() && isWhitespace(v[0])) v = v.substr(1);
      while (!v.empty() && isWhitespace(v[v.size() - 1])) v = v.substr(0, v.size() - 1);
      return v;
    };
    StringView inner = trim(item.substr(0, colon));
    StringView outer = colon < item.size() ? trim(item.substr(colon + 1)) : inner;
    if (!inner.empty() && !outer.empty()) {
      for (const String& n : names) {
        if (n.view() == inner) out.push_back(String(outer));
      }
    }
    start = end + 1;
  }
  return out;
}

// Blink's shadow pseudo ids: a UA shadow element names its pseudo-element in the `pseudo` attribute (form_ua_shadow).
bool shadowPseudoNameMatches(const SimpleSelector& s, const AtomicString& name) {
  if (name.isNull()) return false;
  switch (s.pseudoElement) {
    case PseudoElement::WebkitCustom:
    case PseudoElement::InternalCustom: return name.equalsIgnoringASCIICase(s.value.view());
    case PseudoElement::Placeholder:
    case PseudoElement::WebkitInputPlaceholder: return name == "-webkit-input-placeholder" || name == "placeholder";
    case PseudoElement::FileSelectorButton:
    case PseudoElement::WebkitFileUploadButton: return name == "-webkit-file-upload-button" || name == "file-selector-button";
    default: {
      return name.equalsIgnoringASCIICase(String::fromUtf8(css::pseudoElementName(s.pseudoElement)).view());
    }
  }
}

// Blink's IsOrContainsHostPseudoClass (with :has()), through the logical pseudo-classes. Nested rules share their
// parents' lists, so each list is read once per pass.
bool listContainsHostOrHas(const css::SelectorList& list, std::unordered_map<const css::SelectorList*, bool>& known) {
  if (auto it = known.find(&list); it != known.end()) return it->second;
  bool found = false;
  for (const SimpleSelector& s : list.simples()) {
    if (s.match != SelectorMatch::PseudoClass) continue;
    if (s.pseudoClass == PseudoClass::Host || s.pseudoClass == PseudoClass::HostFunction || s.pseudoClass == PseudoClass::HostContext ||
        s.pseudoClass == PseudoClass::Has || (s.argument && listContainsHostOrHas(*s.argument, known))) {
      found = true;
      break;
    }
  }
  known.emplace(&list, found);
  return found;
}

// A list worth memoizing: flat lists of compounds are as cheap to match again as to look up.
bool listNeedsMemo(const css::SelectorList& list) {
  for (const SimpleSelector& s : list.simples()) {
    if (s.argument || (s.nth && s.nth->of)) return true;
    if (!s.isLastInComplex && s.relation != Combinator::SubSelector) return true;
  }
  return false;
}

}  // namespace

// --- SelectorCaches ------------------------------------------------------------------------------------------------

SelectorCaches::SelectorCaches() = default;
SelectorCaches::~SelectorCaches() = default;
void SelectorCaches::clear() { data.reset(); }

void SelectorChecker::beginPass() { ++gPass; }
void setFocusVisiblePredicate(FocusVisiblePredicate predicate) { gFocusVisible = predicate; }

namespace selector_internal {

// --- Matcher -------------------------------------------------------------------------------------------------------

Matcher::Matcher(MatchContext& ctx, const dom::Element& element)
    : ctx_(ctx), caches_(ctx.forQuery ? (ctx.caches ? ctx.caches : &local_) : &cachesForPass(element.document())) {
  const dom::Document& doc = element.document();
  quirks_ = doc.inQuirksMode();
  htmlDocument_ = doc.isHTMLDocument();
  recording_ = !ctx.forQuery;
  filterEnabled_ = !ctx.forQuery || ctx.caches;
  if (ctx.sheetScope && ctx.sheetScope->rootNode().isShadowRoot()) {
    sheetHost_ = static_cast<const dom::ShadowRoot&>(ctx.sheetScope->rootNode()).hostElement();
  }
}

SelectorCaches::Data& Matcher::data() {
  if (!caches_->data) caches_->data = std::make_unique<SelectorCaches::Data>();
  return *caches_->data;
}

void Matcher::note(const dom::Element& e, uint32_t flag) {
  if (!recording_) return;
  auto& target = const_cast<dom::Element&>(e);
  target.setStyleAffectedFlags(target.styleAffectedFlags() | flag);
}

// The children's flags are kept on the parent element; a child of a shadow root keeps them on the host.
void Matcher::noteParent(const dom::Element& e, uint32_t flag) {
  if (!recording_) return;
  if (const dom::Element* holder = parentOrHost(e)) note(*holder, flag);
}

bool Matcher::matchSelector(const css::ComplexSelectorView& selector, const dom::Element& e) {
  Frame frame;
  frame.inSubject = frame.top = true;
  return selector.length && matchComplex(selector.rightmost, selector.length, e, frame);
}

// Who a tree step reaches. Blink's ParentElement and NextSelectorExceedsScope: a selector in a shadow tree may step
// from the tree's top to the host (for :host) but no further.
const dom::Element* Matcher::parentForWalk(const dom::Element& e, const Frame& frame) const {
  if (&e == ctx_.scopeLimit) return nullptr;
  if (&e == sheetHost_ && !frame.hostAsNormal) return nullptr;
  const dom::Element* p = e.parentElement();
  if (!p && ctx_.sheetScope && &e.treeScope() == ctx_.sheetScope && e.parentNode() && e.parentNode()->isShadowRoot()) {
    p = static_cast<const dom::ShadowRoot*>(e.parentNode())->hostElement();
  }
  return p == frame.stopAt && p ? nullptr : p;
}

// The element on the far side of Combinator::ShadowPseudo: the slot in the sheet's tree for ::slotted(), the host in
// the sheet's tree for ::part(), the host for UA shadow pseudo-elements.
const dom::Element* Matcher::crossShadowPseudo(const SimpleSelector& s, const dom::Element& e) const {
  if (s.pseudoElement == PseudoElement::Slotted) {
    int guard = 0;
    for (const dom::Element* slot = e.assignedSlotInternal(); slot && guard < 64; slot = slot->assignedSlotInternal(), ++guard) {
      if (&slot->treeScope() == ctx_.sheetScope) return slot;
    }
    return nullptr;
  }
  const dom::Element* host = hostOf(e);
  if (s.pseudoElement == PseudoElement::Part && ctx_.sheetScope) {
    while (host && &host->treeScope() != ctx_.sheetScope) host = hostOf(*host);
  }
  return host;
}

// Selectors 4 §16: right to left. Failure semantics are Blink's MatchStatus: a failed compound retries from the most
// recent ~ while it is in the same run of siblings, then from the most recent descendant combinator; older choice
// points cannot succeed where the newest failed, since a farther position only has fewer candidates. So one complex
// selector costs O(depth * compounds) on any tree, and needs no recursion per compound.
bool Matcher::matchComplex(const SimpleSelector* s, uint32_t length, const dom::Element& start, const Frame& initial) {
  Frame frame = initial;
  const dom::Element* e = &start;
  uint32_t i = 0;
  uint32_t descendantNext = 0, siblingNext = 0;
  const dom::Element* descendantAt = nullptr;  // the ancestor last tried for the newest descendant combinator
  const dom::Element* siblingAt = nullptr;     // the sibling last tried for the newest ~
  bool subjectCompound = true;
  for (;;) {
    uint32_t end = i;
    while (end + 1 < length && !s[end].isLastInComplex && s[end].relation == Combinator::SubSelector) ++end;
    bool failAllSiblings = false;
    if (matchCompound(s + i, end - i + 1, *e, frame)) {
      const Combinator relation = s[end].relation;
      if (end + 1 == length || s[end].isLastInComplex) {
        // Selectors 4 §4.5: the leftmost compound of a relative selector relates to the anchor. A descendant is
        // already known to be inside: the walk stops at the anchor.
        bool holds = true;
        if (relation == Combinator::RelativeChild) {
          holds = e->parentNode() == frame.anchorChildren;
        } else if (relation == Combinator::RelativeNextSibling) {
          holds = e->previousElementSibling() == frame.anchor;
        } else if (relation == Combinator::RelativeSubsequentSibling) {
          holds = false;
          for (const dom::Element* p = e->previousElementSibling(); p && !holds; p = p->previousElementSibling()) holds = p == frame.anchor;
        }
        if (holds) return true;
      } else {
        if (subjectCompound && frame.top && filterEnabled_ && relation != Combinator::ShadowPseudo) {
          // The ancestor filter: most failing selectors stop here (style.md §6).
          SelectorFilter& filter = data().filter;
          filter.alignToParent(start.parentElement());
          if (filter.rejects(css::ComplexSelectorView{s, length, 0}, quirks_)) return false;
        }
        subjectCompound = false;
        frame.inSubject = false;
        const dom::Element* next = nullptr;
        switch (relation) {
          case Combinator::Descendant:
            next = parentForWalk(*e, frame);
            if (!next) return false;
            descendantNext = end + 1;
            descendantAt = next;
            siblingAt = nullptr;
            break;
          case Combinator::Child:
            next = parentForWalk(*e, frame);
            if (!next) return false;
            siblingAt = nullptr;
            break;
          case Combinator::NextSibling:
            noteParent(*e, kChildrenAffectedByDirectAdjacent);
            if (ctx_.flags && frame.top) ctx_.flags->childrenAffectedByDirectAdjacent = true;
            next = e->previousElementSibling();
            failAllSiblings = !next;
            break;
          case Combinator::SubsequentSibling:
            noteParent(*e, kChildrenAffectedByIndirectAdjacent);
            if (ctx_.flags && frame.top) ctx_.flags->childrenAffectedByIndirectAdjacent = true;
            next = e->previousElementSibling();
            failAllSiblings = !next;
            if (next) {
              siblingNext = end + 1;
              siblingAt = next;
            }
            break;
          case Combinator::ShadowPseudo:
            next = crossShadowPseudo(s[end], *e);
            if (!next) return false;
            siblingAt = nullptr;
            break;
          default:
            return false;
        }
        if (next) {
          e = next;
          i = end + 1;
          continue;
        }
      }
    }
    // The compound failed: the newest choice point moves on.
    if (!failAllSiblings && siblingAt) {
      siblingAt = siblingAt->previousElementSibling();
      if (siblingAt) {
        e = siblingAt;
        i = siblingNext;
        continue;
      }
    }
    siblingAt = nullptr;
    if (!descendantAt) return false;
    descendantAt = parentForWalk(*descendantAt, frame);
    if (!descendantAt) return false;
    e = descendantAt;
    i = descendantNext;
  }
}

// The rest of the compound decides first who is asked about a user action, and :has() goes last: it is the expensive one,
// and only the elements the compound allows should become anchors (style.md §7.1: a change restyles exactly those).
bool Matcher::matchCompound(const SimpleSelector* compound, uint32_t length, const dom::Element& e, const Frame& frame) {
  auto isUserAction = [](const SimpleSelector& s) {
    return s.match == SelectorMatch::PseudoClass && css::isUserActionPseudoClass(s.pseudoClass);
  };
  auto isHas = [](const SimpleSelector& s) { return s.match == SelectorMatch::PseudoClass && s.pseudoClass == PseudoClass::Has; };
  bool deferred = false;
  for (uint32_t k = 0; k < length; ++k) {
    if (isUserAction(compound[k]) || isHas(compound[k])) {
      deferred = true;
      continue;
    }
    if (!matchSimple(compound[k], e, frame, compound, length)) return false;
  }
  if (!deferred) return true;
  for (uint32_t k = 0; k < length; ++k) {
    if (isUserAction(compound[k]) && !matchSimple(compound[k], e, frame, compound, length)) return false;
  }
  for (uint32_t k = 0; k < length; ++k) {
    if (isHas(compound[k]) && !matchSimple(compound[k], e, frame, compound, length)) return false;
  }
  return true;
}

// CSS Scoping 1 §3.2.1: in its own shadow tree the host is featureless, only :host* can match it. Blink also lets :scope
// and :has() look, and the logical pseudo-classes around one of those (see the top of this file).
bool Matcher::allowedOnSheetHost(const SimpleSelector& s) {
  switch (s.match) {
    case SelectorMatch::PseudoClass:
      switch (s.pseudoClass) {
        case PseudoClass::Host: case PseudoClass::HostFunction: case PseudoClass::HostContext: case PseudoClass::Scope:
        case PseudoClass::Has: return true;
        case PseudoClass::Is: case PseudoClass::Where: case PseudoClass::WebkitAny: case PseudoClass::Not:
          return s.argument && listContainsHostOrHas(*s.argument, data().hostOrHasLists);
        default: return false;
      }
    case SelectorMatch::PseudoElement:
    case SelectorMatch::Nesting: return true;
    case SelectorMatch::Universal: return !s.namespaceURI.isNull();  // only implicit ones have one (default namespace)
    default: return false;
  }
}

bool Matcher::matchSimple(const SimpleSelector& s, const dom::Element& e, const Frame& frame,
                          const SimpleSelector* compound, uint32_t compoundLength) {
  if (&e == sheetHost_ && !frame.hostAsNormal && !allowedOnSheetHost(s)) return false;
  switch (s.match) {
    case SelectorMatch::Universal:
      return s.namespaceURI.isNull() || e.namespaceURI().view() == s.namespaceURI.view() || &e == sheetHost_;
    case SelectorMatch::Tag: {
      const bool htmlRules = htmlDocument_ && e.isHTMLElement();
      if (!(e.localName() == (htmlRules ? s.lowerName : s.name)) && !(htmlDocument_ && !htmlRules && e.localName().equalsIgnoringASCIICase(s.name.view()))) return false;
      return s.namespaceURI.isNull() || e.namespaceURI().view() == s.namespaceURI.view();
    }
    case SelectorMatch::Id:
      if (!e.hasID()) return false;
      return quirks_ ? equalsMaybeIgnoringCase(e.idAttribute().view(), s.value.view(), true) : e.idAttribute() == s.value;
    case SelectorMatch::Class: {
      if (!e.hasAttributes()) return false;
      for (const AtomicString& c : e.classNames()) {
        // Selectors 4 §6.6: quirks mode classes compare ASCII case-insensitively.
        if (quirks_ ? equalsMaybeIgnoringCase(c.view(), s.value.view(), true) : c == s.value) return true;
      }
      return false;
    }
    case SelectorMatch::PseudoClass: return matchPseudoClass(s, e, frame, compound, compoundLength);
    case SelectorMatch::PseudoElement: return matchPseudoElement(s, e, frame);
    case SelectorMatch::Nesting:  // CSS Nesting 1 §3.1: a top-level & is :scope
      if (ctx_.scope) return ctx_.scope == &e;
      return sheetHost_ ? ctx_.forQuery && sheetHost_ == &e : e.document().documentElement() == &e;
    default: return matchAttribute(s, e, htmlDocument_ && e.isHTMLElement(), htmlDocument_ && !e.isHTMLElement());
  }
}

bool Matcher::matchPseudoElement(const SimpleSelector& s, const dom::Element& e, const Frame& frame) {
  if (ctx_.forQuery) return false;  // pseudo-elements are not elements a query can return (Selectors 4 §3.6)
  if (s.relation == Combinator::ShadowPseudo) {
    if (s.pseudoElement == PseudoElement::Slotted) {
      if (!crossShadowPseudo(s, e)) return false;
      Frame inner;
      inner.hostAsNormal = true;
      inner.inSubject = frame.inSubject;
      return s.argument && matchArgument(*s.argument, e, inner);
    }
    if (s.pseudoElement == PseudoElement::Part) return matchPart(s, e);
    if (ctx_.forPseudoElement) return false;  // the RuleSet indexes these flattened onto the originating element
    const dom::ShadowRoot* root = containingShadowRootOf(e);
    if (!root || !root->isUserAgent()) return false;
    return shadowPseudoNameMatches(s, e.getAttribute(dom::QualifiedName::attribute("pseudo")));
  }
  return ctx_.forPseudoElement && frame.inSubject && s.pseudoElement == ctx_.pseudoElement;
}

// CSS Shadow Parts 1 §4: e is in a tree below the sheet's; its part names travel up through each host's exportparts.
bool Matcher::matchPart(const SimpleSelector& s, const dom::Element& e) {
  const AtomicString& attribute = e.getAttribute(dom::QualifiedName::attribute("part"));
  if (attribute.isNull() || !hostOf(e) || (ctx_.sheetScope && &e.treeScope() == ctx_.sheetScope)) return false;
  std::vector<String> names;
  forEachToken(attribute.view(), [&](StringView t) { names.push_back(String(t)); });
  const dom::Element* host = hostOf(e);
  int guard = 0;
  while (host && ctx_.sheetScope && &host->treeScope() != ctx_.sheetScope && !names.empty() && ++guard < 256) {
    names = exportedPartNames(*host, names);
    host = hostOf(*host);
  }
  if (!host || names.empty()) return false;
  for (const AtomicString& wanted : s.identList) {
    if (std::none_of(names.begin(), names.end(), [&](const String& n) { return n.view() == wanted.view(); })) return false;
  }
  return !s.identList.empty();
}

// Selectors 4 §4.2-§4.4: :is()/:where()/:not() arguments, memoized when they can branch.
bool Matcher::matchArgument(const css::SelectorList& list, const dom::Element& e, const Frame& frame) {
  Frame inner;
  inner.inSubject = frame.inSubject;
  inner.hostAsNormal = frame.hostAsNormal;
  const bool memoize = listNeedsMemo(list);
  SelectorCaches::Data::MemoKey key{&list, &e, ctx_.scope, ctx_.sheetScope, static_cast<uint8_t>((frame.hostAsNormal ? 1 : 0) | (frame.inSubject ? 2 : 0))};
  if (memoize) {
    auto& memo = data().memo;
    if (auto it = memo.find(key); it != memo.end()) return it->second;
  }
  bool result = false;
  for (size_t i = 0; i < list.size() && !result; ++i) {
    const css::ComplexSelectorView v = list.at(i);
    result = v.length && matchComplex(v.rightmost, v.length, e, inner);
  }
  if (memoize) {
    auto& memo = data().memo;
    if (memo.size() >= kMemoLimit) memo.clear();
    memo.emplace(key, result);
  }
  return result;
}

// Quirks Mode §3.5 "The :active and :hover quirk" as Chrome applies it: in a compound of nothing but :hover, :active
// and `*`, they match links only. Inside :is() and friends the quirk does not apply (Chrome 156).
bool Matcher::hoverOrActiveQuirk(const SimpleSelector* compound, uint32_t length, const dom::Element& e, const Frame& frame) const {
  if (!quirks_ || !frame.top || isLinkForSelectors(e)) return false;
  for (uint32_t k = 0; k < length; ++k) {
    const SimpleSelector& s = compound[k];
    if (s.match == SelectorMatch::Universal) continue;
    if (s.match == SelectorMatch::PseudoClass && (s.pseudoClass == PseudoClass::Hover || s.pseudoClass == PseudoClass::Active)) continue;
    return false;
  }
  return true;
}

// Selectors 4 §14.3-§14.4: the 1-based index among the siblings that count (same type, or matching "of S"); 0 when e
// itself does not count. Short walks are repeated; after kShortSiblingWalk the parent gets a table for the whole pass.
int Matcher::nthIndex(const SimpleSelector& s, const dom::Element& e, bool fromEnd, bool ofType) {
  const css::SelectorList* of = s.nth ? s.nth->of.get() : nullptr;
  Frame plain;
  auto counts = [&](const dom::Element& sibling) {
    if (ofType) return sibling.localName() == e.localName() && sibling.namespaceURI() == e.namespaceURI();
    return !of || matchArgument(*of, sibling, plain);
  };
  int index = 1, steps = 0;
  const dom::Element* sibling = fromEnd ? e.nextElementSibling() : e.previousElementSibling();
  for (; sibling && steps < kShortSiblingWalk; sibling = fromEnd ? sibling->nextElementSibling() : sibling->previousElementSibling()) {
    ++steps;
    if (counts(*sibling)) ++index;
  }
  if (!sibling) return index;
  const dom::ContainerNode* parent = e.parentNode();
  if (!parent) return index;
  SelectorCaches::Data::NthKey key{parent, ofType ? static_cast<const void*>(e.localName().impl()) : static_cast<const void*>(of),
                                   ofType ? static_cast<const void*>(e.namespaceURI().impl()) : static_cast<const void*>(ctx_.scope)};
  auto& table = data().nth;
  auto found = table.find(key);
  if (found == table.end()) {
    SelectorCaches::Data::NthEntry entry;
    for (const dom::Element* c = dom::ElementTraversal::firstChild(*parent); c; c = dom::ElementTraversal::nextSibling(*c)) {
      if (counts(*c)) entry.forward.emplace(c, ++entry.count);
    }
    found = data().nth.emplace(key, std::move(entry)).first;
  }
  auto it = found->second.forward.find(&e);
  if (it == found->second.forward.end()) return 0;
  return static_cast<int>(fromEnd ? found->second.count - it->second + 1 : it->second);
}

// :first-of-type / :last-of-type: usually decided by the nearest sibling of the same type.
bool Matcher::nthIndexIsOne(const SimpleSelector& s, const dom::Element& e, bool fromEnd) {
  int steps = 0;
  for (const dom::Element* sibling = fromEnd ? e.nextElementSibling() : e.previousElementSibling(); sibling;
       sibling = fromEnd ? sibling->nextElementSibling() : sibling->previousElementSibling()) {
    if (sibling->localName() == e.localName() && sibling->namespaceURI() == e.namespaceURI()) return false;
    if (++steps >= kShortSiblingWalk) return nthIndex(s, e, fromEnd, true) == 1;
  }
  return true;
}

// HTML §3.2.6.4: an element without a dir attribute (a <bdi> has one implied) has its parent's directionality.
gfx::TextDirection Matcher::inheritedDirection(const dom::Element& e) {
  auto& known = data().directions;
  std::vector<const dom::Element*> path;
  gfx::TextDirection result = gfx::TextDirection::Ltr;
  for (const dom::Element* a = &e; a; a = a->parentElement()) {
    if (auto it = known.find(a); it != known.end()) {
      result = it->second;
      break;
    }
    path.push_back(a);
    if (a->hasAttribute(dom::QualifiedName::attribute("dir")) || isHTMLNamed(*a, kBdi())) {
      result = a->directionality();
      break;
    }
  }
  for (const dom::Element* a : path) known[a] = result;
  return result;
}

// HTML §3.2.6.2 the language: xml:lang wins over lang on one element, then the parent; shadow trees inherit from the host
// (Chrome). The document's Content-Language has no carrier in dom.
const AtomicString& Matcher::inheritedLanguage(const dom::Element& e) {
  auto& known = data().languages;
  std::vector<const dom::Element*> path;
  const AtomicString* result = &AtomicString::null();
  for (const dom::Element* a = &e; a; a = parentOrHost(*a)) {
    if (auto it = known.find(a); it != known.end()) {
      result = &it->second;
      break;
    }
    path.push_back(a);
    const AtomicString* own = nullptr;
    for (const dom::Attribute& attr : a->attributes()) {
      if (!(attr.name.localName() == "lang")) continue;
      if (attr.name.namespaceURI().isNull()) {
        own = &attr.value;
      } else if (attr.name.namespaceURI() == "http://www.w3.org/XML/1998/namespace") {
        own = &attr.value;
        break;
      }
    }
    if (own) {
      result = own;
      break;
    }
  }
  if (path.empty()) return *result;
  const AtomicString value = *result;
  for (const dom::Element* a : path) known[a] = value;
  return known[&e];
}

bool Matcher::matchPseudoClass(const SimpleSelector& s, const dom::Element& e, const Frame& frame,
                               const SimpleSelector* compound, uint32_t compoundLength) {
  dom::Document& doc = e.document();
  auto flags = [&]() -> ElementStyleFlags* { return ctx_.flags && frame.inSubject ? ctx_.flags : nullptr; };
  auto form = [&](PseudoState state) { return html::forms::matchesFormPseudo(e, state); };
  switch (s.pseudoClass) {
    // Selectors 4 §14 tree-structural.
    case PseudoClass::Root: return doc.documentElement() == &e;
    case PseudoClass::Empty: {
      note(e, kAffectedByEmpty);
      if (auto* f = flags()) f->affectedByEmpty = true;
      for (dom::Node* c = e.firstChild(); c; c = c->nextSibling()) {
        if (c->isElementNode()) return false;
        if (c->isTextNode() && !static_cast<const dom::CharacterData*>(c)->data().isEmpty()) return false;
      }
      return true;
    }
    case PseudoClass::FirstChild:
      noteParent(e, kChildrenAffectedByFirstChild);
      if (auto* f = flags()) f->childrenAffectedByFirstChild = true;
      return !e.previousElementSibling();
    case PseudoClass::LastChild:
      noteParent(e, kChildrenAffectedByLastChild);
      if (auto* f = flags()) f->childrenAffectedByLastChild = true;
      return !e.nextElementSibling();
    case PseudoClass::OnlyChild:
      noteParent(e, kChildrenAffectedByFirstChild | kChildrenAffectedByLastChild);
      if (auto* f = flags()) f->childrenAffectedByFirstChild = f->childrenAffectedByLastChild = true;
      return !e.previousElementSibling() && !e.nextElementSibling();
    case PseudoClass::FirstOfType:
      noteParent(e, kChildrenAffectedByForwardPositional);
      if (auto* f = flags()) f->childrenAffectedByNth = true;
      return nthIndexIsOne(s, e, false);
    case PseudoClass::LastOfType:
      noteParent(e, kChildrenAffectedByBackwardPositional);
      if (auto* f = flags()) f->childrenAffectedByNth = true;
      return nthIndexIsOne(s, e, true);
    case PseudoClass::OnlyOfType:
      noteParent(e, kChildrenAffectedByForwardPositional | kChildrenAffectedByBackwardPositional);
      if (auto* f = flags()) f->childrenAffectedByNth = true;
      return nthIndexIsOne(s, e, false) && nthIndexIsOne(s, e, true);
    case PseudoClass::NthChild:
    case PseudoClass::NthLastChild:
    case PseudoClass::NthOfType:
    case PseudoClass::NthLastOfType: {
      if (!s.nth) return false;
      const bool fromEnd = s.pseudoClass == PseudoClass::NthLastChild || s.pseudoClass == PseudoClass::NthLastOfType;
      const bool ofType = s.pseudoClass == PseudoClass::NthOfType || s.pseudoClass == PseudoClass::NthLastOfType;
      noteParent(e, fromEnd ? kChildrenAffectedByBackwardPositional : kChildrenAffectedByForwardPositional);
      if (auto* f = flags()) f->childrenAffectedByNth = true;
      if (s.nth->of) {
        Frame plain;
        plain.inSubject = frame.inSubject;
        plain.hostAsNormal = frame.hostAsNormal;
        if (!matchArgument(*s.nth->of, e, plain)) return false;
      }
      const int index = nthIndex(s, e, fromEnd, ofType);
      return index > 0 && s.nth->matchesIndex(index);
    }
    // Selectors 4 §4 logical.
    case PseudoClass::Is:
    case PseudoClass::Where:
    case PseudoClass::WebkitAny: return s.argument && matchArgument(*s.argument, e, frame);
    case PseudoClass::Not: return s.argument && !matchArgument(*s.argument, e, frame);
    case PseudoClass::Has: {
      bool hostInCompound = false;
      for (uint32_t k = 0; k < compoundLength; ++k) {
        const PseudoClass other = compound[k].pseudoClass;
        hostInCompound |= compound[k].match == SelectorMatch::PseudoClass &&
                          (other == PseudoClass::Host || other == PseudoClass::HostFunction || other == PseudoClass::HostContext);
      }
      return s.argument && matchHas(s, e, frame, hostInCompound);
    }
    // Selectors 4 §7 linguistic.
    case PseudoClass::Dir: {
      // HTML §3.2.6.4 the directionality; other arguments are valid and match nothing (Selectors 4 §7.1).
      const bool rtl = inheritedDirection(e) == gfx::TextDirection::Rtl;
      return s.value.equalsIgnoringASCIICase(rtl ? u"rtl" : u"ltr");
    }
    case PseudoClass::Lang: {
      // Chrome: the inherited language (through shadow hosts) starts with the argument, up to a dash; see top of file.
      if (s.identList.empty()) return false;
      StringView value = inheritedLanguage(e).view(), want = s.identList[0].view();
      if (value.empty() || want.size() > value.size()) return false;
      if (!equalsMaybeIgnoringCase(value.substr(0, want.size()), want, true)) return false;
      return value.size() == want.size() || value[want.size()] == '-';
    }
    // Selectors 4 §8 location.
    case PseudoClass::AnyLink:
    case PseudoClass::WebkitAnyLink:
    case PseudoClass::Link: return isLinkForSelectors(e);
    case PseudoClass::Visited: return false;  // every link is unvisited (privacy and determinism)
    case PseudoClass::LocalLink: {
      // Selectors 4 §8.3 (not shipped by Chrome 156; UA sheets only): the target differs from the document at most in
      // its fragment.
      if (!isLinkForSelectors(e)) return false;
      auto withoutFragment = [](const String& url) {
        std::string text = url.toUtf8();
        return text.substr(0, text.find('#'));
      };
      return withoutFragment(e.urlAttribute(dom::QualifiedName::attribute("href"))) == withoutFragment(doc.url().toString());
    }
    case PseudoClass::Target: return doc.cssTarget() == &e;
    case PseudoClass::TargetWithin: return inclusiveFlatAncestor(doc.cssTarget(), e);
    case PseudoClass::Scope:
      if (ctx_.scope) return ctx_.scope == &e;
      return sheetHost_ ? ctx_.forQuery && sheetHost_ == &e : doc.documentElement() == &e;
    // Selectors 4 §9 user action.
    case PseudoClass::Hover:
      if (frame.inSubject) note(e, kSelfAffectedByHover);
      if (auto* f = flags()) f->affectedByHover = true;
      if (hoverOrActiveQuirk(compound, compoundLength, e, frame)) return false;
      return e.hovered();  // dom keeps the bit on the whole chain and reports every change of it
    case PseudoClass::Active:
      if (frame.inSubject) note(e, kSelfAffectedByActive);
      if (auto* f = flags()) f->affectedByActive = true;
      if (hoverOrActiveQuirk(compound, compoundLength, e, frame)) return false;
      return e.active();
    case PseudoClass::Focus: {
      if (frame.inSubject) note(e, kSelfAffectedByFocus);
      if (auto* f = flags()) f->affectedByFocus = true;
      const dom::Element* focused = doc.focusedElement();
      if (!focused) return false;
      if (focused == &e) return true;
      // HTML §6.6.3: a shadow host with delegatesFocus matches when the focus is inside its shadow tree.
      const dom::ShadowRoot* root = e.authorShadowRoot();
      return root && root->delegatesFocus() && e.isShadowIncludingInclusiveAncestorOf(*focused);
    }
    case PseudoClass::FocusVisible:
      if (frame.inSubject) note(e, kSelfAffectedByFocusVisible);
      if (auto* f = flags()) f->affectedByFocusVisible = true;
      return doc.focusedElement() == &e && (!gFocusVisible || gFocusVisible(e));
    case PseudoClass::FocusWithin:
      if (frame.inSubject) note(e, kSelfAffectedByFocusWithin);
      if (auto* f = flags()) f->affectedByFocusWithin = true;
      return inclusiveFlatAncestor(doc.focusedElement(), e);
    case PseudoClass::WebkitDrag:
      if (auto* f = flags()) f->affectedByDrag = true;
      return false;  // no drag and drop in this engine
    // HTML §4.16.3 input pseudo-classes, answered by the form controls.
    case PseudoClass::Enabled:
    case PseudoClass::Disabled:
      if (isHTMLNamed(e, kObject())) return false;
      if (isHTMLNamed(e, kOption()) || isHTMLNamed(e, kOptgroup())) return isDisabledOptionOrOptgroup(e) == (s.pseudoClass == PseudoClass::Disabled);
      return form(s.pseudoClass == PseudoClass::Enabled ? PseudoState::Enabled : PseudoState::Disabled);
    case PseudoClass::ReadWrite: return form(PseudoState::ReadWrite);
    case PseudoClass::ReadOnly: return form(PseudoState::ReadOnly);
    case PseudoClass::PlaceholderShown: return form(PseudoState::PlaceholderShown);
    case PseudoClass::Default: return form(PseudoState::Default);
    case PseudoClass::Checked: return form(PseudoState::Checked);
    case PseudoClass::Indeterminate: return form(PseudoState::Indeterminate);
    case PseudoClass::Valid: return form(PseudoState::Valid);
    case PseudoClass::Invalid: return form(PseudoState::Invalid);
    case PseudoClass::InRange: {
      if (form(PseudoState::InRange)) return true;
      const html::HTMLInputElement* input = asInput(e);
      return input && html::forms::hasStepRange(input->inputType()) && !input->isBarredFromConstraintValidation() && !input->isOutOfRange();
    }
    case PseudoClass::OutOfRange: return form(PseudoState::OutOfRange);
    case PseudoClass::Required: return form(PseudoState::Required);
    case PseudoClass::Optional:
      return form(PseudoState::Optional) || ((asInput(e) || isHTMLNamed(e, kButton())) && !form(PseudoState::Required));
    case PseudoClass::UserValid: return form(PseudoState::UserValid);
    case PseudoClass::UserInvalid: return form(PseudoState::UserInvalid);
    case PseudoClass::Autofill:
    case PseudoClass::WebkitAutofill:
    case PseudoClass::InternalAutofillPreviewed:
    case PseudoClass::InternalAutofillSelected: return false;  // this engine has no autofill
    // Display state.
    case PseudoClass::Open:  // HTML §4.16.3: details and dialog through their open attribute (no pickers here)
      return (isHTMLNamed(e, kDetails()) || isHTMLNamed(e, kDialog())) && e.hasAttribute(dom::QualifiedName::attribute("open"));
    case PseudoClass::Closed:
      return (isHTMLNamed(e, kDetails()) || isHTMLNamed(e, kDialog())) && !e.hasAttribute(dom::QualifiedName::attribute("open"));
    case PseudoClass::Modal: {
      if (doc.fullscreenElement() == &e) return true;
      const html::HTMLDialogElement* dialog = html::asDialog(const_cast<dom::Element*>(&e));
      return dialog && dialog->isModal();
    }
    case PseudoClass::Fullscreen:
    case PseudoClass::WebkitFullScreen: return doc.fullscreenElement() == &e;
    case PseudoClass::WebkitFullScreenAncestor: return doc.fullscreenElement() != &e && inclusiveFlatAncestor(doc.fullscreenElement(), e);
    case PseudoClass::WebkitFullScreenDocument: return doc.fullscreenElement() && doc.documentElement() == &e;
    case PseudoClass::PopoverOpen: return e.isHTMLElement() && html::isPopoverShowing(e);
    case PseudoClass::InternalPopoverInTopLayer:
      return e.isHTMLElement() && e.hasAttribute(dom::QualifiedName::attribute("popover")) && inTopLayer(e);
    case PseudoClass::InternalDialogInTopLayer: return isHTMLNamed(e, kDialog()) && inTopLayer(e);
    // Media elements have no decoders: they stay paused and never buffer (html_media_element.h).
    case PseudoClass::Playing:
    case PseudoClass::Buffering:
    case PseudoClass::Stalled:
    case PseudoClass::VolumeLocked: return false;
    case PseudoClass::Paused: return asMedia(e) != nullptr;
    case PseudoClass::Seeking: return asMedia(e) && asMedia(e)->seeking();
    case PseudoClass::Muted: return asMedia(e) && asMedia(e)->muted();
    // Custom elements and shadow DOM.
    case PseudoClass::Defined: return e.isDefined();
    case PseudoClass::State: return e.hasCustomState(s.value);
    case PseudoClass::Host: return sheetHost_ == &e;
    case PseudoClass::HostFunction: {
      if (sheetHost_ != &e || !s.argument) return false;
      Frame inner;
      inner.hostAsNormal = true;
      inner.inSubject = frame.inSubject;
      return matchArgument(*s.argument, e, inner);
    }
    case PseudoClass::HostContext: {
      // CSS Scoping 1 §3.2.1: the host or any shadow-including ancestor.
      if (sheetHost_ != &e || !s.argument) return false;
      Frame inner;
      inner.hostAsNormal = true;
      inner.inSubject = frame.inSubject;
      for (const dom::Element* a = &e; a; a = parentOrHost(*a)) {
        if (matchArgument(*s.argument, *a, inner)) return true;
      }
      return false;
    }
    case PseudoClass::HasSlotted: return e.isSlotElement() && !e.assignedNodesInternal().empty();
    case PseudoClass::Heading:
    case PseudoClass::HeadingFunction: {
      if (!e.isHTMLElement() || e.localName().length() != 2 || e.localName()[0] != 'h') return false;
      const char16_t level = e.localName()[1];
      if (level < '1' || level > '6') return false;
      if (s.pseudoClass == PseudoClass::Heading) return true;
      return std::any_of(s.identList.begin(), s.identList.end(), [&](const AtomicString& n) { return n.length() == 1 && n[0] == level; });
    }
    // Blink's UA-only predicates.
    case PseudoClass::InternalIsHtml: return e.isHTMLElement() && htmlDocument_;
    case PseudoClass::InternalHtmlDocument: return htmlDocument_;
    case PseudoClass::InternalListBox:
      return isHTMLNamed(e, kSelect()) && !static_cast<const html::HTMLSelectElement*>(static_cast<const html::HTMLElement*>(&e))->usesMenuList();
    case PseudoClass::InternalTextField: {
      const html::HTMLInputElement* input = asInput(e);
      return input && (html::forms::isTextInputType(input->inputType()) || input->inputType() == html::forms::InputType::Number);
    }
    case PseudoClass::InternalHasDatalist: {
      const html::HTMLInputElement* input = asInput(e);
      return input && input->list();
    }
    case PseudoClass::InternalShadowHostHasNonAutoAppearance: {
      const dom::ShadowRoot* root = containingShadowRootOf(e);
      if (!root || !root->isUserAgent() || !root->hostElement()) return false;
      const ComputedStyle* style = root->hostElement()->computedStyle().get();
      return style && style->appearance() != EAppearance::None;  // Blink: HasEffectiveAppearance
    }
    case PseudoClass::InternalSelectHasSlottedButton: {
      if (!isHTMLNamed(e, kSelect())) return false;
      const dom::Element* first = dom::ElementTraversal::firstChild(e);
      return first && isHTMLNamed(*first, kButton());
    }
    case PseudoClass::InternalSelectContainsInput: {
      if (!isHTMLNamed(e, kSelect())) return false;
      for (const dom::Element* d = dom::ElementTraversal::firstWithin(e); d; d = dom::ElementTraversal::next(*d, &e)) {
        if (isHTMLNamed(*d, kInput())) return true;
      }
      return false;
    }
    case PseudoClass::WindowInactive: return doc.host() && !doc.hasFocus();
    // No state to read: scrollbar parts match only while a scrollbar's own style is resolved (paint owns those);
    // pickers, WebVTT cues, find-in-page, scroll markers, interest targets, view transitions, XR and PiP do not exist
    // here or have no active instance; @page pseudo-classes never reach element matching.
    default: return false;
  }
}

}  // namespace selector_internal

// --- SelectorChecker -----------------------------------------------------------------------------------------------

bool SelectorChecker::match(const css::ComplexSelectorView& selector, const dom::Element& element, MatchContext& ctx) {
  if (!selector.length) return false;
  Matcher matcher(ctx, element);
  return matcher.matchSelector(selector, element);
}

bool SelectorChecker::matchList(const css::SelectorList& list, const dom::Element& element, MatchContext& ctx) {
  Matcher matcher(ctx, element);
  for (size_t i = 0; i < list.size(); ++i) {
    if (matcher.matchSelector(list.at(i), element)) return true;
  }
  return false;
}

}  // namespace web::style
