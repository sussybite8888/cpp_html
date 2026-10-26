// NodeIterator / TreeWalker tests, hand-ported in part from web-platform-tests
// (not vendored): https://github.com/web-platform-tests/wpt at commit
// 02f5da61b96a03debc12e3c6d37614ac504fd2d2:
//   dom/traversal/NodeIterator.html
//   dom/traversal/NodeIterator-removal.html
//   dom/traversal/TreeWalker.html
//   dom/traversal/TreeWalker-basic.html
//   dom/traversal/TreeWalker-currentNode.html
//   dom/traversal/TreeWalker-traversal-reject.html
//   dom/traversal/TreeWalker-traversal-skip.html
//   dom/traversal/TreeWalker-traversal-skip-most.html
//   dom/traversal/TreeWalker-walking-outside-a-root.html
//   dom/traversal/TreeWalker-acceptNode-filter.html
// WebIDL argument conversion assertions (NodeFilter as a callback object,
// whatToShow wrapping) belong to bindings-dom and are not ported.
// Expected failures: none.
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/traversal_api.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

class LambdaFilter final : public NodeFilter {
 public:
  explicit LambdaFilter(std::function<uint16_t(Node&, ExceptionState&)> f) : fn_(std::move(f)) {}
  uint16_t acceptNode(Node& node, ExceptionState& es) override { return fn_(node, es); }

 private:
  std::function<uint16_t(Node&, ExceptionState&)> fn_;
};

RefPtr<NodeFilter> filterOf(std::function<uint16_t(Node&)> f) {
  return makeRef<LambdaFilter>([f](Node& n, ExceptionState&) { return f(n); });
}

// <div id=root><p id=p1><b id=b1>text1</b><i id=i1/></p><p id=p2><b id=b2/>text2</p><span id=s1/></div>
struct Tree {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> root, p1, b1, i1, p2, b2, s1;
  RefPtr<Text> text1, text2;
  Tree() {
    root = mk("div");
    p1 = mk("p");
    b1 = mk("b");
    i1 = mk("i");
    p2 = mk("p");
    b2 = mk("b");
    s1 = mk("span");
    text1 = doc->createTextNode("text1");
    text2 = doc->createTextNode("text2");
    ExceptionState es;
    doc->appendChild(root, es);
    root->appendChild(p1, es);
    p1->appendChild(b1, es);
    b1->appendChild(text1, es);
    p1->appendChild(i1, es);
    root->appendChild(p2, es);
    p2->appendChild(b2, es);
    p2->appendChild(text2, es);
    root->appendChild(s1, es);
    ids = {{root.get(), "root"}, {p1.get(), "p1"}, {b1.get(), "b1"}, {i1.get(), "i1"}, {p2.get(), "p2"}, {b2.get(), "b2"}, {s1.get(), "s1"}};
  }
  RefPtr<Element> mk(const char* tag) {
    IgnoredExceptionState es;
    return doc->createElement(AtomicString(tag), es);
  }
  std::vector<std::pair<Node*, std::string>> ids;
  std::string name(Node* n) const {
    if (!n) return "null";
    for (auto& [node, id] : ids)
      if (node == n) return id;
    return n->nodeType() == NodeType::Text ? "#text" : "?";
  }
};

// What Node::removeChildInternal does for iterators (via
// Document::forEachNodeIterator): the pre-removing steps, then the unlink.
void removeChild(Node& parent, Node& child, std::initializer_list<NodeIterator*> iterators) {
  for (NodeIterator* it : iterators) it->nodeWillBeRemoved(child);
  IgnoredExceptionState es;
  parent.removeChild(child, es);
}

}  // namespace

TEST(WptTraversal, NodeIteratorForwardAndBackward) {
  Tree t;
  auto it = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, nullptr);
  EXPECT_EQ(it->referenceNode(), t.root.get());
  EXPECT_TRUE(it->pointerBeforeReferenceNode());
  ExceptionState es;
  std::string order;
  while (Node* n = it->nextNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("root p1 b1 #text i1 p2 b2 #text s1 "));
  EXPECT_FALSE(it->pointerBeforeReferenceNode());
  EXPECT_EQ(it->referenceNode(), t.s1.get());
  order.clear();
  while (Node* n = it->previousNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("s1 #text b2 p2 i1 #text b1 p1 root "));
  EXPECT_TRUE(it->pointerBeforeReferenceNode());
  EXPECT_TRUE(it->previousNode(es) == nullptr);
}

