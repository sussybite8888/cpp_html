// Custom element tests: hand-ported WPT files (assertions the C++ API can
// express). The JS constructor is played by TestConstructor, which follows
// the [HTMLConstructor] steps (HTML §3.2.3) the generated bindings run: with
// a non-empty construction stack it takes the top entry and replaces it with
// the "already constructed" marker; with an empty stack it creates the
// element through Document::createElementForHTMLConstructor. Every DOM call
// a test makes "from script" runs inside a CEReactionsScope, as the
// generated [CEReactions] wrappers do. IDL-level checks (TypeError for a
// non-constructor, property getters run in order) belong to bindings-dom.
// Upstream: https://github.com/web-platform-tests/wpt at commit
// 02f5da61b96a03debc12e3c6d37614ac504fd2d2:
//   custom-elements/CustomElementRegistry.html
//   custom-elements/custom-element-registry/upgrade.html
//   custom-elements/upgrading/upgrading-enqueue-reactions.html
//   custom-elements/upgrading/Node-cloneNode.html
//   custom-elements/attribute-changed-callback.html
//   custom-elements/connected-callbacks.html, custom-elements/disconnected-callbacks.html
//   custom-elements/adopted-callback.html
//   custom-elements/Document-createElement.html, custom-elements/Document-createElementNS.html
//   custom-elements/HTMLElement-constructor.html
//   custom-elements/pseudo-class-defined.html
//   custom-elements/reaction-timing.html
//   custom-elements/enqueue-custom-element-callback-reactions-inside-another-callback.html
//   custom-elements/HTMLElement-attachInternals.html
//   custom-elements/element-internals-shadowroot.html
//   custom-elements/state/custom-state-set.html
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

#define EXPECT_DOM_THROW(CODE, STMT)                                                                         \
  do {                                                                                                       \
    ExceptionState es_;                                                                                      \
    STMT;                                                                                                    \
    EXPECT_TRUE(es_.hadException() && es_.code() == DOMExceptionCode::CODE) << #CODE << " from: " << #STMT; \
  } while (0)

namespace {
IgnoredExceptionState ignored;

std::string str(const String& s) { return s.isNull() ? "null" : s.toUtf8(); }
std::string str(const AtomicString& s) { return str(s.string()); }
std::string argString(const CustomElementCallbackArg& a) {
  if (const String* s = std::get_if<String>(&a)) return str(*s);
  if (const bool* b = std::get_if<bool>(&a)) return *b ? "true" : "false";
  if (const RefPtr<Node>* n = std::get_if<RefPtr<Node>>(&a)) return *n ? str((*n)->nodeName()) : "null";
  return "null";
}

std::string join(const std::vector<std::string>& v) {
  std::string out;
  for (const auto& s : v) out += (out.empty() ? "" : " | ") + s;
  return out;
}

// Plays a JS class `class extends HTMLElement { constructor() { super(); body(this) } ... }`.
class TestConstructor final : public CustomElementConstructor {
 public:
  TestConstructor(std::vector<std::string>* log, std::string label) : log_(log), label_(std::move(label)) {}
  CustomElementRegistry* registry = nullptr;
  std::set<std::string> callbacks;            // lifecycle callbacks present on the prototype
  CustomElementDefinitionProperties props;    // observedAttributes / disabledFeatures / formAssociated
  std::function<bool(Element&, ExceptionState&)> body;  // false = the constructor threw (es set)
  std::function<RefPtr<Element>(Document&, Element&)> returnOverride;  // `return other` from the constructor
  std::function<void(const char*, Element&)> onCallback;
  int superCalls = 1;       // how many times the body calls super()
  bool throwOnRead = false; // a getter in define step 14 throws
  int constructed = 0, reports = 0, reads = 0;
  std::string lastReport;

  CustomElementDefinition* definition() const { return registry ? registry->definitionForConstructor(*this) : nullptr; }

  bool construct(Element& element, ExceptionState& es) override {
    ++constructed;
    log("constructor");
    CustomElementDefinition* def = definition();
    RefPtr<Element> self;
    for (int i = 0; i < superCalls; ++i) {
      // [HTMLConstructor] steps 7-13 with a non-empty construction stack.
      if (!def || def->constructionStack.empty()) {
        es.throwTypeError("Illegal constructor");
        return false;
      }
      RefPtr<Element> top = def->constructionStack.back();
      if (!top) {
        es.throwTypeError("Failed to construct 'HTMLElement': This instance is already constructed");
        return false;
      }
      def->constructionStack.back() = nullptr;
      self = top;
    }
    if (body && !body(*self, es)) return false;
    if (returnOverride) return returnOverride(self->document(), *self).get() == &element;
    return self.get() == &element;
  }
  RefPtr<Element> createElement(Document& document, ExceptionState& es) override {
    ++constructed;
    log("constructor");
    CustomElementDefinition* def = definition();
    if (!def) {
      es.throwTypeError("Illegal constructor");
      return nullptr;
    }
    RefPtr<Element> e = document.createElementForHTMLConstructor(*def);
    if (body && !body(*e, es)) return nullptr;
    return returnOverride ? returnOverride(document, *e) : e;
  }
  void invokeCallback(const char* name, Element& element, const std::vector<String>& args) override {
    std::vector<CustomElementCallbackArg> typed(args.begin(), args.end());
    invokeCallback(name, element, typed);
  }
  void invokeCallback(const char* name, Element& element, const std::vector<CustomElementCallbackArg>& args) override {
    std::string line = name;
    for (const auto& a : args) line += " " + argString(a);
    log(line);
    if (onCallback) onCallback(name, element);
  }
  bool hasCallback(const char* name) const override { return callbacks.count(name) != 0; }
  bool isSameConstructor(const CustomElementConstructor& other) const override { return &other == this; }
  bool readDefinitionProperties(CustomElementDefinitionProperties& out, ExceptionState& es) override {
    ++reads;
    if (throwOnRead) {
      es.throwTypeError("observedAttributes getter threw");
      return false;
    }
    out = props;
    return true;
  }
  void reportException(Element&, ExceptionState& es) override {
    ++reports;
    lastReport = es.isJSException() ? "JS" : str(es.message());
    log("report");
    es.clear();
  }

