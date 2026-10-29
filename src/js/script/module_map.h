// Per-realm module map, import maps and module graph fetching (docs/design/
// js.md §7, HTML §8.1.5). Owned by js-script-execution after wave 0.
//
// QuickJS's module loader is synchronous, so a graph is fetched before
// evaluation: the root through loader::ResourceFetcher (CORS, strict
// JavaScript MIME check, integrity), then the import/export specifier scanner
// prefetches every static dependency into this map keyed by (URL, type
// attribute). The synchronous JSModuleLoaderFunc2 serves from the map;
// specifiers it misses fall back to ResourceFetcher::fetchSync. Resolution
// (import maps with scopes and integrity) runs in the normalizer.
//
// This class is pure C++ (compiled with and without JavaScript); the fetching
// and the QuickJS hooks are in module_loader.cpp.
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/string.h"

namespace web::url {
class URL;
}

namespace web::js {

class Realm;

// HTML §8.1.5.6 import maps (after "merge existing and new import maps").
// Every list is kept sorted in descending code unit order of its keys
// ("sort and normalize a module specifier map", "sort and normalize scopes"),
// so the first match is the most specific one.
struct ImportMap {
  struct Entry {
    std::string specifier;
    std::string address;  // empty when the mapping is null (blocked)
  };
  std::vector<Entry> imports;
  struct Scope {
    std::string prefix;
    std::vector<Entry> imports;
  };
  std::vector<Scope> scopes;
  std::vector<Entry> integrity;  // specifier = URL, address = integrity metadata
};

// HTML §8.1.5.5 the module types of "module type allowed": the type string of
// a module request ("javascript-or-wasm" without a type attribute), or
// nullopt for a type this user agent does not allow. Workers have no CSS
// module scripts (CSSStyleSheet is not exposed there).
std::optional<std::string> allowedModuleType(bool hasTypeAttribute, const std::string& type, bool window);

// Sorts entries by descending code unit order of their keys (UTF-16 order).
void sortImportMapEntries(std::vector<ImportMap::Entry>& entries);

class ModuleMap {
 public:
  explicit ModuleMap(Realm& realm);
  ~ModuleMap();
  ModuleMap(const ModuleMap&) = delete;
  ModuleMap& operator=(const ModuleMap&) = delete;

  Realm& realm() const { return realm_; }

  // HTML §8.1.5.1 module map entries, keyed by (URL, module type:
  // "javascript-or-wasm", "json", "css").
  struct Entry {
    enum class State : uint8_t { Fetching, Fetched, Failed };
    std::string url;
    std::string moduleType;
    State state = State::Fetching;
    String source;            // the UTF-8 decoded body when fetched
    std::string responseURL;  // the module's base URL (after redirects)
    std::string failure;      // why the fetch failed (diagnostics)
    void* record = nullptr;   // the compiled module record (module_loader.cpp)
    // The static module requests the scanner found, as (URL, module type)
    // after resolution, and the syntax probe's verdict (0 not yet, 1 ok,
    // 2 a SyntaxError).
    std::vector<std::pair<std::string, std::string>> staticRequests;
    bool scanned = false;
    uint8_t syntax = 0;
    std::vector<std::function<void()>> waiters;  // run once the fetch settles
  };
  Entry* find(const std::string& url, const std::string& moduleType);
  Entry& ensure(const std::string& url, const std::string& moduleType);  // a Fetching entry when new
  // The first fetched entry whose request or response URL is `url` (any type).
  const Entry* findByURL(const std::string& url) const;
  // Settles `entry` and runs its waiters.
  void settle(Entry& entry);
  // Drops every compiled module record (the realm's context is going away).
  void forgetRecords();

  size_t size() const;
  bool contains(const std::string& url, const std::string& moduleType) const;
  // The fetched source of an entry, if present and fetched.
  std::optional<String> source(const std::string& url, const std::string& moduleType) const;
  void setSource(const std::string& url, const std::string& moduleType, String source);
  void clear();

  const ImportMap& importMap() const { return importMap_; }
  // HTML §8.1.5.6.4 "merge existing and new import maps": new rules that
  // would change an already resolved specifier are dropped, then rules
  // already present take precedence over new ones.
  void mergeImportMap(const ImportMap& newMap);
  // HTML §8.1.5.5 "resolve a module specifier"; nullopt on failure.
  std::optional<std::string> resolve(const std::string& specifier, const url::URL& baseURL) const;
  // The same with the TypeError message on failure; with `record` the result
  // is added to the resolved module set ("add module to resolved module set").
  std::optional<std::string> resolve(const std::string& specifier, const url::URL& baseURL, std::string* error,
                                     bool record);
  // HTML §8.1.5.5 "resolve a module integrity metadata" (empty when none).
  std::string integrityFor(const std::string& url) const;

  // HTML §8.1.5.6 a specifier resolution record of the resolved module set.
  struct ResolvedRecord {
    std::string serializedBaseURL;
    std::string specifier;
    bool asURLIsNullOrSpecial = true;
  };
  const std::vector<ResolvedRecord>& resolvedModuleSet() const { return resolved_; }

 private:
  std::optional<std::string> resolveImpl(const std::string& specifier, const url::URL& baseURL, std::string* error,
                                         ResolvedRecord* recordOut) const;
  Realm& realm_;
  std::unordered_map<std::string, std::unique_ptr<Entry>> entries_;  // key: url + "\n" + type
  ImportMap importMap_;
  std::vector<ResolvedRecord> resolved_;
  std::unordered_map<std::string, size_t> resolvedIndex_;  // base + "\n" + specifier -> index
};

}  // namespace web::js
