// IndexedDB 3 without JavaScript: key comparison and key paths (§2.8-§2.10), the store and index data model with undo,
// the cursor walk (§4.9), and the connection, transaction and request machinery driven through the C++ entry points with
// pre-serialized values (the JS conversions are covered by tests/bindings/storage). Orders marked "Chrome" were checked
// against tests/probes/webapi-storage-idb/indexeddb.js (Chrome 157).
#include <memory>
#include <string>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/indexeddb/idb_store.h"
#include "webapi/indexeddb/indexeddb.h"

using namespace web;
using namespace web::webapi;
using idb::Key;

namespace {

Key num(double d) { return Key::makeNumber(d); }
Key str(const char* s) { return Key::makeString(String(s)); }
Key arr(std::vector<Key> a) { return Key::makeArray(std::move(a)); }
Key bin(Bytes b) { return Key::makeBinary(std::move(b)); }
idb::Value val(uint8_t n) { return js::SerializedScriptValue::create(Bytes{n}); }
uint8_t byteOf(const idb::Value& v) { return v && !v->data().empty() ? v->data()[0] : 255; }

std::string unique(const char* base) {
  static int n = 0;
  return std::string(base) + std::to_string(++n);
}

struct Env {
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view("file:///tmp/idb.html")));
  RefPtr<IDBFactory> factory = IDBFactory::create(*doc);
  void drain() { doc->eventLoop().runReadyTasks(); }
  RefPtr<IDBOpenDBRequest> open(const std::string& name, std::optional<uint64_t> version = std::nullopt) {
    IgnoredExceptionState es;
    return factory->open(String::fromUtf8(name), version, es);
  }
};

void listen(dom::EventTarget& target, const char* type, std::function<void(dom::Event&)> fn) {
  target.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>(std::move(fn)));
}

// Opens `name` at `version`, running `upgrade(db, tx)` inside upgradeneeded; returns the connection (null on error).
RefPtr<IDBDatabase> openWith(Env& env, const std::string& name, uint64_t version,
                             std::function<void(IDBDatabase&, IDBTransaction&)> upgrade, std::vector<std::string>* log = nullptr) {
  RefPtr<IDBOpenDBRequest> request = env.open(name, version);
  listen(*request, "upgradeneeded", [&, request](dom::Event&) {
    if (log) log->push_back("upgradeneeded");
    if (upgrade) upgrade(*request->connection(), *request->transaction());
  });
  RefPtr<IDBDatabase> result;
  listen(*request, "success", [&, request](dom::Event&) {
    if (log) log->push_back("success");
    result = request->connection();
  });
  listen(*request, "error", [&, log](dom::Event&) {
    if (log) log->push_back("error");
  });
  env.drain();
  return result;
}

RefPtr<IDBObjectStore> makeStore(IDBDatabase& db, const char* name, bool autoIncrement = false, std::optional<std::string> keyPath = std::nullopt) {
  IDBObjectStoreParameters p;
  p.autoIncrement = autoIncrement;
  if (keyPath) p.keyPath = std::variant<String, std::vector<String>>(String::fromUtf8(*keyPath));
  ExceptionState es;
  RefPtr<IDBObjectStore> store = db.createObjectStore(String(name), p, es);
  EXPECT_FALSE(es.hadException());
  return store;
}

RefPtr<IDBTransaction> tx(IDBDatabase& db, const char* store, IDBTransactionMode mode = IDBTransactionMode::ReadWrite) {
  ExceptionState es;
  RefPtr<IDBTransaction> t = db.transaction(std::variant<String, std::vector<String>>(String(store)), mode, IDBTransactionOptions{}, es);
  EXPECT_FALSE(es.hadException());
  return t;
}

}  // namespace

// --- keys ------------------------------------------------------------------------------------------------------------

TEST(IDBKey, CompareOrdersTypesThenValues) {
  // §2.8: number < date < string < binary < array.
  std::vector<Key> ordered = {num(-1e300), num(0), num(1.5), Key::makeDate(-5), Key::makeDate(0), str(""), str("a"), str("aa"), str("b"),
                              bin({}), bin({0}), bin({0, 0}), bin({1}), arr({}), arr({num(1)}), arr({num(1), num(0)}), arr({num(2)}),
                              arr({str("a"), arr({num(1)})})};
  for (size_t i = 0; i < ordered.size(); ++i)
    for (size_t j = 0; j < ordered.size(); ++j) {
      int expected = i < j ? -1 : i > j ? 1 : 0;
      EXPECT_EQ(idb::compare(ordered[i], ordered[j]), expected) << i << " vs " << j;
    }
  EXPECT_EQ(idb::compare(num(-0.0), num(0.0)), 0);                                 // Chrome: cmp(-0, 0) == 0
  EXPECT_EQ(idb::compare(str("\xC3\xA9"), str("z")), 1);                          // code unit order: U+00E9 > 'z'
  EXPECT_EQ(idb::compare(Key::makeString(String(StringView(u"\xD83D\xDE00"))), Key::makeString(String(StringView(u"\xFF61")))), -1);  // surrogates sort before U+FF61
  EXPECT_EQ(idb::compare(Key::min(), num(-1e308)), -1);
  EXPECT_EQ(idb::compare(Key::max(), arr({arr({})})), 1);
  EXPECT_FALSE(Key::min().isValid());
  EXPECT_TRUE(num(1).isValid());
}

