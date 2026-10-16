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
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "base/string.h"

namespace web::url {
class URL;
}

namespace web::js {

class Realm;

// HTML §8.1.5.6 import maps (after "merge existing and new import maps").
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
  std::vector<Entry> integrity;
};

class ModuleMap {
 public:
  explicit ModuleMap(Realm& realm);
  ~ModuleMap();
  ModuleMap(const ModuleMap&) = delete;
  ModuleMap& operator=(const ModuleMap&) = delete;

  Realm& realm() const { return realm_; }

  // Entries keyed by (URL, module type: "javascript-or-wasm", "json", "css").
  size_t size() const;
  bool contains(const std::string& url, const std::string& moduleType) const;
  // The fetched source of an entry, if present and fetched.
  std::optional<String> source(const std::string& url, const std::string& moduleType) const;
  void setSource(const std::string& url, const std::string& moduleType, String source);
  void clear();

  const ImportMap& importMap() const { return importMap_; }
  // HTML §8.1.5.6.4 "merge existing and new import maps".
  void mergeImportMap(const ImportMap& newMap);
  // HTML §8.1.5.5 "resolve a module specifier"; nullopt on failure.
  std::optional<std::string> resolve(const std::string& specifier, const url::URL& baseURL) const;

 private:
  struct Entry {
    std::string url;
    std::string moduleType;
    String source;
  };
  Realm& realm_;
  std::vector<Entry> entries_;
  ImportMap importMap_;
};

}  // namespace web::js
