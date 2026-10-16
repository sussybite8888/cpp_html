// Web Storage (HTML §12.2). Owner after wave 0: webapi-storage-idb.
#include "webapi/storage/storage.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/execution_context.h"

namespace web::webapi {

// --- StorageArea ----------------------------------------------------------------------------------------------

String StorageArea::key(size_t index) const { return index < items_.size() ? items_[index].first : String(); }

String StorageArea::getItem(const String& k) const {
  for (const auto& [name, value] : items_)
    if (name == k) return value;
  return String();
}

size_t StorageArea::usedBytes() const {
  size_t total = 0;
  for (const auto& [name, value] : items_) total += (name.length() + value.length()) * 2;
  return total;
}

// HTML §12.2.1 setItem(): QuotaExceededError when the new value does not fit; the area is left unchanged.
bool StorageArea::setItem(const String& k, const String& value, ExceptionState& es) {
  auto it = std::find_if(items_.begin(), items_.end(), [&](const auto& p) { return p.first == k; });
  size_t before = usedBytes();
  size_t oldSize = it == items_.end() ? 0 : (it->first.length() + it->second.length()) * 2;
  size_t newSize = (k.length() + value.length()) * 2;
  if (before - oldSize + newSize > kQuotaBytes) {
    es.throwDOMException(DOMExceptionCode::QuotaExceededError,
                         String("Failed to execute 'setItem' on 'Storage': Setting the value of '") + k +
                             "' exceeded the quota.");
    return false;
  }
  if (it == items_.end())
    items_.emplace_back(k, value);
  else
    it->second = value;
  return true;
}

void StorageArea::removeItem(const String& k) {
  items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const auto& p) { return p.first == k; }), items_.end());
}

void StorageArea::clear() { items_.clear(); }

std::vector<String> StorageArea::keys() const {
  std::vector<String> out;
  out.reserve(items_.size());
  for (const auto& p : items_) out.push_back(p.first);
  return out;
}

// --- StorageNamespace -----------------------------------------------------------------------------------------

StorageNamespace::StorageNamespace() = default;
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

// Wave 0: a Page has one Window per frame and no window enumeration yet; webapi-storage-idb broadcasts.
void StorageNamespace::dispatchStorageEvent(const std::string&, dom::Document&, const String&, const String&,
                                            const String&, bool) {}

// --- Storage ----------------------------------------------------------------------------------------------------

RefPtr<Storage> Storage::create(RefPtr<StorageArea> area, dom::Document* document, bool isLocal) {
  auto storage = makeRef<Storage>();
  storage->area_ = std::move(area);
  storage->document_ = document;
  storage->isLocal_ = isLocal;
  return storage;
}

void Storage::setItem(const String& key, const String& value, ExceptionState& es) {
  String old = area_->getItem(key);
  if (old == value && !old.isNull()) return;  // §12.2.1 step 3: no change, no event
  if (!area_->setItem(key, value, es)) return;
  (void)document_;
  (void)isLocal_;
}

void Storage::removeItem(const String& key) { area_->removeItem(key); }
void Storage::clear() { area_->clear(); }

namespace {
StorageNamespace* (*g_resolver)(dom::ExecutionContext&) = nullptr;
const char kLocalStorageKey = 0;
const char kSessionStorageKey = 0;

// One Storage object per Document (the IDL attribute returns the same object every time).
RefPtr<Storage> storageFor(dom::ExecutionContext& context, bool isLocal, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  StorageNamespace* ns = g_resolver ? g_resolver(context) : nullptr;
  if (!document || !ns) {
    es.throwSecurityError(String("Storage is disabled inside 'data:' URLs and opaque contexts."));
    return nullptr;
  }
  const void* key = isLocal ? &kLocalStorageKey : &kSessionStorageKey;
  if (RefCountedBase* existing = document->supplement(key)) return RefPtr<Storage>(static_cast<Storage*>(existing));
  RefPtr<StorageArea> area = isLocal ? ns->localArea(context.storageKey()) : ns->sessionArea(context.storageKey(), 0);
  RefPtr<Storage> storage = Storage::create(std::move(area), document, isLocal);
  document->setSupplement(key, storage);
  return storage;
}
}  // namespace

void setStorageNamespaceResolver(StorageNamespace* (*resolver)(dom::ExecutionContext&)) { g_resolver = resolver; }
RefPtr<Storage> localStorage(dom::ExecutionContext& context, ExceptionState& es) { return storageFor(context, true, es); }
RefPtr<Storage> sessionStorage(dom::ExecutionContext& context, ExceptionState& es) {
  return storageFor(context, false, es);
}

// --- StorageManager (wave-0 stub with the documented fixed answers) ------------------------------------

RefPtr<StorageManager> StorageManager::create(dom::ExecutionContext&) { return makeRef<StorageManager>(); }
RefPtr<Promise> StorageManager::persisted() { return Promise::resolved(PromiseValue(false)); }
RefPtr<Promise> StorageManager::persist() { return Promise::resolved(PromiseValue(false)); }
RefPtr<Promise> StorageManager::estimate() { return Promise::resolved(PromiseValue()); }

}  // namespace web::webapi