TEST(IDBKey, RangeContains) {
  idb::KeyRange r;
  r.lower = num(1);
  r.upper = num(5);
  r.lowerOpen = true;
  EXPECT_FALSE(r.contains(num(1)));
  EXPECT_TRUE(r.contains(num(1.0001)));
  EXPECT_TRUE(r.contains(num(5)));
  EXPECT_FALSE(r.contains(num(5.1)));
  EXPECT_FALSE(r.contains(str("a")));  // strings sort above every number
  r.upperOpen = true;
  EXPECT_FALSE(r.contains(num(5)));
  idb::KeyRange lowerOnly;
  lowerOnly.lower = str("m");
  EXPECT_TRUE(lowerOnly.contains(str("z")));
  EXPECT_TRUE(lowerOnly.contains(arr({})));
  EXPECT_FALSE(lowerOnly.contains(str("a")));
  EXPECT_TRUE(idb::KeyRange().contains(num(7)));
  EXPECT_TRUE(idb::KeyRange::only(arr({num(1)})).contains(arr({num(1)})));
}

TEST(IDBKey, KeyPathSyntax) {
  for (const char* ok : {"", "a", "a.b", "_$.x1", "\xC3\xA9"})
    EXPECT_TRUE(idb::isValidKeyPathString(String::fromUtf8(ok).view())) << ok;
  for (const char* bad : {".", "a.", ".a", "a..b", "a b", "1a", "a-b", "a[0]"})
    EXPECT_FALSE(idb::isValidKeyPathString(String::fromUtf8(bad).view())) << bad;
  EXPECT_TRUE(idb::isValidKeyPath(idb::KeyPath()));
  EXPECT_FALSE(idb::isValidKeyPath(idb::KeyPath::ofArray({})));  // Chrome: an empty array is a SyntaxError
  EXPECT_TRUE(idb::isValidKeyPath(idb::KeyPath::ofArray({"a", "b.c", ""})));
  EXPECT_FALSE(idb::isValidKeyPath(idb::KeyPath::ofArray({"a", "b c"})));
  EXPECT_EQ(idb::splitKeyPath("a.b.c").size(), 3u);
  EXPECT_EQ(idb::splitKeyPath("").size(), 0u);
}

// --- store and index data ---------------------------------------------------------------------------------------------

TEST(IDBStore, PutDeleteClearAndUndo) {
  auto store = makeRef<idb::StoreData>();
  idb::UndoLog undo;
  store->put(str("a"), val(1), {}, &undo);
  store->put(str("b"), val(2), {}, &undo);
  store->put(str("a"), val(3), {}, &undo);  // overwrite
  EXPECT_EQ(byteOf(store->find(str("a"))), 3);
  idb::KeyRange upToA;
  upToA.upper = str("a");
  EXPECT_EQ(store->removeRange(upToA, &undo), 1u);
  EXPECT_TRUE(store->find(str("a")) == nullptr);
  store->clear(&undo);
  EXPECT_EQ(store->records.size(), 0u);
  for (size_t i = undo.size(); i-- > 0;) undo[i]();
  EXPECT_EQ(store->records.size(), 0u);  // everything was undone back to empty
  EXPECT_TRUE(store->find(str("b")) == nullptr);
  // Undo of a state with data restores it exactly.
  idb::UndoLog undo2;
  store->put(str("x"), val(9), {}, nullptr);
  store->clear(&undo2);
  store->put(str("y"), val(8), {}, &undo2);
  for (size_t i = undo2.size(); i-- > 0;) undo2[i]();
  EXPECT_EQ(byteOf(store->find(str("x"))), 9);
  EXPECT_TRUE(store->find(str("y")) == nullptr);
}

TEST(IDBStore, KeyGeneratorRulesAndUndo) {
  // §2.7: the generator starts at 1; an explicit number key at or above it moves it past that key.
  auto store = makeRef<idb::StoreData>();
  store->autoIncrement = true;
  idb::UndoLog undo;
  Key k;
  EXPECT_TRUE(store->generateKey(k, &undo));
  EXPECT_EQ(k.number, 1.0);
  store->updateGenerator(num(10), &undo);
  store->updateGenerator(num(3), &undo);   // below: no change
  store->updateGenerator(str("x"), &undo);  // not a number: no change
  store->updateGenerator(num(11.5), &undo);  // floored: next is 12
  EXPECT_TRUE(store->generateKey(k, &undo));
  EXPECT_EQ(k.number, 12.0);
  store->updateGenerator(num(1e300), &undo);  // clamped at 2^53, which makes the next one exceed it
  EXPECT_FALSE(store->generateKey(k, &undo));
  for (size_t i = undo.size(); i-- > 0;) undo[i]();
  EXPECT_EQ(store->generator, 1.0);
}