 private:
  void log(const std::string& s) {
    if (log_) log_->push_back(label_.empty() ? s : label_ + " " + s);
  }
  std::vector<std::string>* log_;
  std::string label_;
};

// A document with a CustomElementRegistry (a Window's document).
struct Env {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<CustomElementRegistry> registry = makeRef<CustomElementRegistry>();
  std::vector<std::string> log;
  Env() {
    doc->setCustomElementRegistry(registry);
    auto html = doc->createElement(AtomicString("html"), ignored);
    doc->appendChildInternal(html);
    body = doc->createElement(AtomicString("body"), ignored);
    html->appendChildInternal(body);
  }
  ~Env() { doc->eventLoop().performMicrotaskCheckpoint(); }
  RefPtr<Element> body;
  RefPtr<TestConstructor> ctor(std::string label = "", std::set<std::string> callbacks = {}) {
    auto c = makeRef<TestConstructor>(&log, std::move(label));
    c->registry = registry.get();
    c->callbacks = std::move(callbacks);
    return c;
  }
  // customElements.define(name, ctor, {extends})
  bool define(const char* name, RefPtr<TestConstructor> c, const char* extends = nullptr) {
    CustomElementRegistry::DefineOptions options;
    if (extends) options.extends = AtomicString(extends);
    ExceptionState es;
    CEReactionsScope scope;
    registry->define(AtomicString(name), std::move(c), options, doc.get(), es);
    return !es.hadException();
  }
  RefPtr<Element> create(const char* name, const char* is = nullptr) {
    CEReactionsScope scope;
    return doc->createElement(AtomicString(name), is ? AtomicString(is) : AtomicString::null(), ignored);
  }
  std::string take() { return join(std::exchange(log, {})); }
};

std::string lines(std::initializer_list<const char*> l) { return join(std::vector<std::string>(l.begin(), l.end())); }

class PseudoHost final : public RenderingHost {
 public:
  std::vector<std::pair<Element*, PseudoState>> states;
  void nodeWillBeDestroyed(Node&) override {}
  void nodeWillBeRemoved(Node&) override {}
  void subtreeRemoved(Node&) override {}
  void childrenChanged(ContainerNode&, const ChildChange&) override {}
  void styleInvalidated(Node&, StyleChangeType) override {}
  void attributeChanged(Element&, const QualifiedName&) override {}
  void classAttributeChanged(Element&, const std::vector<AtomicString>&, const std::vector<AtomicString>&) override {}
  void idChanged(Element&, const AtomicString&, const AtomicString&) override {}
  void pseudoStateChanged(Element& e, PseudoState s) override { states.emplace_back(&e, s); }
  void textChanged(CharacterData&) override {}
  void styleSheetsChanged(Document&) override {}
};
}  // namespace

// --- custom-elements/CustomElementRegistry.html ----------------------------------------------------

TEST(WptCustomElements, CustomElementRegistryDefine) {
  Env env;
  // Invalid names throw SyntaxError before anything is read from the constructor.
  for (const char* name : {"", "a", "A-b", "a-B", "1-a", "-a", "a", "annotation-xml", "color-profile", "font-face", "font-face-src",
                           "font-face-uri", "font-face-format", "font-face-name", "missing-glyph", "a b-c", "a-\t"}) {
    auto c = env.ctor();
    ExceptionState es;
    env.registry->define(AtomicString(name), c, {}, env.doc.get(), es);
    EXPECT_TRUE(es.hadException() && es.code() == DOMExceptionCode::SyntaxError) << name;
    EXPECT_EQ(c->reads, 0) << name;
  }
  // Valid names (including the 2025 relaxation: any valid element local name).
  for (const char* name : {"a-", "a-b", "a-1", "a-é", "a.b-c", "a_b-c", "x-😀", "a-b-c-d"}) {
    auto c = env.ctor();
    EXPECT_TRUE(env.define(name, c)) << name;
    EXPECT_EQ(c->reads, 1) << name;
  }
  // Same name twice, same constructor twice.
  auto a = env.ctor();
  EXPECT_TRUE(env.define("x-dup", a));
  EXPECT_DOM_THROW(NotSupportedError, env.registry->define(AtomicString("x-dup"), env.ctor(), {}, env.doc.get(), es_));
  EXPECT_DOM_THROW(NotSupportedError, env.registry->define(AtomicString("x-other"), a, {}, env.doc.get(), es_));
  EXPECT_EQ(env.registry->get(AtomicString("x-other")), nullptr);
  // extends: a valid custom element name, or an HTMLUnknownElement name, or unknown.
  for (const char* ext : {"x-dup", "bgsound", "blink", "abc", "isindex"}) {
    CustomElementRegistry::DefineOptions o;
    o.extends = AtomicString(ext);
    auto c = env.ctor();
    EXPECT_DOM_THROW(NotSupportedError, env.registry->define(AtomicString("x-ext"), c, o, env.doc.get(), es_));
    EXPECT_EQ(c->reads, 0) << ext;
  }
  EXPECT_TRUE(env.define("x-para", env.ctor(), "p"));
  CustomElementDefinition* def = env.registry->get(AtomicString("x-para"));
  ASSERT_TRUE(def);
  EXPECT_EQ(def->localName, AtomicString("p"));
  EXPECT_TRUE(def->isCustomizedBuiltIn());
  // A throwing getter in step 14 rethrows and leaves nothing defined; the
  // "element definition is running" flag is reset.
  auto bad = env.ctor();
  bad->throwOnRead = true;
  ExceptionState es;
  env.registry->define(AtomicString("x-bad"), bad, {}, env.doc.get(), es);
  EXPECT_TRUE(es.hadException() && es.kind() == ExceptionState::Kind::TypeError);
  EXPECT_EQ(env.registry->get(AtomicString("x-bad")), nullptr);
  EXPECT_FALSE(env.registry->isDefining());
  EXPECT_TRUE(env.define("x-bad", env.ctor()));
  // define() re-entered while reading properties throws NotSupportedError.
  struct Reentrant final : CustomElementConstructor {
    CustomElementRegistry* registry = nullptr;
    Document* doc = nullptr;
    bool inner = false;
    using CustomElementConstructor::invokeCallback;
    bool construct(Element&, ExceptionState&) override { return true; }
    RefPtr<Element> createElement(Document&, ExceptionState&) override { return nullptr; }
    void invokeCallback(const char*, Element&, const std::vector<String>&) override {}
    bool hasCallback(const char*) const override { return false; }
    bool isSameConstructor(const CustomElementConstructor& o) const override { return &o == this; }
    bool readDefinitionProperties(CustomElementDefinitionProperties&, ExceptionState&) override {
      ExceptionState innerEs;
      registry->define(AtomicString("x-inner"), makeRef<TestConstructor>(nullptr, ""), {}, doc, innerEs);
      inner = innerEs.hadException() && innerEs.code() == DOMExceptionCode::NotSupportedError;
      return true;
    }
  };
  auto re = makeRef<Reentrant>();
  re->registry = env.registry.get();
  re->doc = env.doc.get();
  EXPECT_TRUE(env.define("x-outer", nullptr) == false);  // null constructor: TypeError
  {
    ExceptionState e2;
    env.registry->define(AtomicString("x-outer"), re, {}, env.doc.get(), e2);
    EXPECT_FALSE(e2.hadException());
  }
  EXPECT_TRUE(re->inner);
  EXPECT_EQ(env.registry->get(AtomicString("x-inner")), nullptr);
  // get / getName.
  EXPECT_EQ(env.registry->get(AtomicString("x-dup"))->constructor.get(), static_cast<CustomElementConstructor*>(a.get()));
  EXPECT_EQ(env.registry->get(AtomicString("x-missing")), nullptr);
  EXPECT_EQ(env.registry->getName(*a), AtomicString("x-dup"));
  EXPECT_TRUE(env.registry->getName(*env.ctor()).isNull());
}

