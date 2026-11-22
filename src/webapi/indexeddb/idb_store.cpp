// IndexedDB 3 §2 data model: object stores, indexes, databases, the cursor walk. Owner: webapi-storage-idb.
#include "webapi/indexeddb/idb_store.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace web::webapi::idb {

// --- cursor walk ----------------------------------------------------------------------------------------------

namespace {
struct Bound {
  EntryKey at;
  bool inclusive;
};
}  // namespace

// IndexedDB 3 §4.9 "iterate a cursor", steps 5-14, over an ordered entry map. The strictest of the start bounds (the
// current position, the key range, the continue target) is one seek; the far end of the range is checked once.
Entries::const_iterator seek(const Entries& entries, Direction direction, const KeyRange* range, const EntryKey* position,
                             const Key* targetKey, const Key* targetPrimary) {
  const bool forward = direction == Direction::Next || direction == Direction::NextUnique;
  const bool unique = direction == Direction::NextUnique || direction == Direction::PrevUnique;
  EntryLess less;
  std::optional<Bound> bound;
  // Forward walks keep the greatest lower bound, backward walks the least upper bound.
  auto tighten = [&](EntryKey at, bool inclusive) {
    if (!bound) {
      bound = Bound{std::move(at), inclusive};
      return;
    }
    bool replace;
    if (forward)
      replace = less(bound->at, at) || (!less(at, bound->at) && bound->inclusive && !inclusive);
    else
      replace = less(at, bound->at) || (!less(bound->at, at) && bound->inclusive && !inclusive);
    if (replace) bound = Bound{std::move(at), inclusive};
  };
  if (forward) {
    if (position) tighten(unique ? EntryKey{position->key, Key::max()} : *position, false);
    if (range && range->lower)
      tighten(range->lowerOpen ? EntryKey{*range->lower, Key::max()} : EntryKey{*range->lower, Key::min()}, !range->lowerOpen);
    if (targetKey) tighten({*targetKey, targetPrimary ? *targetPrimary : Key::min()}, true);
    auto it = !bound ? entries.begin() : bound->inclusive ? entries.lower_bound(bound->at) : entries.upper_bound(bound->at);
    if (it == entries.end() || !withinUpper(range, it->first.key)) return entries.end();
    return it;
  }
  if (position) tighten(unique ? EntryKey{position->key, Key::min()} : *position, false);
  if (range && range->upper)
    tighten(range->upperOpen ? EntryKey{*range->upper, Key::min()} : EntryKey{*range->upper, Key::max()}, !range->upperOpen);
  if (targetKey) tighten({*targetKey, targetPrimary ? *targetPrimary : Key::max()}, true);
  auto it = !bound ? entries.end() : bound->inclusive ? entries.upper_bound(bound->at) : entries.lower_bound(bound->at);
  if (it == entries.begin()) return entries.end();
  --it;
  if (range && range->lower) {
    int c = compare(it->first.key, *range->lower);
    if (c < 0 || (c == 0 && range->lowerOpen)) return entries.end();
  }
  if (unique) it = entries.lower_bound({it->first.key, Key::min()});  // the lowest primary key of the key just found
  return it;
}

Entries::const_iterator firstInRange(const Entries& entries, const KeyRange* range) {
  return seek(entries, Direction::Next, range, nullptr);
}

// --- IndexData ----------------------------------------------------------------------------------------------------

bool IndexData::conflicts(const std::vector<Key>& keys, const Key& primary) const {
  if (!unique) return false;
  for (const Key& k : keys) {
    for (auto it = entries.lower_bound({k, Key::min()}); it != entries.end() && compare(it->first.key, k) == 0; ++it)
      if (compare(it->first.primary, primary) != 0) return true;
  }
  return false;
}

void IndexData::setKeys(const Key& primary, std::vector<Key> keys) {
  if (auto old = keysOf.find(primary); old != keysOf.end()) {
    for (const Key& k : old->second) entries.erase({k, primary});
    keysOf.erase(old);
  }
  if (keys.empty()) return;
  for (const Key& k : keys) entries.emplace(EntryKey{k, primary}, Value());
  keysOf[primary] = std::move(keys);
}

