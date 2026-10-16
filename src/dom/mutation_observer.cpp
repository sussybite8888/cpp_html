// MutationObserver (DOM §4.3).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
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

// --- MutationObserver (skeleton: records queued, delivered on checkpoint) ---------------------

namespace {
std::unordered_map<const Node*, std::vector<MutationObserver::Registration*>>& registrations() {
  static auto* m = new std::unordered_map<const Node*, std::vector<MutationObserver::Registration*>>();
  return *m;
}
std::vector<MutationObserver*>& pendingObservers() {
  static auto* v = new std::vector<MutationObserver*>();
  return *v;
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

MutationObserver::MutationObserver(RefPtr<MutationCallback> callback) : callback_(std::move(callback)) {}
MutationObserver::~MutationObserver() { disconnect(); }

void MutationObserver::observe(Node& target, const MutationObserverInit& options, ExceptionState& es) {
  MutationObserverInit o = options;
  if (!o.attributesSpecified && (o.attributeOldValueSpecified || o.attributeFilterSpecified)) o.attributes = true;
  if (!o.characterDataSpecified && o.characterDataOldValueSpecified) o.characterData = true;
  if (!o.childList && !o.attributes && !o.characterData) {
    es.throwTypeError("The options object must set at least one of 'attributes', 'characterData', or 'childList' to true.");
    return;
  }
  if (o.attributeOldValue && !o.attributes) {
    es.throwTypeError("The options object may only set 'attributeOldValue' to true when 'attributes' is true or not present.");
    return;
  }
  if (o.characterDataOldValue && !o.characterData) {
    es.throwTypeError("The options object may only set 'characterDataOldValue' to true when 'characterData' is true or not present.");
    return;
  }
  for (auto& reg : registrations_)
    if (reg->node == &target) {
      reg->options = o;
      return;
    }
  auto reg = std::make_unique<Registration>(Registration{this, o, &target, {}});
  registrations()[&target].push_back(reg.get());
  registrations_.push_back(std::move(reg));
  nodes_.push_back(&target);
}

void MutationObserver::disconnect() {
  for (auto& reg : registrations_) {
    auto& list = registrations()[reg->node];
    list.erase(std::remove(list.begin(), list.end(), reg.get()), list.end());
  }
  registrations_.clear();
  nodes_.clear();
  records_.clear();
}

std::vector<RefPtr<MutationRecord>> MutationObserver::takeRecords() {
  auto out = std::move(records_);
  records_.clear();
  return out;
}

void MutationObserver::enqueueRecord(RefPtr<MutationRecord> record) {
  records_.push_back(std::move(record));
  auto& pending = pendingObservers();
  if (std::find(pending.begin(), pending.end(), this) == pending.end()) {
    pending.push_back(this);
    if (!nodes_.empty()) nodes_.front()->document().eventLoop()->queueMicrotask([] { MutationObserver::deliverAll(); });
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
template <typename Fn>
void forInterestedObservers(Node& target, Fn fn) {
  // DOM "queue a mutation record": walk inclusive ancestors.
  std::vector<std::pair<MutationObserver*, const MutationObserverInit*>> interested;
  for (Node* n = &target; n; n = n->parentNode()) {
    auto* regs = MutationObserver::registrationsFor(*n);
    if (!regs) continue;
    for (auto* reg : *regs) {
      if (n != &target && !reg->options.subtree) continue;
      bool already = false;
      for (auto& [obs, _] : interested)
        if (obs == reg->observer) already = true;
      if (!already) interested.emplace_back(reg->observer, &reg->options);
    }
  }
  for (auto& [observer, options] : interested) fn(*observer, *options);
}
}  // namespace

void MutationObserver::queueAttributeRecord(Element& target, const QualifiedName& name, const AtomicString& oldValue) {
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.attributes) return;
    if (o.attributeFilterSpecified && name.namespaceURI().isNull() &&
        std::find(o.attributeFilter.begin(), o.attributeFilter.end(), name.localName()) == o.attributeFilter.end())
      return;
    if (o.attributeFilterSpecified && !name.namespaceURI().isNull()) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::Attributes;
    rec->target = &target;
    rec->attributeName = name.localName();
    rec->attributeNamespace = name.namespaceURI();
    if (o.attributeOldValue) rec->oldValue = oldValue.string();
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::queueCharacterDataRecord(CharacterData& target, const String& oldValue) {
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.characterData) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::CharacterData;
    rec->target = &target;
    if (o.characterDataOldValue) rec->oldValue = oldValue;
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::queueChildListRecord(Node& target, std::vector<RefPtr<Node>> added, std::vector<RefPtr<Node>> removed,
                                            Node* previousSibling, Node* nextSibling) {
  if (registrations().empty()) return;
  forInterestedObservers(target, [&](MutationObserver& obs, const MutationObserverInit& o) {
    if (!o.childList) return;
    auto rec = makeRef<MutationRecord>();
    rec->type = MutationRecord::Type::ChildList;
    rec->target = &target;
    rec->addedNodes = added;
    rec->removedNodes = removed;
    rec->previousSibling = previousSibling;
    rec->nextSibling = nextSibling;
    obs.enqueueRecord(std::move(rec));
  });
}

void MutationObserver::deliverAll() {
  auto pending = std::move(pendingObservers());
  pendingObservers().clear();
  for (MutationObserver* obs : pending) {
    RefPtr<MutationObserver> keep(obs);
    auto records = obs->takeRecords();
    if (!records.empty() && obs->callback_) obs->callback_->call(records, *obs);
  }
}

void MutationObserver::nodeWillBeDestroyed(Node& node) {
  auto it = registrations().find(&node);
  if (it == registrations().end()) return;
  for (auto* reg : it->second) {
    auto& regs = reg->observer->registrations_;
    regs.erase(std::remove_if(regs.begin(), regs.end(), [&](const std::unique_ptr<Registration>& r) { return r.get() == reg; }), regs.end());
    auto& nodes = reg->observer->nodes_;
    nodes.erase(std::remove(nodes.begin(), nodes.end(), &node), nodes.end());
  }
  registrations().erase(it);
}

}  // namespace web::dom
