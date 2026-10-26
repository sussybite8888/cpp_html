// Shadow DOM tests: hand-ported WPT files (assertions the C++ API can
// express; IDL presence/TypeError checks belong to bindings-dom).
// Upstream: https://github.com/web-platform-tests/wpt at commit
// 02f5da61b96a03debc12e3c6d37614ac504fd2d2:
//   shadow-dom/Element-interface-attachShadow.html
//   shadow-dom/ShadowRoot-interface.html
//   shadow-dom/Slottable-mixin.html
//   shadow-dom/HTMLSlotElement-interface.html
//   shadow-dom/slotchange.html
//   shadow-dom/slots-fallback.html
//   shadow-dom/imperative-slot-api.html
//   shadow-dom/event-composed-path.html (+ resources/event-path-test-helpers.js)
//   shadow-dom/Extensions-to-Event-Interface.html
//   shadow-dom/event-with-related-target.html
//   shadow-dom/Document-prototype-adoptNode.html, shadow-dom/Document-prototype-importNode.html
//   shadow-dom/getElementById-dynamic-001.html
#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {
IgnoredExceptionState ignored;
RefPtr<Element> make(Document& doc, const char* tag) { return doc.createElement(AtomicString(tag), ignored); }
RefPtr<ShadowRoot> attach(Element& host, ShadowRootMode mode = ShadowRootMode::Open, SlotAssignmentMode slots = SlotAssignmentMode::Named) {
  ShadowRootInit init;
  init.mode = mode;
  init.slotAssignment = slots;
  return host.attachShadow(init, ignored);
}
bool sameNodes(const std::vector<Node*>& a, std::initializer_list<Node*> b) { return a == std::vector<Node*>(b); }

// A labelled tree as in resources/event-path-test-helpers.js: "name" for a
// div, "name-S" for a slot, "sr:open"/"sr:closed" children become the shadow
// root of their parent.
struct Tree {
  RefPtr<Document> doc = Document::createHTML();
  std::map<std::string, RefPtr<Node>> nodes;
  std::map<const EventTarget*, std::string> labels;
  struct Spec {
    std::string name;
    std::vector<Spec> children;
  };
  // The tree is detached, as createTestTree() builds it.
  Node& build(Node* parent, const Spec& spec) {
    RefPtr<Node> node;
    size_t colon = spec.name.find(':');
    if (colon != std::string::npos) {
      node = attach(static_cast<Element&>(*parent), spec.name.substr(colon + 1) == "closed" ? ShadowRootMode::Closed : ShadowRootMode::Open);
      label(spec.name.substr(0, colon), node);
    } else {
      node = make(*doc, spec.name.rfind("slot", 0) == 0 ? "slot" : "div");
      label(spec.name, node);
      if (parent) parent->appendChildInternal(node);
    }
    for (const Spec& c : spec.children) build(node.get(), c);
    return *node;
  }
  void label(const std::string& name, RefPtr<Node> n) {
    nodes[name] = n;
    labels[n.get()] = name;
  }
  Node& operator[](const std::string& name) { return *nodes.at(name); }
  std::string name(const EventTarget* t) const {
    auto it = labels.find(t);
    return t ? (it == labels.end() ? "?" : it->second) : "null";
  }
  // dispatchEventWithLog: one row per listener call: currentTarget, target,
  // relatedTarget and the composed path.
  std::vector<std::string> dispatch(const std::string& target, Event& event) {
    std::vector<std::string> rows;
    std::vector<Node*> attached;
    for (auto& [key, start] : nodes)
      for (Node* n = start.get(); n; n = n->parentNode()) {
        if (std::find(attached.begin(), attached.end(), n) != attached.end() || !labels.count(n)) continue;
        attached.push_back(n);
        n->addEventListener(event.type(), makeRef<NativeEventListener>([this, &rows](Event& e) {
                              std::string path;
                              for (EventTarget* t : e.composedPath()) path += (path.empty() ? "" : ",") + name(t);
                              rows.push_back(name(e.currentTarget()) + " " + name(e.target()) + " " + name(e.relatedTarget()) + " [" + path + "]");
                            }));
      }
    (*this)[target].dispatchEvent(event);
    return rows;
  }
};

// An event with a relatedTarget (as MouseEvent/FocusEvent store it).
class RelatedEvent final : public Event {
 public:
  RelatedEvent(const AtomicString& type, EventTarget* related) : Event(type, EventInit{true, false, true}), related_(related) {}
  EventTarget* relatedTarget() const override { return related_.get(); }
  void setRelatedTarget(EventTarget* t) override { related_ = t; }

 private:
  RefPtr<EventTarget> related_;
};
}  // namespace

