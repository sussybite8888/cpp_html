// Custom elements (HTML §4.13): registry, definitions, reactions.
//
// The JS constructor and lifecycle callbacks are held behind
// CustomElementConstructor (implemented by the js module). Reactions are
// queued on the element and run by CEReactionsScope (RAII guard that the
// generated bindings create around [CEReactions] operations) or at the
// microtask checkpoint for the backup element queue.
//
// [HTMLConstructor] contract (docs/design/js.md §5): upgrade pushes the
// element on CustomElementDefinition::constructionStack and calls
// constructor->construct(element); the HTML element constructor takes the
// top entry and replaces it with nullptr, the "already constructed" marker.
// With an empty stack it creates the element through
// Document::createElementForHTMLConstructor(definition).
#pragma once

#include <deque>
#include <map>
#include <optional>
#include <variant>
#include <vector>

#include "base/promise.h"
#include "dom/element.h"

namespace web {
class EventLoop;
}

namespace web::dom {

class CustomElementRegistry;

// One argument of a lifecycle callback: null, a string (attribute names and
// values; a null String converts to null), a boolean (formDisabledCallback),
// a node (adoptedCallback's documents, formAssociatedCallback's form) or an
// arbitrary JS value (formStateRestoreCallback's state).
using CustomElementCallbackArg = std::variant<std::monostate, String, bool, RefPtr<Node>, JSValueSlot>;

// What "define" step 14 reads from the constructor (HTML §4.13.4).
struct CustomElementDefinitionProperties {
  std::vector<AtomicString> observedAttributes;
  bool disableShadow = false, disableInternals = false, formAssociated = false;
};

class CustomElementConstructor : public RefCounted<CustomElementConstructor> {
 public:
  ~CustomElementConstructor() override = default;
  // Runs the constructor for an upgrade (HTML "upgrade an element" step 9.3)
  // with `element` on top of the definition's construction stack. Returns
  // false (and sets es) if the constructor threw or did not return element.
  virtual bool construct(Element& element, ExceptionState& es) = 0;
  // Creates a new element by calling `new C()` (DOM "create an element" step 6.1).
  virtual RefPtr<Element> createElement(Document& document, ExceptionState& es) = 0;
  virtual void invokeCallback(const char* name, Element& element, const std::vector<String>& args) = 0;
  // Typed form used by the reaction queue; the default converts to strings
  // (null for non-string arguments) and calls the overload above.
  virtual void invokeCallback(const char* name, Element& element, const std::vector<CustomElementCallbackArg>& args);
  virtual bool hasCallback(const char* name) const = 0;
  virtual bool isSameConstructor(const CustomElementConstructor& other) const = 0;
  // HTML §4.13.4 define step 14 (Get "prototype", lifecycle callbacks,
  // observedAttributes, disabledFeatures, formAssociated); false + es when a
  // getter or conversion threw. The default reports no extra properties.
  virtual bool readDefinitionProperties(CustomElementDefinitionProperties& out, ExceptionState& es) { return true; }
  // The constructor as a JS value (whenDefined resolves with it).
  virtual JSValueSlot value() const { return JSValueSlot(); }
  // Reports an exception thrown by construct()/createElement() (HTML
  // "report the exception"). The default forwards non-JS exceptions to the
  // document's ScriptHost; a JS-backed constructor reports pending JS errors.
  virtual void reportException(Element& element, ExceptionState& es);
  virtual void traceJS(JSTracer&) const {}
};

class CustomElementDefinition : public RefCounted<CustomElementDefinition> {
 public:
  AtomicString name;        // valid custom element name
  AtomicString localName;   // same as name, or the built-in for customized built-ins
  RefPtr<CustomElementConstructor> constructor;
  std::vector<AtomicString> observedAttributes;
  bool observesAllAttributes = false;  // unused (observedAttributes is the list)
  bool disableShadow = false, disableInternals = false;
  bool formAssociated = false;
  // HTML "construction stack"; a null entry is the "already constructed" marker.
  std::vector<RefPtr<Element>> constructionStack;
  bool hasConnectedCallback = false, hasDisconnectedCallback = false, hasAdoptedCallback = false,
       hasAttributeChangedCallback = false, hasFormAssociatedCallback = false, hasFormResetCallback = false,
       hasFormDisabledCallback = false, hasFormStateRestoreCallback = false, hasConnectedMoveCallback = false;
  bool isCustomizedBuiltIn() const { return name != localName; }
  bool observesAttribute(const AtomicString& attr) const;
  bool hasLifecycleCallback(const char* name) const;
};

class CustomElementRegistry final : public RefCounted<CustomElementRegistry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct DefineOptions {
    AtomicString extends;  // customized built-in
  };
  CustomElementRegistry();
  // HTML §4.13.4 define(); `document` is the relevant global's document
  // (upgrade candidates). The constructor's readDefinitionProperties() runs
  // at step 14, after the name checks.
  void define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const DefineOptions& options, Document* document,
              ExceptionState& es);
  // Wave-0 form: the properties were read by the caller.
  void define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const std::vector<AtomicString>& observedAttributes,
              const DefineOptions& options, bool disableShadow, bool disableInternals, bool formAssociated, ExceptionState& es);
  CustomElementDefinition* get(const AtomicString& name) const;
  CustomElementDefinition* lookup(const AtomicString& namespaceURI, const AtomicString& localName, const AtomicString& isValue) const;
  CustomElementDefinition* definitionForConstructor(const CustomElementConstructor& ctor) const;
  AtomicString getName(const CustomElementConstructor& ctor) const;
  // whenDefined(name): the same promise for a name until it is defined;
  // rejected with SyntaxError for invalid names.
  RefPtr<Promise> whenDefined(const AtomicString& name);
  // C++ form of whenDefined (runs now when already defined).
  void addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback);
  void upgrade(Node& root);
  bool isDefining() const { return elementDefinitionIsRunning_; }
  // Registry the document created with `associate()` (null when none).
  void setAssociatedDocument(Document* d) { document_ = d; }
  // HTML "try to upgrade an element": queues an upgrade reaction if a
  // definition exists.
  void tryToUpgrade(Element& element);
  static bool isValidCustomElementName(const AtomicString& name);
  void traceJS(JSTracer& tracer) const override;

 private:
  using ReadProperties = std::function<bool(CustomElementDefinitionProperties&, ExceptionState&)>;
  void defineImpl(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const DefineOptions& options, Document* document,
                  const ReadProperties& read, ExceptionState& es);
  std::map<AtomicString, RefPtr<CustomElementDefinition>> definitions_;
  std::map<AtomicString, std::vector<std::function<void()>>> whenDefined_;
  std::map<AtomicString, WrapperRef<Promise>> whenDefinedPromises_;
  Document* document_ = nullptr;
  bool elementDefinitionIsRunning_ = false;
};