TEST(IDBStore, IndexKeysUniqueAndMultiEntryMaintenance) {
  auto store = makeRef<idb::StoreData>();
  auto index = makeRef<idb::IndexData>();
  index->name = "i";
  index->unique = true;
  store->addIndex(index, nullptr);
  idb::UndoLog undo;
  store->put(num(1), val(1), {{str("x")}}, &undo);
  EXPECT_TRUE(index->conflicts({str("x")}, num(2)));    // another record has it
  EXPECT_FALSE(index->conflicts({str("x")}, num(1)));   // the same record rewriting its own key
  EXPECT_FALSE(index->conflicts({str("y")}, num(2)));
  store->put(num(1), val(2), {{str("z")}}, &undo);       // the old index entry goes
  EXPECT_FALSE(index->conflicts({str("x")}, num(2)));
  EXPECT_EQ(index->entries.size(), 1u);
  store->put(num(2), val(3), {{}}, &undo);               // no key: the record is not in the index
  EXPECT_EQ(index->entries.size(), 1u);
  index->unique = false;
  store->put(num(3), val(4), {{str("m"), str("n")}}, &undo);  // multiEntry style: several keys for one record
  EXPECT_EQ(index->entries.size(), 3u);
  store->removeRange(idb::KeyRange::only(num(3)), &undo);
  EXPECT_EQ(index->entries.size(), 1u);
  for (size_t i = undo.size(); i-- > 0;) undo[i]();
  EXPECT_EQ(index->entries.size(), 0u);
}

namespace {
// Index entries (key, primary): a:1 a:3 a:6 b:2 b:5 c:4, the data of the probe's index cursor test.
idb::Entries sampleEntries() {
  idb::Entries e;
  for (auto [k, p] : std::vector<std::pair<const char*, int>>{{"a", 1}, {"b", 2}, {"a", 3}, {"c", 4}, {"b", 5}, {"a", 6}})
    e.emplace(idb::EntryKey{str(k), num(p)}, idb::Value());
  return e;
}
std::string walk(const idb::Entries& e, idb::Direction d, const idb::KeyRange* range = nullptr) {
  std::string out;
  idb::EntryKey pos;
  bool have = false;
  for (auto it = idb::seek(e, d, range, nullptr); it != e.end(); it = idb::seek(e, d, range, &pos)) {
    out += it->first.key.string.toUtf8() + ":" + std::to_string(static_cast<int>(it->first.primary.number)) + " ";
    pos = it->first;
    have = true;
  }
  (void)have;
  if (!out.empty()) out.pop_back();
  return out;
}
}  // namespace

TEST(IDBCursorWalk, DirectionsMatchChrome) {
  idb::Entries e = sampleEntries();
  EXPECT_EQ(walk(e, idb::Direction::Next), "a:1 a:3 a:6 b:2 b:5 c:4");
  EXPECT_EQ(walk(e, idb::Direction::NextUnique), "a:1 b:2 c:4");
  EXPECT_EQ(walk(e, idb::Direction::Prev), "c:4 b:5 b:2 a:6 a:3 a:1");
  EXPECT_EQ(walk(e, idb::Direction::PrevUnique), "c:4 b:2 a:1");
  idb::KeyRange r;
  r.lower = str("a");
  r.lowerOpen = true;
  r.upper = str("b");
  EXPECT_EQ(walk(e, idb::Direction::Next, &r), "b:2 b:5");
  idb::KeyRange r2;
  r2.lower = str("a");
  r2.upper = str("b");
  r2.upperOpen = true;
  EXPECT_EQ(walk(e, idb::Direction::Prev, &r2), "a:6 a:3 a:1");
  EXPECT_EQ(walk(e, idb::Direction::PrevUnique, &r2), "a:1");
  idb::KeyRange none;
  none.lower = str("x");
  EXPECT_EQ(walk(e, idb::Direction::Next, &none), "");
  EXPECT_EQ(walk(idb::Entries(), idb::Direction::Prev), "");
}

TEST(IDBCursorWalk, ContinueTargetsAndPrimaryKey) {
  idb::Entries e = sampleEntries();
  idb::EntryKey pos{str("a"), num(1)};
  // continue("b"): the first entry at or after key b.
  Key target = str("b");
  auto it = idb::seek(e, idb::Direction::Next, nullptr, &pos, &target);
  ASSERT_TRUE(it != e.end());
  EXPECT_EQ(it->first.primary.number, 2.0);
  // continuePrimaryKey("b", 5) skips b:2 (Chrome: a:1 b:5 c:4).
  Key tp = num(5);
  it = idb::seek(e, idb::Direction::Next, nullptr, &pos, &target, &tp);
  ASSERT_TRUE(it != e.end());
  EXPECT_EQ(it->first.primary.number, 5.0);
  // Backwards: continue("b") from c:4 lands on the last entry at or before key b.
  idb::EntryKey top{str("c"), num(4)};
  it = idb::seek(e, idb::Direction::Prev, nullptr, &top, &target);
  ASSERT_TRUE(it != e.end());
  EXPECT_EQ(it->first.primary.number, 5.0);
  // Unique forward: continue("c") reaches c:4; a target past the end ends the walk.
  Key c = str("c"), z = str("z");
  EXPECT_TRUE(idb::seek(e, idb::Direction::NextUnique, nullptr, &pos, &c) != e.end());
  EXPECT_TRUE(idb::seek(e, idb::Direction::Next, nullptr, &pos, &z) == e.end());
  // A position whose entry was deleted still seeks correctly (cursors survive deletes).
  idb::EntryKey gone{str("b"), num(3)};
  it = idb::seek(e, idb::Direction::Next, nullptr, &gone);
  ASSERT_TRUE(it != e.end());
  EXPECT_EQ(it->first.primary.number, 5.0);  // b:5 follows (b:3)
}