TEST(WptCustomElements, CustomElementRegistryWhenDefined) {
  Env env;
  RefPtr<Promise> invalid = env.registry->whenDefined(AtomicString("invalid"));
  EXPECT_EQ(invalid->state(), Promise::State::Rejected);
  EXPECT_EQ(invalid->rejection().code, DOMExceptionCode::SyntaxError);
  RefPtr<Promise> p1 = env.registry->whenDefined(AtomicString("x-later"));
  RefPtr<Promise> p2 = env.registry->whenDefined(AtomicString("x-later"));
  EXPECT_EQ(p1.get(), p2.get());  // the same promise until defined
  EXPECT_EQ(p1->state(), Promise::State::Pending);
  bool called = false;
  env.registry->addWhenDefinedCallback(AtomicString("x-later"), [&] { called = true; });
  EXPECT_TRUE(env.define("x-later", env.ctor()));
  EXPECT_EQ(p1->state(), Promise::State::Fulfilled);
  EXPECT_TRUE(called);
  RefPtr<Promise> p3 = env.registry->whenDefined(AtomicString("x-later"));
  EXPECT_EQ(p3->state(), Promise::State::Fulfilled);
  // A failed define does not resolve the pending promise.
  RefPtr<Promise> p4 = env.registry->whenDefined(AtomicString("x-fail"));
  auto bad = env.ctor();
  bad->throwOnRead = true;
  EXPECT_FALSE(env.define("x-fail", bad));
  EXPECT_EQ(p4->state(), Promise::State::Pending);
}

// --- custom-elements/custom-element-registry/upgrade.html -----------------------------------------

TEST(WptCustomElements, RegistryUpgrade) {
  Env env;
  RefPtr<Element> el = env.create("x-up");
  RefPtr<Element> host = env.create("div");
  auto root = host->attachShadow(ShadowRootInit{}, ignored);
  RefPtr<Element> inShadow = env.create("x-up");
  root->appendChildInternal(inShadow);
  host->appendChildInternal(el);
  auto c = env.ctor();
  EXPECT_TRUE(env.define("x-up", c));
  // Disconnected candidates are not upgraded by define().
  EXPECT_EQ(c->constructed, 0);
  EXPECT_EQ(el->customElementState(), Element::kUndefined);
  {
    CEReactionsScope scope;
    env.registry->upgrade(*host);
  }
  // upgrade() walks shadow-including descendants in shadow-including tree order.
  EXPECT_EQ(c->constructed, 2);
  EXPECT_EQ(el->customElementState(), Element::kCustom);
  EXPECT_EQ(inShadow->customElementState(), Element::kCustom);
  EXPECT_EQ(el->customElementDefinition(), c->definition());
  // Upgrading an upgraded element is a no-op.
  {
    CEReactionsScope scope;
    env.registry->upgrade(*el);
  }
  EXPECT_EQ(c->constructed, 2);
  // Elements whose definition does not match stay undefined.
  RefPtr<Element> other = env.create("x-none");
  {
    CEReactionsScope scope;
    env.registry->upgrade(*other);
  }
  EXPECT_EQ(other->customElementState(), Element::kUndefined);
}

TEST(CustomElements, UpgradeToleratesConstructorPoppingItsStackEntry) {
  // js's JSCustomElementConstructor::construct runs upgrade steps 6-9
  // itself and removes the entry (the element or its marker) that dom
  // pushed: dom's step 9 must not pop a second time.
  Env env;
  RefPtr<Element> el = env.create("x-pop");
  env.body->appendChildInternal(el);
  auto c = env.ctor();
  CustomElementDefinition* seen = nullptr;
  c->body = [&](Element&, ExceptionState&) {
    seen = c->definition();
    seen->constructionStack.pop_back();  // the marker
    return true;
  };
  EXPECT_TRUE(env.define("x-pop", c));
  EXPECT_EQ(c->constructed, 1);
  EXPECT_EQ(el->customElementState(), Element::kCustom);
  ASSERT_TRUE(seen != nullptr);
  EXPECT_TRUE(seen->constructionStack.empty());
}

// --- custom-elements/upgrading/upgrading-enqueue-reactions.html -----------------------------------

TEST(WptCustomElements, UpgradingEnqueueReactions) {
  Env env;
  RefPtr<Element> el = env.create("x-attrs");
  el->setAttribute(AtomicString("a"), AtomicString("1"), ignored);
  el->setAttribute(AtomicString("b"), AtomicString("2"), ignored);
  el->setAttributeNS(AtomicString("http://x"), AtomicString("p:c"), AtomicString("3"), ignored);
  {
    CEReactionsScope scope;
    env.body->appendChild(el, ignored);
  }
  auto c = env.ctor("", {"attributeChangedCallback", "connectedCallback"});
  c->props.observedAttributes = {AtomicString("a"), AtomicString("c")};
  EXPECT_TRUE(env.define("x-attrs", c));
  // The constructor runs first, then attributeChangedCallback for each
  // observed attribute in attribute order (old value null), then connectedCallback.
  EXPECT_EQ(env.take(), lines({"constructor", "attributeChangedCallback a null 1 null", "attributeChangedCallback c null 3 http://x",
                               "connectedCallback"}));
  // An attribute changed by the constructor is not reported (the element is
  // not custom yet); the snapshot taken before construction is.
  RefPtr<Element> t = env.create("x-title");
  t->setAttribute(AtomicString("title"), AtomicString("foo"), ignored);
  auto ct = env.ctor("", {"attributeChangedCallback"});
  ct->props.observedAttributes = {AtomicString("title")};
  ct->body = [](Element& e, ExceptionState&) {
    e.setAttribute(AtomicString("title"), AtomicString("bar"), ignored);
    return true;
  };
  EXPECT_TRUE(env.define("x-title", ct));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*t);
  }
  EXPECT_EQ(env.take(), lines({"constructor", "attributeChangedCallback title null foo null"}));
  // A constructor that throws: no callbacks, failed state, exception reported.
  RefPtr<Element> f = env.create("x-throws");
  f->setAttribute(AtomicString("a"), AtomicString("1"), ignored);
  {
    CEReactionsScope scope;
    env.body->appendChild(f, ignored);
  }
  auto cf = env.ctor("", {"attributeChangedCallback", "connectedCallback"});
  cf->props.observedAttributes = {AtomicString("a")};
  cf->body = [](Element&, ExceptionState& es) {
    es.throwTypeError("bad");
    return false;
  };
  EXPECT_TRUE(env.define("x-throws", cf));
  EXPECT_EQ(env.take(), lines({"constructor", "report"}));
  EXPECT_EQ(f->customElementState(), Element::kFailed);
  EXPECT_EQ(f->customElementDefinition(), nullptr);
  EXPECT_FALSE(f->isDefined());
  // A failed element is never upgraded again; later reactions do not run.
  {
    CEReactionsScope scope;
    f->setAttribute(AtomicString("a"), AtomicString("2"), ignored);
    f->remove();
    env.registry->upgrade(*f);
  }
  EXPECT_TRUE(env.take().empty());
  // A constructor that returns another object: TypeError, failed.
  RefPtr<Element> r = env.create("x-other-return");
  auto cr = env.ctor();
  cr->returnOverride = [](Document& d, Element&) { return d.createElement(AtomicString("div"), ignored); };
  EXPECT_TRUE(env.define("x-other-return", cr));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*r);
  }
  EXPECT_EQ(r->customElementState(), Element::kFailed);
  EXPECT_EQ(cr->reports, 1);
}

// --- custom-elements/HTMLElement-constructor.html --------------------------------------------------

