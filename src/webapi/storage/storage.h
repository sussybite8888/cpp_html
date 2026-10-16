// Web Storage (HTML §12) and the Storage Standard's StorageManager. Owner after wave 0: webapi-storage-idb.
//
// docs/design/webapi.md §1.1: browser::Page owns one StorageNamespace; its StorageAreas are keyed by
// ExecutionContext::storageKey(), so every file: document shares "file://" (Chrome, ARCHITECTURE.md §12).
// Wave 0: StorageArea/StorageNamespace are real (in-memory, 5 MB quota per area); Storage is the per-Window
// object over an area; storage events are dispatched to the other same-key windows by the owner package.
#pragma once

#include <map>
#include <memory>

#include "webapi/webapi_types.h"

namespace web::webapi {

// One area per (storage key, local|session).
class StorageArea : public RefCounted<StorageArea> {
 public:
  static constexpr size_t kQuotaBytes = 5 * 1024 * 1024;  // per origin, counted as UTF-16 code units * 2 (Chrome)
  size_t length() const { return items_.size(); }
  String key(size_t index) const;  // null String past the end
  String getItem(const String& key) const;  // null String when absent
  bool setItem(const String& key, const String& value, ExceptionState&);  // QuotaExceededError at 5 MB
  void removeItem(const String& key);
  void clear();
  std::vector<String> keys() const;  // insertion order (Chrome enumerates in insertion order)

 private:
  size_t usedBytes() const;
  std::vector<std::pair<String, String>> items_;
};

class StorageNamespace {
 public:
  StorageNamespace();
  ~StorageNamespace();
  StorageNamespace(const StorageNamespace&) = delete;
  StorageNamespace& operator=(const StorageNamespace&) = delete;

  RefPtr<StorageArea> localArea(const std::string& storageKey);
  RefPtr<StorageArea> sessionArea(const std::string& storageKey, uint64_t topLevelBrowsingContextId);
  // HTML §12.2.1 "broadcast": a StorageEvent at every other Window of the Page whose document has the same
  // storage key (webapi-storage-idb implements the window enumeration).
  void dispatchStorageEvent(const std::string& storageKey, dom::Document& source, const String& key,
                            const String& oldValue, const String& newValue, bool isLocal);

 private:
  std::map<std::string, RefPtr<StorageArea>> local_;
  std::map<std::pair<std::string, uint64_t>, RefPtr<StorageArea>> session_;
};

// IDL Storage: localStorage / sessionStorage of one Window (named properties via the legacy platform object hooks).
class Storage final : public RefCounted<Storage>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Storage> create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal);
  unsigned length() const { return static_cast<unsigned>(area_->length()); }
  String key(unsigned index) const { return area_->key(index); }
  String getItem(const String& key) const { return area_->getItem(key); }
  void setItem(const String& key, const String& value, ExceptionState&);
  void removeItem(const String& key);
  void clear();
  // Legacy platform object (js.md §5): named getter/setter/deleter.
  std::vector<String> supportedPropertyNames() const { return area_->keys(); }
  StorageArea& area() const { return *area_; }

 private:
  RefPtr<StorageArea> area_;
  dom::Document* document_ = nullptr;  // raw: the Window owns this object and outlives no document
  bool isLocal_ = true;
};

// WindowLocalStorage / WindowSessionStorage partial free functions (js.md §6 table).
RefPtr<Storage> localStorage(dom::ExecutionContext&, ExceptionState&);
RefPtr<Storage> sessionStorage(dom::ExecutionContext&, ExceptionState&);
// The Page's namespace for a context, installed by browser::Page (null for inert documents and workers).
void setStorageNamespaceResolver(StorageNamespace* (*resolver)(dom::ExecutionContext&));

// Storage Standard §6 StorageManager (navigator.storage): fixed quota, never persisted.
struct StorageEstimate {
  uint64_t usage = 0;
  uint64_t quota = 0;
};
class StorageManager final : public RefCounted<StorageManager>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<StorageManager> create(dom::ExecutionContext&);
  RefPtr<Promise> persisted();  // false
  RefPtr<Promise> persist();    // false
  RefPtr<Promise> estimate();   // StorageEstimate dictionary (owner converts)
};

}  // namespace web::webapi
