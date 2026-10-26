// MutationObserver (DOM §4.3): observe() option validation, registered and
// transient registered observers, "queue a mutation record", the compound
// "notify mutation observers" microtask, takeRecords and disconnect.
//
// Agent-wide state (the pending observer set, the microtask-queued flag, the
// per-node registration lists) is thread-local: one agent per thread.
#include "dom/mutation_observer.h"

#include <algorithm>
#include <memory>
#include <unordered_map>

#include "base/event_loop.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"

namespace web::dom {

namespace {

using RegistrationMap = std::unordered_map<const Node*, std::vector<MutationObserver::Registration*>>;

// Leaked on purpose: Node destructors can run during thread/process teardown.
RegistrationMap& registrations() {
  thread_local RegistrationMap* m = new RegistrationMap();
  return *m;
}

struct AgentState {
  std::vector<RefPtr<MutationObserver>> pending;  // DOM "pending mutation observers"
  // DOM "mutation observer microtask queued": the queued microtask holds a
  // copy of the token, so a use_count of 1 means the loop dropped the task
  // (destroyed without running it) and the flag is stale.
  std::shared_ptr<char> microtaskToken;
  uint64_t nextObserverId = 1;
};
AgentState& agent() {
  thread_local AgentState* s = new AgentState();
  return *s;
}

}  // namespace

String MutationRecord::typeName() const {
  switch (type) {
    case Type::Attributes: return "attributes";
    case Type::CharacterData: return "characterData";
    case Type::ChildList: return "childList";
  }
  return String();
}

MutationObserver::MutationObserver(RefPtr<MutationCallback> callback)
    : callback_(std::move(callback)), id_(agent().nextObserverId++) {}

MutationObserver::~MutationObserver() { disconnect(); }

// DOM §4.3.1 observe(target, options).
void MutationObserver::observe(Node& target, const MutationObserverInit& options, ExceptionState& es) {
  MutationObserverInit o = options;
  // Steps 1-2: attributeOldValue / attributeFilter imply attributes, and
  // characterDataOldValue implies characterData, unless given explicitly.
  if (!o.attributesSpecified && (o.attributeOldValueSpecified || o.attributeFilterSpecified)) o.attributes = true;
  if (!o.characterDataSpecified && o.characterDataOldValueSpecified) o.characterData = true;
  // Steps 3-6: the TypeError conditions.
  if (!o.childList && !o.attributes && !o.characterData) {
    es.throwTypeError("The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
    return;
  }
  if (o.attributeOldValue && !o.attributes) {
    es.throwTypeError("The options object may only set 'attributeOldValue' to true when 'attributes' is true or not present.");
    return;
  }
  if (o.attributeFilterSpecified && !o.attributes) {
    es.throwTypeError("The options object may only set 'attributeFilter' when 'attributes' is true or not present.");
    return;
  }
  if (o.characterDataOldValue && !o.characterData) {
    es.throwTypeError("The options object may only set 'characterDataOldValue' to true when 'characterData' is true or not present.");
    return;
  }
  // Step 7: an existing registration for this observer is updated in place
  // and the transient registered observers derived from it are dropped.
  for (auto& reg : registrations_) {
    if (reg->node == &target && !reg->isTransient()) {
      removeTransientRegistrations(reg.get());
      reg->options = std::move(o);
      return;
    }
  }
  // Step 8: otherwise append a new registered observer.
  auto reg = std::make_unique<Registration>(Registration{this, std::move(o), &target, nullptr});
  registrations()[&target].push_back(reg.get());
  registrations_.push_back(std::move(reg));
  nodes_.push_back(&target);
}

void MutationObserver::dropRegistration(const Registration* reg) {
  auto it = registrations().find(reg->node);
  if (it != registrations().end()) {
    auto& list = it->second;
    list.erase(std::remove(list.begin(), list.end(), reg), list.end());
    if (list.empty()) registrations().erase(it);
  }
  if (!reg->isTransient()) nodes_.erase(std::remove(nodes_.begin(), nodes_.end(), reg->node), nodes_.end());
  registrations_.erase(std::remove_if(registrations_.begin(), registrations_.end(),
                                      [&](const std::unique_ptr<Registration>& r) { return r.get() == reg; }),
                       registrations_.end());
}

void MutationObserver::removeTransientRegistrations(const Registration* source) {
  std::vector<const Registration*> doomed;
  for (auto& reg : registrations_)
    if (reg->isTransient() && (!source || reg->source == source)) doomed.push_back(reg.get());
  for (const Registration* reg : doomed) dropRegistration(reg);
}

// DOM §4.3.1 disconnect(): remove every registration (transient included)
// and empty the record queue.
void MutationObserver::disconnect() {
  for (auto& reg : registrations_) {
    auto it = registrations().find(reg->node);
    if (it == registrations().end()) continue;
    auto& list = it->second;
    list.erase(std::remove(list.begin(), list.end(), reg.get()), list.end());
    if (list.empty()) registrations().erase(it);
  }
  registrations_.clear();
  nodes_.clear();
  records_.clear();
}

// DOM §4.3.1 takeRecords().
std::vector<RefPtr<MutationRecord>> MutationObserver::takeRecords() {
  auto out = std::move(records_);
  records_.clear();
  return out;
}

// DOM "queue a mutation observer microtask" plus appending to the queue.
void MutationObserver::enqueueRecord(RefPtr<MutationRecord> record) {
  EventLoop* loop = record->target ? &record->target->document().eventLoop() : nullptr;
  records_.push_back(std::move(record));
  AgentState& a = agent();
  if (!pending_) {
    pending_ = true;
    a.pending.push_back(this);
  }
  if (loop && (!a.microtaskToken || a.microtaskToken.use_count() == 1)) {
    a.microtaskToken = std::make_shared<char>();
    loop->queueMicrotask([token = a.microtaskToken] { MutationObserver::deliverAll(); });
  }
}

void MutationObserver::traceJS(JSTracer& tracer) const {
  if (callback_) callback_->traceJS(tracer);
}

const std::vector<MutationObserver::Registration*>* MutationObserver::registrationsFor(const Node& node) {
  auto it = registrations().find(&node);
  return it == registrations().end() ? nullptr : &it->second;
}

namespace {

using Interested = std::vector<std::pair<MutationObserver*, bool /*wants oldValue*/>>;

// DOM §4.3.3 "queue a mutation record" steps 1-3: the interested observers,
// found by walking target's inclusive ancestors. `qualifies(options, wantsOld)`
// is the per-registration type test; a later qualifying registration of the
// same observer can only turn the mapped old-value flag on, as in the spec.
template <typename Qualifies>
Interested collectInterested(Node& target, Qualifies qualifies) {
  Interested out;
  for (Node* n = &target; n; n = n->parentNode()) {
    const auto* regs = MutationObserver::registrationsFor(*n);
    if (!regs) continue;
    for (const auto* reg : *regs) {
      if (n != &target && !reg->options.subtree) continue;
      bool wantsOld = false;
      if (!qualifies(reg->options, wantsOld)) continue;
      auto it = std::find_if(out.begin(), out.end(), [&](auto& p) { return p.first == reg->observer; });
      if (it == out.end())
        out.emplace_back(reg->observer, wantsOld);
      else
        it->second = it->second || wantsOld;  // an old value is requested if any registration asks
    }
  }
  return out;
}

}  // namespace

// DOM §4.3.3 for attribute changes ("handle attribute changes").
void MutationObserver::queueAttributeRecord(Element& target, const QualifiedName& name, const AtomicString& oldValue) {
  if (registrations().empty()) return;
  auto interested = collectInterested(target, [&](const MutationObserverInit& o, bool& wantsOld) {
    if (!o.attributes) return false;
    // attributeFilter present: the local name must be listed and the
    // namespace null.
    if (o.attributeFilterSpecified) {
      if (!name.namespaceURI().isNull()) return false;
      if (std::find(o.attributeFilter.begin(), o.attributeFilter.end(), name.localName()) == o.attributeFilter.end()) return false;
    }
    wantsOld = o.attributeOldValue;
    return true;
  });
  for (auto& [observer, wantsOld] : interested) {
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::Attributes;
    rec->target = &target;
    rec->attributeName = name.localName();
    rec->attributeNamespace = name.namespaceURI();
    if (wantsOld) rec->oldValue = oldValue.string();
    observer->enqueueRecord(std::move(rec));
  }
}

// DOM §4.10 "replace data" step: characterData records.
void MutationObserver::queueCharacterDataRecord(CharacterData& target, const String& oldValue) {
  if (registrations().empty()) return;
  auto interested = collectInterested(target, [&](const MutationObserverInit& o, bool& wantsOld) {
    if (!o.characterData) return false;
    wantsOld = o.characterDataOldValue;
    return true;
  });
  for (auto& [observer, wantsOld] : interested) {
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::CharacterData;
    rec->target = &target;
    if (wantsOld) rec->oldValue = oldValue;
    observer->enqueueRecord(std::move(rec));
  }
}

void MutationObserver::queueChildListRecord(Node& target, std::vector<RefPtr<Node>> added, std::vector<RefPtr<Node>> removed,
                                            Node* previousSibling, Node* nextSibling) {
  if (registrations().empty()) return;

  // DOM §4.2.3 "remove" step 20: for each inclusive ancestor of the old
  // parent and each of its registered observers with subtree true, append a
  // transient registered observer to the removed node. Deduplicated per
  // (observer, source) so a remove/insert loop cannot grow the list.
  for (const RefPtr<Node>& node : removed) {
    for (Node* n = &target; n; n = n->parentNode()) {
      const auto* regs = registrationsFor(*n);
      if (!regs) continue;
      std::vector<Registration*> copy = *regs;
      for (Registration* reg : copy) {
        if (!reg->options.subtree) continue;
        const Registration* root = reg->source ? reg->source : reg;
        bool have = false;
        if (const auto* existing = registrationsFor(*node))
          for (const Registration* e : *existing)
            if (e->observer == reg->observer && e->source == root) have = true;
        if (have) continue;
        auto transient = std::make_unique<Registration>(Registration{reg->observer, reg->options, node.get(), root});
        registrations()[node.get()].push_back(transient.get());
        reg->observer->registrations_.push_back(std::move(transient));
      }
    }
  }

  auto interested = collectInterested(target, [&](const MutationObserverInit& o, bool& wantsOld) {
    wantsOld = false;
    return o.childList;
  });
  for (auto& [observer, wantsOld] : interested) {
    (void)wantsOld;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::ChildList;
    rec->target = &target;
    rec->addedNodes = added;
    rec->removedNodes = removed;
    rec->previousSibling = previousSibling;
    rec->nextSibling = nextSibling;
    observer->enqueueRecord(std::move(rec));
  }
}

// DOM §4.3.3 "notify mutation observers".
void MutationObserver::deliverAll() {
  AgentState& a = agent();
  a.microtaskToken.reset();
  auto notify = std::move(a.pending);
  a.pending.clear();
  for (auto& mo : notify) mo->pending_ = false;
  std::stable_sort(notify.begin(), notify.end(), [](const RefPtr<MutationObserver>& x, const RefPtr<MutationObserver>& y) { return x->id_ < y->id_; });
  for (RefPtr<MutationObserver>& mo : notify) {
    // Step 5.2: transient registered observers die at delivery.
    mo->removeTransientRegistrations(nullptr);
    auto records = mo->takeRecords();
    if (!records.empty() && mo->callback_) mo->callback_->call(records, *mo);
  }
}

// Called from ~Node: registrations on a dying node go away with it.
void MutationObserver::nodeWillBeDestroyed(Node& node) {
  if (registrations().empty()) return;
  auto it = registrations().find(&node);
  if (it == registrations().end()) return;
  std::vector<Registration*> regs = std::move(it->second);
  registrations().erase(it);
  for (Registration* reg : regs) {
    auto& owned = reg->observer->registrations_;
    if (!reg->isTransient()) {
      auto& nodes = reg->observer->nodes_;
      nodes.erase(std::remove(nodes.begin(), nodes.end(), &node), nodes.end());
    }
    owned.erase(std::remove_if(owned.begin(), owned.end(), [&](const std::unique_ptr<Registration>& r) { return r.get() == reg; }), owned.end());
  }
}

}  // namespace web::dom