TEST(WptCustomElements, HTMLElementConstructorConstructionStack) {
  Env env;
  // Calling super() twice during an upgrade hits the "already constructed" marker.
  RefPtr<Element> el = env.create("x-twice");
  auto c = env.ctor();
  c->superCalls = 2;
  EXPECT_TRUE(env.define("x-twice", c));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*el);
  }
  EXPECT_EQ(el->customElementState(), Element::kFailed);
  EXPECT_EQ(c->reports, 1);
  EXPECT_TRUE(c->definition()->constructionStack.empty());  // popped even when the constructor threw
  // `new C()` with an empty construction stack creates a custom element directly.
  auto c2 = env.ctor();
  EXPECT_TRUE(env.define("x-direct", c2));
  RefPtr<Element> direct = c2->createElement(*env.doc, ignored);
  ASSERT_TRUE(direct);
  EXPECT_EQ(direct->localName(), AtomicString("x-direct"));
  EXPECT_EQ(direct->customElementState(), Element::kCustom);
  EXPECT_EQ(direct->customElementDefinition(), c2->definition());
  // Customized built-in: the base element with the `is` value.
  auto c3 = env.ctor();
  EXPECT_TRUE(env.define("x-builtin", c3, "p"));
  RefPtr<Element> b = c3->createElement(*env.doc, ignored);
  EXPECT_EQ(b->localName(), AtomicString("p"));
  EXPECT_EQ(b->isValue(), AtomicString("x-builtin"));
  EXPECT_TRUE(b->isDefined());
}

// --- custom-elements/upgrading/Node-cloneNode.html ------------------------------------------------

TEST(WptCustomElements, UpgradingNodeCloneNode) {
  Env env;
  auto c = env.ctor("", {"attributeChangedCallback"});
  c->props.observedAttributes = {AtomicString("id")};
  EXPECT_TRUE(env.define("x-clone", c));
  RefPtr<Element> el = env.create("x-clone");
  EXPECT_EQ(c->constructed, 1);
  {
    CEReactionsScope scope;
    el->setAttribute(AtomicString("id"), AtomicString("v"), ignored);
  }
  env.take();
  RefPtr<Node> copy;
  {
    CEReactionsScope scope;
    copy = el->cloneNode(false);
    // The clone is created with the synchronous flag unset: an upgrade is
    // queued and runs when the [CEReactions] scope ends.
    EXPECT_EQ(copy->customElementState(), Element::kUndefined);
  }
  auto* clone = static_cast<Element*>(copy.get());
  EXPECT_EQ(clone->customElementState(), Element::kCustom);
  EXPECT_EQ(c->constructed, 2);
  // Attributes are copied before the upgrade, so the upgrade reports them.
  EXPECT_EQ(env.take(), lines({"constructor", "attributeChangedCallback id null v null"}));
  // Deep clone upgrades descendants in tree order.
  RefPtr<Element> parent = env.create("div");
  parent->appendChildInternal(env.create("x-clone"));
  parent->appendChildInternal(env.create("x-clone"));
  env.take();
  {
    CEReactionsScope scope;
    parent->cloneNode(true);
  }
  EXPECT_EQ(env.take(), lines({"constructor", "constructor"}));
  // A customized built-in clone keeps its `is` value.
  auto cb = env.ctor();
  EXPECT_TRUE(env.define("x-cp", cb, "p"));
  RefPtr<Element> p = env.create("p", "x-cp");
  EXPECT_EQ(cb->constructed, 1);
  RefPtr<Node> pc;
  {
    CEReactionsScope scope;
    pc = p->cloneNode(false);
  }
  EXPECT_EQ(static_cast<Element&>(*pc).isValue(), AtomicString("x-cp"));
  EXPECT_EQ(pc->customElementState(), Element::kCustom);
  EXPECT_EQ(cb->constructed, 2);
  // Cloning a failed element yields an element that upgrades again only if
  // the definition matches; a constructor that throws reports each time.
  auto ct = env.ctor();
  ct->body = [](Element&, ExceptionState& es) {
    es.throwTypeError("no");
    return false;
  };
  EXPECT_TRUE(env.define("x-cthrow", ct));
  RefPtr<Element> failed = env.create("x-cthrow");
  EXPECT_EQ(failed->customElementState(), Element::kFailed);
  {
    CEReactionsScope scope;
    failed->cloneNode(false);
  }
  EXPECT_EQ(ct->reports, 2);
}

// --- custom-elements/attribute-changed-callback.html ----------------------------------------------

TEST(WptCustomElements, AttributeChangedCallback) {
  Env env;
  auto c = env.ctor("", {"attributeChangedCallback"});
  c->props.observedAttributes = {AtomicString("title"), AtomicString("id"), AtomicString("r")};
  EXPECT_TRUE(env.define("x-acc", c));
  RefPtr<Element> el = env.create("x-acc");
  env.take();
  auto run = [&](const std::function<void()>& f) {
    CEReactionsScope scope;
    f();
  };
  run([&] { el->setAttribute(AtomicString("title"), AtomicString("foo"), ignored); });
  run([&] { el->setAttribute(AtomicString("title"), AtomicString("bar"), ignored); });
  run([&] { el->setAttribute(AtomicString("title"), AtomicString("bar"), ignored); });  // same value still fires
  run([&] { el->setAttribute(AtomicString("other"), AtomicString("x"), ignored); });    // unobserved
  run([&] { el->removeAttribute(AtomicString("title")); });
  run([&] { el->removeAttribute(AtomicString("title")); });  // absent: nothing
  run([&] { el->setAttributeNS(AtomicString("urn:n"), AtomicString("p:title"), AtomicString("ns"), ignored); });
  run([&] { el->toggleAttribute(AtomicString("r"), std::nullopt, ignored); });
  run([&] { el->toggleAttribute(AtomicString("r"), std::nullopt, ignored); });
  EXPECT_EQ(env.take(), lines({"attributeChangedCallback title null foo null", "attributeChangedCallback title foo bar null",
                               "attributeChangedCallback title bar bar null", "attributeChangedCallback title bar null null",
                               "attributeChangedCallback title null ns urn:n", "attributeChangedCallback r null  null",
                               "attributeChangedCallback r  null null"}));
  // observedAttributes without attributeChangedCallback: nothing is observed.
  auto c2 = env.ctor();
  c2->props.observedAttributes = {AtomicString("title")};
  EXPECT_TRUE(env.define("x-noacc", c2));
  EXPECT_TRUE(c2->definition()->observedAttributes.empty());
  // Attr node APIs report too (setAttributeNode / attributes.setNamedItem).
  RefPtr<Attr> attr = env.doc->createAttribute(AtomicString("id"), ignored);
  attr->setValue(AtomicString("a1"));
  run([&] { el->setAttributeNode(*attr, ignored); });
  EXPECT_EQ(env.take(), lines({"attributeChangedCallback id null a1 null"}));
  // Changes inside an observed callback are delivered after it returns
  // (a nested [CEReactions] scope runs them at its end).
  c->onCallback = [&](const char*, Element& e) {
    if (e.getAttribute(AtomicString("title")) == AtomicString("1")) {
      CEReactionsScope scope;
      e.setAttribute(AtomicString("title"), AtomicString("2"), ignored);
    }
  };
  run([&] { el->setAttribute(AtomicString("title"), AtomicString("1"), ignored); });
  EXPECT_EQ(env.take(), lines({"attributeChangedCallback title null 1 null", "attributeChangedCallback title 1 2 null"}));
}

// --- custom-elements/connected-callbacks.html, disconnected-callbacks.html ------------------------

