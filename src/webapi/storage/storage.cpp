// Web Storage (HTML §12.2) and StorageManager (Storage Standard §6). Owner: webapi-storage-idb.
#include "webapi/storage/storage.h"

#include <algorithm>

#include "base/event_loop.h"
#include "base/json.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"
#include "webapi/indexeddb/idb_store.h"

#if CPP_HTML_ENABLE_JS
#include "js/realm.h"
#endif

namespace web::webapi {

// --- StorageArea ----------------------------------------------------------------------------------------------

String StorageArea::key(size_t index) const { return index < items_.size() ? items_[index].first : String(); }

String StorageArea::getItem(const String& k) const {
  auto it = index_.find(k.toU16());
  return it == index_.end() ? String() : items_[it->second].second;
}

// HTML §12.2.1 setItem(): QuotaExceededError when the new value does not fit; the area is left unchanged.
bool StorageArea::setItem(const String& k, const String& value, ExceptionState& es) {
  auto it = index_.find(k.toU16());
  size_t oldSize = it == index_.end() ? 0 : (items_[it->second].first.length() + items_[it->second].second.length()) * 2;
  size_t newSize = (k.length() + value.length()) * 2;
  if (usedBytes_ - oldSize + newSize > kQuotaBytes) {
    es.throwDOMException(DOMExceptionCode::QuotaExceededError,
                         String("Setting the value of '") + k + "' exceeded the quota.");
    return false;
  }
  usedBytes_ = usedBytes_ - oldSize + newSize;
  if (it == index_.end()) {
    index_.emplace(k.toU16(), items_.size());
    items_.emplace_back(k, value);
  } else {
    items_[it->second].second = value;
  }
  return true;
}

bool StorageArea::removeItem(const String& k) {
  auto it = index_.find(k.toU16());
  if (it == index_.end()) return false;
  size_t at = it->second;
  usedBytes_ -= (items_[at].first.length() + items_[at].second.length()) * 2;
  index_.erase(it);
  items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(at));
  for (size_t i = at; i < items_.size(); ++i) index_[items_[i].first.toU16()] = i;
  return true;
}

bool StorageArea::clear() {
  bool had = !items_.empty();
  items_.clear();
  index_.clear();
  usedBytes_ = 0;
  return had;
}

std::vector<String> StorageArea::keys() const {
  std::vector<String> out;
  out.reserve(items_.size());
  for (const auto& p : items_) out.push_back(p.first);
  return out;
}

// --- StorageNamespace -----------------------------------------------------------------------------------------

// The Storage objects of the Page that can receive storage events. Storage objects remove themselves when they die and
// hold a weak reference, so a namespace that goes first is safe.
struct StorageNamespace::Listeners {
  std::vector<Storage*> storages;
};

StorageNamespace::StorageNamespace() : listeners_(std::make_shared<Listeners>()) {}
StorageNamespace::~StorageNamespace() = default;

RefPtr<StorageArea> StorageNamespace::localArea(const std::string& storageKey) {
  RefPtr<StorageArea>& area = local_[storageKey];
  if (!area) area = makeRef<StorageArea>();
  return area;
}

RefPtr<StorageArea> StorageNamespace::sessionArea(const std::string& storageKey, uint64_t topLevelBrowsingContextId) {
  RefPtr<StorageArea>& area = session_[{storageKey, topLevelBrowsingContextId}];
  if (!area) area = makeRef<StorageArea>();
  return area;
}

RefPtr<idb::Registry> StorageNamespace::indexedDBRegistry(const std::string& storageKey) {
  RefPtr<idb::Registry>& registry = indexedDB_[storageKey];
  if (!registry) registry = makeRef<idb::Registry>();
  return registry;
}