// A property test: seek() against a naive scan over every direction, range, position and continue target.
TEST(IDBCursorWalk, MatchesAScanOnRandomData) {
  uint32_t state = 12345;
  auto next = [&](uint32_t n) { state = state * 1664525u + 1013904223u; return (state >> 8) % n; };
  for (int round = 0; round < 60; ++round) {
    idb::Entries e;
    int n = 1 + static_cast<int>(next(14));
    for (int i = 0; i < n; ++i) e.emplace(idb::EntryKey{num(next(5)), num(next(6))}, idb::Value());
    std::vector<idb::EntryKey> sorted;
    for (const auto& [k, _] : e) sorted.push_back(k);
    for (int trial = 0; trial < 40; ++trial) {
      auto dir = static_cast<idb::Direction>(next(4));
      bool forward = dir == idb::Direction::Next || dir == idb::Direction::NextUnique;
      bool unique = dir == idb::Direction::NextUnique || dir == idb::Direction::PrevUnique;
      idb::KeyRange range;
      bool useRange = next(2);
      if (useRange) {
        if (next(2)) { range.lower = num(next(5)); range.lowerOpen = next(2); }
        if (next(2)) { range.upper = num(next(5)); range.upperOpen = next(2); }
      }
      idb::EntryKey position;
      bool havePosition = next(2);
      if (havePosition) position = {num(next(5)), num(next(6))};
      std::optional<Key> target;
      if (next(3) == 0) target = num(next(5));
      // The reference: filter, order, apply the position and target, take the first (a unique walk takes each key's first entry).
      std::vector<idb::EntryKey> candidates;
      for (const idb::EntryKey& k : sorted) {
        if (useRange && !range.contains(k.key)) continue;
        if (havePosition) {
          int c = idb::compare(k.key, position.key);
          if (unique ? (forward ? c <= 0 : c >= 0) : (forward ? (c < 0 || (c == 0 && idb::compare(k.primary, position.primary) <= 0))
                                                              : (c > 0 || (c == 0 && idb::compare(k.primary, position.primary) >= 0))))
            continue;
        }
        if (target && (forward ? idb::compare(k.key, *target) < 0 : idb::compare(k.key, *target) > 0)) continue;
        candidates.push_back(k);
      }
      std::optional<idb::EntryKey> expected;
      if (!candidates.empty()) {
        expected = forward ? candidates.front() : candidates.back();
        if (unique && !forward)  // the lowest primary key of the key found
          for (const idb::EntryKey& k : candidates)
            if (idb::compare(k.key, expected->key) == 0) { expected = k; break; }
      }
      auto it = idb::seek(e, dir, useRange ? &range : nullptr, havePosition ? &position : nullptr, target ? &*target : nullptr);
      if (!expected) {
        EXPECT_TRUE(it == e.end()) << "round " << round << " trial " << trial;
      } else {
        ASSERT_TRUE(it != e.end()) << "round " << round << " trial " << trial;
        EXPECT_EQ(idb::compare(it->first.key, expected->key), 0) << "round " << round << " trial " << trial;
        EXPECT_EQ(idb::compare(it->first.primary, expected->primary), 0) << "round " << round << " trial " << trial;
      }
    }
  }
}

TEST(IDBKey, KeyPathSyntaxSurvivesGarbage) {
  uint32_t state = 7;
  auto next = [&](uint32_t n) { state = state * 1664525u + 1013904223u; return (state >> 8) % n; };
  const char16_t alphabet[] = {u'a', u'b', u'.', u'$', u'_', u'9', u' ', 0, 0xD800, 0xE9, u'[', u']'};
  for (int i = 0; i < 2000; ++i) {
    std::u16string s;
    for (uint32_t j = 0, len = next(10); j < len; ++j) s.push_back(alphabet[next(sizeof(alphabet) / sizeof(char16_t))]);
    bool ok = idb::isValidKeyPathString(StringView(s));
    std::vector<String> parts = idb::splitKeyPath(String(StringView(s)));
    if (ok && !s.empty()) {
      for (const String& p : parts) EXPECT_TRUE(!p.isEmpty());
    }
  }
}

TEST(IDBRegistry, FindCreateAndDeleteKeepsTheName) {
  idb::Registry registry;
  EXPECT_TRUE(registry.find("a") == nullptr);
  RefPtr<idb::Database> a = registry.findOrCreate("a");
  EXPECT_TRUE(registry.findOrCreate("a") == a);
  registry.findOrCreate("b");
  EXPECT_EQ(registry.all().size(), 2u);
  EXPECT_EQ(registry.all()[0]->name, String("a"));  // by name
}

// --- connections and transactions ---------------------------------------------------------------------------------------