TEST(WptCustomElements, ConnectedAndDisconnectedCallbacks) {
  Env env;
  auto c = env.ctor("", {"connectedCallback", "disconnectedCallback"});
  EXPECT_TRUE(env.define("x-conn", c));
  auto run = [&](const std::function<void()>& f) {
    CEReactionsScope scope;
    f();
  };
  RefPtr<Element> el = env.create("x-conn");
  RefPtr<Element> detached = env.create("div");
  env.take();
  // Inserting into a disconnected tree does not call connectedCallback.
  run([&] { detached->appendChild(el, ignored); });
  EXPECT_TRUE(env.take().empty());
  // Connecting the tree does; removing it calls disconnectedCallback.
  run([&] { env.body->appendChild(detached, ignored); });
  run([&] { detached->remove(); });
  EXPECT_EQ(env.take(), lines({"connectedCallback", "disconnectedCallback"}));
  // Removing from a disconnected tree: nothing.
  run([&] { el->remove(); });
  EXPECT_TRUE(env.take().empty());
  // In a shadow tree of a connected host.
  RefPtr<Element> host = env.create("div");
  auto root = host->attachShadow(ShadowRootInit{}, ignored);
  run([&] { root->appendChild(el, ignored); });
  EXPECT_TRUE(env.take().empty());
  run([&] { env.body->appendChild(host, ignored); });
  run([&] { host->remove(); });
  EXPECT_EQ(env.take(), lines({"connectedCallback", "disconnectedCallback"}));
  // Moving within the document (insertBefore on a connected node): disconnected then connected.
  run([&] { env.body->appendChild(el, ignored); });
  RefPtr<Element> other = env.create("div");
  run([&] { env.body->appendChild(other, ignored); });
  env.take();
  run([&] { other->appendChild(el, ignored); });
  EXPECT_EQ(env.take(), lines({"disconnectedCallback", "connectedCallback"}));
  // Fragments: every custom element is connected in tree order.
  auto a = env.ctor("a", {"connectedCallback"});
  auto b = env.ctor("b", {"connectedCallback"});
  EXPECT_TRUE(env.define("x-a", a));
  EXPECT_TRUE(env.define("x-b", b));
  RefPtr<DocumentFragment> frag = env.doc->createDocumentFragment();
  RefPtr<Element> xa = env.create("x-a");
  xa->appendChildInternal(env.create("x-b"));
  frag->appendChildInternal(xa);
  frag->appendChildInternal(env.create("x-b"));
  env.take();
  run([&] { env.body->appendChild(frag, ignored); });
  EXPECT_EQ(env.take(), lines({"a connectedCallback", "b connectedCallback", "b connectedCallback"}));
  // Elements without the callbacks: no reactions are queued at all.
  auto none = env.ctor();
  EXPECT_TRUE(env.define("x-none", none));
  RefPtr<Element> n = env.create("x-none");
  run([&] { env.body->appendChild(n, ignored); });
  EXPECT_FALSE(n->customElementReactions() && !n->customElementReactions()->reactions.empty());
}

// --- custom-elements/adopted-callback.html --------------------------------------------------------

TEST(WptCustomElements, AdoptedCallback) {
  Env env;
  auto c = env.ctor("", {"connectedCallback", "disconnectedCallback", "adoptedCallback"});
  EXPECT_TRUE(env.define("x-adopt", c));
  RefPtr<Document> other = env.doc->implementation().createHTMLDocument("other");
  auto run = [&](const std::function<void()>& f) {
    CEReactionsScope scope;
    f();
  };
  RefPtr<Element> el = env.create("x-adopt");
  env.take();
  run([&] { other->adoptNode(*el, ignored); });
  EXPECT_EQ(env.take(), lines({"adoptedCallback #document #document"}));
  EXPECT_EQ(&el->document(), other.get());
  // Moving a connected element into a connected element of another
  // document: disconnected, adopted, connected.
  run([&] { env.doc->adoptNode(*el, ignored); });
  run([&] { env.body->appendChild(el, ignored); });
  env.take();
  run([&] { other->body()->appendChild(el, ignored); });
  EXPECT_EQ(env.take(), lines({"disconnectedCallback", "adoptedCallback #document #document", "connectedCallback"}));
  // A custom element inside a shadow tree is adopted with its host.
  RefPtr<Element> host = env.create("div");
  auto root = host->attachShadow(ShadowRootInit{}, ignored);
  RefPtr<Element> inner = env.create("x-adopt");
  root->appendChildInternal(inner);
  env.take();
  run([&] { other->adoptNode(*host, ignored); });
  EXPECT_EQ(env.take(), lines({"adoptedCallback #document #document"}));
  EXPECT_EQ(&inner->document(), other.get());
  // importNode into a document without a registry: the copy is not upgraded.
  RefPtr<Node> imported;
  run([&] { imported = other->importNode(*env.create("x-adopt"), false, ignored); });
  EXPECT_EQ(imported->customElementState(), Element::kUndefined);
}

// --- custom-elements/Document-createElement.html, Document-createElementNS.html -------------------

