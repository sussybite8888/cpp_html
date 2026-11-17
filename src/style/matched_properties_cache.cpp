// MatchedPropertiesCache (docs/design/style.md §4, Blink core/css/resolver/matched_properties_cache.cc). Owned by
// style-cascade.
#include "style/matched_properties_cache.h"
#include "style/perf_stats.h"

#include "style/style_resolver.h"

namespace web::style {

bool MatchedPropertiesCache::Key::operator==(const Key& o) const {
  return hash == o.hash && sets == o.sets && versions == o.versions && priorities == o.priorities;
}

std::optional<MatchedPropertiesCache::Key> MatchedPropertiesCache::keyFor(const MatchResult& result) {
  if (!result.isCacheable || result.declarations.empty()) return std::nullopt;
  Key key;
  key.sets.reserve(result.declarations.size());
  size_t h = 0x9E3779B97F4A7C15ull;
  auto mix = [&](uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); };
  for (const MatchedDeclarations& m : result.declarations) {
    key.sets.push_back(m.properties);
    key.versions.push_back(m.properties ? m.properties->version() : 0);
    key.priorities.push_back(m.priority.high);
    key.priorities.push_back(m.priority.position);
    mix(reinterpret_cast<uintptr_t>(m.properties));
    mix(key.versions.back());
    mix(m.priority.high);
  }
  key.hash = h;
  return key;
}

bool MatchedPropertiesCache::isCacheable(const ComputedStyle& s) {
  return !s.hasExplicitInheritance() && !s.dependsOnAttributes() && !s.hasContainerUnits();
}

std::shared_ptr<const ComputedStyle> MatchedPropertiesCache::find(const Key& key, const ComputedStyle& parent) {
  auto it = buckets_.find(key.hash);
  if (it != buckets_.end()) {
    for (const Entry& e : it->second) {
      if (e.key == key && e.parent->inheritedDataShared(parent)) {
        ++hits_;
        ++perfStats().mpcHits;
        return e.style;
      }
    }
  }
  ++misses_;
  ++perfStats().mpcMisses;
  return nullptr;
}

void MatchedPropertiesCache::add(const Key& key, const ComputedStyle& parent,
                                 std::shared_ptr<const ComputedStyle> cascaded, const MatchResult& result) {
  if (count_ >= kMaxEntries) clear();
  Entry e;
  e.key = key;
  e.parent = std::make_shared<const ComputedStyle>(parent);
  e.style = std::move(cascaded);
  for (const MatchedDeclarations& m : result.declarations) {
    if (m.properties) e.keepAlive.push_back(RefPtr<const css::CSSPropertyValueSet>(m.properties));
  }
  auto& bucket = buckets_[key.hash];
  // A bucket keeps the latest few parents (siblings under different parents with equal matches).
  if (bucket.size() >= 4) {
    bucket.erase(bucket.begin());
    --count_;
  }
  bucket.push_back(std::move(e));
  ++count_;
}

void MatchedPropertiesCache::clear() {
  buckets_.clear();
  count_ = 0;
}

}  // namespace web::style