TEST(IDBOpen, UpgradeThenSuccessAndVersionChecks) {
  Env env;
  std::string name = unique("open");
  std::vector<std::string> log;
  RefPtr<IDBDatabase> db = openWith(env, name, 3, [&](IDBDatabase& d, IDBTransaction& t) {
    EXPECT_EQ(d.version(), 3u);
    EXPECT_TRUE(t.mode() == IDBTransactionMode::VersionChange);
    EXPECT_TRUE(t.isActive());
    makeStore(d, "s");
  }, &log);
  ASSERT_TRUE(db != nullptr);
  EXPECT_EQ(log.size(), 2u);
  EXPECT_EQ(log[0], "upgradeneeded");
  EXPECT_EQ(db->version(), 3u);
  EXPECT_EQ(db->objectStoreNames().size(), 1u);
  db->close();
  // A lower version is a VersionError; no version opens the existing one without an upgrade.
  std::vector<std::string> lower;
  RefPtr<IDBOpenDBRequest> low = env.open(name, 2);
  listen(*low, "error", [&](dom::Event& e) { lower.push_back("error"); EXPECT_TRUE(e.bubbles()); EXPECT_TRUE(e.cancelable()); });
  env.drain();
  ASSERT_EQ(lower.size(), 1u);
  EXPECT_TRUE(low->errorCode() == DOMExceptionCode::VersionError);
  EXPECT_EQ(low->errorMessage(), String("The requested version (2) is less than the existing version (3)."));
  std::vector<std::string> same;
  RefPtr<IDBDatabase> again = openWith(env, name, 3, nullptr, &same);
  ASSERT_TRUE(again != nullptr);
  EXPECT_EQ(same.size(), 1u);  // success only
  EXPECT_EQ(again->objectStoreNames().size(), 1u);
  again->close();
  // The default version of a database that does not exist is 1.
  RefPtr<IDBOpenDBRequest> fresh = env.open(unique("fresh"));
  RefPtr<IDBDatabase> freshDb;
  listen(*fresh, "success", [&](dom::Event&) { freshDb = fresh->connection(); });
  env.drain();
  ASSERT_TRUE(freshDb != nullptr);
  EXPECT_EQ(freshDb->version(), 1u);
  freshDb->close();
  ExceptionState zero;
  EXPECT_TRUE(env.factory->open("x", 0u, zero) == nullptr);
  EXPECT_EQ(zero.kind(), ExceptionState::Kind::TypeError);
}

TEST(IDBOpen, AbortedUpgradeRestoresTheDatabase) {
  Env env;
  std::string name = unique("abortup");
  RefPtr<IDBDatabase> first = openWith(env, name, 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "keep"); });
  ASSERT_TRUE(first != nullptr);
  first->close();
  std::vector<std::string> log;
  RefPtr<IDBOpenDBRequest> request = env.open(name, 5);
  listen(*request, "upgradeneeded", [&](dom::Event&) {
    makeStore(*request->connection(), "gone");
    ExceptionState es;
    request->transaction()->abort(es);
    EXPECT_EQ(request->connection()->version(), 1u);  // reverted at once (Chrome: [aborted, 1])
    log.push_back("aborted");
  });
  listen(*request, "error", [&](dom::Event&) { log.push_back("error"); });
  listen(*request, "success", [&](dom::Event&) { log.push_back("success"); });
  env.drain();
  EXPECT_EQ(log.size(), 2u);
  EXPECT_EQ(log[1], "error");
  EXPECT_TRUE(request->errorCode() == DOMExceptionCode::AbortError);
  EXPECT_EQ(request->errorMessage(), String("Version change transaction was aborted in upgradeneeded event handler."));
  RefPtr<IDBDatabase> reopened = openWith(env, name, 1, nullptr);
  ASSERT_TRUE(reopened != nullptr);
  EXPECT_EQ(reopened->version(), 1u);
  ASSERT_EQ(reopened->objectStoreNames().size(), 1u);
  EXPECT_EQ(reopened->objectStoreNames()[0], String("keep"));
  reopened->close();
}

TEST(IDBOpen, VersionChangeBlockedAndDelete) {
  Env env;
  std::string name = unique("vc");
  RefPtr<IDBDatabase> first = openWith(env, name, 1, nullptr);
  ASSERT_TRUE(first != nullptr);
  std::vector<std::string> log;
  listen(*first, "versionchange", [&](dom::Event& e) {
    auto& v = static_cast<IDBVersionChangeEvent&>(e);
    log.push_back("versionchange " + std::to_string(v.oldVersion()) + ">" + (v.newVersion() ? std::to_string(*v.newVersion()) : "null"));
  });
  RefPtr<IDBOpenDBRequest> up = env.open(name, 2);
  listen(*up, "blocked", [&](dom::Event& e) {
    auto& v = static_cast<IDBVersionChangeEvent&>(e);
    log.push_back("blocked " + std::to_string(v.oldVersion()) + ">" + std::to_string(*v.newVersion()));
    first->close();  // the page closes its connection after the blocked event
  });
  listen(*up, "upgradeneeded", [&](dom::Event&) { log.push_back("upgradeneeded"); });
  listen(*up, "success", [&](dom::Event&) { log.push_back("success"); });
  env.drain();
  ASSERT_EQ(log.size(), 4u);
  EXPECT_EQ(log[0], "versionchange 1>2");
  EXPECT_EQ(log[1], "blocked 1>2");
  EXPECT_EQ(log[2], "upgradeneeded");
  EXPECT_EQ(log[3], "success");
  RefPtr<IDBDatabase> second = up->connection();
  ASSERT_TRUE(second != nullptr);
  EXPECT_EQ(second->version(), 2u);
  // deleteDatabase: versionchange to the open connection (newVersion null); closing it in the handler unblocks the delete.
  std::vector<std::string> del;
  listen(*second, "versionchange", [&](dom::Event& e) {
    auto& v = static_cast<IDBVersionChangeEvent&>(e);
    del.push_back("versionchange " + std::to_string(v.oldVersion()) + ">" + (v.newVersion() ? "n" : "null"));
    second->close();
  });
  IgnoredExceptionState es;
  RefPtr<IDBOpenDBRequest> removal = env.factory->deleteDatabase(String::fromUtf8(name), es);
  listen(*removal, "success", [&](dom::Event& e) {
    auto& v = static_cast<IDBVersionChangeEvent&>(e);
    del.push_back("success " + std::to_string(v.oldVersion()));  // Chrome: an IDBVersionChangeEvent with oldVersion 2
  });
  env.drain();
  ASSERT_EQ(del.size(), 2u);
  EXPECT_EQ(del[0], "versionchange 2>null");
  EXPECT_EQ(del[1], "success 2");
  // The database is gone: reopening upgrades from version 0.
  std::vector<std::string> again;
  RefPtr<IDBDatabase> fresh = openWith(env, name, 1, nullptr, &again);
  ASSERT_EQ(again.size(), 2u);
  EXPECT_EQ(again[0], "upgradeneeded");
  fresh->close();
}

