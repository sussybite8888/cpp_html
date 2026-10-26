// Custom elements (HTML §4.13): registry, upgrades, reaction queues,
// ElementInternals and CustomStateSet.
#include "dom/custom_elements.h"

#include <algorithm>
#include <cstring>

#include "base/string_utils.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"

namespace web::dom {

namespace {
const char* const kLifecycleCallbacks[] = {"connectedCallback",       "disconnectedCallback", "adoptedCallback",
                                           "attributeChangedCallback", "connectedMoveCallback"};
const char* const kFormCallbacks[] = {"formAssociatedCallback", "formResetCallback", "formDisabledCallback", "formStateRestoreCallback"};
FormAssociatedUpgradeHook g_formAssociatedUpgradeHook = nullptr;
}  // namespace

void setFormAssociatedUpgradeHook(FormAssociatedUpgradeHook hook) { g_formAssociatedUpgradeHook = hook; }

// --- CustomElementConstructor defaults ----------------------------------------------------

void CustomElementConstructor::invokeCallback(const char* name, Element& element, const std::vector<CustomElementCallbackArg>& args) {
  std::vector<String> strings;
  for (const auto& a : args) strings.push_back(std::holds_alternative<String>(a) ? std::get<String>(a) : String());
  invokeCallback(name, element, strings);
}

void CustomElementConstructor::reportException(Element& element, ExceptionState& es) {
  // HTML "report the exception" for C++-side failures; a pending JS
  // exception is reported by the js implementation.
  if (es.hadException() && !es.isJSException()) element.document().reportException(es.message(), element.document().url(), 0, 0);
  es.clear();
}

// --- definitions ----------------------------------------------------------------------------

bool CustomElementDefinition::observesAttribute(const AtomicString& attr) const {
  return std::find(observedAttributes.begin(), observedAttributes.end(), attr) != observedAttributes.end();
}

bool CustomElementDefinition::hasLifecycleCallback(const char* n) const {
  auto is = [n](const char* s) { return std::strcmp(n, s) == 0; };
  if (is("connectedCallback")) return hasConnectedCallback;
  if (is("disconnectedCallback")) return hasDisconnectedCallback;
  if (is("adoptedCallback")) return hasAdoptedCallback;
  if (is("attributeChangedCallback")) return hasAttributeChangedCallback;
  if (is("connectedMoveCallback")) return hasConnectedMoveCallback;
  if (!formAssociated) return false;
  if (is("formAssociatedCallback")) return hasFormAssociatedCallback;
  if (is("formResetCallback")) return hasFormResetCallback;
  if (is("formDisabledCallback")) return hasFormDisabledCallback;
  if (is("formStateRestoreCallback")) return hasFormStateRestoreCallback;
  return false;
}

CustomElementRegistry::CustomElementRegistry() = default;

bool CustomElementRegistry::isValidCustomElementName(const AtomicString& name) {
  // HTML §4.13.3 "valid custom element name" (2025 relaxation, as Chrome
  // 155 and 156: behaviors.chrome.json "ceNames"): a valid element local name that
  // starts with an ASCII lower alpha, contains '-', no ASCII upper alpha, and
  // is not a reserved name.
  if (name.isEmpty() || !isASCIILower(name[0]) || !isValidElementLocalName(name.view()) || !name.string().contains(u'-')) return false;
  for (char16_t c : name.view())
    if (isASCIIUpper(c)) return false;
  static const char* const kReserved[] = {"annotation-xml", "color-profile", "font-face", "font-face-src", "font-face-uri",
                                          "font-face-format", "font-face-name", "missing-glyph"};
  for (const char* r : kReserved)
    if (name == r) return false;
  return true;
}

void CustomElementRegistry::define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const DefineOptions& options,
                                   Document* document, ExceptionState& es) {
  CustomElementConstructor* ctor = constructor.get();
  defineImpl(name, std::move(constructor), options, document,
             [ctor](CustomElementDefinitionProperties& p, ExceptionState& e) { return ctor->readDefinitionProperties(p, e); }, es);
}

