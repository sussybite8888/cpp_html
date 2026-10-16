// Custom elements (HTML §4.13): registry, definitions, reactions.
//
// The JS constructor and lifecycle callbacks are held behind
// CustomElementConstructor (implemented by the js module). Reactions are
// queued on the element and run by CEReactionsScope (RAII guard that the
// generated bindings create around [CEReactions] operations) or at the
// microtask checkpoint for the backup element queue.
#pragma once

#include <map>
#include <optional>
#include <vector>

#include "dom/element.h"

namespace web::dom {

class CustomElementRegistry;

class CustomElementConstructor : public RefCounted<CustomElementConstructor> {
 public:
  ~CustomElementConstructor() override = default;
  // Runs the constructor for an upgrade (HTML "upgrade an element" step 8) or
  // for createElement; `element` is the element being upgraded. Returns false
  // (and sets es) if the constructor threw or violated the requirements.
  virtual bool construct(Element& element, ExceptionState& es) = 0;
  // Creates a new element by calling `new C()` (HTML "create an element" step 6).
  virtual RefPtr<Element> createElement(Document& document, ExceptionState& es) = 0;
  virtual void invokeCallback(const char* name, Element& element, const std::vector<String>& args) = 0;
  virtual bool hasCallback(const char* name) const = 0;
  virtual bool isSameConstructor(const CustomElementConstructor& other) const = 0;
  virtual void traceJS(JSTracer&) const {}
};

class CustomElementDefinition : public RefCounted<CustomElementDefinition> {
 public:
  AtomicString name;        // valid custom element name
  AtomicString localName;   // same as name, or the built-in for customized built-ins
  RefPtr<CustomElementConstructor> constructor;
  std::vector<AtomicString> observedAttributes;
  bool observesAllAttributes = false;  // observedAttributes absent -> none; this flag unused
  bool disableShadow = false, disableInternals = false;
  bool formAssociated = false;
  std::vector<RefPtr<Element>> constructionStack;
  bool hasConnectedCallback = false, hasDisconnectedCallback = false, hasAdoptedCallback = false,
       hasAttributeChangedCallback = false, hasFormAssociatedCallback = false, hasFormResetCallback = false,
       hasFormDisabledCallback = false, hasFormStateRestoreCallback = false;
  bool isCustomizedBuiltIn() const { return name != localName; }
  bool observesAttribute(const AtomicString& attr) const;
};

class CustomElementRegistry final : public RefCounted<CustomElementRegistry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct DefineOptions {
    AtomicString extends;  // customized built-in
  };
  CustomElementRegistry();
  void define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const std::vector<AtomicString>& observedAttributes,
              const DefineOptions& options, bool disableShadow, bool disableInternals, bool formAssociated, ExceptionState& es);
  CustomElementDefinition* get(const AtomicString& name) const;
  CustomElementDefinition* lookup(const AtomicString& namespaceURI, const AtomicString& localName, const AtomicString& isValue) const;
  CustomElementDefinition* definitionForConstructor(const CustomElementConstructor& ctor) const;
  AtomicString getName(const CustomElementConstructor& ctor) const;
  // whenDefined returns a promise: the js module wires it through this hook.
  void addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback);
  void upgrade(Node& root);
  bool isDefining() const { return elementDefinitionIsRunning_; }
  // HTML "try to upgrade an element": queues an upgrade reaction if a
  // definition exists.
  void tryToUpgrade(Element& element);
  static bool isValidCustomElementName(const AtomicString& name);
  void traceJS(JSTracer& tracer) const override;

 private:
  std::map<AtomicString, RefPtr<CustomElementDefinition>> definitions_;
  std::map<AtomicString, std::vector<std::function<void()>>> whenDefined_;
  bool elementDefinitionIsRunning_ = false;
};

// Reactions.
class CustomElementReactionQueue {
 public:
  // Enqueue a callback reaction (connected/disconnected/adopted/attributeChanged).
  static void enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args);
  static void enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition);
  // Processes an element's queue (HTML "invoke custom element reactions").
  static void invokeReactions(Element& element);
  // Backup element queue processing (microtask).
  static void processBackupQueue();
  static void elementWillBeDestroyed(Element& element);
};

// RAII guard for [CEReactions]: pushes an element queue on construction and
// invokes reactions for every element in it on destruction.
class CEReactionsScope {
 public:
  CEReactionsScope();
  ~CEReactionsScope();
  static CEReactionsScope* current();
  void enqueue(Element& element);

 private:
  std::vector<RefPtr<Element>> queue_;
  CEReactionsScope* previous_;
};

// HTML "upgrade an element".
void upgradeElement(Element& element, CustomElementDefinition& definition);

}  // namespace web::dom
