// Channel messaging (HTML §9.4), BroadcastChannel (HTML §9.5) and the window.postMessage plumbing (HTML §9.3.3)
// used by browser::Window. Messages are structured-serialized (js/structured_clone.h) and delivered as
// dom::MessageEvent tasks in the receiver's TaskGroup. Includes MessagePortChannel of docs/design/webapi.md §1.1,
// which carries messages between runtimes (page <-> dedicated worker).
// Owner after wave 0: webapi-messaging-workers. Wave 0: entanglement and the port message queues are real for
// C++ payloads; JS payloads are serialized by the owner package.
#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <mutex>

#include "base/event_loop.h"
#include "js/structured_clone.h"
#include "webapi/webapi_types.h"

namespace web::js {
class Realm;
}

namespace web::webapi {

// docs/design/webapi.md §1.1: the two ends of an entangled pair; side 0 and side 1.
class MessagePortChannel final : public ThreadSafeRefCounted<MessagePortChannel> {
 public:
  using Receiver = std::function<void(RefPtr<SerializedScriptValue>, std::vector<RefPtr<MessagePortChannel>>)>;
  static RefPtr<MessagePortChannel> create() { return adoptRef(new MessagePortChannel()); }
  ~MessagePortChannel();
  void postMessage(int fromSide, RefPtr<SerializedScriptValue> message, std::vector<RefPtr<MessagePortChannel>> ports);
  // Delivers queued and future messages for `side` as tasks in the receiver context's TaskGroup.
  void setReceiver(int side, dom::ExecutionContext* context, Receiver receiver);
  void close(int side);
  bool isClosed() const;

 private:
  MessagePortChannel() = default;
  struct Message {
    RefPtr<SerializedScriptValue> data;
    std::vector<RefPtr<MessagePortChannel>> ports;
  };
  struct Side {
    dom::ExecutionContext* context = nullptr;
    Receiver receiver;
    std::deque<Message> queue;  // messages waiting for a receiver
    bool closed = false;
  };
  void flush(int side);
  mutable std::mutex mutex_;
  Side sides_[2];
};

class MessagePort final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<MessagePort> create(dom::ExecutionContext&, RefPtr<MessagePortChannel> channel, int side);
  ~MessagePort() override;
  // HTML §9.4.4 postMessage(message, transfer | options).
  void postMessage(const js::ScriptValue& message, const std::vector<js::ScriptValue>& transfer, ExceptionState&);
  void start();  // implicit when onmessage is set
  void close();
  MessagePortChannel* channel() const { return channel_.get(); }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return started_ && !closed_ && hasAnyEventListeners(); }

 private:
  MessagePort(dom::ExecutionContext& context, RefPtr<MessagePortChannel> channel, int side)
      : context_(&context), channel_(std::move(channel)), side_(side) {}
  void deliver(RefPtr<SerializedScriptValue> message, std::vector<RefPtr<MessagePortChannel>> ports);
  dom::ExecutionContext* context_;
  RefPtr<MessagePortChannel> channel_;
  int side_;
  bool started_ = false, closed_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

class MessageChannel final : public RefCounted<MessageChannel>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<MessageChannel> create(dom::ExecutionContext&, ExceptionState&);
  MessagePort* port1() const { return port1_.get(); }  // [SameObject]
  MessagePort* port2() const { return port2_.get(); }

 private:
  RefPtr<MessagePort> port1_, port2_;
};

// HTML §9.5 BroadcastChannel: same Page, same storage key.
class BroadcastChannel final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<BroadcastChannel> create(dom::ExecutionContext&, const String& name, ExceptionState&);
  ~BroadcastChannel() override;
  const String& name() const { return name_; }
  void postMessage(const js::ScriptValue& message, ExceptionState&);  // InvalidStateError once closed
  void close();
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !closed_ && hasAnyEventListeners(); }

 private:
  BroadcastChannel(dom::ExecutionContext& context, String name) : context_(&context), name_(std::move(name)) {}
  dom::ExecutionContext* context_;
  String name_;
  bool closed_ = false;
};

// HTML §9.3.3 "window post message steps" for browser::Window::postMessage: targetOrigin "*", "/" (the incumbent
// origin) or an absolute URL whose origin must match the target's (else the message is dropped); an unparsable
// targetOrigin is a SyntaxError. The message is serialized in `sourceRealm` and a MessageEvent task is queued in
// the target document's TaskGroup.
void postMessageToWindow(dom::EventTarget& targetWindow, dom::ExecutionContext& target, js::Realm* sourceRealm,
                         const js::ScriptValue& message, const String& targetOrigin,
                         const std::vector<js::ScriptValue>& transfer, dom::EventTarget* sourceWindow, ExceptionState&);

}  // namespace web::webapi