void CustomElementRegistry::define(const AtomicString& name, RefPtr<CustomElementConstructor> constructor,
                                   const std::vector<AtomicString>& observedAttributes, const DefineOptions& options, bool disableShadow,
                                   bool disableInternals, bool formAssociated, ExceptionState& es) {
  defineImpl(name, std::move(constructor), options, document_,
             [&](CustomElementDefinitionProperties& p, ExceptionState&) {
               p.observedAttributes = observedAttributes;
               p.disableShadow = disableShadow;
               p.disableInternals = disableInternals;
               p.formAssociated = formAssociated;
               return true;
             },
             es);
}

void CustomElementRegistry::defineImpl(const AtomicString& name, RefPtr<CustomElementConstructor> constructor, const DefineOptions& options,
                                       Document* document, const ReadProperties& read, ExceptionState& es) {
  // HTML §4.13.4 define().
  if (!constructor) {
    es.throwTypeError("The provided value is not a constructor.");
    return;
  }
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
  AtomicString localName = name;
  if (!options.extends.isNull()) {
    if (isValidCustomElementName(options.extends)) {
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "\"" + options.extends.string() + "\" is a valid custom element name");
      return;
    }
    const char* iface = html_names::interfaceForTag(options.extends);
    if (!iface || std::strcmp(iface, "HTMLUnknownElement") == 0) {
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "\"" + options.extends.string() + "\" is an HTMLUnknownElement");
      return;
    }
    localName = options.extends;
  }
  if (elementDefinitionIsRunning_) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "this CustomElementRegistry is already defining a custom element");
    return;
  }
  elementDefinitionIsRunning_ = true;
  CustomElementDefinitionProperties props;
  bool ok = read(props, es);
  elementDefinitionIsRunning_ = false;
  if (!ok || es.hadException()) return;
  auto def = makeRef<CustomElementDefinition>();
  def->name = name;
  def->localName = localName;
  def->constructor = std::move(constructor);
  def->observedAttributes = std::move(props.observedAttributes);
  def->disableShadow = props.disableShadow;
  def->disableInternals = props.disableInternals;
  def->formAssociated = props.formAssociated;
  CustomElementConstructor& ctor = *def->constructor;
  bool* lifecycle[] = {&def->hasConnectedCallback, &def->hasDisconnectedCallback, &def->hasAdoptedCallback,
                       &def->hasAttributeChangedCallback, &def->hasConnectedMoveCallback};
  for (size_t i = 0; i < 5; ++i) *lifecycle[i] = ctor.hasCallback(kLifecycleCallbacks[i]);
  if (!def->hasAttributeChangedCallback) def->observedAttributes.clear();
  bool* form[] = {&def->hasFormAssociatedCallback, &def->hasFormResetCallback, &def->hasFormDisabledCallback, &def->hasFormStateRestoreCallback};
  for (size_t i = 0; i < 4; ++i) *form[i] = def->formAssociated && ctor.hasCallback(kFormCallbacks[i]);
  definitions_[name] = def;
  // Upgrade candidates: shadow-including descendants of the document in
  // shadow-including tree order.
  if (!document) document = document_;
  if (document) {
    std::vector<RefPtr<Element>> candidates;
    for (Node* n = document; n; n = ShadowIncludingTraversal::next(*n, document)) {
      if (!n->isElementNode()) continue;
      auto* e = static_cast<Element*>(n);
      if (e->namespaceURI() == ns_names::kHTML && e->localName() == localName && (options.extends.isNull() || e->isValue() == name))
        candidates.push_back(e);
    }
    for (auto& e : candidates) CustomElementReactionQueue::enqueueUpgradeReaction(*e, *def);
  }
  if (auto it = whenDefinedPromises_.find(name); it != whenDefinedPromises_.end()) {
    RefPtr<Promise> promise = it->second.refPtr();
    whenDefinedPromises_.erase(it);
    if (promise) promise->resolve(def->constructor->value());
  }
  if (auto it = whenDefined_.find(name); it != whenDefined_.end()) {
    auto callbacks = std::move(it->second);
    whenDefined_.erase(it);
    for (auto& cb : callbacks)
      if (cb) cb();
  }
}

CustomElementDefinition* CustomElementRegistry::get(const AtomicString& name) const {
  auto it = definitions_.find(name);
  return it == definitions_.end() ? nullptr : it->second.get();
}