TEST(WptTraversal, NodeIteratorWhatToShowAndFilter) {
  Tree t;
  ExceptionState es;
  auto texts = t.doc->createNodeIterator(*t.root, NodeFilter::kShowText, nullptr);
  EXPECT_EQ(texts->nextNode(es), t.text1.get());
  EXPECT_EQ(texts->nextNode(es), t.text2.get());
  EXPECT_TRUE(texts->nextNode(es) == nullptr);
  // Both SKIP and REJECT only skip the node itself for a NodeIterator.
  auto it = t.doc->createNodeIterator(
      *t.root, NodeFilter::kShowElement,
      filterOf([&](Node& n) -> uint16_t { return &n == t.p1.get() ? NodeFilter::kFilterReject : (&n == t.p2.get() ? NodeFilter::kFilterSkip : NodeFilter::kFilterAccept); }));
  std::string order;
  while (Node* n = it->nextNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("root b1 i1 b2 s1 "));
}

TEST(WptTraversal, NodeIteratorFilterExceptionAndRecursion) {
  Tree t;
  // A throwing filter propagates JSException and leaves the iterator unchanged.
  auto thrower = makeRef<LambdaFilter>([](Node&, ExceptionState& es) {
    es.rethrowJSException();
    return static_cast<uint16_t>(NodeFilter::kFilterAccept);
  });
  auto it = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, thrower);
  ExceptionState es;
  EXPECT_TRUE(it->nextNode(es) == nullptr);
  EXPECT_TRUE(es.isJSException());
  EXPECT_EQ(it->referenceNode(), t.root.get());
  EXPECT_TRUE(it->pointerBeforeReferenceNode());
  // Re-entering the iterator from its own filter throws InvalidStateError.
  NodeIterator* self = nullptr;
  int errors = 0;
  auto recursive = makeRef<LambdaFilter>([&](Node&, ExceptionState& outer) {
    ExceptionState inner;
    self->nextNode(inner);
    if (inner.hadException() && inner.code() == DOMExceptionCode::InvalidStateError) ++errors;
    (void)outer;
    return static_cast<uint16_t>(NodeFilter::kFilterAccept);
  });
  auto it2 = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, recursive);
  self = it2.get();
  ExceptionState es2;
  EXPECT_EQ(it2->nextNode(es2), t.root.get());
  EXPECT_EQ(errors, 1);
  EXPECT_FALSE(es2.hadException());
}

// --- NodeIterator-removal.html -----------------------------------------------------------------

TEST(WptTraversal, NodeIteratorRemovalReferenceMovesForward) {
  Tree t;
  ExceptionState es;
  auto it = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, nullptr);
  // Move reference to b1's text, pointer after it.
  while (it->referenceNode() != t.text1.get()) it->nextNode(es);
  EXPECT_FALSE(it->pointerBeforeReferenceNode());
  // Removing p1 (contains the reference): pointer is after the reference so
  // the reference becomes the node preceding p1 = root, pointer stays after.
  removeChild(*t.root, *t.p1, {it.get()});
  EXPECT_EQ(it->referenceNode(), t.root.get());
  EXPECT_FALSE(it->pointerBeforeReferenceNode());
  EXPECT_EQ(it->nextNode(es), t.p2.get());
}

TEST(WptTraversal, NodeIteratorRemovalPointerBefore) {
  Tree t;
  ExceptionState es;
  auto it = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, nullptr);
  // reference = p2, pointer before it (after previousNode from b2).
  while (it->referenceNode() != t.b2.get()) it->nextNode(es);
  it->previousNode(es);  // reference b2, pointer before b2
  EXPECT_EQ(it->referenceNode(), t.b2.get());
  EXPECT_TRUE(it->pointerBeforeReferenceNode());
  removeChild(*t.p2, *t.b2, {it.get()});  // the next node after b2 inside root is text2
  EXPECT_EQ(it->referenceNode(), t.text2.get());
  EXPECT_TRUE(it->pointerBeforeReferenceNode());
  // Remove the last subtree: nothing follows, so pointer flips and reference moves back.
  auto it2 = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, nullptr);
  while (it2->referenceNode() != t.s1.get()) it2->nextNode(es);
  it2->previousNode(es);
  EXPECT_TRUE(it2->pointerBeforeReferenceNode());
  EXPECT_EQ(it2->referenceNode(), t.s1.get());
  removeChild(*t.root, *t.s1, {it2.get()});
  EXPECT_FALSE(it2->pointerBeforeReferenceNode());
  EXPECT_EQ(it2->referenceNode(), t.text2.get());  // last descendant of the previous sibling p2
}