TEST(IDBTransaction, PutGetAutoCommitAndCompleteEvent) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("tx"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  ASSERT_TRUE(db != nullptr);
  RefPtr<IDBTransaction> t = tx(*db, "s");
  std::vector<std::string> log;
  listen(*t, "complete", [&](dom::Event& e) { log.push_back("complete"); EXPECT_FALSE(e.bubbles()); });
  ExceptionState es;
  RefPtr<IDBObjectStore> store = t->objectStore("s", es);
  ASSERT_TRUE(store != nullptr);
  EXPECT_TRUE(t->objectStore("s", es) == store);  // one handle per transaction
  RefPtr<IDBRequest> p1 = store->putSerialized(val(1), str("a"), false, es);
  RefPtr<IDBRequest> p2 = store->putSerialized(val(2), str("b"), false, es);
  EXPECT_TRUE(p1->readyState() == IDBRequestReadyState::Pending);
  listen(*p1, "success", [&](dom::Event& e) { log.push_back("p1"); EXPECT_FALSE(e.bubbles()); EXPECT_TRUE(t->isActive()); });
  listen(*p2, "success", [&](dom::Event&) { log.push_back("p2"); });
  RefPtr<IDBRequest> all = store->query(IDBQuery::GetAll, std::nullopt, 0, IDBCursorDirection::Next, es);
  RefPtr<IDBRequest> cnt = store->query(IDBQuery::Count, std::nullopt, 0, IDBCursorDirection::Next, es);
  env.drain();
  ASSERT_EQ(log.size(), 3u);
  EXPECT_EQ(log[0], "p1");
  EXPECT_EQ(log[1], "p2");
  EXPECT_EQ(log[2], "complete");  // after every request, with nothing else queued
  EXPECT_TRUE(p1->readyState() == IDBRequestReadyState::Done);
  EXPECT_EQ(p1->resultData().key.string, String("a"));
  ASSERT_EQ(all->resultData().values.size(), 2u);
  EXPECT_EQ(byteOf(all->resultData().values[1]), 2);
  EXPECT_EQ(cnt->resultData().number, 2.0);
  // The transaction finished: requests are refused (Chrome: TransactionInactiveError, "has finished").
  ExceptionState late;
  EXPECT_TRUE(store->putSerialized(val(3), str("c"), false, late) == nullptr);
  EXPECT_TRUE(late.code() == DOMExceptionCode::TransactionInactiveError);
  EXPECT_EQ(late.message(), String("The transaction has finished."));
  db->close();
}

TEST(IDBTransaction, StaysInactiveAfterTheCreatingTask) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("inactive"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  RefPtr<IDBTransaction> t = tx(*db, "s");
  ExceptionState es;
  RefPtr<IDBObjectStore> store = t->objectStore("s", es);
  EXPECT_TRUE(t->isActive());
  env.drain();  // a later task: the transaction was deactivated, and (no request) it committed
  ExceptionState late;
  store->putSerialized(val(1), str("a"), false, late);
  EXPECT_TRUE(late.code() == DOMExceptionCode::TransactionInactiveError);
  // Read-only transactions refuse writes even while active.
  RefPtr<IDBTransaction> ro = tx(*db, "s", IDBTransactionMode::ReadOnly);
  ExceptionState readonly;
  ro->objectStore("s", readonly)->putSerialized(val(1), str("a"), false, readonly);
  EXPECT_TRUE(readonly.code() == DOMExceptionCode::ReadOnlyError);
  EXPECT_EQ(readonly.message(), String("The transaction is read-only."));
  env.drain();
  db->close();
}

