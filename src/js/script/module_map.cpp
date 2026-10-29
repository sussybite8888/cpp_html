// Per-realm module map and import-map resolution (docs/design/js.md §7, HTML
// §8.1.5.1, §8.1.5.5-§8.1.5.6). The graph fetching, the specifier scanner and
// the QuickJS loader/normalizer are module_loader.cpp's.
// Pure C++: compiled with and without JavaScript.
#include "js/script/module_map.h"

#include <algorithm>

#include "url/url.h"

namespace web::js {

namespace {

std::string keyOf(const std::string& url, const std::string& type) { return url + "\n" + type; }

bool startsWith(const std::string& s, const std::string& prefix) { return s.compare(0, prefix.size(), prefix) == 0; }
bool endsWithSlash(const std::string& s) { return !s.empty() && s.back() == '/'; }

// "Resolve a URL-like module specifier" (HTML §8.1.5.5): "/", "./" and "../"
// are relative to the base; anything else must be an absolute URL.
url::URL resolveURLLike(const std::string& specifier, const url::URL& baseURL) {
  if (startsWith(specifier, "/") || startsWith(specifier, "./") || startsWith(specifier, "../"))
    return url::URL::parse(std::string_view(specifier), &baseURL);
  return url::URL::parse(std::string_view(specifier));
}

// "Resolve an imports match": the first key (in descending order) that
// equals the specifier, or that ends in "/" and prefixes it (only when the
// specifier is not a URL or is a special URL). A null mapping and a
// backtracking prefix match throw (TypeError).
std::optional<std::string> importsMatch(const std::vector<ImportMap::Entry>& imports, const std::string& normalized,
                                        const url::URL& asURL, std::string* error, bool& threw) {
  for (const ImportMap::Entry& e : imports) {
    if (e.specifier == normalized) {
      if (e.address.empty()) {
        threw = true;
        if (error) *error = "The specifier \"" + normalized + "\" is blocked by a null entry of the import map.";
        return std::nullopt;
      }
      return e.address;
    }
    if (endsWithSlash(e.specifier) && startsWith(normalized, e.specifier) && (!asURL.isValid() || asURL.isSpecial())) {
      threw = true;
      if (e.address.empty()) {
        if (error) *error = "The specifier \"" + normalized + "\" is blocked by a null entry of the import map.";
        return std::nullopt;
      }
      url::URL base = url::URL::parse(std::string_view(e.address));
      url::URL resolved = url::URL::parse(std::string_view(normalized.substr(e.specifier.size())), &base);
      if (!resolved.isValid()) {
        if (error) *error = "The specifier \"" + normalized + "\" could not be resolved against \"" + e.address + "\".";
        return std::nullopt;
      }
      std::string out = resolved.serialize();
      if (!startsWith(out, e.address)) {  // backtracking above the mapped prefix
        if (error) *error = "The specifier \"" + normalized + "\" backtracks above its prefix \"" + e.specifier + "\".";
        return std::nullopt;
      }
      threw = false;
      return out;
    }
  }
  return std::nullopt;
}

bool scopeApplies(const std::string& prefix, const std::string& serializedBase) {
  return prefix == serializedBase || (endsWithSlash(prefix) && startsWith(serializedBase, prefix));
}

// A rule `key` would change how the resolved `record` resolves.
bool affects(const std::string& key, const ModuleMap::ResolvedRecord& record) {
  return key == record.specifier ||
         (endsWithSlash(key) && startsWith(record.specifier, key) && record.asURLIsNullOrSpecial);
}

// HTML §8.1.5.6.4 "merge module specifier maps": existing rules win.
void mergeEntries(std::vector<ImportMap::Entry>& existing, const std::vector<ImportMap::Entry>& incoming) {
  for (const ImportMap::Entry& e : incoming) {
    bool present = std::any_of(existing.begin(), existing.end(),
                               [&](const ImportMap::Entry& x) { return x.specifier == e.specifier; });
    if (!present) existing.push_back(e);
  }
  sortImportMapEntries(existing);
}

}  // namespace

std::optional<std::string> allowedModuleType(bool hasTypeAttribute, const std::string& type, bool window) {
  if (!hasTypeAttribute) return std::string("javascript-or-wasm");
  if (type == "json") return type;
  if (type == "css" && window) return type;
  return std::nullopt;  // includes an explicit "javascript-or-wasm" or "javascript"
}

void sortImportMapEntries(std::vector<ImportMap::Entry>& entries) {
  std::stable_sort(entries.begin(), entries.end(), [](const ImportMap::Entry& a, const ImportMap::Entry& b) {
    return String::fromUtf8(b.specifier) < String::fromUtf8(a.specifier);  // code unit order, descending
  });
}

ModuleMap::ModuleMap(Realm& realm) : realm_(realm) {}
ModuleMap::~ModuleMap() = default;

ModuleMap::Entry* ModuleMap::find(const std::string& url, const std::string& moduleType) {
  auto it = entries_.find(keyOf(url, moduleType));
  return it == entries_.end() ? nullptr : it->second.get();
}

ModuleMap::Entry& ModuleMap::ensure(const std::string& url, const std::string& moduleType) {
  std::unique_ptr<Entry>& slot = entries_[keyOf(url, moduleType)];
  if (!slot) {
    slot = std::make_unique<Entry>();
    slot->url = url;
    slot->moduleType = moduleType;
    slot->responseURL = url;
  }
  return *slot;
}

const ModuleMap::Entry* ModuleMap::findByURL(const std::string& url) const {
  for (const auto& [key, entry] : entries_) {
    if (entry->state == Entry::State::Fetched && (entry->url == url || entry->responseURL == url)) return entry.get();
  }
  return nullptr;
}

void ModuleMap::settle(Entry& entry) {
  std::vector<std::function<void()>> waiters;
  waiters.swap(entry.waiters);
  for (auto& w : waiters) w();
}

void ModuleMap::forgetRecords() {
  for (auto& [key, entry] : entries_) entry->record = nullptr;
}

size_t ModuleMap::size() const { return entries_.size(); }

bool ModuleMap::contains(const std::string& url, const std::string& moduleType) const {
  return entries_.count(keyOf(url, moduleType)) != 0;
}

std::optional<String> ModuleMap::source(const std::string& url, const std::string& moduleType) const {
  auto it = entries_.find(keyOf(url, moduleType));
  if (it == entries_.end() || it->second->state != Entry::State::Fetched) return std::nullopt;
  return it->second->source;
}

void ModuleMap::setSource(const std::string& url, const std::string& moduleType, String source) {
  Entry& e = ensure(url, moduleType);
  e.source = std::move(source);
  e.state = Entry::State::Fetched;
  e.record = nullptr;
  settle(e);
}

void ModuleMap::clear() {
  entries_.clear();
  importMap_ = ImportMap();
  resolved_.clear();
}

// HTML §8.1.5.6.4 "merge existing and new import maps".
void ModuleMap::mergeImportMap(const ImportMap& newMap) {
  // Step 2: scopes. Rules that would change a resolved specifier whose base
  // URL the scope covers are dropped; the rest merge with existing ones winning.
  for (ImportMap::Scope scope : newMap.scopes) {
    for (const ResolvedRecord& record : resolved_) {
      if (!scopeApplies(scope.prefix, record.serializedBaseURL)) continue;
      std::erase_if(scope.imports, [&](const ImportMap::Entry& e) { return affects(e.specifier, record); });
    }
    auto it = std::find_if(importMap_.scopes.begin(), importMap_.scopes.end(),
                           [&](const ImportMap::Scope& s) { return s.prefix == scope.prefix; });
    if (it == importMap_.scopes.end())
      importMap_.scopes.push_back(std::move(scope));
    else
      mergeEntries(it->imports, scope.imports);
  }
  std::stable_sort(importMap_.scopes.begin(), importMap_.scopes.end(),
                   [](const ImportMap::Scope& a, const ImportMap::Scope& b) {
                     return String::fromUtf8(b.prefix) < String::fromUtf8(a.prefix);
                   });
  // Step 3: integrity entries for URLs that already have one are ignored.
  mergeEntries(importMap_.integrity, newMap.integrity);
  // Steps 4-6: top-level imports, filtered by every resolved record.
  std::vector<ImportMap::Entry> imports = newMap.imports;
  for (const ResolvedRecord& record : resolved_)
    std::erase_if(imports, [&](const ImportMap::Entry& e) { return affects(e.specifier, record); });
  mergeEntries(importMap_.imports, imports);
}

std::optional<std::string> ModuleMap::resolveImpl(const std::string& specifier, const url::URL& baseURL,
                                                  std::string* error, ResolvedRecord* recordOut) const {
  // Steps 3-5.
  std::string serializedBase = baseURL.serialize();
  url::URL asURL = resolveURLLike(specifier, baseURL);
  std::string normalized = asURL.isValid() ? asURL.serialize() : specifier;
  bool threw = false;
  std::optional<std::string> result;
  // Step 7: scopes covering the base URL, most specific first (sorted).
  for (const ImportMap::Scope& s : importMap_.scopes) {
    if (!scopeApplies(s.prefix, serializedBase)) continue;
    result = importsMatch(s.imports, normalized, asURL, error, threw);
    if (result || threw) break;
  }
  // Step 8: the top-level imports.
  if (!result && !threw) result = importsMatch(importMap_.imports, normalized, asURL, error, threw);
  if (threw) return std::nullopt;
  // Step 9: the URL itself.
  if (!result && asURL.isValid()) result = normalized;
  if (!result) {  // step 12: a bare specifier without a mapping
    if (error)
      *error = "Failed to resolve module specifier \"" + specifier +
               "\". Relative references must start with either \"/\", \"./\", or \"../\".";
    return std::nullopt;
  }
  if (recordOut) *recordOut = ResolvedRecord{serializedBase, normalized, !asURL.isValid() || asURL.isSpecial()};
  return result;
}

std::optional<std::string> ModuleMap::resolve(const std::string& specifier, const url::URL& baseURL) const {
  return resolveImpl(specifier, baseURL, nullptr, nullptr);
}

std::optional<std::string> ModuleMap::resolve(const std::string& specifier, const url::URL& baseURL,
                                              std::string* error, bool record) {
  ResolvedRecord r;
  std::optional<std::string> result = resolveImpl(specifier, baseURL, error, record ? &r : nullptr);
  // Step 11 "add module to resolved module set" (once per distinct record).
  if (result && record &&
      std::none_of(resolved_.begin(), resolved_.end(), [&](const ResolvedRecord& x) {
        return x.serializedBaseURL == r.serializedBaseURL && x.specifier == r.specifier;
      }))
    resolved_.push_back(std::move(r));
  return result;
}

std::string ModuleMap::integrityFor(const std::string& url) const {
  for (const ImportMap::Entry& e : importMap_.integrity)
    if (e.specifier == url) return e.address;
  return std::string();
}

}  // namespace web::js
