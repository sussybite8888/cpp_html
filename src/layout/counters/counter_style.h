// CSS Counter Styles 3: counter style objects (predefined §6-§7, `@counter-style` §3, `symbols()` §4) and the
// "generate a counter representation" algorithm (§2). Owned by layout-tree (docs/design/layout.md §3).
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/atomic_string.h"
#include "base/string.h"
#include "style/types/layout.h"

namespace web::css {
class CSSCounterStyleRule;
}
namespace web::style {
class StyleEngine;
}

namespace web::layout {

class CounterStyleRegistry;

// §3.1 `system`, plus the §7 complex styles. Blink keeps the same closed list; `extends` copies the base's system.
enum class CounterSystem : uint8_t { Cyclic, Fixed, Symbolic, Alphabetic, Numeric, Additive, ChineseLonghand,
  KoreanLonghand, EthiopicNumeric };

// The digits and markers of the complex CJK styles (§7.1).
struct CjkLonghandTable {
  const char16_t* digits;        // 0 to 9, one code unit each
  const char16_t* digitMarkers;  // tens, hundreds, thousands
  const char16_t* groupMarkers;  // 10^4, 10^8; empty for the styles limited to 4 digits
  bool informal;                 // drop the digit 1 before a marker
};

class CounterStyle {
 public:
  struct AdditiveTuple {
    int weight;
    String symbol;
  };
  struct Range {
    int64_t lower, upper;
  };
  // §2 "generate a counter representation" without prefix and suffix: the range check, the system's algorithm, the
  // negative sign, `pad`; the fallback chain when out of range or (Blink) longer than 120 code units.
  String representation(int value, CounterStyleRegistry&, int fallbackDepth = 0) const;
  // What ::marker shows (CSS Lists 3 §3.3): prefix, representation, suffix. The prefix and suffix stay this style's
  // when the value falls back (Chrome 156: "@counter-style x {system: fixed; prefix: '<'; ...}" gives "<i> ").
  String markerText(int value, CounterStyleRegistry&) const;

  CounterSystem system = CounterSystem::Symbolic;
  std::vector<String> symbols;
  std::vector<AdditiveTuple> additive;
  int firstSymbolValue = 1;
  const CjkLonghandTable* cjk = nullptr;
  String negativePrefix = String(u"-"), negativeSuffix;
  String prefix, suffix = String(u". ");
  std::vector<Range> ranges;  // empty: `auto`, the system's default range (§3.5)
  uint32_t padLength = 0;
  String padSymbol;
  AtomicString fallback;  // `fallback`; empty: decimal

 private:
  bool inRange(int value) const;
  std::optional<String> initialRepresentation(int value) const;
};

// The counter styles of one document: author `@counter-style` rules over the predefined styles, resolved lazily.
// `extends` and `fallback` cycles resolve as the spec says (§3.1.7, §3.7: cycle members extend decimal). A registry
// caches, so make a new one after the sheets change.
class CounterStyleRegistry {
 public:
  explicit CounterStyleRegistry(style::StyleEngine* engine = nullptr) : engine_(engine) {}
  const CounterStyle& find(const AtomicString& name);          // unknown names are decimal (§3)
  const CounterStyle& find(const style::ListStyleType&);       // CounterStyle or Symbols kinds
  static const CounterStyle& decimal();

 private:
  const CounterStyle* buildFromRule(const css::CSSCounterStyleRule&);
  style::StyleEngine* engine_;
  std::unordered_map<AtomicString, std::unique_ptr<CounterStyle>> styles_;  // null entry: invalid rule
  std::unordered_map<std::u16string, std::unique_ptr<CounterStyle>> symbolsStyles_;
  std::unordered_set<AtomicString> building_;
};

// The style with this predefined name, or null.
const CounterStyle* predefinedCounterStyle(const AtomicString& name);
// The text one list-style-type gives a marker with this ordinal (`none`: empty, <string>: the string as written).
String markerTextForListStyle(const style::ListStyleType&, int ordinal, CounterStyleRegistry&);
// disc, circle, square and the disclosure triangles: Blink paints these as symbols, not glyphs (paint-text reads it).
bool isSymbolListStyle(const style::ListStyleType&);

}  // namespace web::layout