TEST(WptCustomElements, DocumentCreateElement) {
  Env env;
  auto c = env.ctor();
  EXPECT_TRUE(env.define("x-make", c));
  RefPtr<Element> el = env.create("x-make");
  EXPECT_EQ(c->constructed, 1);
  EXPECT_EQ(el->localName(), AtomicString("x-make"));
  EXPECT_EQ(el->customElementState(), Element::kCustom);
  EXPECT_TRUE(el->isDefined());
  // Upper case is lowered in HTML documents before the lookup.
  RefPtr<Element> upper = env.create("X-MAKE");
  EXPECT_EQ(upper->customElementState(), Element::kCustom);
  EXPECT_EQ(c->constructed, 2);
  // createElementNS with a prefix: the result gets the prefix.
  RefPtr<Element> ns;
  {
    CEReactionsScope scope;
    ns = env.doc->createElementNS(ns_names::kHTML, AtomicString("foo:x-make"), ignored);
  }
  EXPECT_EQ(ns->customElementState(), Element::kCustom);
  EXPECT_EQ(ns->prefix(), AtomicString("foo"));
  EXPECT_EQ(ns->localName(), AtomicString("x-make"));
  // A non-HTML namespace does not look up definitions.
  RefPtr<Element> svg;
  {
    CEReactionsScope scope;
    svg = env.doc->createElementNS(ns_names::kSVG, AtomicString("x-make"), ignored);
  }
  EXPECT_EQ(svg->customElementState(), Element::kUncustomized);
  EXPECT_EQ(c->constructed, 3);
  // Every invalid result is reported and replaced by a failed HTMLUnknownElement.
  struct Case {
    const char* name;
    std::function<bool(Element&, ExceptionState&)> body;
    std::function<RefPtr<Element>(Document&, Element&)> ret;
    const char* message;
  };
  RefPtr<Document> otherDoc = env.doc->implementation().createHTMLDocument("o");
  std::vector<Case> cases = {
      {"x-throw", [](Element&, ExceptionState& es) { es.throwTypeError("boom"); return false; }, nullptr, "boom"},
      {"x-attr", [](Element& e, ExceptionState&) { e.setAttribute(AtomicString("a"), AtomicString("b"), ignored); return true; }, nullptr,
       "The result must not have attributes"},
      {"x-child", [](Element& e, ExceptionState&) { e.appendChildInternal(e.document().createTextNode("t")); return true; }, nullptr,
       "The result must not have children"},
      {"x-parent", [&](Element& e, ExceptionState&) { env.body->appendChildInternal(&e); return true; }, nullptr,
       "The result must not have a parent"},
      {"x-doc", nullptr, [&](Document&, Element&) { return otherDoc->createElement(AtomicString("x-doc"), ignored); },
       "The result must be in the same document"},
      {"x-local", nullptr, [](Document& d, Element&) { return d.createElement(AtomicString("div"), ignored); },
       "The result must have the same localName"},
      {"x-null", nullptr, [](Document&, Element&) { return RefPtr<Element>(); }, "The custom element constructor did not return an element."},
  };
  for (const Case& k : cases) {
    auto ck = env.ctor();
    ck->body = k.body;
    ck->returnOverride = k.ret;
    EXPECT_TRUE(env.define(k.name, ck));
    RefPtr<Element> r = env.create(k.name);
    ASSERT_TRUE(r) << k.name;
    EXPECT_EQ(r->localName(), AtomicString(k.name));
    EXPECT_EQ(r->namespaceURI(), ns_names::kHTML);
    EXPECT_EQ(r->customElementState(), Element::kFailed) << k.name;
    EXPECT_FALSE(r->isDefined());
    EXPECT_EQ(ck->reports, 1) << k.name;
    EXPECT_EQ(ck->lastReport, std::string(k.message)) << k.name;
    EXPECT_FALSE(r->hasAttributes());
    EXPECT_EQ(r->parentNode(), nullptr);
  }
  // Customized built-ins: createElement(local, {is}) upgrades synchronously.
  auto cb = env.ctor();
  EXPECT_TRUE(env.define("x-p", cb, "p"));
  RefPtr<Element> p = env.create("p", "x-p");
  EXPECT_EQ(cb->constructed, 1);
  EXPECT_EQ(p->localName(), AtomicString("p"));
  EXPECT_EQ(p->isValue(), AtomicString("x-p"));
  EXPECT_EQ(p->customElementState(), Element::kCustom);
  // `is` naming an autonomous definition, or a definition for another local
  // name, does not apply.
  RefPtr<Element> div = env.create("div", "x-p");
  EXPECT_EQ(div->customElementState(), Element::kUndefined);
  EXPECT_EQ(div->isValue(), AtomicString("x-p"));
  RefPtr<Element> auto2 = env.create("x-make", "x-p");
  EXPECT_EQ(auto2->customElementState(), Element::kCustom);
  // Before define(): undefined, and the `is` value is kept for a later upgrade.
  RefPtr<Element> early = env.create("span", "x-span");
  EXPECT_EQ(early->customElementState(), Element::kUndefined);
  auto cs = env.ctor();
  {
    CEReactionsScope scope;
    env.body->appendChild(early, ignored);
  }
  EXPECT_TRUE(env.define("x-span", cs, "span"));
  EXPECT_EQ(early->customElementState(), Element::kCustom);
  EXPECT_EQ(cs->constructed, 1);
  // Documents without a registry (no browsing context) never construct.
  RefPtr<Document> inert = env.doc->implementation().createHTMLDocument("inert");
  RefPtr<Element> plain = inert->createElement(AtomicString("x-make"), ignored);
  EXPECT_EQ(plain->customElementState(), Element::kUndefined);
  EXPECT_EQ(c->constructed, 4);
}

// --- custom-elements/pseudo-class-defined.html ----------------------------------------------------

TEST(WptCustomElements, PseudoClassDefined) {
  Env env;
  PseudoHost host;
  env.doc->setRenderingHost(&host);
  RefPtr<Element> div = env.create("div");
  EXPECT_TRUE(div->isDefined());
  RefPtr<Element> undef = env.create("x-def");
  EXPECT_FALSE(undef->isDefined());
  RefPtr<Element> builtin = env.create("p", "x-pdef");
  EXPECT_FALSE(builtin->isDefined());
  {
    CEReactionsScope scope;
    env.body->appendChild(undef, ignored);
    env.body->appendChild(builtin, ignored);
  }
  host.states.clear();
  auto c = env.ctor();
  EXPECT_TRUE(env.define("x-def", c));
  EXPECT_TRUE(undef->isDefined());
  EXPECT_TRUE(env.define("x-pdef", env.ctor(), "p"));
  EXPECT_TRUE(builtin->isDefined());
  int definedChanges = 0;
  for (auto& [e, s] : host.states)
    if (s == PseudoState::Defined) ++definedChanges;
  EXPECT_EQ(definedChanges, 2);
  // A failed upgrade is not :defined.
  RefPtr<Element> f = env.create("x-fails");
  auto cf = env.ctor();
  cf->body = [](Element&, ExceptionState& es) {
    es.throwTypeError("x");
    return false;
  };
  {
    CEReactionsScope scope;
    env.body->appendChild(f, ignored);
  }
  EXPECT_TRUE(env.define("x-fails", cf));
  EXPECT_FALSE(f->isDefined());
  // Elements created after define() are :defined at once.
  EXPECT_TRUE(env.create("x-def")->isDefined());
  // A non-HTML element with a custom element name is uncustomized (defined).
  RefPtr<Element> svg = env.doc->createElementNS(ns_names::kSVG, AtomicString("x-def"), ignored);
  EXPECT_TRUE(svg->isDefined());
  env.doc->setRenderingHost(nullptr);
}

// --- custom-elements/reaction-timing.html ---------------------------------------------------------
// --- custom-elements/enqueue-custom-element-callback-reactions-inside-another-callback.html -------

TEST(WptCustomElements, ReactionTiming) {
  Env env;
  auto c = env.ctor("", {"attributeChangedCallback", "connectedCallback", "disconnectedCallback"});
  c->props.observedAttributes = {AtomicString("r")};
  EXPECT_TRUE(env.define("x-timing", c));
  RefPtr<Element> a = env.create("x-timing");
  RefPtr<Element> b = env.create("x-timing");
  a->setAttribute(AtomicString("id"), AtomicString("A"), ignored);
  b->setAttribute(AtomicString("id"), AtomicString("B"), ignored);
  std::vector<std::string> order;
  c->onCallback = [&](const char* name, Element& e) { order.push_back(str(e.getAttribute(AtomicString("id"))) + " " + name); };
  // Reactions run when the outermost [CEReactions] operation returns, in the
  // order elements were enqueued, not one by one as the mutations happen.
  {
    CEReactionsScope scope;
    a->setAttribute(AtomicString("r"), AtomicString("1"), ignored);
    b->setAttribute(AtomicString("r"), AtomicString("1"), ignored);
    a->setAttribute(AtomicString("r"), AtomicString("2"), ignored);
    EXPECT_TRUE(order.empty());
  }
  EXPECT_EQ(join(order), lines({"A attributeChangedCallback", "A attributeChangedCallback", "B attributeChangedCallback"}));
  order.clear();
  // Disconnecting an element while its connectedCallback is still queued
  // runs connectedCallback, then disconnectedCallback.
  c->onCallback = [&](const char* name, Element& e) {
    order.push_back(str(e.getAttribute(AtomicString("id"))) + " " + name);
    if (&e == a.get() && std::string(name) == "connectedCallback") {
      CEReactionsScope scope;  // b.remove() from script
      b->remove();
    }
  };
  {
    CEReactionsScope scope;
    RefPtr<DocumentFragment> frag = env.doc->createDocumentFragment();
    frag->appendChildInternal(a);
    frag->appendChildInternal(b);
    env.body->appendChild(frag, ignored);
  }
  EXPECT_EQ(join(order), lines({"A connectedCallback", "B connectedCallback", "B disconnectedCallback"}));
  order.clear();
  // A reaction enqueued for the same element inside its own callback runs
  // within the nested scope, before the outer callback returns.
  c->onCallback = [&](const char* name, Element& e) {
    order.push_back(std::string(name) + " start");
    if (std::string(name) == "connectedCallback") {
      CEReactionsScope scope;
      e.setAttribute(AtomicString("r"), AtomicString("in"), ignored);
    }
    order.push_back(std::string(name) + " end");
  };
  {
    CEReactionsScope scope;
    env.body->appendChild(b, ignored);
  }
  EXPECT_EQ(join(order), lines({"connectedCallback start", "attributeChangedCallback start", "attributeChangedCallback end", "connectedCallback end"}));
}

