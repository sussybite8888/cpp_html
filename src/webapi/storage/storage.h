// Web Storage (HTML §12) and the Storage Standard's StorageManager. Owner: webapi-storage-idb.
//
// docs/design/webapi.md §1.1: browser::Page owns one StorageNamespace; its StorageAreas are keyed by
// ExecutionContext::storageKey(), so every file: document shares "file://" (Chrome, ARCHITECTURE.md §12).
// StorageArea/StorageNamespace are in-memory (Chrome's 5 Mi UTF-16 code units of keys and values per area);
// Storage is the per-Window object over an area and broadcasts storage events to the other Windows of the Page that use
// the same area. The namespace also owns the IndexedDB databases of each storage key (indexeddb/).
#pragma once

#include <map>
#include <memory>
#include <unordered_map>

#include "webapi/webapi_types.h"

namespace web::webapi {

namespace idb {
class Registry;
}
class Storage;

// One area per (storage key, local|session).
class StorageArea : public RefCounted<StorageArea> {
 public:
  // Chrome stores 5 Mi UTF-16 code units of keys plus values per origin and area (measured in Chrome 157: a one
  // character key allows a value of 5,242,879 code units); counted here as bytes (two per code unit).
  static constexpr size_t kQuotaBytes = 10 * 1024 * 1024;
  size_t length() const { return items_.size(); }
  String key(size_t index) const;  // null String past the end
  String getItem(const String& key) const;  // null String when absent
  bool setItem(const String& key, const String& value, ExceptionState&);  // QuotaExceededError past the quota
  bool removeItem(const String& key);  // true when the key was present
  bool clear();                        // true when something was removed
  std::vector<String> keys() const;  // insertion order (Chrome's order is a hash order that is not reproducible)
  size_t usedBytes() const { return usedBytes_; }

 private:
  std::vector<std::pair<String, String>> items_;
  std::unordered_map<std::u16string, size_t> index_;  // key -> position in items_
  size_t usedBytes_ = 0;
};

class StorageNamespace {
 public:
  StorageNamespace();
  ~StorageNamespace();
  StorageNamespace(const StorageNamespace&) = delete;
  StorageNamespace& operator=(const StorageNamespace&) = delete;

  RefPtr<StorageArea> localArea(const std::string& storageKey);
  RefPtr<StorageArea> sessionArea(const std::string& storageKey, uint64_t topLevelBrowsingContextId);
  // HTML §12.2.1 "broadcast": a StorageEvent at every other Window of the Page whose Storage object uses the same
  // area (the Windows that have used localStorage or sessionStorage; Chrome also reaches Windows that only added a
  // `storage` listener, which this engine cannot observe). Queued as tasks of each target's event loop.
  void dispatchStorageEvent(const std::string& storageKey, dom::Document& source, const String& key,
                            const String& oldValue, const String& newValue, bool isLocal);
  void dispatchStorageEvent(const StorageArea& area, const Storage* sourceStorage, dom::Document& source,
                            const String& key, const String& oldValue, const String& newValue);
  // The IndexedDB databases of a storage key.
  RefPtr<idb::Registry> indexedDBRegistry(const std::string& storageKey);
  // Bytes held by the key's areas and databases (StorageManager.estimate).
  uint64_t usageFor(const std::string& storageKey) const;

 private:
  friend class Storage;
  struct Listeners;
  std::map<std::string, RefPtr<StorageArea>> local_;
  std::map<std::pair<std::string, uint64_t>, RefPtr<StorageArea>> session_;
  std::map<std::string, RefPtr<idb::Registry>> indexedDB_;
  std::shared_ptr<Listeners> listeners_;
};

// IDL Storage: localStorage / sessionStorage of one Window (named properties via the legacy platform object hooks).
class Storage final : public RefCounted<Storage>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Storage> create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal);
  static RefPtr<Storage> create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal, StorageNamespace& ns);
  ~Storage() override;
  unsigned length() const { return static_cast<unsigned>(area_->length()); }
  String key(unsigned index) const { return area_->key(index); }
  String getItem(const String& key) const { return area_->getItem(key); }
  void setItem(const String& key, const String& value, ExceptionState&);
  void removeItem(const String& key);
  void clear();
  // Legacy platform object (js.md §5): named getter/setter/deleter.
  std::vector<String> supportedPropertyNames() const { return area_->keys(); }
  StorageArea& area() const { return *area_; }
  bool isLocal() const { return isLocal_; }
  dom::Document* document() const { return document_; }

 private:
  void broadcast(const String& key, const String& oldValue, const String& newValue);
  RefPtr<StorageArea> area_;
  dom::Document* document_ = nullptr;  // raw: the document owns this object (a supplement) and outlives it
  bool isLocal_ = true;
  StorageNamespace* namespace_ = nullptr;
  std::weak_ptr<StorageNamespace::Listeners> listeners_;
};

// WindowLocalStorage / WindowSessionStorage partial free functions (js.md §6 table).
RefPtr<Storage> localStorage(dom::ExecutionContext&, ExceptionState&);
RefPtr<Storage> sessionStorage(dom::ExecutionContext&, ExceptionState&);
// The Page's namespace for a context, installed by browser::Page (null for inert documents and workers).
void setStorageNamespaceResolver(StorageNamespace* (*resolver)(dom::ExecutionContext&));
// The namespace of `context`: the Page's, or for a context the resolver does not know (a worker, a document without
// a Page) a process-wide fallback shared by all such contexts.
StorageNamespace& storageNamespaceFor(dom::ExecutionContext& context);

// Storage Standard §6 StorageManager (navigator.storage): fixed quota, never persisted.
struct StorageEstimate {
  uint64_t usage = 0;
  uint64_t quota = 0;
};
class StorageManager final : public RefCounted<StorageManager>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static constexpr uint64_t kQuotaBytes = 4ull * 1024 * 1024 * 1024;
  static RefPtr<StorageManager> create(dom::ExecutionContext&);
  RefPtr<Promise> persisted();  // false
  RefPtr<Promise> persist();    // false
  RefPtr<Promise> estimate();   // {usage, quota}
  StorageEstimate estimateNow() const;

 private:
  StorageNamespace* namespace_ = nullptr;  // the Page's, which outlives its windows
  std::string storageKey_;
};

}  // namespace web::webapi

namespace web::browser {
class Navigator;
}
namespace web::webapi {
// NavigatorStorage.storage ([SameObject]: the binding caches it).
RefPtr<StorageManager> storage(browser::Navigator&);
}  // namespace web::webapi
