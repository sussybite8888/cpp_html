// CSS Lists 3 §4 (counters), §3 (marker text), CSS Content 3 §3.2 (quotes), computed in tree order over the flat tree.
// Chrome 156 behaviours kept deliberately (each probed; tests/probes/layout-tree):
//   * list-item: <ol>/<ul>/<menu>/<dir> reset it, only an HTML <li> increments it implicitly; `value` does not touch it.
//     A reversed <ol> without `start` resets it to 1 (the marker numbers below are not affected).
//   * The marker's number is not that counter: it is the ListItemOrdinal of the item among the items of its list
//     (an explicit `value`, else counter-set: list-item, else the previous ordinal plus the item's list-item increment
//     or the list's step). So `ol {counter-reset: list-item 10}` moves counter(list-item) but not the markers.
//   * display: contents elements apply no counter properties (the spec says they do).
//   * Style containment (CSS Contain 2 §4.1): a read passes through; a counter-increment or counter-set inside creates
//     a counter of the contained subtree, starting at 0.
//   * Quote depth changes inside style containment do not leak out.
#include "layout/counters/counters.h"

#include <deque>
#include <limits>
#include <unordered_map>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "layout/layout_view.h"
#include "style/types/box.h"
#include "style/types/content.h"

namespace web::layout {

namespace {

// Hostile `counter-reset` lists stop counting instead of hanging the page or filling memory. One unit is a list node
// allocated or visited (16 bytes at most); a page with a million elements and ordinary lists stays far below it.
constexpr uint64_t kMaxWork = 5'000'000;

const AtomicString& listItemName() {
  static const AtomicString name("list-item");
  return name;
}

int clampedAdd(int a, int b) {
  const int64_t v = int64_t(a) + b;
  return static_cast<int>(std::clamp<int64_t>(v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
}

bool isHTMLElement(const dom::Element& e) {
  static const AtomicString ns("http://www.w3.org/1999/xhtml");
  return e.namespaceURI() == ns;
}
bool isHTML(const dom::Element& e, const AtomicString& name) { return isHTMLElement(e) && e.localName() == name; }

const AtomicString& kOlName() {
  static const AtomicString s("ol");
  return s;
}
const AtomicString& kLiName() {
  static const AtomicString s("li");
  return s;
}

bool isListOwner(const dom::Element& e) {
  static const AtomicString ul("ul"), menu("menu"), dir("dir");
  return isHTMLElement(e) && (e.localName() == kOlName() || e.localName() == ul || e.localName() == menu || e.localName() == dir);
}

// HTML "rules for parsing integers" on an attribute value.
std::optional<int> parseHTMLInteger(StringView v) {
  size_t i = 0;
  while (i < v.size() && (v[i] == ' ' || v[i] == '\t' || v[i] == '\n' || v[i] == '\f' || v[i] == '\r')) ++i;
  bool negative = false;
  if (i < v.size() && (v[i] == '-' || v[i] == '+')) negative = v[i++] == '-';
  if (i >= v.size() || v[i] < '0' || v[i] > '9') return std::nullopt;
  int64_t value = 0;
  for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; ++i) {
    value = value * 10 + (v[i] - '0');
    if (value > int64_t(std::numeric_limits<int>::max()) + 1) return std::nullopt;
  }
  value = negative ? -value : value;
  if (value > std::numeric_limits<int>::max()) return std::nullopt;
  return static_cast<int>(value);
}

std::optional<int> integerAttribute(const dom::Element& e, const char* name) {
  const AtomicString& v = e.getAttribute(dom::QualifiedName::attribute(AtomicString(name)));
  return v.isNull() ? std::nullopt : parseHTMLInteger(v.view());
}
bool hasAttribute(const dom::Element& e, const char* name) {
  return !e.getAttribute(dom::QualifiedName::attribute(AtomicString(name))).isNull();
}

struct Counter {
  AtomicString name;
  int value = 0;
  uint64_t parentFrame = 0;  // the frame of the creator's parent: a sibling of the creator has the same one
  uint32_t scope = 0;        // the style containment scope it was created in
  bool replaced = false;     // a later sibling instantiated the name: gone from every set that is still in use
};

// A counters set (§4.4), persistent: the head is the innermost counter, children share their parent's list.
struct SetNode {
  Counter* counter;
  const SetNode* next;
};

struct Frame {
  dom::Node* node = nullptr;            // the parent whose flat-tree children are being walked
  dom::Node* nextChild = nullptr;
  const SetNode* set = nullptr;         // the counters of this frame's element after its own properties
  const SetNode* lastChildSet = nullptr;
  uint64_t id = 0;
  uint32_t scope = 0;                   // the containment scope of the children
  int savedQuoteDepth = -1;             // >= 0: restore when the frame ends (style containment)
  std::vector<LayoutObject*> trailing;  // generated boxes visited after the children
};

class Walker {
 public:
  explicit Walker(LayoutView& view) : view_(view), registry_(view.styleEngine()) {}

  void run() {
    dom::Element* root = view_.document().documentElement();
    if (!root) return;
    Frame top;
    top.id = ++frameIds_;
    frames_.push_back(std::move(top));
    enterElement(*root);
    while (frames_.size() > 1) {
      Frame& f = frames_.back();
      dom::Node* c = f.nextChild;
      if (!c) {
        leaveFrame();
        continue;
      }
      f.nextChild = dom::FlatTreeTraversal::nextSibling(*c);
      if (c->isElementNode()) enterElement(static_cast<dom::Element&>(*c));
    }
  }

  // Query mode: the object to capture the counters of.
  const LayoutObject* target = nullptr;
  std::function<void(Walker&)> onTarget;

  String counterString(const AtomicString& name, const style::ListStyleType& type) { return counterValueText(capturedSet_, name, type); }
  String countersString(const AtomicString& name, const String& separator, const style::ListStyleType& type) {
    return countersValueText(capturedSet_, name, separator, type);
  }
  CounterStyleRegistry& registry() { return registry_; }
  std::optional<int> capturedOrdinal;

 private:
  // §4.4 "inherit counters": the parent's set, then what the previous sibling has of names the set lacks. Chrome: a
  // name held only outside the current style containment does not count as held.
  const SetNode* inheritSet(Frame& parent) {
    const SetNode* result = parent.set;
    const SetNode* prev = parent.lastChildSet;
    if (!prev || prev == result) return result;
    std::vector<Counter*> additions;
    for (const SetNode* n = prev; n && n != parent.set; n = n->next) {
      ++work_;
      if (n->counter->replaced) continue;
      bool held = false;
      for (const SetNode* m = parent.set; m && !held; m = m->next, ++work_)
        held = !m->counter->replaced && m->counter->name == n->counter->name && m->counter->scope == n->counter->scope;
      if (!held) additions.push_back(n->counter);
    }
    for (auto it = additions.rbegin(); it != additions.rend(); ++it) result = push(result, *it);
    return result;
  }

  const SetNode* push(const SetNode* set, Counter* c) {
    ++work_;
    nodes_.push_back({c, set});
    return &nodes_.back();
  }

  Counter* innermost(const SetNode* set, const AtomicString& name) {
    for (; set; set = set->next, ++work_)
      if (!set->counter->replaced && set->counter->name == name) return set->counter;
    return nullptr;
  }

  // Drops replaced counters; once per element, so a long counter-reset list stays linear in the set's size.
  const SetNode* compact(const SetNode* set) {
    std::vector<Counter*> kept;
    bool any = false;
    for (const SetNode* n = set; n; n = n->next, ++work_) {
      if (n->counter->replaced) any = true;
      else kept.push_back(n->counter);
    }
    if (!any) return set;
    const SetNode* result = nullptr;
    for (auto it = kept.rbegin(); it != kept.rend(); ++it) result = push(result, *it);
    return result;
  }

  // §4.2 "instantiate": replaces the innermost counter of that name if a previous sibling (or the element) made it. No
  // set in use keeps the replaced one: the earlier siblings are finished and the parent's set never had it.
  const SetNode* instantiate(const SetNode* set, const AtomicString& name, int value, const Frame& parent, uint32_t scope) {
    counters_.push_back({name, value, parent.id, scope});
    Counter* created = &counters_.back();
    Counter* old = innermost(set, name);
    if (old && old->parentFrame == parent.id && old->scope == scope) old->replaced = true;
    return push(set, created);
  }

  const SetNode* writable(const SetNode* set, const AtomicString& name, const Frame& parent, uint32_t scope, Counter*& out) {
    out = innermost(set, name);
    if (out && out->scope == scope) return set;
    set = instantiate(set, name, 0, parent, scope);
    out = set->counter;
    return set;
  }

  // §4.5: counter-reset, then counter-increment, then counter-set, each in source order; the implicit list-item work.
  const SetNode* applyDirectives(const SetNode* set, const dom::Element* element, const style::ComputedStyle& s,
                                 const Frame& parent, uint32_t scope) {
    if (work_ > kMaxWork) return set;
    bool explicitReset = false, explicitIncrement = false;
    for (const auto& d : s.counterReset().items) explicitReset |= d.name == listItemName();
    for (const auto& d : s.counterIncrement().items) explicitIncrement |= d.name == listItemName();
    if (element && !explicitReset && isListOwner(*element)) {
      int reset = 0;
      if (element->localName() == kOlName()) {
        const bool reversed = hasAttribute(*element, "reversed");
        if (std::optional<int> start = integerAttribute(*element, "start")) reset = clampedAdd(*start, reversed ? 1 : -1);
        else reset = reversed ? 1 : 0;  // Chrome: a reversed list's item count is not known at attach time
      }
      set = instantiate(set, listItemName(), reset, parent, scope);
    }
    for (const auto& d : s.counterReset().items) {
      if (work_ > kMaxWork) return set;
      set = instantiate(set, d.name, d.value, parent, scope);
    }
    if (element && !explicitIncrement && isHTML(*element, kLiName()) && styleIsListItem(s)) {
      Counter* c = nullptr;
      set = writable(set, listItemName(), parent, scope, c);
      c->value = clampedAdd(c->value, listStep());
    }
    for (const auto& d : s.counterIncrement().items) {
      Counter* c = nullptr;
      set = writable(set, d.name, parent, scope, c);
      c->value = clampedAdd(c->value, d.value);
      ++work_;
    }
    for (const auto& d : s.counterSet().items) {
      Counter* c = nullptr;
      set = writable(set, d.name, parent, scope, c);
      c->value = d.value;
      ++work_;
    }
    return compact(set);
  }

  // Marker ordinals (Blink ListItemOrdinal). The enclosing list is the nearest ol, ul, menu or dir, else the parent.
  struct ListState {
    dom::Node* owner = nullptr;
    bool hasValue = false, reversed = false;
    int value = 0;
    int start = 1;
  };

  ListState& listFor(dom::Node* owner) {
    auto [it, inserted] = lists_.try_emplace(owner);
    ListState& state = it->second;
    if (!inserted) return state;
    state.owner = owner;
    if (owner && owner->isElementNode()) {
      const auto& e = static_cast<const dom::Element&>(*owner);
      if (isHTML(e, kOlName())) {
        state.reversed = hasAttribute(e, "reversed");
        if (std::optional<int> start = integerAttribute(e, "start")) state.start = *start;
        else if (state.reversed) state.start = countItems(e);
      }
    }
    return state;
  }

  // The items of a list: rendered list items that are not inside a nested list (Blink ListItemOrdinal::ItemCount).
  int countItems(const dom::Element& list) {
    int count = 0;
    for (dom::Node* n = dom::FlatTreeTraversal::firstChild(list); n;) {
      bool descend = true;
      if (n->isElementNode()) {
        const auto& e = static_cast<const dom::Element&>(*n);
        const auto& s = e.computedStyle();
        if (!s || s->isDisplayNone() || isListOwner(e)) descend = false;
        else if (styleIsListItem(*s) && e.layoutObject()) ++count;
      }
      ++work_;
      n = descend ? dom::FlatTreeTraversal::next(*n, &list) : dom::FlatTreeTraversal::nextSkippingChildren(*n, &list);
    }
    return count;
  }

  dom::Node* enclosingList(const dom::Node& item) {
    return listOwners_.empty() ? dom::FlatTreeTraversal::parent(item) : listOwners_.back();
  }

  int listStep() {
    if (listOwners_.empty()) return 1;
    const dom::Node* owner = listOwners_.back();
    return owner->isElementNode() && isHTML(static_cast<const dom::Element&>(*owner), kOlName()) &&
                   hasAttribute(static_cast<const dom::Element&>(*owner), "reversed") ? -1 : 1;
  }

  int nextOrdinal(const dom::Element* element, const dom::Node& node, const style::ComputedStyle& s) {
    ListState& list = listFor(enclosingList(node));
    const int step = list.reversed ? -1 : 1;
    int value;
    std::optional<int> explicitValue;
    if (element && isHTML(*element, kLiName())) explicitValue = integerAttribute(*element, "value");
    const style::CounterDirective* set = s.counterSet().find(listItemName());
    const style::CounterDirective* increment = s.counterIncrement().find(listItemName());
    if (explicitValue) {
      value = *explicitValue;
    } else if (set) {
      value = set->value;
    } else {
      const int base = list.hasValue ? list.value : clampedAdd(list.start, -step);
      value = clampedAdd(base, increment ? increment->value : step);
    }
    list.hasValue = true;
    list.value = value;
    return value;
  }

  // CSS Lists 3 §4.6: `counter()` reads the innermost counter, 0 without one; Chrome does not instantiate on a read.
  String counterValueText(const SetNode* set, const AtomicString& name, const style::ListStyleType& type) {
    Counter* c = innermost(set, name);
    return valueText(c ? c->value : 0, type);
  }

  String countersValueText(const SetNode* set, const AtomicString& name, const String& separator,
                           const style::ListStyleType& type) {
    std::vector<int> values;  // innermost first
    for (const SetNode* n = set; n; n = n->next)
      if (!n->counter->replaced && n->counter->name == name) values.push_back(n->counter->value);
    if (values.empty()) values.push_back(0);
    StringBuilder sb;
    for (size_t i = values.size(); i-- > 0;) {
      sb.append(valueText(values[i], type).view());
      if (i) sb.append(separator.view());
    }
    return sb.toString();
  }

  String valueText(int value, const style::ListStyleType& type) {
    switch (type.kind) {
      case style::ListStyleType::Kind::None: return String();
      case style::ListStyleType::Kind::String: return type.string;
      default: return registry_.find(type).representation(value, registry_);
    }
  }

  const AtomicString& localeOf(const LayoutObject& object) {
    const dom::Node* n = object.node();
    if (!n) n = currentElement_;
    if (n == localeFor_) return locale_;
    localeFor_ = n;
    const auto* e = n && n->isElementNode() ? static_cast<const dom::Element*>(n) : nullptr;
    // Chrome: a <q> or <blockquote> quotes in the language around it, whatever its own lang says; any other element in
    // its own (tests/probes/layout-tree/behaviours-4.html).
    static const AtomicString kQ("q"), kBlockquote("blockquote");
    if (e && (isHTML(*e, kQ) || isHTML(*e, kBlockquote))) e = dom::FlatTreeTraversal::parentElement(*e);
    locale_ = e ? e->computeInheritedLanguage() : AtomicString();
    return locale_;
  }

  // CSS Content 3 §3.2. A close-quote at depth 0 shows nothing and changes nothing (Chrome).
  void updateGeneratedText(LayoutText& text, const SetNode* set) {
    const style::ContentItem* item = text.contentItem();
    if (!item) return;
    using K = style::ContentItem::Kind;
    switch (item->kind) {
      case K::Counter: {
        style::ListStyleType type = item->hasCounterStyle ? item->counterStyle : style::ListStyleType::counterStyle("decimal");
        text.setText(counterValueText(set, item->counterName, type), false);
        break;
      }
      case K::Counters: {
        style::ListStyleType type = item->hasCounterStyle ? item->counterStyle : style::ListStyleType::counterStyle("decimal");
        text.setText(countersValueText(set, item->counterName, item->text, type), false);
        break;
      }
      case K::OpenQuote:
        text.setText(quoteTextFor(text.style(), localeOf(text), size_t(quoteDepth_), true), false);
        ++quoteDepth_;
        break;
      case K::CloseQuote:
        if (quoteDepth_ > 0) {
          --quoteDepth_;
          text.setText(quoteTextFor(text.style(), localeOf(text), size_t(quoteDepth_), false), false);
        } else {
          text.setText(String(), false);
        }
        break;
      case K::NoOpenQuote: ++quoteDepth_; break;
      case K::NoCloseQuote:
        if (quoteDepth_ > 0) --quoteDepth_;
        break;
      default: break;
    }
  }

  // A generated box: its own counter properties (it is a child of the element), its marker number when it is a list
  // item, then its generated text in order; nested generated boxes the same way.
  void visitGeneratedBox(LayoutObject& box, Frame& parent) {
    const style::ComputedStyle& s = box.style();
    const bool isMarker = box.pseudoKey().id == dom::PseudoId::Marker;
    const SetNode* set = inheritSet(parent);
    // ::marker takes only the properties of CSS Lists 3 §3.2: counters are not among them.
    if (!isMarker) set = applyDirectives(set, nullptr, s, parent, parent.scope);
    if (target == &box && onTarget) {
      capturedSet_ = set;
      onTarget(*this);
    }
    parent.lastChildSet = set;
    Frame inner;
    inner.id = ++frameIds_;
    inner.set = set;
    inner.scope = parent.scope;
    if (isMarker) updateMarkerText(box);
    // A generated list item is not among the items of any list (Blink's ordinal walk visits elements): it shows 1.
    if (!isMarker && styleIsListItem(s)) currentOrdinal_ = 1;
    for (LayoutObject* o = box.firstChild(); o; o = o->nextSibling()) visitGeneratedChild(*o, inner);
  }

  void visitGeneratedChild(LayoutObject& o, Frame& frame) {
    if (o.isText()) {
      updateGeneratedText(static_cast<LayoutText&>(o), frame.lastChildSet ? frame.lastChildSet : frame.set);
    } else if (o.isPseudoElement()) {
      visitGeneratedBox(o, frame);
    } else if (o.isAnonymousBox()) {  // the fixups and anonymous flex items may have wrapped the text
      for (LayoutObject* c = o.firstChild(); c; c = c->nextSibling()) visitGeneratedChild(*c, frame);
    }
  }

  void updateMarkerText(LayoutObject& marker) {
    const style::ComputedStyle& s = marker.style();
    if (!s.contentData().isNormal()) return;
    String text = markerTextForListStyle(s.listStyleType(), currentOrdinal_, registry_);
    if (marker.isListMarker()) static_cast<LayoutListMarker&>(marker).setMarkerText(text);
    for (LayoutObject* o = marker.firstChild(); o; o = o->nextSibling()) {
      if (o->isText() && !static_cast<LayoutText*>(o)->contentItem()) static_cast<LayoutText*>(o)->setText(text, false);
    }
  }

  void enterElement(dom::Element& element) {
    if (work_ > kMaxWork) return;
    ++work_;
    const auto& s = element.computedStyle();
    if (!s || s->isDisplayNone()) return;
    LayoutObject* object = element.layoutObject();
    if (!object && !s->isDisplayContents()) return;  // no box: no counters, nothing generated (CSS Lists 3 §4.5)
    Frame& parent = frames_.back();
    currentElement_ = &element;
    const SetNode* set = inheritSet(parent);
    // Chrome 156: display: contents applies no counter properties.
    if (object) set = applyDirectives(set, &element, *s, parent, parent.scope);
    parent.lastChildSet = set;

    Frame frame;
    frame.node = &element;
    frame.id = ++frameIds_;
    frame.set = set;
    frame.scope = parent.scope;
    if (object && style::containFlags(*s).style) {
      frame.scope = ++scopeIds_;
      frame.savedQuoteDepth = quoteDepth_;
    }
    const bool item = object && styleIsListItem(*s);
    if (item) currentOrdinal_ = nextOrdinal(&element, element, *s);
    if (target == object && object && onTarget) {
      capturedSet_ = set;
      if (item) capturedOrdinal = currentOrdinal_;
      onTarget(*this);
    }
    if (isListOwner(element)) listOwners_.push_back(&element);
    // Generated boxes: in front of the children unless they follow them.
    std::vector<LayoutObject*> leading;
    element.forEachPseudoElementData([&](const dom::PseudoKey& key, const auto&, LayoutObject* o) {
      if (!o || key.parent || o->isText()) return;
      switch (key.id) {
        case dom::PseudoId::FirstLetter: case dom::PseudoId::Backdrop: break;
        case dom::PseudoId::After: frame.trailing.push_back(o); break;
        case dom::PseudoId::Marker: leading.insert(leading.begin(), o); break;
        default: leading.push_back(o); break;
      }
    });
    for (LayoutObject* o : leading) visitGeneratedBox(*o, frame);
    if (object && !object->canHaveChildren()) {
      finishFrame(frame);
      return;
    }
    frame.nextChild = dom::FlatTreeTraversal::firstChild(element);
    frames_.push_back(std::move(frame));
  }

  void finishFrame(Frame& frame) {
    currentElement_ = frame.node && frame.node->isElementNode() ? static_cast<dom::Element*>(frame.node) : nullptr;
    for (LayoutObject* o : frame.trailing) visitGeneratedBox(*o, frame);
    if (frame.savedQuoteDepth >= 0) quoteDepth_ = frame.savedQuoteDepth;
    if (!listOwners_.empty() && listOwners_.back() == frame.node) listOwners_.pop_back();
  }

  void leaveFrame() {
    finishFrame(frames_.back());
    frames_.pop_back();
  }

  LayoutView& view_;
  CounterStyleRegistry registry_;
  std::vector<Frame> frames_;
  std::deque<Counter> counters_;
  std::deque<SetNode> nodes_;
  std::unordered_map<dom::Node*, ListState> lists_;
  std::vector<dom::Node*> listOwners_;  // the open ol, ul, menu and dir elements
  const dom::Node* localeFor_ = nullptr;
  const dom::Node* currentElement_ = nullptr;
  AtomicString locale_;
  const SetNode* capturedSet_ = nullptr;
  uint64_t frameIds_ = 0, work_ = 0;
  uint32_t scopeIds_ = 0;
  int quoteDepth_ = 0;
  int currentOrdinal_ = 1;
};

}  // namespace

void CounterTree::update(LayoutView& view) {
  if (!view.hasCounterUsers()) return;
  Walker(view).run();
}

String counterText(const LayoutObject& object, const AtomicString& name, const AtomicString& styleName, const String& separator) {
  LayoutView& view = object.view();
  Walker walker(view);
  String result;
  walker.target = &object;
  walker.onTarget = [&](Walker& w) {
    style::ListStyleType type = style::ListStyleType::counterStyle(styleName.isEmpty() ? AtomicString("decimal") : styleName);
    result = separator.isNull() ? w.counterString(name, type) : w.countersString(name, separator, type);
  };
  walker.run();
  return result;
}

String markerTextFor(const LayoutObject& listItem) {
  // The marker box holds what is shown (`content`, or the text CounterTree wrote); without one, the number it would show.
  for (const LayoutObject* c = listItem.firstChild(); c; c = c->nextSibling()) {
    if (!c->isPseudoElement() || c->pseudoKey().id != dom::PseudoId::Marker) continue;
    StringBuilder sb;
    for (const LayoutObject* o = c->firstChild(); o; o = o->nextInPreOrder(c))
      if (o->isText()) sb.append(static_cast<const LayoutText*>(o)->text().view());
    return sb.toString();
  }
  LayoutView& view = listItem.view();
  Walker walker(view);
  String result;
  walker.target = &listItem;
  walker.onTarget = [&](Walker& w) {
    if (!w.capturedOrdinal) return;
    result = markerTextForListStyle(listItem.style().listStyleType(), *w.capturedOrdinal, w.registry());
  };
  walker.run();
  return result;
}

String contentAltText(const LayoutObject& box) {
  StringBuilder sb;
  using K = style::ContentItem::Kind;
  for (const style::ContentItem& item : box.style().contentData().altItems) {
    const AtomicString styleName = item.hasCounterStyle && item.counterStyle.kind == style::ListStyleType::Kind::CounterStyle
                                       ? item.counterStyle.name : AtomicString("decimal");
    if (item.kind == K::Text) sb.append(item.text.view());
    else if (item.kind == K::Counter) sb.append(counterText(box, item.counterName, styleName).view());
    else if (item.kind == K::Counters) sb.append(counterText(box, item.counterName, styleName, item.text).view());
  }
  return sb.toString();
}

namespace {

// Chrome's quote table (blink::QuotesData, probed for every language CLDR lists; a language not listed uses the default).
// Lookup: the lowercased locale, then without its region.
struct LanguageQuotes {
  const char* languages;  // space-separated, lowercase
  const char16_t* quotes[4];
};
const LanguageQuotes kLanguageQuotes[] = {
    {"am fa fr-ch", {u"«", u"»", u"‹", u"›"}},
    {"ar ur", {u"”", u"“", u"’", u"‘"}},
    {"bg lt", {u"„", u"“", u"„", u"“"}},
    {"ca el it pt-pt", {u"«", u"»", u"“", u"”"}},
    {"cs de de-ch et hr sk sl de-at", {u"„", u"“", u"‚", u"‘"}},
    {"fi he sv", {u"”", u"”", u"’", u"’"}},
    {"fr", {u"«", u"»", u"«", u"»"}},
    {"hu", {u"„", u"”", u"»", u"«"}},
    {"ja zh-hant", {u"「", u"」", u"『", u"』"}},
    {"nb nn", {u"«", u"»", u"‘", u"’"}},
    {"nl", {u"‘", u"’", u"‘", u"’"}},
    {"pl ro", {u"„", u"”", u"«", u"»"}},
    {"ru uk", {u"«", u"»", u"„", u"“"}},
    {"sr", {u"„", u"”", u"’", u"’"}},
};

const LanguageQuotes* quotesForLanguage(std::string lang) {
  for (char& c : lang) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (c == '_') c = '-';
  }
  while (!lang.empty()) {
    for (const LanguageQuotes& q : kLanguageQuotes) {
      std::string_view list(q.languages);
      for (size_t i = 0; i < list.size();) {
        size_t end = list.find(' ', i);
        if (end == std::string_view::npos) end = list.size();
        if (list.substr(i, end - i) == lang) return &q;
        i = end + 1;
      }
    }
    const size_t dash = lang.rfind('-');
    if (dash == std::string::npos) return nullptr;
    lang.resize(dash);
  }
  return nullptr;
}

}  // namespace

String quoteTextFor(const style::ComputedStyle& s, const AtomicString& locale, size_t depth, bool open) {
  const style::QuotesData& quotes = s.quotes();
  if (quotes.mode == style::QuotesData::Mode::Auto && !locale.isEmpty()) {
    if (const LanguageQuotes* q = quotesForLanguage(locale.string().toUtf8()))
      return String(q->quotes[(depth ? 2 : 0) + (open ? 0 : 1)]);
  }
  return open ? quotes.open(depth) : quotes.close(depth);
}

}  // namespace web::layout
