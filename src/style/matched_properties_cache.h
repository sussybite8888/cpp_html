// MatchedPropertiesCache (docs/design/style.md §4, Blink's matched_properties_cache): skips the cascade for an element
// whose matched declaration blocks (and priorities) equal an earlier element's and whose parent shares its
// inherited data. Owned by style-cascade.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "css/om/property_value_set.h"
#include "style/computed_style.h"

namespace web::style {

struct MatchResult;

class MatchedPropertiesCache {
 public:
  struct Key {
    std::vector<const css::CSSPropertyValueSet*> sets;
    std::vector<uint64_t> versions;
    std::vector<uint64_t> priorities;
    size_t hash = 0;
    bool operator==(const Key&) const;
  };
  // Null when the match result cannot be cached (MatchResult::isCacheable false or no declarations).
  static std::optional<Key> keyFor(const MatchResult&);

  // The cascaded style (before StyleAdjuster) stored for `key`, if it was computed with a parent whose inherited
  // groups are the same objects as `parent`'s.
  std::shared_ptr<const ComputedStyle> find(const Key&, const ComputedStyle& parent);
  void add(const Key&, const ComputedStyle& parent, std::shared_ptr<const ComputedStyle> cascaded,
           const MatchResult&);
  void clear();
  size_t size() const { return count_; }
  size_t hits() const { return hits_; }
  size_t misses() const { return misses_; }

  // Whether a cascaded style can be shared with other elements: no explicit inheritance of non-inherited properties,
  // no attr(), no container-relative units (Blink MatchedPropertiesCache::IsStyleCacheable).
  static bool isCacheable(const ComputedStyle& cascaded);

 private:
  struct Entry {
    Key key;
    std::shared_ptr<const ComputedStyle> parent;  // snapshot sharing the parent's groups (identity comparison)
    std::shared_ptr<const ComputedStyle> style;
    std::vector<RefPtr<const css::CSSPropertyValueSet>> keepAlive;  // keeps the key's blocks (and addresses) alive
  };
  static constexpr size_t kMaxEntries = 2048;
  std::unordered_map<size_t, std::vector<Entry>> buckets_;
  size_t count_ = 0, hits_ = 0, misses_ = 0;
};

}  // namespace web::style
