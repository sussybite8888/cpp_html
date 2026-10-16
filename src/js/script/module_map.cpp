// Per-realm module map and import-map resolution (docs/design/js.md §7, HTML
// §8.1.5.5-§8.1.5.6). Owner after wave 0: js-script-execution, which adds the
// graph fetching, the specifier scanner and the QuickJS loader/normalizer.
// Pure C++: compiled with and without JavaScript.
#include "js/script/module_map.h"

#include <algorithm>

#include "url/url.h"

namespace web::js {

ModuleMap::ModuleMap(Realm& realm) : realm_(realm) {}
ModuleMap::~ModuleMap() = default;

size_t ModuleMap::size() const { return entries_.size(); }

bool ModuleMap::contains(const std::string& url, const std::string& moduleType) const {
  return std::any_of(entries_.begin(), entries_.end(),
                     [&](const Entry& e) { return e.url == url && e.moduleType == moduleType; });
}

std::optional<String> ModuleMap::source(const std::string& url, const std::string& moduleType) const {
  for (const Entry& e : entries_) {
    if (e.url == url && e.moduleType == moduleType) return e.source;
  }
  return std::nullopt;
}

void ModuleMap::setSource(const std::string& url, const std::string& moduleType, String source) {
  for (Entry& e : entries_) {
    if (e.url == url && e.moduleType == moduleType) {
      e.source = std::move(source);
      return;
    }
  }
  entries_.push_back(Entry{url, moduleType, std::move(source)});
}

void ModuleMap::clear() {
  entries_.clear();
  importMap_ = ImportMap();
}

namespace {

void mergeEntries(std::vector<ImportMap::Entry>& existing, const std::vector<ImportMap::Entry>& incoming) {
  for (const ImportMap::Entry& e : incoming) {
    bool present = std::any_of(existing.begin(), existing.end(),
                               [&](const ImportMap::Entry& x) { return x.specifier == e.specifier; });
    if (!present) existing.push_back(e);  // the earlier rule wins
  }
}

// HTML §8.1.5.5 "resolve an imports match": an exact key, or the longest key
// ending in "/" that prefixes the specifier.
std::optional<std::string> importsMatch(const std::vector<ImportMap::Entry>& imports, const std::string& specifier,
                                        bool& blocked) {
  const ImportMap::Entry* best = nullptr;
  for (const ImportMap::Entry& e : imports) {
    if (e.specifier == specifier) {
      best = &e;
      break;
    }
    if (!e.specifier.empty() && e.specifier.back() == '/' && specifier.rfind(e.specifier, 0) == 0 &&
        (!best || e.specifier.size() > best->specifier.size()))
      best = &e;
  }
  if (!best) return std::nullopt;
  if (best->address.empty()) {  // a null mapping blocks resolution (TypeError)
    blocked = true;
    return std::nullopt;
  }
  return best->address + specifier.substr(best->specifier.size());
}

}  // namespace

// HTML §8.1.5.6.4 "merge existing and new import maps": rules already
// present take precedence over new ones.
void ModuleMap::mergeImportMap(const ImportMap& newMap) {
  for (const ImportMap::Scope& scope : newMap.scopes) {
    auto it = std::find_if(importMap_.scopes.begin(), importMap_.scopes.end(),
                           [&](const ImportMap::Scope& s) { return s.prefix == scope.prefix; });
    if (it == importMap_.scopes.end())
      importMap_.scopes.push_back(scope);
    else
      mergeEntries(it->imports, scope.imports);
  }
  mergeEntries(importMap_.imports, newMap.imports);
  mergeEntries(importMap_.integrity, newMap.integrity);
}

// HTML §8.1.5.5 "resolve a module specifier".
std::optional<std::string> ModuleMap::resolve(const std::string& specifier, const url::URL& baseURL) const {
  // "Resolve a URL-like module specifier": "/", "./", "../" are relative to
  // the base; anything else must be an absolute URL.
  url::URL asURL;
  bool relative = specifier.rfind("/", 0) == 0 || specifier.rfind("./", 0) == 0 || specifier.rfind("../", 0) == 0;
  if (relative)
    asURL = url::URL::parse(std::string_view(specifier), &baseURL);
  else
    asURL = url::URL::parse(std::string_view(specifier));
  std::string normalized = asURL.isValid() ? asURL.serialize() : specifier;
  std::string base = baseURL.serialize();
  bool blocked = false;
  // Steps 7-8: scopes whose prefix matches the base URL, most specific first.
  std::vector<const ImportMap::Scope*> scopes;
  for (const ImportMap::Scope& s : importMap_.scopes) {
    if (base == s.prefix || (!s.prefix.empty() && s.prefix.back() == '/' && base.rfind(s.prefix, 0) == 0))
      scopes.push_back(&s);
  }
  std::sort(scopes.begin(), scopes.end(),
            [](const ImportMap::Scope* a, const ImportMap::Scope* b) { return a->prefix.size() > b->prefix.size(); });
  for (const ImportMap::Scope* s : scopes) {
    if (auto hit = importsMatch(s->imports, normalized, blocked)) return hit;
    if (blocked) return std::nullopt;
  }
  if (auto hit = importsMatch(importMap_.imports, normalized, blocked)) return hit;  // step 9
  if (blocked || !asURL.isValid()) return std::nullopt;  // step 11: bare specifier without a mapping
  return normalized;
}

}  // namespace web::js