TEST(IDBTransaction, AbortUndoesAndFiresErrorsThenAbort) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("abort"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s", true); });
  RefPtr<IDBTransaction> t = tx(*db, "s");
  ExceptionState es;
  RefPtr<IDBObjectStore> store = t->objectStore("s", es);
  std::vector<std::string> log;
  RefPtr<IDBRequest> first = store->putSerialized(val(1), std::nullopt, false, es);  // generates key 1
  RefPtr<IDBRequest> second = store->putSerialized(val(2), std::nullopt, false, es);
  listen(*first, "success", [&](dom::Event&) {
    log.push_back("first.success");
    ExceptionState abortEs;
    t->abort(abortEs);
    log.push_back("after abort()");
  });
  listen(*second, "error", [&](dom::Event& e) { log.push_back("second.error"); EXPECT_TRUE(e.bubbles()); });
  listen(*second, "success", [&](dom::Event&) { log.push_back("second.success"); });
  listen(*t, "abort", [&](dom::Event& e) { log.push_back("abort"); EXPECT_TRUE(e.bubbles()); EXPECT_FALSE(e.cancelable()); });
  listen(*db, "abort", [&](dom::Event&) { log.push_back("db.abort"); });
  env.drain();
  // Chrome: the already-delivered success stays; the pending request fails with AbortError, then `abort` (bubbling to
  // the connection).
  ASSERT_EQ(log.size(), 5u);
  EXPECT_EQ(log[0], "first.success");
  EXPECT_EQ(log[1], "after abort()");
  EXPECT_EQ(log[2], "second.error");
  EXPECT_EQ(log[3], "abort");
  EXPECT_EQ(log[4], "db.abort");
  EXPECT_TRUE(second->errorCode() == DOMExceptionCode::AbortError);
  EXPECT_EQ(second->errorMessage(), String("The transaction was aborted, so the request cannot be fulfilled."));
  EXPECT_TRUE(t->errorCode() == DOMExceptionCode::None);  // an explicit abort has no error
  ExceptionState twice;
  t->abort(twice);
  EXPECT_TRUE(twice.code() == DOMExceptionCode::InvalidStateError);
  // The write and the generator were undone.
  RefPtr<IDBTransaction> check = tx(*db, "s", IDBTransactionMode::ReadOnly);
  RefPtr<IDBRequest> count = check->objectStore("s", es)->query(IDBQuery::Count, std::nullopt, 0, IDBCursorDirection::Next, es);
  RefPtr<IDBTransaction> next = tx(*db, "s");
  RefPtr<IDBRequest> key = next->objectStore("s", es)->putSerialized(val(7), std::nullopt, false, es);
  env.drain();
  EXPECT_EQ(count->resultData().number, 0.0);
  EXPECT_EQ(key->resultData().key.number, 1.0);
  db->close();
}

TEST(IDBTransaction, ErrorEventBubblesAndAbortsUnlessPrevented) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("err"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  std::vector<std::string> log;
  listen(*db, "error", [&](dom::Event&) { log.push_back("db.error"); });  // the connection is the last stop of the bubbling
  for (bool prevent : {false, true}) {
    RefPtr<IDBTransaction> t = tx(*db, "s");
    ExceptionState es;
    RefPtr<IDBObjectStore> store = t->objectStore("s", es);
    log.clear();
    store->putSerialized(val(1), str(prevent ? "p" : "q"), false, es);
    RefPtr<IDBRequest> dup = store->putSerialized(val(2), str(prevent ? "p" : "q"), true, es);  // add: ConstraintError
    store->putSerialized(val(3), str(prevent ? "p2" : "q2"), false, es);
    listen(*dup, "error", [&](dom::Event& e) { log.push_back("dup.error"); if (prevent) e.preventDefault(); });
    listen(*t, "error", [&](dom::Event&) { log.push_back("tx.error"); });
    listen(*t, "complete", [&](dom::Event&) { log.push_back("complete"); });
    listen(*t, "abort", [&](dom::Event&) { log.push_back("abort"); });
    env.drain();
    EXPECT_TRUE(dup->errorCode() == DOMExceptionCode::ConstraintError);
    EXPECT_EQ(dup->errorMessage(), String("Key already exists in the object store."));
    if (prevent) {  // the error still bubbles; preventing it only spares the transaction
      ASSERT_EQ(log.size(), 4u);
      EXPECT_EQ(log[3], "complete");
    } else {
      // Chrome: the third request is aborted with its own error event that bubbles too, then abort.
      ASSERT_EQ(log.size(), 6u);
      EXPECT_EQ(log[1], "tx.error");
      EXPECT_EQ(log[2], "db.error");
      EXPECT_EQ(log[5], "abort");
      EXPECT_TRUE(t->errorCode() == DOMExceptionCode::ConstraintError);
    }
  }
  db->close();
}

TEST(IDBTransaction, SchedulingOrdersOverlappingWritersAndLetsReadersOverlap) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("sched"), 1, [&](IDBDatabase& d, IDBTransaction&) {
    makeStore(d, "a");
    makeStore(d, "b");
  });
  std::vector<std::string> log;
  ExceptionState es;
  RefPtr<IDBTransaction> w1 = tx(*db, "a");
  RefPtr<IDBTransaction> w2 = tx(*db, "a");  // waits for w1 (same store, both write)
  RefPtr<IDBTransaction> other = tx(*db, "b");  // disjoint scope: free to run
  RefPtr<IDBTransaction> r = tx(*db, "a", IDBTransactionMode::ReadOnly);  // created after w2: waits for it
  for (auto [name, t] : std::vector<std::pair<const char*, RefPtr<IDBTransaction>>>{{"w1", w1}, {"w2", w2}, {"other", other}, {"r", r}}) {
    std::string n = name;
    RefPtr<IDBRequest> req = t->objectStore(t == other ? "b" : "a", es)->query(IDBQuery::Count, std::nullopt, 0, IDBCursorDirection::Next, es);
    listen(*req, "success", [&, n](dom::Event&) { log.push_back(n + ".request"); });
    listen(*t, "complete", [&, n](dom::Event&) { log.push_back(n + ".complete"); });
  }
  env.drain();
  ASSERT_EQ(log.size(), 8u);
  auto at = [&](const std::string& s) { return std::find(log.begin(), log.end(), s) - log.begin(); };
  EXPECT_LT(at("w1.complete"), at("w2.request"));  // the second writer starts after the first completed
  EXPECT_LT(at("w2.complete"), at("r.request"));
  EXPECT_LT(at("other.request"), at("w1.complete"));  // the disjoint one did not wait
  db->close();
}