TEST(CustomElements, BackupElementQueueMicrotask) {
  // HTML "enqueue an element on the appropriate element queue": with no
  // [CEReactions] scope (the parser, C++ callers) the backup element queue
  // runs in one microtask.
  Env env;
  auto c = env.ctor("", {"connectedCallback", "attributeChangedCallback"});
  c->props.observedAttributes = {AtomicString("x")};
  EXPECT_TRUE(env.define("x-backup", c));
  RefPtr<Element> el = env.create("x-backup");
  env.take();
  env.body->appendChildInternal(el);
  el->setAttribute(AtomicString("x"), AtomicString("1"), ignored);
  EXPECT_TRUE(env.log.empty());
  env.doc->eventLoop().performMicrotaskCheckpoint();
  EXPECT_EQ(env.take(), lines({"connectedCallback", "attributeChangedCallback x null 1 null"}));
  // Elements created before define() and connected without a scope upgrade
  // in the microtask too.
  RefPtr<Element> late = env.doc->createElement(QualifiedName::html(AtomicString("x-late")), false);
  env.body->appendChildInternal(late);
  auto cl = env.ctor("late", {"connectedCallback"});
  {
    ExceptionState es;
    env.registry->define(AtomicString("x-late"), cl, {}, env.doc.get(), es);
  }
  EXPECT_EQ(late->customElementState(), Element::kUndefined);
  env.doc->eventLoop().performMicrotaskCheckpoint();
  EXPECT_EQ(late->customElementState(), Element::kCustom);
  EXPECT_EQ(env.take(), lines({"late constructor", "late connectedCallback"}));
  // A document destroyed with connected custom elements: the teardown
  // removals queue no reaction that outlives the document or its loop, and
  // the backup queue keeps working for other documents.
  {
    Env other;
    auto co = other.ctor("", {"connectedCallback", "disconnectedCallback"});
    EXPECT_TRUE(other.define("x-gone", co));
    RefPtr<Element> gone = other.create("x-gone");
    {
      CEReactionsScope scope;
      other.body->appendChild(gone, ignored);
    }
    gone->setAttribute(AtomicString("id"), AtomicString("g"), ignored);
    other.log.clear();
    other.body = nullptr;
    gone = nullptr;
  }
  RefPtr<Element> again = env.create("x-backup");
  env.take();
  env.body->appendChildInternal(again);
  env.doc->eventLoop().performMicrotaskCheckpoint();
  EXPECT_EQ(env.take(), lines({"connectedCallback"}));
}

TEST(CustomElements, ConnectedMoveCallback) {
  // DOM §4.2.3 "move" (moveBefore): connectedMoveCallback when defined,
  // else disconnectedCallback then connectedCallback.
  Env env;
  auto withMove = env.ctor("m", {"connectedCallback", "disconnectedCallback", "connectedMoveCallback"});
  auto without = env.ctor("n", {"connectedCallback", "disconnectedCallback"});
  EXPECT_TRUE(env.define("x-move", withMove));
  EXPECT_TRUE(env.define("x-nomove", without));
  RefPtr<Element> a = env.create("div"), b = env.create("div");
  RefPtr<Element> m = env.create("x-move"), n = env.create("x-nomove");
  {
    CEReactionsScope scope;
    env.body->appendChild(a, ignored);
    env.body->appendChild(b, ignored);
    a->appendChild(m, ignored);
    a->appendChild(n, ignored);
  }
  env.take();
  {
    CEReactionsScope scope;
    b->moveBefore(*m, nullptr, ignored);
    b->moveBefore(*n, nullptr, ignored);
  }
  EXPECT_EQ(env.take(), lines({"m connectedMoveCallback", "n disconnectedCallback", "n connectedCallback"}));
  EXPECT_EQ(m->parentNode(), b.get());
}

// --- custom-elements/HTMLElement-attachInternals.html ---------------------------------------------

TEST(WptCustomElements, HTMLElementAttachInternals) {
  Env env;
  EXPECT_DOM_THROW(NotSupportedError, env.create("div")->attachInternals(es_));
  EXPECT_DOM_THROW(NotSupportedError, env.create("x-undefined")->attachInternals(es_));
  // In the constructor (precustomized) it succeeds; a second call throws.
  RefPtr<ElementInternals> fromCtor;
  bool secondThrew = false;
  auto c = env.ctor();
  c->body = [&](Element& e, ExceptionState& es) {
    fromCtor = e.attachInternals(es);
    ExceptionState again;
    e.attachInternals(again);
    secondThrew = again.hadException() && again.code() == DOMExceptionCode::NotSupportedError;
    return !es.hadException();
  };
  EXPECT_TRUE(env.define("x-internals", c));
  RefPtr<Element> el = env.create("x-internals");
  ASSERT_TRUE(fromCtor);
  EXPECT_EQ(fromCtor->targetElement(), el.get());
  EXPECT_EQ(el->elementInternals(), fromCtor.get());
  EXPECT_TRUE(secondThrew);
  // Upgrade path: in the constructor during an upgrade.
  fromCtor = nullptr;
  RefPtr<Element> pending = env.doc->createElement(QualifiedName::html(AtomicString("x-internals2")), false);
  auto c2 = env.ctor();
  c2->body = c->body;
  // Defined but not yet upgraded (state undefined): throws.
  {
    ExceptionState es;
    env.registry->define(AtomicString("x-internals2"), c2, {}, nullptr, es);
  }
  EXPECT_DOM_THROW(NotSupportedError, pending->attachInternals(es_));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*pending);
  }
  EXPECT_TRUE(fromCtor);
  // After construction, from outside, when not yet attached.
  auto c3 = env.ctor();
  EXPECT_TRUE(env.define("x-later-internals", c3));
  RefPtr<Element> later = env.create("x-later-internals");
  RefPtr<ElementInternals> li = later->attachInternals(ignored);
  EXPECT_TRUE(li);
  // Customized built-ins never get internals.
  EXPECT_TRUE(env.define("x-pint", env.ctor(), "p"));
  EXPECT_DOM_THROW(NotSupportedError, env.create("p", "x-pint")->attachInternals(es_));
  // disabledFeatures: ["internals"].
  auto c4 = env.ctor();
  c4->props.disableInternals = true;
  EXPECT_TRUE(env.define("x-nointernals", c4));
  EXPECT_DOM_THROW(NotSupportedError, env.create("x-nointernals")->attachInternals(es_));
  // Form-associated: the upgrade hook runs and isFormAssociated is true.
  static int hookCalls;
  hookCalls = 0;
  setFormAssociatedUpgradeHook([](Element&) { ++hookCalls; });
  auto cf = env.ctor("", {"formAssociatedCallback", "formResetCallback"});
  cf->props.formAssociated = true;
  EXPECT_TRUE(env.define("x-form", cf));
  EXPECT_TRUE(cf->definition()->hasFormResetCallback);
  RefPtr<Element> fe = env.doc->createElement(QualifiedName::html(AtomicString("x-form")), false);
  {
    CEReactionsScope scope;
    env.registry->upgrade(*fe);
  }
  EXPECT_EQ(hookCalls, 1);
  EXPECT_TRUE(fe->attachInternals(ignored)->isFormAssociated());
  EXPECT_FALSE(li->isFormAssociated());
  // Form callbacks are ignored for definitions that are not form-associated.
  auto cnf = env.ctor("", {"formResetCallback"});
  EXPECT_TRUE(env.define("x-notform", cnf));
  EXPECT_FALSE(cnf->definition()->hasFormResetCallback);
  setFormAssociatedUpgradeHook(nullptr);
}

