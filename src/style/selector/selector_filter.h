// Ancestor bloom filter for descendant combinators (docs/design/style.md §6), Blink's counting filter: the ids,
// classes, tag and attribute names of the ancestors of the element being matched. A selector that needs an ancestor
// feature the filter has never seen fails without walking the ancestors. Declared by w0-style; owned by
// style-selectors-invalidation.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace web::css {
struct ComplexSelectorView;
}
namespace web::dom {
class Element;
}

namespace web::style {

struct RuleData;

class SelectorFilter {
 public:
  SelectorFilter();
  void pushParent(const dom::Element&);
  void popParent(const dom::Element&);
  // Pops and pushes until the stack is exactly the DOM ancestors of a child of `parent` (null: empty). O(1) when the
  // parent is already on top, as it is for siblings in tree order. Never dereferences an element it holds.
  void alignToParent(const dom::Element* parent);
  void clear();
  uint32_t depth() const { return static_cast<uint32_t>(stack_.size()); }

  // Rule-side keys: RuleData::descendantHashes holds up to 4 (collectHashes); zero ends the list.
  bool fastReject(const RuleData&) const;
  // True when some ancestor compound of `selector` needs a feature no ancestor has (selector-side, no stored keys).
  bool rejects(const css::ComplexSelectorView& selector, bool quirksMode) const;
  // `idsAndClasses`: also ids and classes (documents not in quirks mode, where they compare exactly).
  static void collectHashes(const css::ComplexSelectorView& selector, uint32_t out[4], bool idsAndClasses = false);

 private:
  static constexpr uint32_t kBits = 12;
  static constexpr uint32_t kMask = (1u << kBits) - 1;
  struct Frame {
    const dom::Element* element;
    uint32_t firstHash;
  };
  bool mayContain(uint32_t hash) const {
    return counts_[hash & kMask] && counts_[(hash >> kBits) & kMask];
  }
  void add(uint32_t hash);
  void remove(uint32_t hash);
  void popTop();

  uint8_t counts_[1u << kBits];
  std::vector<Frame> stack_;
  std::vector<uint32_t> hashes_;  // of every frame, so a pop never reads an element
  std::unordered_map<const dom::Element*, uint32_t> positions_;
};

}  // namespace web::style