TEST(WptShadow, ElementInterfaceAttachShadow) {
  RefPtr<Document> doc = Document::createHTML();
  for (ShadowRootMode first : {ShadowRootMode::Open, ShadowRootMode::Closed})
    for (ShadowRootMode second : {ShadowRootMode::Open, ShadowRootMode::Closed}) {
      RefPtr<Element> div = make(*doc, "div");
      EXPECT_TRUE(attach(*div, first) != nullptr);
      ExceptionState es;
      ShadowRootInit init;
      init.mode = second;
      EXPECT_TRUE(div->attachShadow(init, es) == nullptr);
      EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError);
    }
  // HTML5_SHADOW_ALLOWED_ELEMENTS and a sample of the disallowed ones.
  for (const char* ok : {"article", "aside", "blockquote", "body", "div", "footer", "h1", "h2", "h3", "h4", "h5", "h6", "header", "main", "nav",
                         "p", "section", "span", "my-element"})
    EXPECT_TRUE(attach(*make(*doc, ok)) != nullptr) << ok;
  for (const char* bad : {"a", "abbr", "address", "button", "img", "input", "li", "td", "video", "form", "details", "search", "slot", "template"}) {
    ExceptionState es;
    EXPECT_TRUE(make(*doc, bad)->attachShadow(ShadowRootInit{}, es) == nullptr) << bad;
    EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError) << bad;
  }
  // Mode and shadowRoot visibility.
  RefPtr<Element> open = make(*doc, "div"), closed = make(*doc, "div");
  RefPtr<ShadowRoot> openRoot = attach(*open), closedRoot = attach(*closed, ShadowRootMode::Closed);
  EXPECT_TRUE(open->shadowRoot() == openRoot.get());
  EXPECT_TRUE(closed->shadowRoot() == nullptr);
  EXPECT_TRUE(closed->authorShadowRoot() == closedRoot.get());
  // A declarative shadow root is reused (emptied) by attachShadow with the same mode.
  RefPtr<Element> host = make(*doc, "div");
  ShadowRoot* declarative = host->attachShadowRoot(ShadowRootInit{}, true, ignored);
  declarative->appendChild(make(*doc, "span"), ignored);
  EXPECT_TRUE(host->attachShadow(ShadowRootInit{}, ignored).get() == declarative);
  EXPECT_FALSE(declarative->hasChildNodes());
  EXPECT_FALSE(declarative->isDeclarative());
  ExceptionState es;
  host->attachShadow(ShadowRootInit{}, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError);
}

TEST(WptShadow, ShadowRootInterface) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> host = make(*doc, "div");
  ShadowRootInit init;
  init.delegatesFocus = true;
  init.clonable = true;
  init.serializable = true;
  RefPtr<ShadowRoot> root = host->attachShadow(init, ignored);
  EXPECT_TRUE(&root->host() == host.get());
  EXPECT_TRUE(root->mode() == ShadowRootMode::Open);
  EXPECT_TRUE(root->delegatesFocus());
  EXPECT_TRUE(root->clonable());
  EXPECT_TRUE(root->serializable());
  EXPECT_TRUE(root->slotAssignment() == SlotAssignmentMode::Named);
  EXPECT_TRUE(root->isDocumentFragment() && root->isShadowRoot());
  EXPECT_TRUE(root->parentNode() == nullptr);
  EXPECT_TRUE(root->ownerDocument() == doc.get());
  // getElementById on a shadow root (connected or not).
  RefPtr<Element> inner = make(*doc, "span");
  inner->setId(AtomicString("x"));
  root->appendChild(inner, ignored);
  EXPECT_TRUE(root->getElementById(AtomicString("x")) == inner.get());
  EXPECT_TRUE(doc->getElementById(AtomicString("x")) == nullptr);
  // cloneNode on a shadow root throws NotSupportedError; a clonable root is
  // copied with its host.
  ExceptionState es;
  EXPECT_TRUE(root->cloneNode(true, es) == nullptr);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError);
  RefPtr<Node> copy = host->cloneNode(false);
  ShadowRoot* copiedRoot = static_cast<Element&>(*copy).authorShadowRoot();
  ASSERT_TRUE(copiedRoot != nullptr);
  EXPECT_TRUE(copiedRoot->firstChild() && copiedRoot->firstChild()->isEqualNode(inner.get()));
  EXPECT_TRUE(copiedRoot->delegatesFocus() && copiedRoot->clonable());
  RefPtr<Element> plainHost = make(*doc, "div");
  attach(*plainHost);
  EXPECT_TRUE(static_cast<Element&>(*plainHost->cloneNode(true)).authorShadowRoot() == nullptr);
  // ShadowRoot.activeElement / Document.activeElement retarget the focused element.
  RefPtr<Element> html = make(*doc, "html"), body = make(*doc, "body");
  doc->appendChild(html, ignored);
  html->appendChild(body, ignored);
  body->appendChild(host, ignored);
  doc->setFocusedElement(inner);
  EXPECT_TRUE(root->activeElement() == inner.get());
  EXPECT_TRUE(doc->activeElement() == host.get());
  doc->setFocusedElement(nullptr);
  EXPECT_TRUE(root->activeElement() == nullptr);
  EXPECT_TRUE(doc->activeElement() == body.get());
}

