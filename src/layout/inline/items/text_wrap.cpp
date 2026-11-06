// CSS Text 4 §5.4 text-wrap-style, as Chrome 156 does it (measured: tests/probes/layout-inline-breaking/text-wrap*).
// Both only choose how wide each line may be: the line breaker then runs as usual with those widths.
//   pretty:  Blink's ScoreLineBreaker: Knuth-Plass style scores as Android's minikin computes them, over the last 4
//            lines of each paragraph, and only when `auto` leaves a last line of one word shorter than a third of it.
//   balance: the same scores with the last line counting like any other, over the first paragraph of the block when it
//            has at most 6 lines. Where the scores do not work (break-spaces, a ::first-line that changes metrics),
//            Blink's ParagraphLineBreaker: the narrowest width that keeps the number of lines, by bisection.
//            (The plan says bisection for all of balance: Chrome parity decides.)
// Neither applies with floats after the start of the text, blocks in inlines or initial letters. Lines beside floats
// get the width they have when it is narrower.
#include <algorithm>
#include <limits>

#include "base/utf.h"
#include "layout/inline/items/break_opportunities.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/inline/line_breaker.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "style/computed_style.h"

namespace web::layout {

using style::ComputedStyle;

namespace {
constexpr size_t kMaxLinesForBalance = 6;
constexpr size_t kMaxLinesForPretty = 4;
constexpr float kScoreInfinity = std::numeric_limits<float>::max();
constexpr float kScoreOverfull = 1e12f;
constexpr float kLastLinePenaltyMultiplier = 4.0f;
constexpr float kLinePenaltyMultiplier = 2.0f;
constexpr int32_t kWidthSlack = 16;  // 1/4 px

// One place a line can end (Blink's LineBreakCandidate).
struct Candidate {
  uint32_t offset;      // where the next line starts
  LayoutUnit noBreak;   // the width so far if the text goes on
  LayoutUnit ifBreak;   // the width so far if the line ends here (hanging spaces do not count)
  float penalty;        // a hyphen
};
}  // namespace

class TextWrapAlgorithms {
 public:
  static LineLayoutOpportunity opportunityOf(LayoutUnit width) { return {LayoutUnit(), width, LayoutUnit(), width}; }

  // How many lines at `width`; nullopt when they do not end by `stopAt` lines, overflow or do something balancing
  // cannot handle.
  static std::optional<std::vector<LayoutUnit>> breakLines(const LineBreaker& owner, LayoutUnit width, size_t stopAt) {
    LineBreaker breaker(owner.node_, LineBreaker::Mode::Content, owner.space_, opportunityOf(width), nullptr, nullptr);
    breaker.textWrapDisabled_ = true;
    std::vector<LayoutUnit> widths;
    while (!breaker.isFinished()) {
      if (widths.size() >= stopAt) return std::nullopt;
      LineInfo line;
      breaker.nextLine(&line);
      // A forced break at the very end of the text splits nothing.
      if (line.hasOverflow || (line.hasForcedBreak && !breaker.isFinished())) return std::nullopt;
      widths.push_back(line.width - line.hangWidth);
    }
    return widths;
  }

  static int32_t balance(const LineBreaker& owner, LayoutUnit available) {
    const auto normal = breakLines(owner, available, kMaxLinesForBalance);
    if (!normal || normal->size() <= 1) return -1;
    LayoutUnit sum;
    for (LayoutUnit w : *normal) sum += w;
    LayoutUnit lower = sum / static_cast<int>(normal->size());
    LayoutUnit upper = available;
    while (lower + LayoutUnit::epsilon() < upper) {
      const LayoutUnit middle = lower + (upper - lower) / 2;
      const auto lines = breakLines(owner, middle, normal->size());
      if (lines) upper = middle;
      else lower = middle;
    }
    return upper.rawValue();
  }

