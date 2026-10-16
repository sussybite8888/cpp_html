// Ancestor bloom filter for descendant combinators (docs/design/style.md §6). Declared by w0-style; owned by
// style-selectors-invalidation. Wave-0 stub: never rejects.
#pragma once

#include <cstdint>

namespace web::dom {
class Element;
}

namespace web::style {

struct RuleData;

class SelectorFilter {
 public:
  void pushParent(const dom::Element&) { ++depth_; }
  void popParent(const dom::Element&) {
    if (depth_) --depth_;
  }
  bool fastReject(const RuleData&) const { return false; }  // the RuleData hashes are not filled in wave 0
  uint32_t depth() const { return depth_; }

 private:
  uint32_t depth_ = 0;
};

}  // namespace web::style