TEST(WptShadow, SlottableMixin) {
  RefPtr<Document> doc = Document::createHTML();
  EXPECT_TRUE(make(*doc, "div")->assignedSlot() == nullptr);
  {
    RefPtr<Element> host = make(*doc, "div");
    RefPtr<ShadowRoot> root = attach(*host);
    RefPtr<Element> child = make(*doc, "b");
    host->appendChild(child, ignored);
    EXPECT_TRUE(child->assignedSlot() == nullptr);
    RefPtr<Text> text = doc->createTextNode("");
    host->appendChild(text, ignored);
    RefPtr<Element> slot = make(*doc, "slot");
    slot->setAttribute(AtomicString("name"), AtomicString("foo"), ignored);
    root->appendChild(slot, ignored);
    EXPECT_TRUE(child->assignedSlot() == nullptr);
    EXPECT_TRUE(text->assignedSlot() == nullptr);
  }
  {
    RefPtr<Element> host = make(*doc, "div");
    RefPtr<Element> child = make(*doc, "b");
    RefPtr<Text> text = doc->createTextNode("");
    host->appendChild(child, ignored);
    host->appendChild(text, ignored);
    RefPtr<ShadowRoot> root = attach(*host);
    RefPtr<Element> slot = make(*doc, "slot");
    root->appendChild(slot, ignored);
    EXPECT_TRUE(child->assignedSlot() == slot.get());
    EXPECT_TRUE(text->assignedSlot() == slot.get());
    slot->setAttribute(AtomicString("name"), AtomicString("foo"), ignored);
    EXPECT_TRUE(child->assignedSlot() == nullptr);
    EXPECT_TRUE(text->assignedSlot() == nullptr);
    child->setSlot("foo");
    EXPECT_TRUE(child->assignedSlot() == slot.get());
    slot->removeAttribute(AtomicString("name"));
    EXPECT_TRUE(text->assignedSlot() == slot.get());
  }
  {
    RefPtr<Element> host = make(*doc, "div");
    RefPtr<Element> child = make(*doc, "b");
    host->appendChild(child, ignored);
    RefPtr<ShadowRoot> root = attach(*host, ShadowRootMode::Closed);
    RefPtr<Element> slot = make(*doc, "slot");
    root->appendChild(slot, ignored);
    EXPECT_TRUE(child->assignedSlot() == nullptr);  // closed tree
    EXPECT_TRUE(child->assignedSlotInternal() == slot.get());
  }
}

TEST(WptShadow, HTMLSlotElementInterface) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> body = make(*doc, "body");
  doc->appendChild(body, ignored);
  for (bool flatten : {false, true}) {
    RefPtr<Element> outside = make(*doc, "slot");
    EXPECT_TRUE(outside->isSlotElement());
    EXPECT_TRUE(outside->assignedNodes(flatten).empty());
    body->appendChild(outside, ignored);
    EXPECT_TRUE(outside->assignedNodes(flatten).empty());  // a slot in a document tree
    RefPtr<Element> host = make(*doc, "div");
    RefPtr<Element> child = make(*doc, "p");
    RefPtr<ShadowRoot> root = attach(*host);
    RefPtr<Element> slot = make(*doc, "slot");
    root->appendChild(slot, ignored);
    EXPECT_TRUE(slot->assignedNodes(flatten).empty());
    host->appendChild(child, ignored);
    EXPECT_TRUE(sameNodes(slot->assignedNodes(flatten), {child.get()}));
    child->setAttribute(AtomicString("slot"), AtomicString("foo"), ignored);
    EXPECT_TRUE(slot->assignedNodes(flatten).empty());
    child->setAttribute(AtomicString("slot"), AtomicString(""), ignored);
    EXPECT_TRUE(sameNodes(slot->assignedNodes(flatten), {child.get()}));
    slot->setAttribute(AtomicString("name"), AtomicString("bar"), ignored);
    EXPECT_TRUE(slot->assignedNodes(flatten).empty());
    slot->setAttribute(AtomicString("name"), AtomicString(""), ignored);
    EXPECT_TRUE(sameNodes(slot->assignedNodes(flatten), {child.get()}));
    // Mutating slotted contents: insertion order follows the host's children.
    RefPtr<Element> b = make(*doc, "b");
    host->insertBefore(b, child.get(), ignored);
    EXPECT_TRUE(sameNodes(slot->assignedNodes(flatten), {b.get(), child.get()}));
    child->remove();
    EXPECT_TRUE(sameNodes(slot->assignedNodes(flatten), {b.get()}));
    EXPECT_TRUE(child->assignedSlotInternal() == nullptr);
  }
  // Nested slots: flatten replaces an inner slot with its assigned nodes.
  RefPtr<Element> outerHost = make(*doc, "div"), innerHost = make(*doc, "div"), p = make(*doc, "p");
  RefPtr<ShadowRoot> outerRoot = attach(*outerHost);
  RefPtr<Element> outerSlot = make(*doc, "slot");
  innerHost->appendChild(outerSlot, ignored);
  outerRoot->appendChild(innerHost, ignored);
  RefPtr<ShadowRoot> innerRoot = attach(*innerHost);
  RefPtr<Element> innerSlot = make(*doc, "slot");
  innerRoot->appendChild(innerSlot, ignored);
  outerHost->appendChild(p, ignored);
  EXPECT_TRUE(sameNodes(innerSlot->assignedNodes(false), {outerSlot.get()}));
  EXPECT_TRUE(sameNodes(innerSlot->assignedNodes(true), {p.get()}));
  EXPECT_EQ(innerSlot->assignedElements(true).size(), 1u);
}

