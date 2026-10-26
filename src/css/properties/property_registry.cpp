// Property and keyword registry over the generated webref tables
// (tools/gen/gen_css_properties.py; ARCHITECTURE.md §7).
#include "css/properties/property_registry.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/string_utils.h"

namespace web::css {

#include "generated/css/keyword_table.inc"
#include "generated/css/property_table.inc"

static_assert(std::size(kPropertyTable) == kPropertyCount, "property table must cover every PropertyId");

namespace {

std::optional<std::string> lowerASCII(std::u16string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char16_t c : s) {
    if (c >= 0x80) return std::nullopt;
    out.push_back(static_cast<char>(toASCIILower(c)));
  }
  return out;
}

}  // namespace

const PropertyMeta& propertyMeta(PropertyId id) {
  size_t i = static_cast<size_t>(id);
  return kPropertyTable[i < kPropertyCount ? i : 0];
}

std::string_view propertyName(PropertyId id) { return propertyMeta(id).name; }

PropertyId propertyIdFromName(std::string_view raw) {
  if (raw.size() >= 2 && raw[0] == '-' && raw[1] == '-') return PropertyId::Variable;
  std::string name = toASCIILowerString(raw);
  // kPropertyTable is sorted by name (entry 0 is the empty Invalid name).
  const PropertyMeta* begin = kPropertyTable + 2;
  const PropertyMeta* end = kPropertyTable + kPropertyCount;
  const PropertyMeta* p = std::lower_bound(begin, end, name, [](const PropertyMeta& m, const std::string& n) {
    return std::strcmp(m.name, n.c_str()) < 0;
  });
  if (p != end && name == p->name) return p->id;
  const auto* abegin = std::begin(kPropertyAliases);
  const auto* aend = abegin + kPropertyAliasCount;
  const auto* a = std::lower_bound(abegin, aend, name, [](const auto& e, const std::string& n) {
    return std::strcmp(e.alias, n.c_str()) < 0;
  });
  if (a != aend && name == a->alias) return a->id;
  return PropertyId::Invalid;
}

PropertyId propertyIdFromName(std::u16string_view name) {
  if (name.size() >= 2 && name[0] == '-' && name[1] == '-') return PropertyId::Variable;
  auto lower = lowerASCII(name);
  return lower ? propertyIdFromName(std::string_view(*lower)) : PropertyId::Invalid;
}

std::string_view keywordName(Keyword k) {
  size_t i = static_cast<size_t>(k);
  return i < kKeywordCount ? kKeywordNames[i] : "";
}

Keyword keywordFromName(std::string_view lowercaseName) {
  static const auto* map = [] {
    auto* m = new std::unordered_map<std::string_view, Keyword>();
    for (size_t i = 1; i < kKeywordCount; ++i) m->emplace(kKeywordNames[i], static_cast<Keyword>(i));
    return m;
  }();
  auto it = map->find(lowercaseName);
  return it == map->end() ? Keyword::Invalid : it->second;
}

Keyword keywordFromName(std::u16string_view name) {
  auto lower = lowerASCII(name);
  return lower ? keywordFromName(std::string_view(*lower)) : Keyword::Invalid;
}

bool isShorthand(PropertyId id) { return propertyMeta(id).shorthand; }

std::span<const PropertyId> longhandsOf(PropertyId id) {
  if (id == PropertyId::All) {
    // CSS Cascade 5 §3.2: `all` is every longhand except direction and unicode-bidi (custom properties excluded);
    // like Chrome, only the web-exposed (enabled, not -internal-) ones.
    static const std::vector<PropertyId>* all = [] {
      auto* v = new std::vector<PropertyId>();
      for (size_t i = 2; i < kPropertyCount; ++i) {
        auto p = static_cast<PropertyId>(i);
        if (propertyMeta(p).shorthand || !propertyMeta(p).enabled || isInternal(p) || p == PropertyId::Direction ||
            p == PropertyId::UnicodeBidi)
          continue;
        v->push_back(p);
      }
      return v;
    }();
    return {all->data(), all->size()};
  }
  const PropertyId* l = propertyMeta(id).longhands;
  if (!l) return {};
  size_t n = 0;
  while (l[n] != PropertyId::Invalid) ++n;
  return {l, n};
}

std::span<const PropertyId> shorthandsContaining(PropertyId id) {
  static const auto* index = [] {
    auto* v = new std::vector<std::vector<PropertyId>>(kPropertyCount);
    for (size_t s = 0; s < kPropertyCount; ++s) {
      auto sid = static_cast<PropertyId>(s);
      for (PropertyId l : longhandsOf(sid)) (*v)[static_cast<size_t>(l)].push_back(sid);
    }
    return v;
  }();
  size_t i = static_cast<size_t>(id);
  if (i >= kPropertyCount) return {};
  return (*index)[i];
}

bool isInherited(PropertyId id) { return propertyMeta(id).inherited; }

// CSS Logical 1 §4: the group is the name with its side/axis/corner words
// removed ("margin-block-start" -> "margin", "border-top-width" ->
// "border-width", "max-inline-size" -> "max-size"); "logical" is true for
// flow-relative members.
std::optional<LogicalGroup> logicalGroupOf(PropertyId id) {
  const PropertyMeta& m = propertyMeta(id);
  if (!m.logical) return std::nullopt;
  static const auto* names = new std::unordered_map<uint16_t, std::string>();
  static const char* const kWords[] = {"block-start", "block-end", "inline-start", "inline-end", "start-start",
                                       "start-end", "end-start", "end-end", "top-left", "top-right", "bottom-left",
                                       "bottom-right", "block", "inline", "top", "right", "bottom", "left"};
  static const char* const kLogicalWords[] = {"block", "inline", "start", "end"};
  auto& cache = *const_cast<std::unordered_map<uint16_t, std::string>*>(names);
  auto it = cache.find(static_cast<uint16_t>(id));
  std::string name = m.name;
  bool logical = false;
  for (const char* w : kLogicalWords)
    if (name.find(w) != std::string::npos) logical = true;
  if (it == cache.end()) {
    std::string g = name;
    for (const char* w : kWords) {
      std::string needle = std::string("-") + w;
      size_t p = g.find(needle);
      if (p != std::string::npos) {
        g.erase(p, needle.size());
        break;
      }
    }
    if (g == "width" || g == "height" || g == "size") g = "size";
    if (g == "top" || g == "right" || g == "bottom" || g == "left") g = "inset";
    it = cache.emplace(static_cast<uint16_t>(id), g).first;
  }
  return LogicalGroup{it->second, logical};
}

bool isInternal(PropertyId id) { return std::strncmp(propertyMeta(id).name, "-internal-", 10) == 0; }

bool isEnabled(PropertyId id) { return id == PropertyId::Variable || (id != PropertyId::Invalid && propertyMeta(id).enabled); }

PropertyId parsablePropertyId(StringView name, bool userAgent) {
  PropertyId id = propertyIdFromName(name);
  if (id == PropertyId::Invalid || id == PropertyId::Variable) return id;
  if (isInternal(id)) return userAgent ? id : PropertyId::Invalid;
  if (!userAgent && !isEnabled(id)) return PropertyId::Invalid;
  return id;
}

}  // namespace web::css