// --- custom-elements/element-internals-shadowroot.html --------------------------------------------

TEST(WptCustomElements, ElementInternalsShadowRoot) {
  Env env;
  RefPtr<ElementInternals> internals;
  ShadowRootMode mode = ShadowRootMode::Closed;
  auto c = env.ctor();
  c->body = [&](Element& e, ExceptionState& es) {
    internals = e.attachInternals(es);
    EXPECT_EQ(internals->shadowRoot(), nullptr);
    ShadowRootInit init;
    init.mode = mode;
    e.attachShadow(init, es);
    return !es.hadException();
  };
  EXPECT_TRUE(env.define("x-sr", c));
  RefPtr<Element> el = env.create("x-sr");
  ASSERT_TRUE(internals);
  // Closed roots are revealed to the element's internals.
  EXPECT_EQ(internals->shadowRoot(), el->authorShadowRoot());
  EXPECT_EQ(el->shadowRoot(), nullptr);
  mode = ShadowRootMode::Open;
  RefPtr<Element> open = env.create("x-sr");
  EXPECT_EQ(internals->shadowRoot(), open->shadowRoot());
  // A root attached before the upgrade is not available to internals.
  RefPtr<Element> pre = env.doc->createElement(QualifiedName::html(AtomicString("x-pre")), false);
  ShadowRootInit closed;
  closed.mode = ShadowRootMode::Closed;
  pre->attachShadow(closed, ignored);
  RefPtr<ElementInternals> preInternals;
  auto cp = env.ctor();
  cp->body = [&](Element& e, ExceptionState& es) {
    preInternals = e.attachInternals(es);
    return true;
  };
  EXPECT_TRUE(env.define("x-pre", cp));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*pre);
  }
  ASSERT_TRUE(preInternals);
  EXPECT_EQ(pre->customElementState(), Element::kCustom);
  EXPECT_EQ(preInternals->shadowRoot(), nullptr);
  // disabledFeatures: ["shadow"]: attachShadow throws, and an element that
  // already has a shadow root fails to upgrade.
  auto cd = env.ctor();
  cd->props.disableShadow = true;
  RefPtr<Element> hosted = env.doc->createElement(QualifiedName::html(AtomicString("x-noshadow")), false);
  hosted->attachShadow(ShadowRootInit{}, ignored);
  EXPECT_TRUE(env.define("x-noshadow", cd));
  RefPtr<Element> fresh = env.create("x-noshadow");
  EXPECT_DOM_THROW(NotSupportedError, fresh->attachShadow(ShadowRootInit{}, es_));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*hosted);
  }
  EXPECT_EQ(hosted->customElementState(), Element::kFailed);
  EXPECT_EQ(cd->reports, 1);
  EXPECT_EQ(cd->constructed, 1);  // only `fresh`; the upgrade threw before constructing
  // A declarative root is reused by attachShadow in the constructor (same
  // mode), emptied, and stays unavailable to internals.
  RefPtr<Element> decl = env.doc->createElement(QualifiedName::html(AtomicString("x-decl")), false);
  ShadowRootInit dinit;
  ShadowRoot* droot = decl->attachShadowRoot(dinit, true, ignored);
  ASSERT_TRUE(droot);
  droot->appendChildInternal(env.create("span"));
  ShadowRoot* returned = nullptr;
  RefPtr<ElementInternals> dInternals;
  auto cdl = env.ctor();
  cdl->body = [&](Element& e, ExceptionState& es) {
    dInternals = e.attachInternals(es);
    returned = e.attachShadowRoot(ShadowRootInit{}, false, es);
    return !es.hadException();
  };
  EXPECT_TRUE(env.define("x-decl", cdl));
  {
    CEReactionsScope scope;
    env.registry->upgrade(*decl);
  }
  EXPECT_EQ(returned, droot);
  EXPECT_FALSE(droot->hasChildNodes());
  EXPECT_FALSE(droot->isDeclarative());
  EXPECT_EQ(dInternals->shadowRoot(), nullptr);
  // A second attachShadow on a non-declarative root throws.
  EXPECT_DOM_THROW(NotSupportedError, decl->attachShadow(ShadowRootInit{}, es_));
}

// --- custom-elements/state/custom-state-set.html --------------------------------------------------

TEST(WptCustomElements, CustomStateSet) {
  Env env;
  PseudoHost host;
  env.doc->setRenderingHost(&host);
  RefPtr<ElementInternals> internals;
  auto c = env.ctor();
  c->body = [&](Element& e, ExceptionState& es) {
    internals = e.attachInternals(es);
    return true;
  };
  EXPECT_TRUE(env.define("x-state", c));
  RefPtr<Element> el = env.create("x-state");
  ASSERT_TRUE(internals);
  CustomStateSet& states = internals->states();
  EXPECT_EQ(&states, &internals->states());  // [SameObject]
  EXPECT_EQ(states.size(), 0u);
  host.states.clear();
  states.setlikeAdd("foo");
  states.setlikeAdd("bar");
  states.setlikeAdd("foo");  // already present: no change
  EXPECT_EQ(states.size(), 2u);
  EXPECT_TRUE(el->hasCustomState(AtomicString("foo")));
  EXPECT_FALSE(el->hasCustomState(AtomicString("--foo")));
  // Any string is accepted (the dashed-ident requirement was dropped).
  states.setlikeAdd("--dashed");
  states.setlikeAdd("with space");
  EXPECT_TRUE(states.setlikeHas("with space"));
  std::vector<String> expected = {"foo", "bar", "--dashed", "with space"};
  EXPECT_TRUE(states.setlikeEntries() == expected);  // insertion order
  EXPECT_TRUE(states.setlikeDelete("bar"));
  EXPECT_FALSE(states.setlikeDelete("bar"));
  EXPECT_FALSE(el->hasCustomState(AtomicString("bar")));
  int notified = 0;
  for (auto& [e, s] : host.states)
    if (e == el.get() && s == PseudoState::CustomState) ++notified;
  EXPECT_EQ(notified, 5);  // foo, bar, --dashed, with space, delete bar
  states.setlikeClear();
  EXPECT_EQ(states.size(), 0u);
  EXPECT_FALSE(el->hasCustomState(AtomicString("foo")));
  // An element without internals has no custom states.
  EXPECT_FALSE(env.create("div")->hasCustomState(AtomicString("foo")));
  // The set outlives its element safely.
  RefPtr<CustomStateSet> kept = &states;
  internals = nullptr;
  el = nullptr;
  env.doc->setRenderingHost(nullptr);
  kept->setlikeAdd("after");
  EXPECT_TRUE(kept->setlikeHas("after"));
}
