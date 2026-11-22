// The JavaScript side of IndexedDB: converting values to keys and back (§2.8), evaluating key paths on objects (§2.10),
// structured cloning for storage (§3.2), and turning a request's Result into the `result` value. Everything here works
// on js::ScriptValue and js::Realm; with JavaScript compiled out `realmFor` returns null and the callers fail early.
// Owner: webapi-storage-idb.
#pragma once

#include <optional>

#include "base/exception_state.h"
#include "js/realm.h"
#include "js/value.h"
#include "webapi/indexeddb/idb_store.h"

namespace web::dom {
class ExecutionContext;
}

namespace web::webapi::idb::script {

// The realm of the script that is calling (a binding call in progress), else the realm of `context`; null when no
// realm exists (scripting off, a destroyed context).
js::Realm* realmFor(dom::ExecutionContext& context);

// §2.8 "convert a value to a key": nullopt for an invalid key (booleans, NaN, undefined, objects, cyclic or sparse
// arrays, anything nested deeper than kMaxKeyDepth).
std::optional<Key> toKey(js::Realm&, const js::ScriptValue&);
// §2.8 "convert a value to a multiEntry key": an array gives its distinct valid members, anything else a single key.
std::vector<Key> toMultiEntryKeys(js::Realm&, const js::ScriptValue&, bool& valid);
js::ScriptValue fromKey(js::Realm&, const Key&);
js::ScriptValue fromKeyPath(js::Realm&, const KeyPath&);

// §2.10 "extract a key from a value using a key path": Ok with the key, Failure when the path does not evaluate (the
// value has no such property), Invalid when the result is not a valid key.
struct Extracted {
  enum class Status : uint8_t { Ok, Failure, Invalid } status = Status::Failure;
  Key key;
};
Extracted extractKey(js::Realm&, const js::ScriptValue& value, const KeyPath&);
// The value a string key path evaluates to (before the conversion to a key); nullopt is failure.
std::optional<js::ScriptValue> evaluateKeyPath(js::Realm&, const js::ScriptValue& value, const String& path);
// §2.10 "check that a key could be injected into a value" and "inject a key into a value using a key path".
bool canInjectKey(js::Realm&, const js::ScriptValue& value, const String& path);
bool injectKey(js::Realm&, const js::ScriptValue& value, const String& path, const Key&);

// §3.2 StructuredSerializeForStorage and its inverse (an empty ScriptValue when the data cannot be read back).
Value serialize(js::Realm&, const js::ScriptValue&, ExceptionState&);
js::ScriptValue deserialize(js::Realm&, const js::SerializedScriptValue&);

// §2.9 "convert a value to a key range": an IDBKeyRange object, or a valid key (the range of that single key).
// `require` makes null and undefined a DataError; otherwise they give no range (everything).
struct QueryRange {
  bool present = false;
  KeyRange range;
};
bool toKeyRange(js::Realm&, const js::ScriptValue&, bool require, QueryRange& out, ExceptionState&);

// Whether `value` is an object that getAll()/getAllKeys() read as an IDBGetAllOptions dictionary (an object that is
// neither an IDBKeyRange nor a valid key).
bool isGetAllOptions(js::Realm&, const js::ScriptValue&);
// Reads an IDBGetAllOptions dictionary from a script object; a TypeError in `es` on a bad member.
struct GetAllOptions {
  js::ScriptValue query = js::ScriptValue::null();
  std::optional<uint32_t> count;
  std::optional<std::string> direction;  // the string as given: the caller validates
};
bool readGetAllOptions(js::Realm&, const js::ScriptValue&, GetAllOptions& out, ExceptionState&);

// The JS value of a finished request.
js::ScriptValue toScript(js::Realm&, const Result&);
// A frozen, DOMStringList-like array (length, item(), contains(), indexed) of `names`.
js::ScriptValue makeStringList(js::Realm&, const std::vector<String>& names);

}  // namespace web::webapi::idb::script
