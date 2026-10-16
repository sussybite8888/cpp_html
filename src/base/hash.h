// Hashing helpers. hashCombine follows boost; stringHash is a 32-bit FNV-1a
// variant over UTF-16 code units, used by String (cached) and AtomicString.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>

namespace web {

inline size_t hashCombine(size_t seed, size_t v) {
  return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2));
}

template <typename T>
size_t hashOf(const T& v) {
  return std::hash<T>()(v);
}

inline uint32_t stringHash(std::u16string_view s) {
  uint32_t h = 2166136261u;
  for (char16_t c : s) {
    h ^= static_cast<uint32_t>(c);
    h *= 16777619u;
  }
  // Zero is reserved to mean "not yet computed".
  return h ? h : 1;
}

inline uint32_t stringHash(std::string_view s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h ? h : 1;
}

}  // namespace web