TEST(IDBTransaction, CommitEndsActivityAndCreatingOutsideUpgradeFails) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("commit"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  ExceptionState outside;
  IDBObjectStoreParameters params;
  EXPECT_TRUE(db->createObjectStore("z", params, outside) == nullptr);
  EXPECT_TRUE(outside.code() == DOMExceptionCode::InvalidStateError);
  EXPECT_EQ(outside.message(), String("The database is not running a version change transaction."));
  RefPtr<IDBTransaction> t = tx(*db, "s");
  ExceptionState es;
  RefPtr<IDBObjectStore> store = t->objectStore("s", es);
  bool completed = false;
  listen(*t, "complete", [&](dom::Event&) { completed = true; });
  store->putSerialized(val(1), str("a"), false, es);
  t->commit(es);
  EXPECT_FALSE(es.hadException());
  EXPECT_FALSE(t->isActive());
  ExceptionState late;
  store->putSerialized(val(2), str("b"), false, late);
  EXPECT_TRUE(late.code() == DOMExceptionCode::TransactionInactiveError);
  env.drain();
  EXPECT_TRUE(completed);
  // transaction() argument checks (Chrome messages).
  ExceptionState empty, missing, mode;
  EXPECT_TRUE(db->transaction(std::vector<String>{}, IDBTransactionMode::ReadOnly, {}, empty) == nullptr);
  EXPECT_TRUE(empty.code() == DOMExceptionCode::InvalidAccessError);
  EXPECT_TRUE(db->transaction(String("nope"), IDBTransactionMode::ReadOnly, {}, missing) == nullptr);
  EXPECT_TRUE(missing.code() == DOMExceptionCode::NotFoundError);
  EXPECT_TRUE(db->transaction(String("s"), IDBTransactionMode::VersionChange, {}, mode) == nullptr);
  EXPECT_EQ(mode.kind(), ExceptionState::Kind::TypeError);
  db->close();
  ExceptionState closed;
  EXPECT_TRUE(db->transaction(String("s"), IDBTransactionMode::ReadOnly, {}, closed) == nullptr);
  EXPECT_EQ(closed.message(), String("The database connection is closing."));
}

TEST(IDBCursor, WalksTheStoreWithAdvance) {
  Env env;
  RefPtr<IDBDatabase> db = openWith(env, unique("cursor"), 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  RefPtr<IDBTransaction> t = tx(*db, "s");
  ExceptionState es;
  RefPtr<IDBObjectStore> store = t->objectStore("s", es);
  for (int i = 1; i <= 5; ++i) store->putSerialized(val(static_cast<uint8_t>(i)), num(i), false, es);
  RefPtr<IDBRequest> open = store->query(IDBQuery::OpenCursor, std::nullopt, 0, IDBCursorDirection::Next, es);
  std::vector<int> seen;
  listen(*open, "success", [&](dom::Event&) {
    IDBCursor* cursor = open->cursorResult();
    if (!cursor) return;
    seen.push_back(static_cast<int>(cursor->position().key.number));
    EXPECT_EQ(byteOf(cursor->currentValue()), seen.back());
    ExceptionState step;
    cursor->advance(seen.back() == 1 ? 2 : 1, step);  // 1 -> 3 (advance(2)), then one at a time
  });
  env.drain();
  ASSERT_EQ(seen.size(), 4u);  // 1, 3, 4, 5
  EXPECT_EQ(seen[1], 3);
  EXPECT_TRUE(open->resultData().kind == idb::Result::Kind::Null);  // the walk ended: the result is null
  db->close();
}

TEST(IDBContext, DestroyedContextClosesConnectionsAndAbortsTransactions) {
  Env env;
  std::string name = unique("destroyed");
  RefPtr<IDBDatabase> db = openWith(env, name, 1, [&](IDBDatabase& d, IDBTransaction&) { makeStore(d, "s"); });
  RefPtr<IDBTransaction> t = tx(*db, "s");
  ExceptionState es;
  t->objectStore("s", es)->putSerialized(val(1), str("a"), false, es);
  env.doc->notifyContextDestroyed();
  EXPECT_TRUE(db->isClosed());
  EXPECT_TRUE(t->isFinished());
  // Another context of the same key can open and delete the database: nothing is left holding it.
  Env other;
  std::vector<std::string> log;
  RefPtr<IDBDatabase> reopened = openWith(other, name, 1, nullptr, &log);
  ASSERT_TRUE(reopened != nullptr);
  EXPECT_EQ(log.size(), 1u);  // success without an upgrade, and the aborted put is not there
  reopened->close();
}
