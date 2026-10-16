// Custom elements (HTML §4.13).
// Owner: dom-core-shadow-custom (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- Custom elements (skeleton) ------------------------------------------------------------------

bool CustomElementDefinition::observesAttribute(const AtomicString& attr) const {
  return std::find(observedAttributes.begin(), observedAttributes.end(), attr) != observedAttributes.end();
}

CustomElementRegistry::CustomElementRegistry() = default;

bool CustomElementRegistry::isValidCustomElementName(const AtomicString& name) {
  if (name.isEmpty() || !isASCIILower(name[0]) || !name.string().contains(u'-')) return false;
  for (char16_t c : name.view())
    if (isASCIIUpper(c)) return false;
  static const char* const kReserved[] = {"annotation-xml", "color-profile", "font-face", "font-face-src", "font-face-uri",
                                          "font-face-format", "font-face-name", "missing-glyph"};
  for (const char* r : kReserved)
    if (name == r) return false;
  return true;
}

void CustomElementRegistry::define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor,
                                   const std::vector<AtomicString>& observedAttributes, const DefineOptions& options, bool disableShadow,
                                   bool disableInternals, bool formAssociated, ExceptionState& es) {
  if (!isValidCustomElementName(name)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "\"" + name.string() + "\" is not a valid custom element name");
    return;
  }
  if (definitions_.count(name)) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "the name \"" + name.string() + "\" has already been used with this registry");
    return;
  }
  if (definitionForConstructor(*constructor)) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "this constructor has already been used with this registry");
    return;
  }
  auto def = makeRef<CustomElementDefinition>();
  def->name = name;
  def->localName = options.extends.isNull() ? name : options.extends;
  def->constructor = std::move(constructor);
  def->observedAttributes = observedAttributes;
  def->disableShadow = disableShadow;
  def->disableInternals = disableInternals;
  def->formAssociated = formAssociated;
  def->hasConnectedCallback = def->constructor->hasCallback("connectedCallback");
  def->hasDisconnectedCallback = def->constructor->hasCallback("disconnectedCallback");
  def->hasAdoptedCallback = def->constructor->hasCallback("adoptedCallback");
  def->hasAttributeChangedCallback = def->constructor->hasCallback("attributeChangedCallback");
  definitions_[name] = def;
  auto it = whenDefined_.find(name);
  if (it != whenDefined_.end()) {
    auto callbacks = std::move(it->second);
    whenDefined_.erase(it);
    for (auto& cb : callbacks) cb();
  }
}

CustomElementDefinition* CustomElementRegistry::get(const AtomicString& name) const {
  auto it = definitions_.find(name);
  return it == definitions_.end() ? nullptr : it->second.get();
}

CustomElementDefinition* CustomElementRegistry::lookup(const AtomicString& namespaceURI, const AtomicString& localName, const AtomicString& isValue) const {
  if (namespaceURI != ns_names::kHTML) return nullptr;
  for (auto& [name, def] : definitions_) {
    if (def->localName != localName) continue;
    if (def->name == localName || def->name == isValue) return def.get();
  }
  return nullptr;
}

CustomElementDefinition* CustomElementRegistry::definitionForConstructor(const CustomElementConstructor& ctor) const {
  for (auto& [name, def] : definitions_)
    if (def->constructor->isSameConstructor(ctor)) return def.get();
  return nullptr;
}

AtomicString CustomElementRegistry::getName(const CustomElementConstructor& ctor) const {
  CustomElementDefinition* def = definitionForConstructor(ctor);
  return def ? def->name : AtomicString::null();
}

void CustomElementRegistry::addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback) {
  if (definitions_.count(name)) {
    callback();
    return;
  }
  whenDefined_[name].push_back(std::move(callback));
}

void CustomElementRegistry::upgrade(Node& root) {
  for (Node* n = &root; n; n = ShadowIncludingTraversal::next(*n, &root))
    if (n->isElementNode()) tryToUpgrade(static_cast<Element&>(*n));
}

void CustomElementRegistry::tryToUpgrade(Element& element) {
  if (element.customElementState() != Element::kUndefined) return;
  if (CustomElementDefinition* def = lookup(element.namespaceURI(), element.localName(), element.isValue()))
    CustomElementReactionQueue::enqueueUpgradeReaction(element, *def);
}

