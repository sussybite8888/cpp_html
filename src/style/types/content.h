// Computed `content` and `quotes` (CSS Content 3 §2-§3). Owned by props-layout; consumed by layout-tree when it
// builds generated-content boxes (docs/design/layout.md §2).
#pragma once

#include <vector>

#include "base/string.h"
#include "css/values/css_value.h"
#include "style/style_types.h"
#include "style/types/layout.h"

namespace web::style {

// One <content-list> item after computed-value time: attr() has been substituted by the cascade (Values 5 §7.7),
// adjacent strings are concatenated and empty ones dropped (Chrome).
struct ContentItem {
  enum class Kind : uint8_t { Text, Counter, Counters, Image, OpenQuote, CloseQuote, NoOpenQuote, NoCloseQuote };
  Kind kind = Kind::Text;
  String text;                  // Text; Counters: the separator
  AtomicString counterName;     // Counter, Counters
  ListStyleType counterStyle;   // Counter, Counters (decimal when written without a style)
  bool hasCounterStyle = false; // an explicit style argument was written (decimal is dropped by Chrome)
  RefPtr<StyleImage> image;     // Image: the computed <image>
  RefPtr<const css::CSSValue> imageValue;   // Image: the computed value kept while no StyleImage factory is installed
  bool operator==(const ContentItem& o) const;
};

struct ContentData {
  enum class Mode : uint8_t { Normal, None, Items };
  Mode mode = Mode::Normal;
  std::vector<ContentItem> items;       // Items
  std::vector<ContentItem> altItems;    // after `/` (Content 3 §2.1); Text, Counter or Counters only
  bool hasAlt = false;
  bool isNormal() const { return mode == Mode::Normal; }
  bool isNone() const { return mode == Mode::None; }
  bool operator==(const ContentData&) const = default;
};

// quotes (Content 3 §3.2): auto | none | [<string> <string>]+. A nesting depth beyond the list reuses its last pair.
struct QuotesData {
  enum class Mode : uint8_t { Auto, None, Pairs };
  Mode mode = Mode::Auto;
  std::vector<std::pair<String, String>> pairs;
  // The open/close string for `depth` (0-based) per §3.2; empty for `none`; `auto` falls back to U+201C/U+201D and
  // U+2018/U+2019 (the language-independent default Chrome uses without lang data).
  const String& open(size_t depth) const;
  const String& close(size_t depth) const;
  bool operator==(const QuotesData&) const = default;
};

// <counter-style> / list-style-type conversions shared by list-style-type, counter() and counters().
ListStyleType listStyleTypeFromValue(const css::CSSValue&);          // keyword none / ident / string / symbols()
RefPtr<const css::CSSValue> listStyleTypeValue(const ListStyleType&);
// The computed `content` value Chrome serializes for `data` (adjacent strings concatenated, decimal styles dropped).
RefPtr<const css::CSSValue> contentValue(const ContentData&);

}  // namespace web::style