uint64_t StorageNamespace::usageFor(const std::string& storageKey) const {
  uint64_t total = 0;
  if (auto it = local_.find(storageKey); it != local_.end()) total += it->second->usedBytes();
  for (const auto& [key, area] : session_)
    if (key.first == storageKey) total += area->usedBytes();
  if (auto it = indexedDB_.find(storageKey); it != indexedDB_.end())
    for (const auto& db : it->second->all())
      for (const auto& store : db->stores)
        for (const auto& [_, value] : store->records) total += value ? value->data().size() : 0;
  return total;
}

// HTML §12.2.1 "broadcast" (the storage-key form: the area is looked up from the key and kind).
void StorageNamespace::dispatchStorageEvent(const std::string& storageKey, dom::Document& source, const String& key,
                                            const String& oldValue, const String& newValue, bool isLocal) {
  if (!isLocal) return;  // a session area is named by its browsing context, which this overload does not know
  dispatchStorageEvent(*localArea(storageKey), nullptr, source, key, oldValue, newValue);
}

// §12.2.1 "broadcast": for each Window whose Storage object uses `area` and is not the source's Storage object, queue
// a task that fires `storage` at that Window with the changed key, the values, the source's URL and its own Storage.
void StorageNamespace::dispatchStorageEvent(const StorageArea& area, const Storage* sourceStorage, dom::Document& source,
                                            const String& key, const String& oldValue, const String& newValue) {
  std::vector<RefPtr<Storage>> targets;
  for (Storage* s : listeners_->storages)
    if (s != sourceStorage && &s->area() == &area && s->document()) targets.emplace_back(s);
  String url = String::fromUtf8(source.url().serialize());
  for (RefPtr<Storage>& target : targets) {
    dom::Document* document = target->document();
    if (document->isContextDestroyed()) continue;
    RefPtr<dom::Document> keepDocument(document);
    document->eventLoop().postTask(
        TaskSource::DOMManipulation,
        [target, keepDocument, key, oldValue, newValue, url] {
          dom::EventTarget* window = keepDocument->host() ? keepDocument->host()->windowEventTarget() : nullptr;
          if (!window || keepDocument->isContextDestroyed()) return;
          dom::StorageEvent::Init init;
          init.key = key;
          init.oldValue = oldValue;
          init.newValue = newValue;
          init.url = url;
          init.storageAreaKeepAlive = target;
          init.storageArea = target.get();
          RefPtr<dom::StorageEvent> event = dom::StorageEvent::create(AtomicString("storage"), init);
          window->dispatchEvent(*event);
        },
        &document->taskGroup());
  }
}

// --- Storage ----------------------------------------------------------------------------------------------------

RefPtr<Storage> Storage::create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal) {
  auto storage = makeRef<Storage>();
  storage->area_ = std::move(area);
  storage->document_ = document;
  storage->isLocal_ = isLocal;
  return storage;
}

RefPtr<Storage> Storage::create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal, StorageNamespace& ns) {
  RefPtr<Storage> storage = create(std::move(area), document, isLocal);
  storage->namespace_ = &ns;
  storage->listeners_ = ns.listeners_;
  ns.listeners_->storages.push_back(storage.get());
  return storage;
}

Storage::~Storage() {
  if (auto listeners = listeners_.lock()) std::erase(listeners->storages, this);
}

void Storage::broadcast(const String& key, const String& oldValue, const String& newValue) {
  if (namespace_ && document_) namespace_->dispatchStorageEvent(*area_, this, *document_, key, oldValue, newValue);
}

// HTML §12.2.1: setItem stores the value (QuotaExceededError when it does not fit), and broadcasts unless the value is
// unchanged; removeItem and clear broadcast only when something was removed.
void Storage::setItem(const String& key, const String& value, ExceptionState& es) {
  String old = area_->getItem(key);
  if (!old.isNull() && old == value) return;
  if (!area_->setItem(key, value, es)) return;
  broadcast(key, old, value);
}

void Storage::removeItem(const String& key) {
  String old = area_->getItem(key);
  if (area_->removeItem(key)) broadcast(key, old, String());
}