TEST(WptShadow, Slotchange) {
  RefPtr<Document> doc = Document::createHTML();
  EventLoop& loop = doc->eventLoop();
  RefPtr<Element> host = make(*doc, "div"), c1 = make(*doc, "div");
  c1->setSlot("slot1");
  host->appendChild(c1, ignored);
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> s1 = make(*doc, "slot");
  s1->setAttribute(AtomicString("name"), AtomicString("slot1"), ignored);
  root->appendChild(s1, ignored);
  loop.performMicrotaskCheckpoint();
  std::vector<std::vector<Node*>> seen;
  bool bubbledToRoot = false;
  s1->addEventListener(AtomicString("slotchange"), makeRef<NativeEventListener>([&](Event& e) {
                         seen.push_back(s1->assignedNodes(false));
                         EXPECT_TRUE(e.bubbles());
                         EXPECT_FALSE(e.composed());
                       }));
  root->addEventListener(AtomicString("slotchange"), makeRef<NativeEventListener>([&](Event&) { bubbledToRoot = true; }));
  RefPtr<Element> d1 = make(*doc, "div");
  d1->setSlot("slot1");
  host->appendChild(d1, ignored);  // append a child to a host
  EXPECT_TRUE(seen.empty());       // fires in a microtask
  loop.performMicrotaskCheckpoint();
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_TRUE(seen[0] == std::vector<Node*>({c1.get(), d1.get()}));
  EXPECT_TRUE(bubbledToRoot);
  c1->remove();  // remove a child from a host
  d1->setSlot("slot-none");  // un-assign: one event for both changes
  loop.performMicrotaskCheckpoint();
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_TRUE(seen[1].empty());
  d1->setSlot("slot1");
  loop.performMicrotaskCheckpoint();
  EXPECT_EQ(seen.size(), 3u);
  s1->setAttribute(AtomicString("name"), AtomicString("slot-none"), ignored);  // rename the slot
  loop.performMicrotaskCheckpoint();
  ASSERT_EQ(seen.size(), 4u);
  EXPECT_TRUE(seen[3].empty());
  d1->setSlot("slot-other");  // no assignment change, no event
  loop.performMicrotaskCheckpoint();
  EXPECT_EQ(seen.size(), 4u);
  // MutationObserver callbacks run before slotchange (behaviors.chrome.json "slotchangeOrder").
  std::vector<std::string> order;
  struct Cb : MutationCallback {
    std::vector<std::string>* order;
    void call(const std::vector<RefPtr<MutationRecord>>&, MutationObserver&) override { order->push_back("mo"); }
  };
  auto cb = makeRef<Cb>();
  cb->order = &order;
  auto mo = makeRef<MutationObserver>(cb);
  MutationObserverInit init;
  init.childList = true;
  mo->observe(*host, init, ignored);
  s1->addEventListener(AtomicString("slotchange"), makeRef<NativeEventListener>([&](Event&) { order.push_back("slotchange"); }));
  s1->removeAttribute(AtomicString("name"));
  host->appendChild(make(*doc, "span"), ignored);
  loop.performMicrotaskCheckpoint();
  EXPECT_TRUE(order == std::vector<std::string>({"mo", "slotchange"}));
}

TEST(WptShadow, SlotsFallback) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> host = make(*doc, "div");
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> s1 = make(*doc, "slot");
  RefPtr<Element> f1 = make(*doc, "div");
  s1->setAttribute(AtomicString("name"), AtomicString("slot1"), ignored);
  s1->appendChild(f1, ignored);
  root->appendChild(s1, ignored);
  // Fallback content is not assigned, but flattening returns it.
  EXPECT_TRUE(s1->assignedNodes(false).empty());
  EXPECT_TRUE(sameNodes(s1->assignedNodes(true), {f1.get()}));
  EXPECT_TRUE(f1->assignedSlot() == nullptr);
  EXPECT_TRUE(FlatTreeTraversal::parent(*f1) == s1.get());
  RefPtr<Element> c1 = make(*doc, "div");
  c1->setSlot("slot1");
  host->appendChild(c1, ignored);
  EXPECT_TRUE(sameNodes(s1->assignedNodes(true), {c1.get()}));
  EXPECT_TRUE(FlatTreeTraversal::parent(*f1) == nullptr);  // fallback is out of the flat tree
  EXPECT_TRUE(FlatTreeTraversal::firstChild(*s1) == c1.get());
  // Fallback that is itself a slot is flattened.
  RefPtr<Element> s2 = make(*doc, "slot");
  RefPtr<Element> f2 = make(*doc, "div");
  RefPtr<Element> s3 = make(*doc, "slot");
  s3->setAttribute(AtomicString("name"), AtomicString("slot3"), ignored);
  s3->appendChild(f2, ignored);
  s2->setAttribute(AtomicString("name"), AtomicString("slot2"), ignored);
  s2->appendChild(s3, ignored);
  root->appendChild(s2, ignored);
  EXPECT_TRUE(sameNodes(s2->assignedNodes(true), {f2.get()}));
  c1->setSlot("slot3");
  EXPECT_TRUE(sameNodes(s2->assignedNodes(true), {c1.get()}));
  EXPECT_TRUE(sameNodes(s1->assignedNodes(true), {f1.get()}));
  // slots-fallback-in-document: a slot in a document tree has no flattened nodes.
  RefPtr<Element> docSlot = make(*doc, "slot");
  docSlot->appendChild(make(*doc, "div"), ignored);
  EXPECT_TRUE(docSlot->assignedNodes(true).empty());
}

