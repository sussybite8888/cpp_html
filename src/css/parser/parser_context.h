// Parser mode and context shared by every CSS parsing entry point.
#pragma once

#include <cstdint>
#include <unordered_map>

#include "base/atomic_string.h"
#include "url/url.h"

namespace web::css {

enum class ParserMode : uint8_t { Standards, Quirks, UserAgent, PresentationAttribute, SVGAttribute };

// @namespace declarations of one sheet (CSS Namespaces 3 §2).
class NamespaceMap {
 public:
  void add(const AtomicString& prefix, const AtomicString& uri) {
    if (prefix.isNull() || prefix.isEmpty()) {
      default_ = uri;
      hasDefault_ = true;
    } else {
      prefixes_[prefix] = uri;
    }
  }
  bool hasDefault() const { return hasDefault_; }
  const AtomicString& defaultNamespace() const { return default_; }   // null when none declared
  // Null AtomicString for an undeclared prefix (the selector is then invalid).
  AtomicString lookup(const AtomicString& prefix) const {
    auto it = prefixes_.find(prefix);
    return it == prefixes_.end() ? AtomicString() : it->second;
  }
  bool empty() const { return !hasDefault_ && prefixes_.empty(); }

 private:
  AtomicString default_;
  bool hasDefault_ = false;
  std::unordered_map<AtomicString, AtomicString> prefixes_;
};

struct ParserContext {
  ParserMode mode = ParserMode::Standards;
  url::URL baseURL;                       // url() resolution (sheet URL or document base URL)
  const class NamespaceMap* namespaces = nullptr;  // @namespace prefixes of the sheet (null = none declared)
  bool nested = false;                    // inside a style rule (relative selectors, '&')
  // UserAgent mode: -internal-* properties, pseudo-classes, values allowed,
  // @supports blink-feature(X), the 0__qem unit, -internal-auto-base().
  bool isUA() const { return mode == ParserMode::UserAgent; }
  // Quirks: unitless lengths / hashless colors for the quirky properties.
  bool quirks() const { return mode == ParserMode::Quirks; }
};

}  // namespace web::css
