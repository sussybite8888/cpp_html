// MutationObserver (DOM §4.3). Records are queued by the mutation
// algorithms through MutationObserverInterestGroup helpers and delivered in
// the "notify mutation observers" compound microtask (EventLoop microtask).
// MutationCallback is implemented by the js module.
#pragma once

#include <vector>

#include "dom/node.h"

namespace web::dom {

class MutationObserver;

struct MutationObserverInit {
  bool childList = false;
  bool attributes = false, attributesSpecified = false;
  bool characterData = false, characterDataSpecified = false;
  bool subtree = false;
  bool attributeOldValue = false, attributeOldValueSpecified = false;
  bool characterDataOldValue = false, characterDataOldValueSpecified = false;
  std::vector<AtomicString> attributeFilter;
  bool attributeFilterSpecified = false;
};

class MutationRecord final : public RefCounted<MutationRecord>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Type : uint8_t { Attributes, CharacterData, ChildList };
  Type type;
  RefPtr<Node> target;
  std::vector<RefPtr<Node>> addedNodes, removedNodes;
  RefPtr<Node> previousSibling, nextSibling;
  AtomicString attributeName, attributeNamespace;
  String oldValue;
  String typeName() const;
};

class MutationCallback : public RefCounted<MutationCallback> {
 public:
  ~MutationCallback() override = default;
  virtual void call(const std::vector<RefPtr<MutationRecord>>& records, MutationObserver& observer) = 0;
  virtual void traceJS(JSTracer&) const {}
};

class MutationObserver final : public RefCounted<MutationObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit MutationObserver(RefPtr<MutationCallback> callback);
  ~MutationObserver() override;
  void observe(Node& target, const MutationObserverInit& options, ExceptionState& es);
  void disconnect();
  std::vector<RefPtr<MutationRecord>> takeRecords();
  // Internal: enqueue + schedule delivery.
  void enqueueRecord(RefPtr<MutationRecord> record);
  bool hasPendingActivity() const override { return !records_.empty() || !nodes_.empty(); }
  void traceJS(JSTracer& tracer) const override;

  struct Registration {
    MutationObserver* observer;
    MutationObserverInit options;
    Node* node;  // registered node
    std::vector<Node*> transientNodes;
  };
  // Registrations on a node (stored in NodeRareData-equivalent map keyed by node).
  static const std::vector<Registration*>* registrationsFor(const Node& node);
  // Mutation algorithm entry points (DOM "queue a mutation record").
  static void queueAttributeRecord(Element& target, const QualifiedName& name, const AtomicString& oldValue);
  static void queueCharacterDataRecord(CharacterData& target, const String& oldValue);
  static void queueChildListRecord(Node& target, std::vector<RefPtr<Node>> added, std::vector<RefPtr<Node>> removed,
                                   Node* previousSibling, Node* nextSibling);
  // Delivery (called from the microtask checkpoint).
  static void deliverAll();
  static void nodeWillBeDestroyed(Node& node);

 private:
  RefPtr<MutationCallback> callback_;
  std::vector<RefPtr<MutationRecord>> records_;
  std::vector<Node*> nodes_;
  std::vector<std::unique_ptr<Registration>> registrations_;
};

}  // namespace web::dom