TEST(WptShadow, ImperativeSlotApi) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> html = make(*doc, "html");
  doc->appendChild(html, ignored);
  auto setup = [&](std::map<std::string, RefPtr<Element>>& t) {
    for (const char* n : {"host", "c1", "c2", "c3", "c4", "nested", "ns1", "host4", "s1", "s2", "s3", "s4"}) t[n] = make(*doc, n[0] == 's' ? "slot" : "div");
    html->appendChild(t["host"], ignored);
    html->appendChild(t["c4"], ignored);
    html->appendChild(t["host4"], ignored);
    RefPtr<ShadowRoot> r = attach(*t["host"], ShadowRootMode::Open, SlotAssignmentMode::Manual);
    for (const char* s : {"s1", "s2", "s3"}) r->appendChild(t[s], ignored);
    for (const char* c : {"c1", "c2", "c3", "nested"}) t["host"]->appendChild(t[c], ignored);
    t["nested"]->appendChild(t["ns1"], ignored);
    t["s4"]->setAttribute(AtomicString("name"), AtomicString("s4"), ignored);
    attach(*t["host4"], ShadowRootMode::Open, SlotAssignmentMode::Manual)->appendChild(t["s4"], ignored);
  };
  auto assigned = [](Element& slot) { return slot.assignedNodes(false); };
  auto list = [](std::initializer_list<RefPtr<Element>> l) {
    std::vector<Node*> v;
    for (auto& e : l) v.push_back(e.get());
    return v;
  };
  auto assign = [](Element& slot, std::initializer_list<RefPtr<Element>> l) { slot.assign(std::vector<RefPtr<Node>>(l.begin(), l.end())); };
  {
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    EXPECT_TRUE(t["host"]->authorShadowRoot()->slotAssignment() == SlotAssignmentMode::Manual);
    EXPECT_TRUE(t["s2"]->assignedElements(false).empty());
    EXPECT_TRUE(t["c1"]->assignedSlot() == nullptr);  // manual: no named assignment
    assign(*t["s1"], {t["c1"]});
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"]}));
    EXPECT_TRUE(t["c1"]->assignedSlot() == t["s1"].get());
    assign(*t["s2"], {t["c2"], t["c3"]});
    EXPECT_TRUE(assigned(*t["s2"]) == list({t["c2"], t["c3"]}));
  }
  {
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    assign(*t["s1"], {t["c2"], t["c3"], t["c1"]});
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c2"], t["c3"], t["c1"]}));  // order preserved
    assign(*t["s1"], {t["c1"], t["c2"]});
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"], t["c2"]}));
    EXPECT_TRUE(t["c3"]->assignedSlot() == nullptr);
    assign(*t["s1"], {t["c2"], t["c3"], t["c1"]});
    assign(*t["s2"], {t["c2"]});  // reassigned slottables move
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c3"], t["c1"]}));
    EXPECT_TRUE(t["c2"]->assignedSlot() == t["s2"].get());
    assign(*t["s3"], {t["c3"]});
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"]}));
    EXPECT_TRUE(t["c3"]->assignedSlot() == t["s3"].get());
  }
  {
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    assign(*t["s1"], {t["c1"]});
    assign(*t["s2"], {t["c2"], t["c1"]});
    assign(*t["s3"], {t["c1"], t["c3"]});
    EXPECT_TRUE(assigned(*t["s1"]).empty());
    EXPECT_TRUE(assigned(*t["s2"]) == list({t["c2"]}));
    EXPECT_TRUE(assigned(*t["s3"]) == list({t["c1"], t["c3"]}));
  }
  {
    // A node taken by a slot in another tree (here a detached slot) leaves
    // the previous slot's tree recomputed: no stale assignment.
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    assign(*t["s1"], {t["c1"]});
    RefPtr<Element> loose = make(t["host"]->document(), "slot");
    assign(*loose, {t["c1"]});
    EXPECT_TRUE(assigned(*t["s1"]).empty());
    EXPECT_TRUE(t["c1"]->assignedSlot() == nullptr);
    EXPECT_TRUE(assigned(*loose).empty());
  }
  {
    // Assigning invalid nodes is allowed and revealed when they move in.
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    assign(*t["s1"], {t["c1"], t["c4"], t["c2"]});
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"], t["c2"]}));
    EXPECT_TRUE(t["c4"]->assignedSlot() == nullptr);
    t["host"]->appendChild(t["c4"], ignored);
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"], t["c4"], t["c2"]}));
    t["host4"]->appendChild(t["c4"], ignored);
    EXPECT_TRUE(assigned(*t["s1"]) == list({t["c1"], t["c2"]}));
    EXPECT_TRUE(t["c4"]->assignedSlot() == nullptr);
    t["host"]->appendChild(t["c4"], ignored);
    EXPECT_TRUE(t["c4"]->assignedSlot() == t["s1"].get());
  }
  {
    std::map<std::string, RefPtr<Element>> t;
    setup(t);
    assign(*t["s1"], {t["c1"], t["c2"], t["c3"]});
    t["host4"]->appendChild(t["s1"], ignored);  // the slot leaves the shadow tree
    EXPECT_TRUE(assigned(*t["s1"]).empty());
    std::map<std::string, RefPtr<Element>> u;
    setup(u);
    assign(*u["s1"], {u["c1"], u["c2"], u["c3"]});
    ShadowRoot* r = u["host"]->authorShadowRoot();
    r->insertBefore(u["s2"], u["s1"].get(), ignored);
    EXPECT_TRUE(assigned(*u["s1"]) == list({u["c1"], u["c2"], u["c3"]}));
    EXPECT_TRUE(assigned(*u["s2"]).empty());
    r->insertBefore(u["s4"], u["s1"].get(), ignored);
    EXPECT_TRUE(assigned(*u["s1"]) == list({u["c1"], u["c2"], u["c3"]}));
    u["ns1"]->appendChild(u["s1"], ignored);
    EXPECT_TRUE(assigned(*u["s1"]).empty());
  }
}