std::vector<Key> IndexData::keysFor(const Key& primary) const {
  auto it = keysOf.find(primary);
  return it == keysOf.end() ? std::vector<Key>() : it->second;
}

// --- StoreData -----------------------------------------------------------------------------------------------------

namespace {
bool nameLess(const String& a, const String& b) { return a.view() < b.view(); }
}  // namespace

IndexData* StoreData::findIndex(const String& n) const {
  for (const auto& i : indexes)
    if (i->name == n) return i.get();
  return nullptr;
}

void StoreData::addIndex(RefPtr<IndexData> index, UndoLog* undo) {
  auto at = std::upper_bound(indexes.begin(), indexes.end(), index, [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
  indexes.insert(at, index);
  if (undo) undo->push_back([self = RefPtr<StoreData>(this), index] { std::erase(self->indexes, index); });
}

void StoreData::removeIndex(const String& n, UndoLog* undo) {
  auto it = std::find_if(indexes.begin(), indexes.end(), [&](const auto& i) { return i->name == n; });
  if (it == indexes.end()) return;
  RefPtr<IndexData> index = *it;
  indexes.erase(it);
  if (undo)
    undo->push_back([self = RefPtr<StoreData>(this), index] {
      auto at = std::upper_bound(self->indexes.begin(), self->indexes.end(), index, [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
      self->indexes.insert(at, index);
    });
}

void StoreData::renameIndex(IndexData& index, const String& newName, UndoLog* undo) {
  RefPtr<IndexData> keep(&index);
  String old = index.name;
  auto resort = [this] {
    std::stable_sort(indexes.begin(), indexes.end(), [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
  };
  index.name = newName;
  resort();
  if (undo)
    undo->push_back([self = RefPtr<StoreData>(this), keep, old] {
      keep->name = old;
      std::stable_sort(self->indexes.begin(), self->indexes.end(), [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
    });
}

Value StoreData::find(const Key& key) const {
  auto it = records.find({key, key});
  return it == records.end() ? Value() : it->second;
}

// The generator holds the next number; past 2^53 (where doubles stop counting by one) it is infinity: exhausted.
bool StoreData::generateKey(Key& out, UndoLog* undo) {
  if (generator > kMaxGeneratorValue) return false;
  out = Key::makeNumber(generator);
  double old = generator;
  generator = generator >= kMaxGeneratorValue ? std::numeric_limits<double>::infinity() : generator + 1;
  if (undo) undo->push_back([self = RefPtr<StoreData>(this), old] { self->generator = old; });
  return true;
}

// §2.7 "possibly update the key generator": value = min(key, 2^53) floored; raise the generator past it.
void StoreData::updateGenerator(const Key& key, UndoLog* undo) {
  if (key.type != Key::Type::Number) return;
  double value = std::floor(std::min(key.number, kMaxGeneratorValue));
  if (value < generator) return;
  double old = generator;
  generator = value >= kMaxGeneratorValue ? std::numeric_limits<double>::infinity() : value + 1;
  if (undo) undo->push_back([self = RefPtr<StoreData>(this), old] { self->generator = old; });
}

void StoreData::put(const Key& primary, Value value, const std::vector<std::vector<Key>>& indexKeys, UndoLog* undo) {
  EntryKey entry{primary, primary};
  Value oldValue;
  bool existed = false;
  if (auto it = records.find(entry); it != records.end()) {
    existed = true;
    oldValue = it->second;
    it->second = value;
  } else {
    records.emplace(entry, value);
  }
  std::vector<std::vector<Key>> oldKeys;
  for (size_t i = 0; i < indexes.size(); ++i) {
    oldKeys.push_back(indexes[i]->keysFor(primary));
    indexes[i]->setKeys(primary, i < indexKeys.size() ? indexKeys[i] : std::vector<Key>());
  }
  if (!undo) return;
  std::vector<RefPtr<IndexData>> touched(indexes.begin(), indexes.end());
  undo->push_back([self = RefPtr<StoreData>(this), entry, existed, oldValue, oldKeys = std::move(oldKeys), touched = std::move(touched)] {
    if (existed) self->records[entry] = oldValue;
    else self->records.erase(entry);
    for (size_t i = 0; i < touched.size(); ++i) touched[i]->setKeys(entry.key, oldKeys[i]);
  });
}

size_t StoreData::removeRange(const KeyRange& range, UndoLog* undo) {
  size_t removed = 0;
  while (true) {
    auto it = firstInRange(records, &range);
    if (it == records.end()) break;
    EntryKey entry = it->first;
    Value oldValue = it->second;
    std::vector<std::vector<Key>> oldKeys;
    for (auto& index : indexes) {
      oldKeys.push_back(index->keysFor(entry.key));
      index->setKeys(entry.key, {});
    }
    records.erase(it);
    ++removed;
    if (undo) {
      std::vector<RefPtr<IndexData>> touched(indexes.begin(), indexes.end());
      undo->push_back([self = RefPtr<StoreData>(this), entry, oldValue, oldKeys = std::move(oldKeys), touched = std::move(touched)] {
        self->records[entry] = oldValue;
        for (size_t i = 0; i < touched.size(); ++i) touched[i]->setKeys(entry.key, oldKeys[i]);
      });
    }
  }
  return removed;
}

void StoreData::clear(UndoLog* undo) {
  auto savedRecords = std::make_shared<Entries>(std::move(records));
  records.clear();
  struct IndexState {
    RefPtr<IndexData> index;
    Entries entries;
    std::map<Key, std::vector<Key>, KeyLess> keysOf;
  };
  auto savedIndexes = std::make_shared<std::vector<IndexState>>();
  for (auto& index : indexes) {
    savedIndexes->push_back({index, std::move(index->entries), std::move(index->keysOf)});
    index->entries.clear();
    index->keysOf.clear();
  }
  if (!undo) return;
  undo->push_back([self = RefPtr<StoreData>(this), savedRecords, savedIndexes] {
    self->records = std::move(*savedRecords);
    for (auto& s : *savedIndexes) {
      s.index->entries = std::move(s.entries);
      s.index->keysOf = std::move(s.keysOf);
    }
  });
}

// --- Database and Registry ------------------------------------------------------------------------------------------

StoreData* Database::findStore(const String& n) const {
  for (const auto& s : stores)
    if (s->name == n) return s.get();
  return nullptr;
}

void Database::addStore(RefPtr<StoreData> store, UndoLog* undo) {
  auto at = std::upper_bound(stores.begin(), stores.end(), store, [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
  stores.insert(at, store);
  if (undo) undo->push_back([self = RefPtr<Database>(this), store] { std::erase(self->stores, store); });
}

void Database::removeStore(const String& n, UndoLog* undo) {
  auto it = std::find_if(stores.begin(), stores.end(), [&](const auto& s) { return s->name == n; });
  if (it == stores.end()) return;
  RefPtr<StoreData> store = *it;
  stores.erase(it);
  if (undo)
    undo->push_back([self = RefPtr<Database>(this), store] {
      auto at = std::upper_bound(self->stores.begin(), self->stores.end(), store, [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
      self->stores.insert(at, store);
    });
}

void Database::renameStore(StoreData& store, const String& newName, UndoLog* undo) {
  RefPtr<StoreData> keep(&store);
  String old = store.name;
  store.name = newName;
  std::stable_sort(stores.begin(), stores.end(), [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
  if (undo)
    undo->push_back([self = RefPtr<Database>(this), keep, old] {
      keep->name = old;
      std::stable_sort(self->stores.begin(), self->stores.end(), [](const auto& a, const auto& b) { return nameLess(a->name, b->name); });
    });
}

RefPtr<Database> Registry::find(const String& name) const {
  auto it = databases_.find(name.toU16());
  return it == databases_.end() ? nullptr : it->second;
}

RefPtr<Database> Registry::findOrCreate(const String& name) {
  RefPtr<Database>& slot = databases_[name.toU16()];
  if (!slot) {
    slot = makeRef<Database>();
    slot->name = name;
  }
  return slot;
}

void Registry::remove(const String& name) { databases_.erase(name.toU16()); }

std::vector<RefPtr<Database>> Registry::all() const {
  std::vector<RefPtr<Database>> out;
  for (const auto& [_, db] : databases_) out.push_back(db);
  return out;
}

}  // namespace web::webapi::idb
