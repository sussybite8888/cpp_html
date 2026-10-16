// Break tokens (docs/design/layout.md §6, CSS Fragmentation 3): where layout of a box resumes in the next
// fragmentainer (block) or line (inline). Created by w0-layout; owned afterwards by layout-multicol-fragmentation.
#pragma once

#include <vector>

#include "base/ref_counted.h"
#include "layout/geometry/logical.h"

namespace web::layout {

class LayoutBox;

class BlockBreakToken final : public RefCounted<BlockBreakToken> {
 public:
  struct Init {
    const LayoutBox* box = nullptr;
    LayoutUnit consumedBlockSize;
    unsigned sequenceNumber = 0;
    std::vector<RefPtr<const RefCountedBase>> childBreakTokens;  // BlockBreakToken or InlineBreakToken
    bool isBreakBefore = false, isForcedBreak = false, isAtBlockEnd = false;
  };
  static RefPtr<const BlockBreakToken> create(Init init) { return adoptRef(new BlockBreakToken(std::move(init))); }
  const LayoutBox& box() const { return *init_.box; }
  LayoutUnit consumedBlockSize() const { return init_.consumedBlockSize; }
  unsigned sequenceNumber() const { return init_.sequenceNumber; }
  const std::vector<RefPtr<const RefCountedBase>>& childBreakTokens() const { return init_.childBreakTokens; }
  bool isBreakBefore() const { return init_.isBreakBefore; }
  bool isForcedBreak() const { return init_.isForcedBreak; }
  bool isAtBlockEnd() const { return init_.isAtBlockEnd; }

 private:
  explicit BlockBreakToken(Init init) : init_(std::move(init)) {}
  Init init_;
};

class InlineBreakToken final : public RefCounted<InlineBreakToken> {
 public:
  static RefPtr<const InlineBreakToken> create(unsigned itemIndex, unsigned textOffset, bool forced) {
    return adoptRef(new InlineBreakToken(itemIndex, textOffset, forced));
  }
  unsigned itemIndex() const { return itemIndex_; }
  unsigned textOffset() const { return textOffset_; }
  bool isForcedBreak() const { return forced_; }

 private:
  InlineBreakToken(unsigned i, unsigned t, bool f) : itemIndex_(i), textOffset_(t), forced_(f) {}
  unsigned itemIndex_, textOffset_;
  bool forced_;
};

}  // namespace web::layout