TEST(WptShadow, EventComposedPath) {
  using S = Tree::Spec;
  auto run = [](const S& spec, std::vector<std::string> expected) {
    Tree t;
    t.build(nullptr, spec);
    RefPtr<Event> event = makeRef<Event>(AtomicString("my-event"), EventInit{true, false, true});
    std::vector<std::string> rows = t.dispatch("target", *event);
    EXPECT_TRUE(rows == expected) << [&] {
      std::string s;
      for (auto& r : rows) s += "\n  " + r;
      return s;
    }();
  };
  run(S{"test1", {S{"d1", {S{"target"}}}}}, {"target target null [target,d1,test1]", "d1 target null [target,d1,test1]", "test1 target null [target,d1,test1]"});
  run(S{"test2", {S{"host", {S{"sr:open", {S{"target"}}}}}}},
      {"target target null [target,sr,host,test2]", "sr target null [target,sr,host,test2]", "host host null [target,sr,host,test2]",
       "test2 host null [target,sr,host,test2]"});
  run(S{"test3", {S{"host", {S{"sr:closed", {S{"target"}}}}}}},
      {"target target null [target,sr,host,test3]", "sr target null [target,sr,host,test3]", "host host null [host,test3]", "test3 host null [host,test3]"});
  const char* modes[][2] = {{"open", "open"}, {"open", "closed"}, {"closed", "open"}, {"closed", "closed"}};
  for (auto& m : modes) {
    std::string a = m[0], b = m[1];
    S spec{"test", {S{"host1", {S{"sr1:" + a, {S{"host2", {S{"sr2:" + b, {S{"target"}}}}}}}}}}};
    std::string full = "[target,sr2,host2,sr1,host1,test]";
    std::string outer = b == "closed" ? "[host2,sr1,host1,test]" : full;
    std::string top = a == "closed" ? "[host1,test]" : outer;
    run(spec, {"target target null " + full, "sr2 target null " + full, "host2 host2 null " + outer, "sr1 host2 null " + outer,
               "host1 host1 null " + top, "test host1 null " + top});
  }
  // Slots: test8 (open) and test9 (closed).
  for (const char* mode : {"open", "closed"}) {
    S spec{"test", {S{"host1", {S{std::string("sr1:") + mode, {S{"slot"}}}, S{"target"}}}}};
    std::string full = "[target,slot,sr1,host1,test]";
    std::string light = std::string(mode) == "closed" ? "[target,host1,test]" : full;
    run(spec, {"target target null " + light, "slot target null " + full, "sr1 target null " + full, "host1 target null " + light,
               "test target null " + light});
  }
  // test10 / test11: slots in nested shadow roots.
  for (const char* mode : {"open", "closed"}) {
    std::string m = mode;
    S spec{"test", {S{"host1", {S{"sr1:" + m, {S{"host2", {S{"sr2:" + m, {S{"slot2"}}}, S{"slot1"}}}}}, S{"target"}}}}};
    std::string path = "[target,slot1,slot2,sr2,host2,sr1,host1,test]";
    std::string p1 = m == "closed" ? "[target,slot1,host2,sr1,host1,test]" : path;
    std::string p2 = m == "closed" ? "[target,host1,test]" : path;
    run(spec, {"target target null " + p2, "slot1 target null " + p1, "slot2 target null " + path, "sr2 target null " + path,
               "host2 target null " + p1, "sr1 target null " + p1, "host1 target null " + p2, "test target null " + p2});
  }
}

TEST(WptShadow, ExtensionsToEventInterface) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> body = make(*doc, "body"), host = make(*doc, "div");
  doc->appendChild(body, ignored);
  body->appendChild(host, ignored);
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> target = make(*doc, "span");
  root->appendChild(target, ignored);
  // composedPath() is empty outside dispatch.
  RefPtr<Event> e = makeRef<Event>(AtomicString("x"), EventInit{true, false, false});
  EXPECT_TRUE(e->composedPath().empty());
  // A non-composed event stops at the shadow root.
  std::vector<EventTarget*> seen;
  for (EventTarget* t : std::vector<EventTarget*>{target.get(), root.get(), host.get(), body.get(), doc.get()})
    t->addEventListener(AtomicString("x"), makeRef<NativeEventListener>([&](Event& ev) { seen.push_back(ev.currentTarget()); }));
  target->dispatchEvent(*e);
  EXPECT_TRUE(seen == std::vector<EventTarget*>({target.get(), root.get()}));
  EXPECT_TRUE(e->target() == nullptr);  // targets in a shadow tree are cleared after dispatch
  EXPECT_TRUE(e->composedPath().empty());
  seen.clear();
  RefPtr<Event> composed = makeRef<Event>(AtomicString("x"), EventInit{true, false, true});
  target->dispatchEvent(*composed);
  EXPECT_TRUE(seen == std::vector<EventTarget*>({target.get(), root.get(), host.get(), body.get(), doc.get()}));
  // Dispatched at the host, the event's target stays (not in a shadow tree).
  RefPtr<Event> atHost = makeRef<Event>(AtomicString("y"), EventInit{true, false, false});
  host->dispatchEvent(*atHost);
  EXPECT_TRUE(atHost->target() == host.get());
}

