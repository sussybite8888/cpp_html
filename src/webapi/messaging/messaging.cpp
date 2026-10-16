// HTML §9.3-§9.5 messaging. Wave-0 subset (w0-webapi-browser); owner: webapi-messaging-workers.
#include "webapi/messaging/messaging.h"

#include <memory>

#include "dom/document.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"
#include "js/structured_clone.h"
#include "url/url.h"

namespace web::webapi {

// --- MessagePortChannel ----------------------------------------------------------------------------------------

MessagePortChannel::~MessagePortChannel() = default;

void MessagePortChannel::postMessage(int fromSide, RefPtr<SerializedScriptValue> message,
                                     std::vector<RefPtr<MessagePortChannel>> ports) {
  int to = fromSide ? 0 : 1;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sides_[to].closed || sides_[fromSide ? 1 : 0].closed) return;
    sides_[to].queue.push_back({std::move(message), std::move(ports)});
  }
  flush(to);
}

void MessagePortChannel::setReceiver(int side, dom::ExecutionContext* context, Receiver receiver) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    sides_[side].context = context;
    sides_[side].receiver = std::move(receiver);
  }
  flush(side);
}

void MessagePortChannel::close(int side) {
  std::lock_guard<std::mutex> lock(mutex_);
  sides_[side].closed = true;
  sides_[side].receiver = nullptr;
  sides_[side].context = nullptr;
  sides_[side].queue.clear();
}

bool MessagePortChannel::isClosed() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return sides_[0].closed || sides_[1].closed;
}

// HTML §9.4.2 "port message queue": enabled once the port has a receiver; each message is a task.
void MessagePortChannel::flush(int side) {
  std::deque<Message> messages;
  dom::ExecutionContext* context = nullptr;
  Receiver receiver;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sides_[side].receiver || !sides_[side].context) return;
    messages.swap(sides_[side].queue);
    context = sides_[side].context;
    receiver = sides_[side].receiver;
  }
  for (Message& m : messages)
    context->eventLoop().postTask(
        TaskSource::PostedMessage,
        [receiver, data = std::move(m.data), ports = std::move(m.ports)]() mutable { receiver(std::move(data), std::move(ports)); },
        &context->taskGroup());
}

// --- MessagePort -----------------------------------------------------------------------------------------------

RefPtr<MessagePort> MessagePort::create(dom::ExecutionContext& context, RefPtr<MessagePortChannel> channel, int side) {
  return adoptRef(new MessagePort(context, std::move(channel), side));
}

MessagePort::~MessagePort() {
  *alive_ = false;
  if (channel_ && started_ && !closed_) channel_->setReceiver(side_, nullptr, nullptr);
}

void MessagePort::postMessage(const js::ScriptValue&, const std::vector<js::ScriptValue>& transfer, ExceptionState& es) {
  if (!transfer.empty()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Transferring objects is not supported yet.");
    return;
  }
  if (closed_ || !channel_) return;
  channel_->postMessage(side_, nullptr, {});
}

// HTML §9.4.4 start(): enables the port message queue. A queued delivery task checks the port is still alive.
void MessagePort::start() {
  if (started_ || closed_ || !channel_) return;
  started_ = true;
  channel_->setReceiver(side_, context_,
                        [port = this, alive = alive_](RefPtr<SerializedScriptValue> data,
                                                      std::vector<RefPtr<MessagePortChannel>> ports) {
                          if (*alive) port->deliver(std::move(data), std::move(ports));
                        });
}

void MessagePort::close() {
  closed_ = true;
  if (channel_) channel_->close(side_);
}

void MessagePort::deliver(RefPtr<SerializedScriptValue>, std::vector<RefPtr<MessagePortChannel>>) {
  if (closed_) return;
  RefPtr<MessagePort> keep(this);
  dom::MessageEvent::Init init;
  dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString("message"), init));
}

RefPtr<MessageChannel> MessageChannel::create(dom::ExecutionContext& context, ExceptionState&) {
  auto channel = makeRef<MessageChannel>();
  RefPtr<MessagePortChannel> pipe = MessagePortChannel::create();
  channel->port1_ = MessagePort::create(context, pipe, 0);
  channel->port2_ = MessagePort::create(context, pipe, 1);
  return channel;
}

// --- BroadcastChannel ------------------------------------------------------------------------------------------

RefPtr<BroadcastChannel> BroadcastChannel::create(dom::ExecutionContext& context, const String& name, ExceptionState&) {
  return adoptRef(new BroadcastChannel(context, name));
}
BroadcastChannel::~BroadcastChannel() = default;

void BroadcastChannel::postMessage(const js::ScriptValue&, ExceptionState& es) {
  if (closed_) es.throwDOMException(DOMExceptionCode::InvalidStateError, "Channel is closed");
}
void BroadcastChannel::close() { closed_ = true; }

// --- window.postMessage ------------------------------------------------------------------------------------------

void postMessageToWindow(dom::EventTarget& targetWindow, dom::ExecutionContext& target, js::Realm*,
                         const js::ScriptValue&, const String& targetOrigin, const std::vector<js::ScriptValue>& transfer,
                         dom::EventTarget* sourceWindow, ExceptionState& es) {
  // HTML §9.3.3 steps 2-4: "*", "/" or a parsable URL.
  if (targetOrigin != "*" && targetOrigin != "/") {
    url::URL parsed = url::URL::parse(targetOrigin.view());
    if (!parsed.isValid()) {
      es.throwDOMException(DOMExceptionCode::SyntaxError,
                           String("Failed to execute 'postMessage' on 'Window': Invalid target origin '") + targetOrigin +
                               "' in a call to 'postMessage'.");
      return;
    }
    if (parsed.origin() != target.origin()) return;  // origin mismatch: dropped silently
  }
  if (!transfer.empty()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Transferring objects is not supported yet.");
    return;
  }
  RefPtr<dom::EventTarget> keepTarget(&targetWindow), keepSource(sourceWindow);
  target.eventLoop().postTask(
      TaskSource::PostedMessage,
      [keepTarget, keepSource] {
        dom::MessageEvent::Init init;
        init.source = keepSource;
        keepTarget->dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString("message"), init));
      },
      &target.taskGroup());
}

}  // namespace web::webapi