// One element's reaction queue (stored in the element's rare data).
struct CustomElementReaction {
  RefPtr<CustomElementDefinition> definition;  // non-null
  bool upgrade = false;
  const char* callback = nullptr;
  std::vector<CustomElementCallbackArg> args;
};
struct CustomElementReactionQueueData {
  std::deque<CustomElementReaction> reactions;
};

// Reactions.
class CustomElementReactionQueue {
 public:
  // Enqueue a callback reaction (connected/disconnected/adopted/attributeChanged/form*).
  static void enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args);
  static void enqueueCallbackReaction(Element& element, const char* callback, std::vector<CustomElementCallbackArg> args);
  static void enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition);
  // Processes an element's queue (HTML "invoke custom element reactions").
  static void invokeReactions(Element& element);
  // Backup element queue processing (microtask).
  static void processBackupQueue();
  static void elementWillBeDestroyed(Element& element);
  // Drops queued elements of a dying document (`loop`: its own event loop).
  static void documentWillBeDestroyed(Document& document, EventLoop* loop);
};

// RAII guard for [CEReactions]: pushes an element queue on construction and
// invokes reactions for every element in it on destruction.
class CEReactionsScope {
 public:
  CEReactionsScope();
  ~CEReactionsScope();
  CEReactionsScope(const CEReactionsScope&) = delete;
  CEReactionsScope& operator=(const CEReactionsScope&) = delete;
  static CEReactionsScope* current();
  void enqueue(Element& element);

 private:
  std::vector<RefPtr<Element>> queue_;
  CEReactionsScope* previous_;
};

// HTML "upgrade an element"; false + es when the constructor failed (the
// element is then "failed" with an empty reaction queue).
bool upgradeElement(Element& element, CustomElementDefinition& definition, ExceptionState& es);
void upgradeElement(Element& element, CustomElementDefinition& definition);
// HTML "look up a custom element definition" in the document's registry.
CustomElementDefinition* lookupCustomElementDefinition(const Document& document, const AtomicString& namespaceURI,
                                                       const AtomicString& localName, const AtomicString& isValue);
// HTML "try to upgrade an element" with the element's node document's registry.
void tryToUpgradeElement(Element& element);
// Upgrade step 10 for form-associated custom elements (reset the form owner,
// formAssociatedCallback / formDisabledCallback); installed by html forms.
using FormAssociatedUpgradeHook = void (*)(Element& element);
void setFormAssociatedUpgradeHook(FormAssociatedUpgradeHook hook);

// CustomStateSet (HTML §4.13.7.4): setlike<DOMString>; changes invalidate :state().
class CustomStateSet final : public RefCounted<CustomStateSet>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit CustomStateSet(Element& element) : element_(&element) {}
  std::vector<String> setlikeEntries() const { return states_; }
  bool setlikeHas(const String& state) const;
  void setlikeAdd(const String& state);
  bool setlikeDelete(const String& state);
  void setlikeClear();
  size_t size() const { return states_.size(); }
  const ScriptWrappable* wrapperOwner() const override;
  void elementDestroyed() { element_ = nullptr; }

 private:
  void changed();
  Element* element_;
  std::vector<String> states_;  // insertion order
};

// ElementInternals (HTML §4.13.7): the dom half. Form association, validity
// and ARIA reflection are added by html (formAssociationData slot).
class ElementInternals final : public RefCounted<ElementInternals>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit ElementInternals(Element& target) : target_(&target) {}
  Element* targetElement() const { return target_; }
  // shadowRoot getter: the target's shadow root when available to internals.
  ShadowRoot* shadowRoot() const;
  CustomStateSet& states();
  // True when the target is a form-associated custom element.
  bool isFormAssociated() const;
  RefCountedBase* formAssociationData() const { return formData_.get(); }
  void setFormAssociationData(RefPtr<RefCountedBase> d) { formData_ = std::move(d); }
  const ScriptWrappable* wrapperOwner() const override;
  void elementDestroyed();

 private:
  Element* target_;
  RefPtr<CustomStateSet> states_;
  RefPtr<RefCountedBase> formData_;
};

}  // namespace web::dom