TEST(WptShadow, EventWithRelatedTarget) {
  // event-with-related-target.html: relatedTarget is retargeted per listener,
  // and an event whose target and relatedTarget retarget to the same node is
  // not dispatched past that node.
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> body = make(*doc, "body"), host = make(*doc, "div"), other = make(*doc, "p");
  doc->appendChild(body, ignored);
  body->appendChild(host, ignored);
  body->appendChild(other, ignored);
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> a = make(*doc, "a"), b = make(*doc, "b");
  root->appendChild(a, ignored);
  root->appendChild(b, ignored);
  std::vector<std::pair<EventTarget*, EventTarget*>> seen;  // currentTarget, relatedTarget
  for (EventTarget* t : std::vector<EventTarget*>{a.get(), b.get(), root.get(), host.get(), body.get(), other.get()})
    t->addEventListener(AtomicString("over"), makeRef<NativeEventListener>([&](Event& ev) { seen.push_back({ev.currentTarget(), ev.relatedTarget()}); }));
  // From the light tree into the shadow tree: relatedTarget is the light node everywhere.
  RefPtr<RelatedEvent> e1 = makeRef<RelatedEvent>(AtomicString("over"), other.get());
  a->dispatchEvent(*e1);
  ASSERT_EQ(seen.size(), 4u);
  for (auto& s : seen) EXPECT_TRUE(s.second == other.get());
  // Inside the shadow tree: retargeted to the host outside, and the event
  // stops at the shadow root (target and relatedTarget meet at the host).
  seen.clear();
  RefPtr<RelatedEvent> e2 = makeRef<RelatedEvent>(AtomicString("over"), b.get());
  a->dispatchEvent(*e2);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_TRUE(seen[0].first == a.get() && seen[0].second == b.get());
  EXPECT_TRUE(seen[1].first == root.get() && seen[1].second == b.get());
  EXPECT_TRUE(e2->relatedTarget() == nullptr);  // cleared: both were in a shadow tree
  // From the shadow tree to the light tree, dispatched at the light node.
  seen.clear();
  RefPtr<RelatedEvent> e3 = makeRef<RelatedEvent>(AtomicString("over"), a.get());
  other->dispatchEvent(*e3);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_TRUE(seen[0].first == other.get() && seen[0].second == host.get());
  EXPECT_TRUE(seen[1].first == body.get() && seen[1].second == host.get());
}

TEST(WptShadow, DocumentAdoptImportNodeAndGetElementById) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Document> other = Document::createHTML()->implementation().createHTMLDocument("t");
  RefPtr<Element> host = make(*doc, "div");
  RefPtr<ShadowRoot> root = attach(*host);
  ExceptionState es;
  other->adoptNode(*root, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::HierarchyRequestError);
  es.clear();
  other->importNode(*root, true, es);
  EXPECT_TRUE(es.code() == DOMExceptionCode::NotSupportedError);
  // getElementById-dynamic-001: ids follow insertion into a shadow tree.
  RefPtr<Element> html = make(*doc, "html");
  doc->appendChild(html, ignored);
  html->appendChild(host, ignored);
  RefPtr<Element> el = make(*doc, "div");
  el->setId(AtomicString("x"));
  EXPECT_TRUE(root->getElementById(AtomicString("x")) == nullptr);
  root->appendChild(el, ignored);
  EXPECT_TRUE(root->getElementById(AtomicString("x")) == el.get());
  EXPECT_TRUE(doc->getElementById(AtomicString("x")) == nullptr);
  el->setId(AtomicString("y"));
  EXPECT_TRUE(root->getElementById(AtomicString("y")) == el.get());
  el->remove();
  EXPECT_TRUE(root->getElementById(AtomicString("y")) == nullptr);
  // Moving the host keeps the shadow tree's id map; the document's map follows.
  RefPtr<Element> inHost = make(*doc, "span");
  inHost->setId(AtomicString("z"));
  root->appendChild(inHost, ignored);
  host->remove();
  EXPECT_TRUE(root->getElementById(AtomicString("z")) == inHost.get());
  EXPECT_FALSE(inHost->isConnected());
  html->appendChild(host, ignored);
  EXPECT_TRUE(inHost->isConnected());
  RefPtr<DocumentFragment> frag = doc->createDocumentFragment();
  RefPtr<Element> fragChild = make(*doc, "i");
  fragChild->setId(AtomicString("f"));
  frag->appendChild(fragChild, ignored);
  EXPECT_TRUE(frag->getElementById(AtomicString("f")) == fragChild.get());
}

TEST(Shadow, FlatTreeAndShadowIncludingTraversal) {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> host = make(*doc, "div"), a = make(*doc, "a"), b = make(*doc, "b"), unassigned = make(*doc, "u");
  unassigned->setSlot("none");
  host->appendChild(a, ignored);
  host->appendChild(unassigned, ignored);
  host->appendChild(b, ignored);
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> header = make(*doc, "header"), slot = make(*doc, "slot");
  root->appendChild(header, ignored);
  root->appendChild(slot, ignored);
  EXPECT_TRUE(FlatTreeTraversal::children(*host) == std::vector<Node*>({header.get(), slot.get()}));
  EXPECT_TRUE(FlatTreeTraversal::children(*slot) == std::vector<Node*>({a.get(), b.get()}));
  EXPECT_TRUE(FlatTreeTraversal::nextSibling(*a) == b.get());
  EXPECT_TRUE(FlatTreeTraversal::previousSibling(*b) == a.get());
  EXPECT_TRUE(FlatTreeTraversal::parent(*unassigned) == nullptr);
  EXPECT_TRUE(FlatTreeTraversal::parentElement(*header) == host.get());
  EXPECT_TRUE(FlatTreeTraversal::next(*header, host.get()) == slot.get());
  EXPECT_TRUE(FlatTreeTraversal::next(*slot, host.get()) == a.get());
  EXPECT_TRUE(FlatTreeTraversal::next(*b, host.get()) == nullptr);
  // Shadow-including order: host, shadow root and its tree, then children.
  std::vector<Node*> order;
  for (Node* n = host.get(); n; n = ShadowIncludingTraversal::next(*n, host.get())) order.push_back(n);
  EXPECT_TRUE(order == std::vector<Node*>({host.get(), root.get(), header.get(), slot.get(), a.get(), unassigned.get(), b.get()}));
  // A slot moved out of the shadow tree drops its assigned nodes.
  slot->remove();
  EXPECT_TRUE(a->assignedSlotInternal() == nullptr);
  EXPECT_TRUE(FlatTreeTraversal::parent(*a) == nullptr);
  // Destroying a slot clears the slottables' back pointers.
  root->appendChild(slot, ignored);
  EXPECT_TRUE(a->assignedSlotInternal() == slot.get());
  slot->remove();
  slot = nullptr;
  EXPECT_TRUE(a->assignedSlotInternal() == nullptr);
}

