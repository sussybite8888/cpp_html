// position-area resolution (CSS Anchor Positioning 1 §3.2) and try-tactics flags (§5.1).
#include "style/types/anchor.h"

namespace web::style {

using css::Keyword;

TryTactics PositionTryFallback::tacticsSet() const {
  TryTactics t;
  for (Keyword k : tactics) {
    if (k == Keyword::FlipBlock) t.flipBlock = true;
    else if (k == Keyword::FlipInline) t.flipInline = true;
    else if (k == Keyword::FlipStart) t.flipStart = true;
  }
  return t;
}

namespace {

enum class Axis { Horizontal, Vertical, Block, Inline, None };

Axis axisOf(Keyword k) {
  switch (k) {
    case Keyword::Left: case Keyword::Right: case Keyword::XStart: case Keyword::XEnd: case Keyword::SpanLeft:
    case Keyword::SpanRight: case Keyword::SpanXStart: case Keyword::SpanXEnd: return Axis::Horizontal;
    case Keyword::Top: case Keyword::Bottom: case Keyword::YStart: case Keyword::YEnd: case Keyword::SpanTop:
    case Keyword::SpanBottom: case Keyword::SpanYStart: case Keyword::SpanYEnd: return Axis::Vertical;
    case Keyword::BlockStart: case Keyword::BlockEnd: case Keyword::SpanBlockStart: case Keyword::SpanBlockEnd:
    case Keyword::SelfBlockStart: case Keyword::SelfBlockEnd: case Keyword::SpanSelfBlockStart: case Keyword::SpanSelfBlockEnd:
      return Axis::Block;
    case Keyword::InlineStart: case Keyword::InlineEnd: case Keyword::SpanInlineStart: case Keyword::SpanInlineEnd:
    case Keyword::SelfInlineStart: case Keyword::SelfInlineEnd: case Keyword::SpanSelfInlineStart: case Keyword::SpanSelfInlineEnd:
      return Axis::Inline;
    default: return Axis::None;
  }
}

// block-start / inline-start ... -> start (the neutral keyword of a complete logical pair).
Keyword neutralOf(Keyword k) {
  switch (k) {
    case Keyword::BlockStart: case Keyword::InlineStart: return Keyword::Start;
    case Keyword::BlockEnd: case Keyword::InlineEnd: return Keyword::End;
    case Keyword::SpanBlockStart: case Keyword::SpanInlineStart: return Keyword::SpanStart;
    case Keyword::SpanBlockEnd: case Keyword::SpanInlineEnd: return Keyword::SpanEnd;
    case Keyword::SelfBlockStart: case Keyword::SelfInlineStart: return Keyword::SelfStart;
    case Keyword::SelfBlockEnd: case Keyword::SelfInlineEnd: return Keyword::SelfEnd;
    case Keyword::SpanSelfBlockStart: case Keyword::SpanSelfInlineStart: return Keyword::SpanSelfStart;
    case Keyword::SpanSelfBlockEnd: case Keyword::SpanSelfInlineEnd: return Keyword::SpanSelfEnd;
    default: return k;
  }
}

enum class Side { Start, Center, End, SpanStart, SpanEnd, SpanAll };


PositionArea::AxisRange rangeOf(Side s, bool mirrored) {
  if (mirrored) {
    if (s == Side::Start) s = Side::End;
    else if (s == Side::End) s = Side::Start;
    else if (s == Side::SpanStart) s = Side::SpanEnd;
    else if (s == Side::SpanEnd) s = Side::SpanStart;
  }
  switch (s) {
    case Side::Start: return {0, 0};
    case Side::Center: return {1, 1};
    case Side::End: return {2, 2};
    case Side::SpanStart: return {0, 1};
    case Side::SpanEnd: return {1, 2};
    case Side::SpanAll: return {0, 2};
  }
  return {0, 2};
}

// Side of a keyword with its axis prefix removed (x-start -> Start, span-block-end -> SpanEnd, left -> Start).
bool sideOf(Keyword k, Side* side) {
  switch (k) {
    case Keyword::Left: case Keyword::Top: case Keyword::Start: case Keyword::SelfStart: case Keyword::XStart:
    case Keyword::YStart: case Keyword::BlockStart: case Keyword::InlineStart: case Keyword::SelfBlockStart:
    case Keyword::SelfInlineStart: *side = Side::Start; return true;
    case Keyword::Right: case Keyword::Bottom: case Keyword::End: case Keyword::SelfEnd: case Keyword::XEnd:
    case Keyword::YEnd: case Keyword::BlockEnd: case Keyword::InlineEnd: case Keyword::SelfBlockEnd:
    case Keyword::SelfInlineEnd: *side = Side::End; return true;
    case Keyword::Center: *side = Side::Center; return true;
    case Keyword::SpanLeft: case Keyword::SpanTop: case Keyword::SpanStart: case Keyword::SpanSelfStart:
    case Keyword::SpanXStart: case Keyword::SpanYStart: case Keyword::SpanBlockStart: case Keyword::SpanInlineStart:
    case Keyword::SpanSelfBlockStart: case Keyword::SpanSelfInlineStart: *side = Side::SpanStart; return true;
    case Keyword::SpanRight: case Keyword::SpanBottom: case Keyword::SpanEnd: case Keyword::SpanSelfEnd:
    case Keyword::SpanXEnd: case Keyword::SpanYEnd: case Keyword::SpanBlockEnd: case Keyword::SpanInlineEnd:
    case Keyword::SpanSelfBlockEnd: case Keyword::SpanSelfInlineEnd: *side = Side::SpanEnd; return true;
    case Keyword::SpanAll: *side = Side::SpanAll; return true;
    default: return false;
  }
}

bool isSelfKeyword(Keyword k) {
  switch (k) {
    case Keyword::SelfStart: case Keyword::SelfEnd: case Keyword::SpanSelfStart: case Keyword::SpanSelfEnd:
    case Keyword::SelfBlockStart: case Keyword::SelfBlockEnd: case Keyword::SpanSelfBlockStart: case Keyword::SpanSelfBlockEnd:
    case Keyword::SelfInlineStart: case Keyword::SelfInlineEnd: case Keyword::SpanSelfInlineStart: case Keyword::SpanSelfInlineEnd:
      return true;
    default: return false;
  }
}

// §3.2: whether start / end of an axis run against the physical direction (right-to-left, bottom-to-top) in `wm`.
bool horizontalAxisMirrored(const WritingDirectionMode& wm) { return wm.isHorizontal() ? !wm.isLtr() : wm.isFlippedBlocks(); }
bool verticalAxisMirrored(const WritingDirectionMode& wm) { return wm.isHorizontal() ? false : !wm.isLtr(); }
bool blockMirrored(const WritingDirectionMode& wm) { return wm.isHorizontal() ? false : wm.isFlippedBlocks(); }
bool inlineMirrored(const WritingDirectionMode& wm) { return !wm.isLtr(); }

// The tracks one keyword selects. `slotIsBlock` tells which logical axis a start / end / self- keyword stands for
// (the first keyword of a pair is the block axis, the second the inline axis); left / right / top / bottom are
// absolute, x- / y- keywords are physical axes with the writing mode's direction, block- / inline- keywords follow
// the writing mode (`wm` is the containing block's, or the element's own for the self- forms).
PositionArea::AxisRange rangeFor(Keyword k, bool slotIsBlock, const WritingDirectionMode& wm) {
  Side side;
  if (!sideOf(k, &side)) return {0, 2};
  bool mirrored = false;
  switch (k) {
    case Keyword::XStart: case Keyword::XEnd: case Keyword::SpanXStart: case Keyword::SpanXEnd:
      mirrored = horizontalAxisMirrored(wm); break;
    case Keyword::YStart: case Keyword::YEnd: case Keyword::SpanYStart: case Keyword::SpanYEnd:
      mirrored = verticalAxisMirrored(wm); break;
    default:
      switch (axisOf(k)) {
        case Axis::Block: mirrored = blockMirrored(wm); break;
        case Axis::Inline: mirrored = inlineMirrored(wm); break;
        case Axis::None:
          if (k != Keyword::Center && k != Keyword::SpanAll) mirrored = slotIsBlock ? blockMirrored(wm) : inlineMirrored(wm);
          break;
        default: break;   // left / right / top / bottom
      }
  }
  return rangeOf(side, mirrored);
}

}  // namespace

PositionArea PositionArea::fromKeywords(const std::vector<Keyword>& ks) {
  PositionArea a;
  if (ks.empty() || ks.size() > 2 || ks[0] == Keyword::None) return a;
  if (ks.size() == 1) {
    switch (axisOf(ks[0])) {
      case Axis::Horizontal: a = {Flavor::Physical, ks[0], Keyword::SpanAll}; break;
      case Axis::Vertical: a = {Flavor::Physical, Keyword::SpanAll, ks[0]}; break;
      case Axis::Block: a = {Flavor::Logical, ks[0], Keyword::SpanAll}; break;
      case Axis::Inline: a = {Flavor::Logical, Keyword::SpanAll, ks[0]}; break;
      case Axis::None: a = {Flavor::Neutral, ks[0], ks[0]}; break;
    }
    return a;
  }
  Axis x = axisOf(ks[0]), y = axisOf(ks[1]);
  bool physical = x == Axis::Horizontal || x == Axis::Vertical || y == Axis::Horizontal || y == Axis::Vertical;
  bool logical = x == Axis::Block || x == Axis::Inline || y == Axis::Block || y == Axis::Inline;
  return {physical ? Flavor::Physical : logical ? Flavor::Logical : Flavor::Neutral, ks[0], ks[1]};
}

std::vector<Keyword> PositionArea::keywords(bool computed) const {
  if (isNone()) return {Keyword::None};
  Keyword a = first, b = second;
  if (flavor == Flavor::Neutral) return a == b ? std::vector<Keyword>{a} : std::vector<Keyword>{a, b};
  if (a == Keyword::SpanAll && b == Keyword::SpanAll) return {a};
  if (a == Keyword::SpanAll) return {b};
  if (b == Keyword::SpanAll) return {a};
  if (computed && flavor == Flavor::Logical) {
    a = neutralOf(a);
    b = neutralOf(b);
  }
  return a == b ? std::vector<Keyword>{a} : std::vector<Keyword>{a, b};
}

void PositionArea::resolve(const WritingDirectionMode& containing, const WritingDirectionMode& self, AxisRange* x,
                           AxisRange* y) const {
  *x = *y = AxisRange{0, 2};
  switch (flavor) {
    case Flavor::None: return;
    case Flavor::Physical:
      *x = rangeFor(first, false, containing);
      *y = rangeFor(second, false, containing);
      return;
    case Flavor::Logical:
    case Flavor::Neutral: {
      // (block, inline): the block axis is vertical in horizontal writing modes and horizontal otherwise.
      const WritingDirectionMode& wm = (isSelfKeyword(first) || isSelfKeyword(second)) ? self : containing;
      bool blockIsVertical = wm.isHorizontal();
      AxisRange block = rangeFor(first, true, wm), inl = rangeFor(second, false, wm);
      *(blockIsVertical ? y : x) = block;
      *(blockIsVertical ? x : y) = inl;
      return;
    }
  }
}

}  // namespace web::style