void CustomElementRegistry::traceJS(JSTracer& tracer) const {
  for (auto& [name, def] : definitions_)
    if (def->constructor) def->constructor->traceJS(tracer);
}

namespace {
CEReactionsScope* g_currentScope = nullptr;
struct PendingReaction {
  enum class Kind { Upgrade, Callback } kind;
  RefPtr<CustomElementDefinition> definition;
  std::string callback;
  std::vector<String> args;
};
std::unordered_map<Element*, std::vector<PendingReaction>>& reactionQueues() {
  static auto* q = new std::unordered_map<Element*, std::vector<PendingReaction>>();
  return *q;
}
std::vector<RefPtr<Element>>& backupQueue() {
  static auto* q = new std::vector<RefPtr<Element>>();
  return *q;
}
bool g_backupQueueScheduled = false;

void enqueueElement(Element& element) {
  if (CEReactionsScope* scope = CEReactionsScope::current()) {
    scope->enqueue(element);
    return;
  }
  backupQueue().push_back(&element);
  if (!g_backupQueueScheduled) {
    g_backupQueueScheduled = true;
    element.document().eventLoop().queueMicrotask([] { CustomElementReactionQueue::processBackupQueue(); });
  }
}
}  // namespace

void CustomElementReactionQueue::enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args) {
  CustomElementDefinition* def = element.customElementDefinition();
  if (!def || !def->constructor->hasCallback(callback)) return;
  reactionQueues()[&element].push_back({PendingReaction::Kind::Callback, def, callback, std::move(args)});
  enqueueElement(element);
}

void CustomElementReactionQueue::enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition) {
  reactionQueues()[&element].push_back({PendingReaction::Kind::Upgrade, &definition, "", {}});
  enqueueElement(element);
}

void CustomElementReactionQueue::invokeReactions(Element& element) {
  auto it = reactionQueues().find(&element);
  if (it == reactionQueues().end()) return;
  auto reactions = std::move(it->second);
  reactionQueues().erase(it);
  for (PendingReaction& r : reactions) {
    if (r.kind == PendingReaction::Kind::Upgrade)
      upgradeElement(element, *r.definition);
    else if (r.definition && r.definition->constructor)
      r.definition->constructor->invokeCallback(r.callback.c_str(), element, r.args);
  }
}

void CustomElementReactionQueue::processBackupQueue() {
  g_backupQueueScheduled = false;
  auto queue = std::move(backupQueue());
  backupQueue().clear();
  for (auto& e : queue) invokeReactions(*e);
}

void CustomElementReactionQueue::elementWillBeDestroyed(Element& element) { reactionQueues().erase(&element); }

CEReactionsScope::CEReactionsScope() : previous_(g_currentScope) { g_currentScope = this; }
CEReactionsScope::~CEReactionsScope() {
  g_currentScope = previous_;
  for (auto& e : queue_) CustomElementReactionQueue::invokeReactions(*e);
}
CEReactionsScope* CEReactionsScope::current() { return g_currentScope; }
void CEReactionsScope::enqueue(Element& element) { queue_.push_back(&element); }

void upgradeElement(Element& element, CustomElementDefinition& definition) {
  if (element.customElementState() != Element::kUndefined) return;
  element.setCustomElementDefinition(&definition);
  element.setCustomElementState(Element::kFailed);
  // attributeChangedCallback for existing attributes, connectedCallback if connected.
  for (const Attribute& a : element.attributes())
    if (definition.observesAttribute(a.name.localName()))
      definition.constructor->invokeCallback("attributeChangedCallback", element,
                                             {a.name.localName().string(), String(), a.value.string(), a.name.namespaceURI().string()});
  ExceptionState es;
  if (!definition.constructor->construct(element, es)) {
    element.setCustomElementState(Element::kFailed);
    return;
  }
  element.setCustomElementState(Element::kCustom);
  if (element.isConnected() && definition.hasConnectedCallback) definition.constructor->invokeCallback("connectedCallback", element, {});
  if (element.document().renderingHost()) element.document().renderingHost()->pseudoStateChanged(element, PseudoState::Defined);
}

}  // namespace web::dom