TEST(Shadow, HostDestroyedBeforeRoot) {
  // A shadow root kept alive past its host never dereferences the host.
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<ShadowRoot> root;
  RefPtr<Element> inner = make(*doc, "span");
  {
    RefPtr<Element> host = make(*doc, "div");
    root = attach(*host);
    root->appendChild(inner, ignored);
  }
  EXPECT_TRUE(root->hostElement() == nullptr);
  EXPECT_TRUE(inner->getRootNode(GetRootNodeOptions{true}) == root.get());
  inner->dispatchSimpleEvent(AtomicString("x"), true);
  root->removeChild(*inner, ignored);
  EXPECT_FALSE(inner->isInShadowTree());
}

TEST(Shadow, IncrementalSlotAssignmentMatchesFullAlgorithm) {
  // Inserts at either end and in the middle, two named slots, text, moves
  // and removals: the eagerly kept lists equal "find slottables".
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> host = make(*doc, "div");
  RefPtr<ShadowRoot> root = attach(*host);
  RefPtr<Element> a = make(*doc, "slot"), b = make(*doc, "slot");
  b->setAttribute(AtomicString("name"), AtomicString("b"), ignored);
  root->appendChild(a, ignored);
  root->appendChild(b, ignored);
  std::vector<RefPtr<Node>> kids;
  for (int i = 0; i < 12; ++i) {
    RefPtr<Node> n = i % 4 == 3 ? RefPtr<Node>(doc->createTextNode("t")) : RefPtr<Node>(make(*doc, "span"));
    if (i % 3 == 1 && n->isElementNode()) static_cast<Element&>(*n).setAttribute(AtomicString("slot"), AtomicString("b"), ignored);
    Node* ref = i % 2 ? host->firstChild() : (i % 5 == 0 && host->firstChild() ? host->firstChild()->nextSibling() : nullptr);
    host->insertBefore(n, ref, ignored);
    kids.push_back(n);
    EXPECT_TRUE(a->assignedNodesInternal() == findSlottables(*a));
    EXPECT_TRUE(b->assignedNodesInternal() == findSlottables(*b));
  }
  host->insertBefore(kids[0], host->firstChild(), ignored);  // a move
  host->removeChild(*kids[5], ignored);
  host->removeChild(*host->lastChild(), ignored);
  host->removeChild(*host->firstChild(), ignored);
  EXPECT_TRUE(a->assignedNodesInternal() == findSlottables(*a));
  EXPECT_TRUE(b->assignedNodesInternal() == findSlottables(*b));
  for (Node* n = host->firstChild(); n; n = n->nextSibling()) EXPECT_TRUE(n->assignedSlotInternal() == findSlot(*n));
  EXPECT_TRUE(kids[5]->assignedSlotInternal() == nullptr);
}

TEST(Shadow, ManySlottedChildrenAndDeepDispatchAreLinear) {
  // 20000 children appended to (then removed from) a slotted host, and one
  // dispatch at depth 20000, each in well under a second (they were cubic
  // and quadratic).
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> host = make(*doc, "div");
  doc->appendChild(host, ignored);
  attach(*host)->appendChild(make(*doc, "slot"), ignored);
  Element* slot = static_cast<Element*>(host->shadowRoot()->firstChild());
  auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  double start = now();
  for (int i = 0; i < 20000; ++i) host->appendChild(make(*doc, "span"), ignored);
  EXPECT_EQ(slot->assignedNodesInternal().size(), size_t(20000));
  EXPECT_TRUE(slot->assignedNodesInternal().back() == host->lastChild());
  while (host->firstChild()) host->removeChild(*host->firstChild(), ignored);
  EXPECT_TRUE(slot->assignedNodesInternal().empty());
  EXPECT_LT(now() - start, 1.0);

  Node* deepest = host.get();
  for (int i = 0; i < 20000; ++i) deepest = deepest->appendChild(make(*doc, "b"), ignored).get();
  size_t calls = 0;
  doc->addEventListener(AtomicString("x"), makeRef<NativeEventListener>([&](Event& e) {
                          ++calls;
                          EXPECT_TRUE(e.target() == deepest);
                        }));
  start = now();
  RefPtr<Event> e = Event::create(AtomicString("x"), true, false);
  deepest->dispatchEvent(*e);
  EXPECT_EQ(calls, size_t(1));
  EXPECT_LT(now() - start, 1.0);

  // The same depth in a detached tree (treeRoot() walks there): linear too.
  RefPtr<Element> detachedTop = make(*doc, "div");
  deepest = detachedTop.get();
  for (int i = 0; i < 20000; ++i) deepest = deepest->appendChild(make(*doc, "b"), ignored).get();
  calls = 0;
  detachedTop->addEventListener(AtomicString("x"), makeRef<NativeEventListener>([&](Event&) { ++calls; }));
  start = now();
  for (int i = 0; i < 5; ++i) deepest->dispatchEvent(*Event::create(AtomicString("x"), true, false));
  EXPECT_EQ(calls, size_t(5));
  EXPECT_LT(now() - start, 0.5);  // ~0.57 s per dispatch when quadratic
}
