// Intrusive reference counting.
//
//   class Node : public RefCounted<Node> { ... };
//   RefPtr<Node> n = makeRef<Node>(args...);     // allocates with count 1
//   RefPtr<Node> m = adoptRef(new Node(...));    // takes over a +1 reference
//
// RefCounted<T> is non-atomic: the engine is single-threaded (see
// ARCHITECTURE.md, "Threading"). Objects that must be shared with the network
// thread use ThreadSafeRefCounted<T>.
//
// RefCountedBase has a virtual destructor so that RefPtr<RefCountedBase> can
// hold type-erased objects (used where a lower layer stores an object defined
// by a higher layer, e.g. Node::renderingData()).
//
// Weak pointers: an object that hands out WeakPtr<T> owns a WeakPtrFactory<T>
// member; destroying the factory (normally with the object) nulls every
// WeakPtr obtained from it.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

#include "base/assert.h"

namespace web {

class RefCountedBase {
 public:
  RefCountedBase() = default;
  RefCountedBase(const RefCountedBase&) : refCount_(0) {}
  RefCountedBase& operator=(const RefCountedBase&) { return *this; }
  virtual ~RefCountedBase() = default;

  void ref() const { ++refCount_; }
  // Every release, typed or through a RefCountedBase* (e.g. a JS wrapper's
  // finalizer), reaches removedLastRef() on the last one.
  void deref() const {
    DCHECK(refCount_ > 0);
    if (--refCount_ == 0) const_cast<RefCountedBase*>(this)->removedLastRef();
  }
  uint32_t refCount() const { return refCount_; }
  bool hasOneRef() const { return refCount_ == 1; }

 protected:
  // The last reference went. An override may defer deletion (a Document
  // outlives its last reference while nodes of it are alive, ARCHITECTURE.md
  // §6.1, as WebKit's Document::removedLastRef).
  virtual void removedLastRef() { delete this; }

 private:
  mutable uint32_t refCount_ = 0;
};

template <typename T>
class RefCounted : public RefCountedBase {};

class ThreadSafeRefCountedBase {
 public:
  virtual ~ThreadSafeRefCountedBase() = default;
  void ref() const { refCount_.fetch_add(1, std::memory_order_relaxed); }
  void deref() const {
    if (refCount_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
  }

 private:
  mutable std::atomic<uint32_t> refCount_{0};
};

template <typename T>
class ThreadSafeRefCounted : public ThreadSafeRefCountedBase {};

template <typename T>
class RefPtr {
 public:
  RefPtr() = default;
  RefPtr(std::nullptr_t) {}
  RefPtr(T* p) : ptr_(p) {
    if (ptr_) ptr_->ref();
  }
  RefPtr(T& r) : ptr_(&r) { ptr_->ref(); }
  RefPtr(const RefPtr& o) : ptr_(o.ptr_) {
    if (ptr_) ptr_->ref();
  }
  RefPtr(RefPtr&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  RefPtr(const RefPtr<U>& o) : ptr_(o.get()) {
    if (ptr_) ptr_->ref();
  }
  template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
  RefPtr(RefPtr<U>&& o) noexcept : ptr_(o.release()) {}
  ~RefPtr() {
    if (ptr_) ptr_->deref();
  }

  RefPtr& operator=(const RefPtr& o) {
    RefPtr tmp(o);
    swap(tmp);
    return *this;
  }
  RefPtr& operator=(RefPtr&& o) noexcept {
    RefPtr tmp(std::move(o));
    swap(tmp);
    return *this;
  }
  RefPtr& operator=(T* p) {
    RefPtr tmp(p);
    swap(tmp);
    return *this;
  }
  RefPtr& operator=(std::nullptr_t) {
    reset();
    return *this;
  }

  T* get() const { return ptr_; }
  T* operator->() const {
    DCHECK(ptr_);
    return ptr_;
  }
  T& operator*() const {
    DCHECK(ptr_);
    return *ptr_;
  }
  explicit operator bool() const { return ptr_ != nullptr; }
  bool operator!() const { return !ptr_; }

  // Gives up ownership without dereferencing; the caller owns the +1.
  [[nodiscard]] T* release() {
    T* p = ptr_;
    ptr_ = nullptr;
    return p;
  }
  void reset() {
    if (T* p = ptr_) {
      ptr_ = nullptr;
      p->deref();
    }
  }
  void swap(RefPtr& o) noexcept { std::swap(ptr_, o.ptr_); }

  template <typename U>
  friend class RefPtr;

  struct AdoptTag {};
  RefPtr(T* p, AdoptTag) : ptr_(p) {}

 private:
  T* ptr_ = nullptr;
};

template <typename T, typename U>
bool operator==(const RefPtr<T>& a, const RefPtr<U>& b) {
  return a.get() == b.get();
}
template <typename T, typename U>
bool operator==(const RefPtr<T>& a, U* b) {
  return a.get() == b;
}
template <typename T>
bool operator==(const RefPtr<T>& a, std::nullptr_t) {
  return a.get() == nullptr;
}

// Wraps a pointer that already carries a reference (e.g. `new T`).
template <typename T>
RefPtr<T> adoptRef(T* p) {
  if (p) p->ref();
  return RefPtr<T>(p, typename RefPtr<T>::AdoptTag{});
}

template <typename T, typename... Args>
RefPtr<T> makeRef(Args&&... args) {
  return adoptRef(new T(std::forward<Args>(args)...));
}

template <typename T, typename U>
RefPtr<T> staticCast(RefPtr<U> p) {
  return RefPtr<T>(static_cast<T*>(p.release()), typename RefPtr<T>::AdoptTag{});
}

// --- Weak pointers ----------------------------------------------------------

namespace internal {
struct WeakFlag : public RefCounted<WeakFlag> {
  bool alive = true;
};
}  // namespace internal

template <typename T>
class WeakPtr {
 public:
  WeakPtr() = default;
  WeakPtr(T* ptr, RefPtr<internal::WeakFlag> flag) : ptr_(ptr), flag_(std::move(flag)) {}
  T* get() const { return (flag_ && flag_->alive) ? ptr_ : nullptr; }
  T* operator->() const { return get(); }
  T& operator*() const { return *get(); }
  explicit operator bool() const { return get() != nullptr; }
  void reset() {
    ptr_ = nullptr;
    flag_ = nullptr;
  }

 private:
  T* ptr_ = nullptr;
  RefPtr<internal::WeakFlag> flag_;
};

template <typename T>
class WeakPtrFactory {
 public:
  explicit WeakPtrFactory(T* owner) : owner_(owner) {}
  ~WeakPtrFactory() { invalidate(); }
  WeakPtrFactory(const WeakPtrFactory&) = delete;
  WeakPtrFactory& operator=(const WeakPtrFactory&) = delete;

  WeakPtr<T> getWeakPtr() {
    if (!flag_) flag_ = makeRef<internal::WeakFlag>();
    return WeakPtr<T>(owner_, flag_);
  }
  void invalidate() {
    if (flag_) {
      flag_->alive = false;
      flag_ = nullptr;
    }
  }

 private:
  T* owner_;
  RefPtr<internal::WeakFlag> flag_;
};

}  // namespace web

namespace std {
template <typename T>
struct hash<web::RefPtr<T>> {
  size_t operator()(const web::RefPtr<T>& p) const { return std::hash<T*>()(p.get()); }
};
}  // namespace std