TEST(WptTraversal, NodeIteratorRemovalIgnoresUnrelated) {
  Tree t;
  ExceptionState es;
  auto it = t.doc->createNodeIterator(*t.p1, NodeFilter::kShowAll, nullptr);
  it->nextNode(es);
  it->nextNode(es);  // b1
  removeChild(*t.root, *t.p2, {it.get()});  // outside the iterator's root
  EXPECT_EQ(it->referenceNode(), t.b1.get());
  removeChild(*t.root, *t.p1, {it.get()});  // the root itself: unchanged
  EXPECT_EQ(it->referenceNode(), t.b1.get());
  EXPECT_EQ(&it->root(), t.p1.get());
}

TEST(WptTraversal, NodeIteratorRemovalOfRootAndLastDescendant) {
  Tree t;
  ExceptionState es;
  // Removing the iterator's root leaves it untouched (DOM §6.1 step 1).
  auto it = t.doc->createNodeIterator(*t.p1, NodeFilter::kShowAll, nullptr);
  it->nextNode(es);
  it->nextNode(es);  // b1, pointer after
  removeChild(*t.root, *t.p1, {it.get()});
  EXPECT_EQ(it->referenceNode(), t.b1.get());  // p1 is the root: unchanged
  // The reference becomes the last inclusive descendant of the previous sibling.
  Tree u;
  auto it2 = u.doc->createNodeIterator(*u.root, NodeFilter::kShowAll, nullptr);
  while (it2->referenceNode() != u.b2.get()) it2->nextNode(es);
  removeChild(*u.root, *u.p2, {it2.get()});
  EXPECT_EQ(it2->referenceNode(), u.i1.get());
  EXPECT_FALSE(it2->pointerBeforeReferenceNode());
  EXPECT_EQ(it2->nextNode(es), u.s1.get());
}

TEST(WptTraversal, FilterRemovesVisitedNodeDoesNotCrash) {
  Tree t;
  ExceptionState es;
  auto it = t.doc->createNodeIterator(*t.root, NodeFilter::kShowAll, filterOf([&](Node& n) -> uint16_t {
                                        if (&n == t.p1.get()) {
                                          IgnoredExceptionState ig;
                                          t.root->removeChild(n, ig);
                                        }
                                        return NodeFilter::kFilterAccept;
                                      }));
  while (it->nextNode(es)) {}
  auto tw = t.doc->createTreeWalker(*t.root, NodeFilter::kShowAll, filterOf([&](Node& n) -> uint16_t {
                                     if (&n == t.p2.get()) {
                                       IgnoredExceptionState ig;
                                       t.root->removeChild(n, ig);
                                     }
                                     return NodeFilter::kFilterAccept;
                                   }));
  while (tw->nextNode(es)) {}
  EXPECT_FALSE(es.hadException());
}

// --- TreeWalker ----------------------------------------------------------------------------------

TEST(WptTraversal, TreeWalkerBasic) {
  Tree t;
  auto tw = t.doc->createTreeWalker(*t.root, NodeFilter::kShowAll, nullptr);
  ExceptionState es;
  EXPECT_EQ(tw->currentNode(), t.root.get());
  EXPECT_TRUE(tw->parentNode(es) == nullptr);
  EXPECT_EQ(tw->firstChild(es), t.p1.get());
  EXPECT_EQ(tw->nextSibling(es), t.p2.get());
  EXPECT_EQ(tw->nextSibling(es), t.s1.get());
  EXPECT_TRUE(tw->nextSibling(es) == nullptr);
  EXPECT_EQ(tw->previousSibling(es), t.p2.get());
  EXPECT_EQ(tw->lastChild(es), t.text2.get());
  EXPECT_EQ(tw->previousSibling(es), t.b2.get());
  EXPECT_EQ(tw->parentNode(es), t.p2.get());
  tw->setCurrentNode(*t.root);
  std::string order;
  while (Node* n = tw->nextNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("p1 b1 #text i1 p2 b2 #text s1 "));
  order.clear();
  while (Node* n = tw->previousNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("#text b2 p2 i1 #text b1 p1 root "));  // root is a valid previousNode target
}