CustomElementDefinition* CustomElementRegistry::lookup(const AtomicString& namespaceURI, const AtomicString& localName,
                                                       const AtomicString& isValue) const {
  // HTML "look up a custom element definition" steps 4-6.
  if (namespaceURI != ns_names::kHTML) return nullptr;
  if (auto it = definitions_.find(localName); it != definitions_.end() && it->second->localName == localName) return it->second.get();
  if (isValue.isNull()) return nullptr;
  if (auto it = definitions_.find(isValue); it != definitions_.end() && it->second->localName == localName) return it->second.get();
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

RefPtr<Promise> CustomElementRegistry::whenDefined(const AtomicString& name) {
  // HTML §4.13.4 whenDefined().
  if (!isValidCustomElementName(name)) {
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(DOMExceptionCode::SyntaxError, "\"" + name.string() + "\" is not a valid custom element name");
    return p;
  }
  if (CustomElementDefinition* def = get(name)) return Promise::resolved(def->constructor->value());
  auto it = whenDefinedPromises_.find(name);
  if (it == whenDefinedPromises_.end()) it = whenDefinedPromises_.emplace(name, Promise::create()).first;
  return it->second.refPtr();
}

void CustomElementRegistry::addWhenDefinedCallback(const AtomicString& name, std::function<void()> callback) {
  if (definitions_.count(name)) {
    if (callback) callback();
    return;
  }
  whenDefined_[name].push_back(std::move(callback));
}

void CustomElementRegistry::upgrade(Node& root) {
  // HTML §4.13.4 upgrade(root).
  std::vector<RefPtr<Element>> candidates;
  for (Node* n = &root; n; n = ShadowIncludingTraversal::next(*n, &root))
    if (n->isElementNode()) candidates.push_back(static_cast<Element*>(n));
  for (auto& e : candidates) tryToUpgradeElement(*e);
}

void CustomElementRegistry::tryToUpgrade(Element& element) {
  if (CustomElementDefinition* def = lookup(element.namespaceURI(), element.localName(), element.isValue()))
    CustomElementReactionQueue::enqueueUpgradeReaction(element, *def);
}

void CustomElementRegistry::traceJS(JSTracer& tracer) const {
  for (auto& [name, def] : definitions_)
    if (def->constructor) def->constructor->traceJS(tracer);
  for (auto& [name, promise] : whenDefinedPromises_) tracer.trace(promise);
}

CustomElementDefinition* lookupCustomElementDefinition(const Document& document, const AtomicString& namespaceURI, const AtomicString& localName,
                                                       const AtomicString& isValue) {
  // HTML "look up a custom element definition": documents without a
  // registry (no browsing context) have no definitions.
  CustomElementRegistry* registry = document.customElementRegistry();
  return registry ? registry->lookup(namespaceURI, localName, isValue) : nullptr;
}

void tryToUpgradeElement(Element& element) {
  // HTML "try to upgrade an element".
  if (CustomElementDefinition* def = lookupCustomElementDefinition(element.document(), element.namespaceURI(), element.localName(), element.isValue()))
    CustomElementReactionQueue::enqueueUpgradeReaction(element, *def);
}

// --- reactions (HTML §4.13.6) ----------------------------------------------------------------

namespace {
CEReactionsScope* g_currentScope = nullptr;
std::vector<RefPtr<Element>>& backupQueue() {
  static auto* q = new std::vector<RefPtr<Element>>();
  return *q;
}
// The loop holding the backup element queue microtask ("processing the
// backup element queue" flag), per loop so a dead inert document's loop
// cannot leave it set.
EventLoop* g_backupQueueLoop = nullptr;

void enqueueElement(Element& element) {
  // HTML "enqueue an element on the appropriate element queue".
  if (CEReactionsScope* scope = CEReactionsScope::current()) {
    scope->enqueue(element);
    return;
  }
  backupQueue().push_back(&element);
  EventLoop& loop = element.document().eventLoop();
  if (g_backupQueueLoop) return;
  g_backupQueueLoop = &loop;
  loop.queueMicrotask([] { CustomElementReactionQueue::processBackupQueue(); });
}

void addReaction(Element& element, CustomElementDefinition& def, const char* callback, std::vector<CustomElementCallbackArg> args) {
  element.ensureCustomElementReactions().reactions.push_back({&def, false, callback, std::move(args)});
  enqueueElement(element);
}
}  // namespace

void CustomElementReactionQueue::enqueueCallbackReaction(Element& element, const char* callback, std::vector<String> args) {
  std::vector<CustomElementCallbackArg> typed(args.begin(), args.end());
  enqueueCallbackReaction(element, callback, std::move(typed));
}

void CustomElementReactionQueue::enqueueCallbackReaction(Element& element, const char* callback, std::vector<CustomElementCallbackArg> args) {
  // HTML "enqueue a custom element callback reaction".
  CustomElementDefinition* def = element.customElementDefinition();
  if (!def || !callback) return;
  if (std::strcmp(callback, "connectedMoveCallback") == 0 && !def->hasConnectedMoveCallback) {
    // Without connectedMoveCallback a move runs disconnectedCallback, then connectedCallback.
    if (def->hasDisconnectedCallback) addReaction(element, *def, "disconnectedCallback", {});
    if (def->hasConnectedCallback) addReaction(element, *def, "connectedCallback", {});
    return;
  }
  if (!def->hasLifecycleCallback(callback)) return;
  if (std::strcmp(callback, "attributeChangedCallback") == 0) {
    const String* attributeName = args.empty() ? nullptr : std::get_if<String>(&args[0]);
    if (!attributeName || !def->observesAttribute(AtomicString(*attributeName))) return;
  }
  addReaction(element, *def, callback, std::move(args));
}

void CustomElementReactionQueue::enqueueUpgradeReaction(Element& element, CustomElementDefinition& definition) {
  // HTML "enqueue a custom element upgrade reaction".
  element.ensureCustomElementReactions().reactions.push_back({&definition, true, nullptr, {}});
  enqueueElement(element);
}

void CustomElementReactionQueue::invokeReactions(Element& element) {
  // HTML "invoke custom element reactions" for one element.
  RefPtr<Element> protect(&element);
  CustomElementReactionQueueData* data = element.customElementReactions();
  while (data && !data->reactions.empty()) {
    CustomElementReaction reaction = std::move(data->reactions.front());
    data->reactions.pop_front();
    if (reaction.upgrade) {
      ExceptionState es;
      if (!upgradeElement(element, *reaction.definition, es) && reaction.definition->constructor)
        reaction.definition->constructor->reportException(element, es);
    } else if (reaction.definition->constructor) {
      reaction.definition->constructor->invokeCallback(reaction.callback, element, reaction.args);
    }
    data = element.customElementReactions();
  }
}

void CustomElementReactionQueue::processBackupQueue() {
  // The backup element queue microtask: elements enqueued meanwhile join it.
  auto& queue = backupQueue();
  for (size_t i = 0; i < queue.size(); ++i) {
    RefPtr<Element> e = queue[i];
    invokeReactions(*e);
  }
  queue.clear();
  g_backupQueueLoop = nullptr;
}

void CustomElementReactionQueue::documentWillBeDestroyed(Document& document, EventLoop* loop) {
  auto& queue = backupQueue();
  queue.erase(std::remove_if(queue.begin(), queue.end(), [&](const RefPtr<Element>& e) { return &e->document() == &document; }), queue.end());
  if (!loop || g_backupQueueLoop != loop) return;
  // The microtask died with this document's loop: requeue it for the
  // elements of other documents still waiting.
  g_backupQueueLoop = nullptr;
  if (queue.empty()) return;
  g_backupQueueLoop = &queue.front()->document().eventLoop();
  g_backupQueueLoop->queueMicrotask([] { CustomElementReactionQueue::processBackupQueue(); });
}

void CustomElementReactionQueue::elementWillBeDestroyed(Element& element) {
  if (CustomElementReactionQueueData* data = element.customElementReactions()) data->reactions.clear();
}

CEReactionsScope::CEReactionsScope() : previous_(g_currentScope) { g_currentScope = this; }
CEReactionsScope::~CEReactionsScope() {
  // [CEReactions]: pop the element queue, then invoke its reactions.
  g_currentScope = previous_;
  for (size_t i = 0; i < queue_.size(); ++i) {
    RefPtr<Element> e = queue_[i];
    CustomElementReactionQueue::invokeReactions(*e);
  }
}
CEReactionsScope* CEReactionsScope::current() { return g_currentScope; }
void CEReactionsScope::enqueue(Element& element) { queue_.push_back(&element); }

bool upgradeElement(Element& element, CustomElementDefinition& definition, ExceptionState& es) {
  // HTML §4.13.5 "upgrade an element".
  uint8_t state = element.customElementState();
  if (state != Element::kUndefined && state != Element::kUncustomized) return true;
  RefPtr<Element> protect(&element);
  RefPtr<CustomElementDefinition> keepDefinition(&definition);
  element.setCustomElementDefinition(&definition);
  element.setCustomElementStateAndNotify(Element::kFailed);
  for (const Attribute& a : std::vector<Attribute>(element.attributes()))
    CustomElementReactionQueue::enqueueCallbackReaction(
        element, "attributeChangedCallback",
        std::vector<CustomElementCallbackArg>{a.name.localName().string(), String(), a.value.string(), a.name.namespaceURI().string()});
  if (element.isConnected())
    CustomElementReactionQueue::enqueueCallbackReaction(element, "connectedCallback", std::vector<CustomElementCallbackArg>{});
  // Step 6. A constructor may run steps 6-9 itself (js's
  // JSCustomElementConstructor pops the entry, element or marker): step 9
  // here removes it only when it is still there.
  size_t stackDepth = definition.constructionStack.size();
  definition.constructionStack.push_back(&element);
  bool ok = false;
  if (definition.disableShadow && element.authorShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The element has a shadow root but its definition disables shadow.");
  } else {
    element.setCustomElementState(Element::kPrecustomized);
    ok = definition.constructor && definition.constructor->construct(element, es) && !es.hadException();
    if (!ok && !es.hadException()) es.throwTypeError("The custom element constructor did not produce the element being upgraded.");
  }
  if (definition.constructionStack.size() > stackDepth) definition.constructionStack.resize(stackDepth);
  if (!ok) {
    element.setCustomElementState(Element::kFailed);
    element.setCustomElementDefinition(nullptr);
    if (CustomElementReactionQueueData* data = element.customElementReactions()) data->reactions.clear();
    return false;
  }
  if (definition.formAssociated && g_formAssociatedUpgradeHook) g_formAssociatedUpgradeHook(element);
  element.setCustomElementStateAndNotify(Element::kCustom);
  return true;
}

void upgradeElement(Element& element, CustomElementDefinition& definition) {
  ExceptionState es;
  if (!upgradeElement(element, definition, es) && definition.constructor) definition.constructor->reportException(element, es);
}

// --- CustomStateSet / ElementInternals -------------------------------------------------------

bool CustomStateSet::setlikeHas(const String& state) const { return std::find(states_.begin(), states_.end(), state) != states_.end(); }
void CustomStateSet::setlikeAdd(const String& state) {
  if (setlikeHas(state)) return;
  states_.push_back(state);
  changed();
}
bool CustomStateSet::setlikeDelete(const String& state) {
  auto it = std::find(states_.begin(), states_.end(), state);
  if (it == states_.end()) return false;
  states_.erase(it);
  changed();
  return true;
}
void CustomStateSet::setlikeClear() {
  if (states_.empty()) return;
  states_.clear();
  changed();
}
void CustomStateSet::changed() {
  // :state() matching changed (HTML §4.13.7.4).
  if (element_)
    if (RenderingHost* rendering = element_->document().renderingHost()) rendering->pseudoStateChanged(*element_, PseudoState::CustomState);
}
const ScriptWrappable* CustomStateSet::wrapperOwner() const { return element_; }

ShadowRoot* ElementInternals::shadowRoot() const {
  // HTML §4.13.7.1 ElementInternals.shadowRoot.
  ShadowRoot* root = target_ ? target_->authorShadowRoot() : nullptr;
  return root && root->availableToElementInternals() ? root : nullptr;
}
CustomStateSet& ElementInternals::states() {
  if (!states_) states_ = makeRef<CustomStateSet>(*target_);
  return *states_;
}
bool ElementInternals::isFormAssociated() const {
  CustomElementDefinition* def = target_ ? target_->customElementDefinition() : nullptr;
  return def && def->formAssociated && target_->customElementState() == Element::kCustom;
}
const ScriptWrappable* ElementInternals::wrapperOwner() const { return target_; }
void ElementInternals::elementDestroyed() {
  target_ = nullptr;
  if (states_) states_->elementDestroyed();
}

}  // namespace web::dom