  // The widths of the lines to change: the last lines of each paragraph (pretty), or all lines of a short paragraph
  // (balance). `tooLong`: balance met a paragraph with more lines than the scores handle.
  static std::vector<std::pair<uint32_t,
      int32_t>> scored(const LineBreaker& owner, LayoutUnit available, bool balanced) {
    std::vector<std::pair<uint32_t, int32_t>> out;
    LineBreaker breaker(owner.node_, LineBreaker::Mode::Content, owner.space_, opportunityOf(available), nullptr,
                        nullptr);
    breaker.textWrapDisabled_ = true;
    std::vector<LineInfo> window;  // the most recent lines of this paragraph
    bool dropped = false;
    while (!breaker.isFinished()) {
      LineInfo line;
      breaker.nextLine(&line);
      const bool endOfParagraph = line.isLastLine || line.hasForcedBreak;
      window.push_back(std::move(line));
      if (window.size() > (balanced ? kMaxLinesForBalance : kMaxLinesForPretty)) {
        window.erase(window.begin());
        dropped = true;
      }
      if (endOfParagraph) {
        if (!dropped || !balanced) {
          if (window.size() >= 2) optimize(breaker, window, available, balanced, out);
        }
        if (balanced) break;  // measured: only the first paragraph of a block is balanced
        window.clear();
        dropped = false;
      }
    }
    std::sort(out.begin(), out.end());
    return out;
  }

 private:
  static LayoutUnit ceilOf(float v) { return LayoutUnit::fromFloatCeil(v); }

  // Opportunities over the given lines, with the first candidate at their start and the last at their end.
  static std::vector<Candidate> candidates(const LineBreaker& breaker, const std::vector<LineInfo>& lines,
                                           float hyphenPenalty, bool balanced) {
    const InlineItemsData& data = *breaker.data_;
    const StringView text = data.textContent.view();
    std::vector<Candidate> out;
    out.push_back({lines.front().startOffset, LayoutUnit(), LayoutUnit(), 0});
    LayoutUnit base;
    for (size_t l = 0; l < lines.size(); ++l) {
      const LineInfo& line = lines[l];
      for (size_t k = 0; k < line.results.size(); ++k) {
        const InlineItemResult& r = line.results[k];
        const InlineItem& item = *r.item;
        if (item.type == InlineItem::Type::Text && r.endOffset > r.startOffset && item.positions &&
            !r.hasOnlyTrailingSpaces) {
          const ComputedStyle& s = *item.style;
          if (s.textWrapMode() == style::ETextWrapMode::Wrap) {
            LineBreakType type = LineBreakType::Normal;
            if (s.wordBreak() == style::EWordBreak::BreakAll) type = LineBreakType::BreakAll;
            else if (s.wordBreak() == style::EWordBreak::KeepAll) type = LineBreakType::KeepAll;
            if (s.lineBreak() == style::ELineBreak::Anywhere) type = LineBreakType::BreakCharacter;
            const auto breaks = breakOpportunitiesFor(data, type, s.lineBreak(), false, s);
            const TextPositions& p = *item.positions;
            const float start = p.position(r.startOffset);
            for (uint32_t o = breaks->next(r.startOffset + 1); o < r.endOffset; o = breaks->next(o + 1)) {
              const bool softHyphen = text[o - 1] == 0xAD;
              if (softHyphen && s.hyphens() == style::EHyphens::None) continue;
              uint32_t wordEnd = o;
              while (wordEnd > r.startOffset && isBreakableSpace(text[wordEnd - 1])) --wordEnd;
              LayoutUnit ifBreak = base + ceilOf(p.position(wordEnd) - start);
              if (softHyphen) {
                // The hyphen's width counts when the line ends there.
                InlineItemResult probe;
                breaker.shapeHyphen(probe, item);
                ifBreak += probe.hyphenInlineSize;
              }
              out.push_back({o, base + ceilOf(p.position(o) - start), ifBreak, softHyphen ? hyphenPenalty : 0});
            }
          }
        }
        base += r.inlineSize;
        const bool lastOfLine = k + 1 == line.results.size();
        if (r.canBreakAfter && !lastOfLine && !line.results[k + 1].hasOnlyTrailingSpaces) {
          // Inside a line, at the end of a result: a space there hangs if the line ended.
          uint32_t end = r.endOffset;
          LayoutUnit ifBreak = base;
          if (item.type == InlineItem::Type::Text && item.positions && end > r.startOffset) {
            uint32_t wordEnd = end;
            while (wordEnd > r.startOffset && isBreakableSpace(text[wordEnd - 1])) --wordEnd;
            ifBreak = base - ceilOf(item.positions->position(end) - item.positions->position(wordEnd));
          }
          // The next line would start at the next result.
          out.push_back({line.results[k + 1].startOffset, base, ifBreak, 0});
        }
      }
      // The break the greedy pass took at the end of this line.
      if (l + 1 < lines.size()) {
        LayoutUnit trailing, hanging, hyphen;
        for (const InlineItemResult& r : line.results) {
          if (r.hasOnlyTrailingSpaces) hanging += r.inlineSize;
          else trailing += r.trailingSpaceWidth;
          if (r.isHyphenated) hyphen += r.hyphenInlineSize;
        }
        out.push_back({lines[l + 1].startOffset, base + trailing, base - hanging + hyphen, hyphen != LayoutUnit()
                      ? hyphenPenalty : 0});
        base += trailing;
      }
    }
    // As measured, balance leaves preserved spaces at the very end of the text out of the last line.
    LayoutUnit trailing;
    if (balanced) {
      for (size_t k = lines.back().results.size(); k;) {
        const InlineItemResult& r = lines.back().results[--k];
        if (r.item->endCollapseType == InlineItem::OpaqueToCollapsing) continue;
        if (r.item->type == InlineItem::Type::Text && r.endOffset > r.startOffset && r.item->positions) {
          uint32_t wordEnd = r.endOffset;
          while (wordEnd > r.startOffset && isBreakableSpace(text[wordEnd - 1])) --wordEnd;
          trailing = ceilOf(r.item->positions->position(r.endOffset) - r.item->positions->position(wordEnd));
        }
        break;
      }
    }
    out.push_back({lines.back().endOffset, base, base - trailing, 0});
    return out;
  }