TEST(WptTraversal, TreeWalkerRejectAndSkip) {
  Tree t;
  ExceptionState es;
  // REJECT p1 hides its whole subtree; SKIP p2 exposes its children.
  auto tw = t.doc->createTreeWalker(
      *t.root, NodeFilter::kShowElement,
      filterOf([&](Node& n) -> uint16_t { return &n == t.p1.get() ? NodeFilter::kFilterReject : (&n == t.p2.get() ? NodeFilter::kFilterSkip : NodeFilter::kFilterAccept); }));
  std::string order;
  while (Node* n = tw->nextNode(es)) order += t.name(n) + " ";
  EXPECT_EQ(order, std::string("b2 s1 "));
  tw->setCurrentNode(*t.root);
  EXPECT_EQ(tw->firstChild(es), t.b2.get());  // skipped p2's child
  EXPECT_EQ(tw->nextSibling(es), t.s1.get());
  EXPECT_EQ(tw->previousSibling(es), t.b2.get());
  EXPECT_EQ(tw->parentNode(es), t.root.get());  // p2 is skipped; root itself is accepted
  EXPECT_EQ(tw->currentNode(), t.root.get());
  tw->setCurrentNode(*t.root);
  EXPECT_EQ(tw->lastChild(es), t.s1.get());
  EXPECT_EQ(tw->previousNode(es), t.b2.get());
  EXPECT_EQ(tw->previousNode(es), t.root.get());  // p1 is rejected with its subtree
  EXPECT_TRUE(tw->previousNode(es) == nullptr);
}

TEST(WptTraversal, TreeWalkerWalkingOutsideRoot) {
  Tree t;
  ExceptionState es;
  auto tw = t.doc->createTreeWalker(*t.p1, NodeFilter::kShowAll, nullptr);
  tw->setCurrentNode(*t.p2);  // outside the root: allowed
  EXPECT_EQ(tw->currentNode(), t.p2.get());
  EXPECT_EQ(tw->parentNode(es), t.root.get());  // walking up past the root from outside
  tw->setCurrentNode(*t.p2);
  EXPECT_EQ(tw->firstChild(es), t.b2.get());
  EXPECT_EQ(tw->nextSibling(es), t.text2.get());
  EXPECT_TRUE(tw->nextSibling(es) == nullptr);  // parent p2 is not root, climbing continues to root.. then stops
  tw->setCurrentNode(*t.p1);
  EXPECT_TRUE(tw->parentNode(es) == nullptr);
  EXPECT_TRUE(tw->nextSibling(es) == nullptr);  // at root
  EXPECT_TRUE(tw->previousSibling(es) == nullptr);
}

TEST(WptTraversal, TreeWalkerFilterExceptionAndActiveFlag) {
  Tree t;
  auto bad = makeRef<LambdaFilter>([](Node&, ExceptionState& es) {
    es.rethrowJSException();
    return static_cast<uint16_t>(NodeFilter::kFilterAccept);
  });
  auto tw = t.doc->createTreeWalker(*t.root, NodeFilter::kShowAll, bad);
  ExceptionState es;
  EXPECT_TRUE(tw->nextNode(es) == nullptr);
  EXPECT_TRUE(es.isJSException());
  EXPECT_EQ(tw->currentNode(), t.root.get());
  for (auto call : {0, 1, 2, 3, 4, 5}) {
    ExceptionState e;
    switch (call) {
      case 0: tw->firstChild(e); break;
      case 1: tw->lastChild(e); break;
      case 2: tw->nextSibling(e); break;
      case 3: tw->previousNode(e); break;
      case 4: tw->parentNode(e); break;
      default: tw->previousSibling(e); break;
    }
    EXPECT_TRUE(!e.hadException() || e.isJSException());
  }
  // After an exception the active flag is cleared: a good filter on a fresh call works.
  Tree t2;
  Node* seen = nullptr;
  TreeWalker* self = nullptr;
  auto reenter = makeRef<LambdaFilter>([&](Node& n, ExceptionState&) {
    ExceptionState inner;
    self->nextNode(inner);
    EXPECT_TRUE(inner.hadException());
    EXPECT_EQ(static_cast<int>(inner.code()), static_cast<int>(DOMExceptionCode::InvalidStateError));
    seen = &n;
    return static_cast<uint16_t>(NodeFilter::kFilterAccept);
  });
  auto tw2 = t2.doc->createTreeWalker(*t2.root, NodeFilter::kShowAll, reenter);
  self = tw2.get();
  ExceptionState es2;
  EXPECT_EQ(tw2->nextNode(es2), t2.p1.get());
  EXPECT_EQ(seen, t2.p1.get());
}

TEST(WptTraversal, WhatToShowMasks) {
  Tree t;
  ExceptionState es;
  auto none = t.doc->createTreeWalker(*t.root, 0, nullptr);
  EXPECT_TRUE(none->nextNode(es) == nullptr);
  EXPECT_TRUE(none->firstChild(es) == nullptr);
  auto comments = t.doc->createNodeIterator(*t.root, NodeFilter::kShowComment | NodeFilter::kShowText, nullptr);
  EXPECT_EQ(comments->nextNode(es), t.text1.get());
}
