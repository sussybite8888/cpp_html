// web::Promise (ARCHITECTURE.md §6.6). Frozen after wave 0.
#include "base/promise.h"

#include "base/event_loop.h"

namespace web {

PromiseRejection PromiseRejection::from(ExceptionState& es) {
  PromiseRejection r;
  r.kind = es.kind();
  r.code = es.code();
  r.message = es.message();
  if (r.kind == ExceptionState::Kind::None) r.kind = ExceptionState::Kind::TypeError;
  es.clear();
  return r;
}

RefPtr<Promise> Promise::create() { return adoptRef(new Promise()); }

RefPtr<Promise> Promise::resolved(PromiseValue v) {
  RefPtr<Promise> p = create();
  p->resolve(std::move(v));
  return p;
}

RefPtr<Promise> Promise::rejected(PromiseRejection r) {
  RefPtr<Promise> p = create();
  p->reject(std::move(r));
  return p;
}

Promise::~Promise() = default;

void Promise::resolve(PromiseValue v) {
  if (state_ != State::Pending) return;
  state_ = State::Fulfilled;
  value_ = std::move(v);
  settle();
}

void Promise::reject(PromiseRejection r) {
  if (state_ != State::Pending) return;
  state_ = State::Rejected;
  rejection_ = std::move(r);
  settle();
}

void Promise::rejectWithDOMException(DOMExceptionCode code, String message) {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::DOMException;
  r.code = code;
  r.message = message.isNull() ? String(domExceptionDefaultMessage(code)) : std::move(message);
  reject(std::move(r));
}

void Promise::setObserver(Observer* o) {
  observer_ = o;
  if (observer_ && state_ != State::Pending) observer_->promiseSettled(*this);
}

void Promise::settle() {
  RefPtr<Promise> keep(this);
  if (observer_) observer_->promiseSettled(*this);
  scheduleContinuations();
}

void Promise::then(std::function<void(Promise&)> continuation) {
  if (!continuation) return;
  continuations_.push_back(std::move(continuation));
  if (state_ != State::Pending) scheduleContinuations();
}

void Promise::scheduleContinuations() {
  if (continuations_.empty()) return;
  std::vector<std::function<void(Promise&)>> pending;
  pending.swap(continuations_);
  RefPtr<Promise> self(this);
  EventLoop* loop = EventLoop::current();
  for (auto& fn : pending) {
    if (loop) {
      loop->queueMicrotask([self, fn = std::move(fn)] { fn(*self); });
    } else {
      // No event loop (pure C++ tests without one): run synchronously.
      fn(*self);
    }
  }
}

void Promise::traceJS(JSTracer& tracer) const {
  if (const auto* slot = std::get_if<JSValueSlot>(&value_)) tracer.trace(*slot);
  if (!rejection_.reason.isEmpty()) tracer.trace(rejection_.reason);
}

}  // namespace web