  // minikin's OptimalLineBreaker as Blink's ScoreLineBreaker::ComputeScores runs it, then the widths of the chosen
  // lines.
  static void optimize(const LineBreaker& breaker, const std::vector<LineInfo>& lines, LayoutUnit available,
                       bool balanced,
                       std::vector<std::pair<uint32_t, int32_t>>& out) {
    const float fontSize = lines.front().lineStyle->computedFontSize();
    const float hyphenPenalty = 0.5f * fontSize * available.toFloat() * 4;
    const float linePenalty = hyphenPenalty * kLinePenaltyMultiplier;
    const std::vector<Candidate> cand = candidates(breaker, lines, hyphenPenalty, balanced);
    if (cand.size() < 3) return;
    if (!balanced) {
      // As measured, pretty changes nothing unless the last line is one word shorter than a third of the line.
      const Candidate& lastLineStart = cand[cand.size() - 2];
      if (lastLineStart.offset != lines.back().startOffset) return;
      if ((cand.back().ifBreak - lastLineStart.noBreak).toFloat() * 3 >= available.toFloat()) return;
    }
    struct Score {
      float score;
      size_t previous;
      unsigned line;
    };
    std::vector<Score> scores;
    scores.reserve(cand.size());
    scores.push_back({0, 0, 0});
    const auto widthOf = [&](unsigned line) {
      return (available - (line == 0 ? lines.front().textIndent : LayoutUnit())).toFloat();
    };
    size_t active = 0;
    for (size_t i = 1; i < cand.size(); ++i) {
      const bool atEnd = i + 1 == cand.size();
      float best = kScoreInfinity, bestHope = 0;
      size_t bestPrevious = 0;
      for (size_t j = active; j < i; ++j) {
        const float jScore = scores[j].score;
        if (jScore + bestHope >= best) continue;
        const float delta = widthOf(scores[j].line) - (cand[i].ifBreak - cand[j].noBreak).toFloat();
        float widthScore = 0, additional = 0;
        if (delta < 0) {
          widthScore = kScoreOverfull;
        } else if (atEnd && !balanced) {
          additional = kLastLinePenaltyMultiplier * cand[j].penalty;
          // A last line of one word shorter than a third of the line is avoided (measured: Chrome always does it, in
          // tests/probes/layout-inline-breaking/text-wrap): the typographic orphans `pretty` is about.
          if (j + 1 == i && (cand[i].ifBreak - cand[j].noBreak).toFloat() * 3 < widthOf(scores[j].line)) widthScore =
              kScoreOverfull;
        } else {
          widthScore = delta * delta;
        }
        if (delta < 0) active = j + 1;
        else bestHope = widthScore;
        const float score = jScore + widthScore + additional;
        if (score <= best) {
          best = score;
          bestPrevious = j;
        }
      }
      scores.push_back({best + cand[i].penalty + linePenalty, bestPrevious, scores[bestPrevious].line + 1});
    }
    // Walk back through the chosen breaks.
    for (size_t i = cand.size() - 1; i;) {
      const size_t previous = scores[i].previous;
      const LayoutUnit width = cand[i].ifBreak - cand[previous].noBreak;
      // Slack for the widths adding up from snapped parts; the next opportunity is a word further than this.
      out.emplace_back(cand[previous].offset, (width + LayoutUnit::fromRawValue(kWidthSlack)).rawValue());
      i = previous;
    }
  }
};

void LineBreaker::applyTextWrap(LineInfo& line) {
  if (mode_ != Mode::Content || textWrapDisabled_) return;
  const ComputedStyle& block = node_.style();
  const style::ETextWrapStyle wrap = block.textWrapStyle();
  if (wrap != style::ETextWrapStyle::Balance && wrap != style::ETextWrapStyle::Pretty) return;
  if (block.textWrapMode() != style::ETextWrapMode::Wrap) return;
  const InlineItemsData& base = *node_.itemsData(false);
  if (base.hasBlockInInline) return;
  const LayoutUnit available = opportunity_.availableInlineSize();
  // Computed for the first line's width: floats beside later lines do not change the choice of breaks.
  if (!base.textWrapMemo || (isFirstFormattedLine_ && base.textWrapMemo->availableRaw != available.rawValue())) {
    InlineItemsData::TextWrapMemo memo;
    memo.availableRaw = available.rawValue();
    bool applicable = true, scoresApply = !base.hasClonedDecorations && &*node_.itemsData(true) == &base;
    bool seenContent = false;
    for (const InlineItem& item : base.items) {
      if (item.type == InlineItem::Type::InitialLetterBox) applicable = false;
      // A float at the start of the block is beside the first line from the start; a later one changes lines as they
      // go.
      if (item.type == InlineItem::Type::Floating && seenContent) applicable = false;
      if (item.type == InlineItem::Type::Text && item.length()) seenContent = true;
      if (item.type == InlineItem::Type::AtomicInline) seenContent = true;
      if (item.type == InlineItem::Type::Text &&
          item.style->whiteSpaceCollapse() == style::EWhiteSpaceCollapse::BreakSpaces)
        scoresApply = false;
    }
    if (applicable) {
      const bool balanced = wrap == style::ETextWrapStyle::Balance;
      if (scoresApply) memo.prettyLines = TextWrapAlgorithms::scored(*this, available, balanced);
      else if (balanced) memo.balancedRaw = TextWrapAlgorithms::balance(*this, available);
    }
    base.textWrapMemo = std::move(memo);
  }
  const InlineItemsData::TextWrapMemo& memo = *base.textWrapMemo;
  if (memo.balancedRaw >= 0) overrideAvailableWidth_ =
      gfx::layoutMin(LayoutUnit::fromRawValue(memo.balancedRaw), available);
  if (!memo.prettyLines.empty()) {
    const auto it =
        std::lower_bound(memo.prettyLines.begin(), memo.prettyLines.end(), std::pair<uint32_t,
                         int32_t>(textOffset_, INT32_MIN));
    if (it != memo.prettyLines.end() && it->first == textOffset_)
      overrideAvailableWidth_ = gfx::layoutMin(LayoutUnit::fromRawValue(it->second) + line.textIndent, available);
  }
}

}  // namespace web::layout