void Storage::clear() {
  if (area_->clear()) broadcast(String(), String(), String());
}

namespace {
StorageNamespace* (*g_resolver)(dom::ExecutionContext&) = nullptr;
const char kLocalStorageKey = 0;
const char kSessionStorageKey = 0;

// A Storage object that has no document (or no Page) still works against a process-wide namespace, which also serves
// worker globals.
StorageNamespace& fallbackNamespace() {
  static auto* ns = new StorageNamespace();
  return *ns;
}

// HTML §12.2.1: the Storage of a Window is null-origin-guarded: an opaque origin throws SecurityError.
bool opaque(dom::ExecutionContext& context) {
  const std::string& key = context.storageKey();
  return key.empty() || key == "null";
}

// One Storage object per Document (the IDL attribute returns the same object every time).
RefPtr<Storage> storageFor(dom::ExecutionContext& context, bool isLocal, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  if (!document || opaque(context)) {
    const char* scheme = context.url().scheme().c_str();
    es.throwSecurityError(String(std::string(scheme) == "data" ? "Storage is disabled inside 'data:' URLs." : "Access is denied for this document."));
    return nullptr;
  }
  StorageNamespace& ns = storageNamespaceFor(context);
  const void* key = isLocal ? &kLocalStorageKey : &kSessionStorageKey;
  if (RefCountedBase* existing = document->supplement(key)) return RefPtr<Storage>(static_cast<Storage*>(existing));
  RefPtr<StorageArea> area = isLocal ? ns.localArea(context.storageKey()) : ns.sessionArea(context.storageKey(), 0);
  RefPtr<Storage> storage = Storage::create(std::move(area), document, isLocal, ns);
  document->setSupplement(key, storage);
  return storage;
}
}  // namespace

void setStorageNamespaceResolver(StorageNamespace* (*resolver)(dom::ExecutionContext&)) { g_resolver = resolver; }

StorageNamespace& storageNamespaceFor(dom::ExecutionContext& context) {
  StorageNamespace* ns = g_resolver ? g_resolver(context) : nullptr;
  return ns ? *ns : fallbackNamespace();
}

RefPtr<Storage> localStorage(dom::ExecutionContext& context, ExceptionState& es) { return storageFor(context, true, es); }
RefPtr<Storage> sessionStorage(dom::ExecutionContext& context, ExceptionState& es) {
  return storageFor(context, false, es);
}

// --- StorageManager -------------------------------------------------------------------------------------------------

RefPtr<StorageManager> StorageManager::create(dom::ExecutionContext& context) {
  auto manager = makeRef<StorageManager>();
  manager->namespace_ = &storageNamespaceFor(context);
  manager->storageKey_ = context.storageKey();
  return manager;
}

RefPtr<Promise> StorageManager::persisted() { return Promise::resolved(PromiseValue(false)); }
RefPtr<Promise> StorageManager::persist() { return Promise::resolved(PromiseValue(false)); }

StorageEstimate StorageManager::estimateNow() const {
  StorageEstimate e;
  e.usage = namespace_ ? namespace_->usageFor(storageKey_) : 0;
  e.quota = kQuotaBytes;
  return e;
}

// Storage Standard §6.2 estimate(): {usage, quota}.
RefPtr<Promise> StorageManager::estimate() {
  StorageEstimate e = estimateNow();
  JsonValue dict = JsonValue::object();
  dict.set("usage", static_cast<double>(e.usage));
  dict.set("quota", static_cast<double>(e.quota));
  return Promise::resolved(PromiseValue(std::move(dict)));
}

RefPtr<StorageManager> storage(browser::Navigator&) {
#if CPP_HTML_ENABLE_JS
  if (js::Realm* realm = js::Realm::current()) return StorageManager::create(realm->executionContext());
#endif
  return makeRef<StorageManager>();
}

}  // namespace web::webapi
