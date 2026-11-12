// Caret movement (Blink's SelectionModifier with the macOS editing behaviour, the platform Chrome's references come
// from): grapheme clusters and words and sentences by UAX #29 (unicode/segmentation.h), lines by the caret rectangles
// layout gives each index (a line is a run of indices whose carets overlap vertically; the goal x carries over
// successive line moves, Blink's LineDirectionPointForBlockDirectionNavigation), paragraphs by the newlines FlatText
// emits for <br>, preserved newlines and block boundaries.
#include <algorithm>
#include <cmath>
#include <limits>

#include "browser/editing/editing_internal.h"
#include "unicode/segmentation.h"

namespace web::browser::editing {

namespace {

constexpr int kMaxScan = 200000;  // caret stops examined per line move: a bound for hostile documents

bool sameLine(const gfx::DoubleRect& a, const gfx::DoubleRect& b) {
  const double ca = a.y + a.height / 2, cb = b.y + b.height / 2;
  return (ca >= b.y && ca <= b.bottom()) || (cb >= a.y && cb <= a.bottom());
}

size_t paragraphStart(const String& text, size_t i) {
  while (i > 0 && text[i - 1] != u'\n') --i;
  return i;
}

size_t paragraphEnd(const String& text, size_t i) {
  while (i < text.length() && text[i] != u'\n') ++i;
  return i;
}

// Word segments of the paragraph holding `i` (UAX #29 word boundaries never cross a newline).
struct Segments {
  size_t base = 0;
  std::vector<size_t> bounds;
};
Segments wordSegments(const String& text, size_t from, size_t to) {
  Segments s;
  s.base = from;
  const String part = text.substring(from, to - from);
  s.bounds = unicode::wordBoundaries(part.view());
  if (s.bounds.empty()) s.bounds = {0, part.length()};
  for (size_t& b : s.bounds) b += from;
  return s;
}

bool isWordLike(const String& text, size_t a, size_t b) {
  if (a >= b) return false;
  return unicode::isWordLike(text.view(), a, b);
}

// macOS (Option+Right): the end of the word the caret is in or the next one.
size_t nextWordEnd(const String& text, size_t i) {
  const size_t n = text.length();
  for (size_t start = paragraphStart(text, std::min(i, n)); start <= n;) {
    const size_t end = paragraphEnd(text, start);
    Segments seg = wordSegments(text, start, end);
    for (size_t k = 0; k + 1 < seg.bounds.size(); ++k)
      if (seg.bounds[k + 1] > i && isWordLike(text, seg.bounds[k], seg.bounds[k + 1])) return seg.bounds[k + 1];
    if (end >= n) return n;
    start = end + 1;
  }
  return n;
}

// macOS (Option+Left): the start of the word the caret is in or the previous one.
size_t previousWordStart(const String& text, size_t i) {
  i = std::min(i, text.length());
  for (size_t end = paragraphEnd(text, i);;) {
    const size_t start = paragraphStart(text, std::min(end, i));
    Segments seg = wordSegments(text, start, end);
    for (size_t k = seg.bounds.size() - 1; k-- > 0;)
      if (seg.bounds[k] < i && isWordLike(text, seg.bounds[k], seg.bounds[k + 1])) return seg.bounds[k];
    if (start == 0) return 0;
    end = start - 1;
    i = std::min(i, end);
  }
}

std::vector<size_t> sentenceBounds(const String& text, size_t at) {
  const size_t start = paragraphStart(text, at), end = paragraphEnd(text, at);
  std::vector<size_t> b = unicode::sentenceBoundaries(text.substring(start, end - start).view());
  for (size_t& v : b) v += start;
  if (b.empty() || b.front() != start) b.insert(b.begin(), start);
  if (b.back() != end) b.push_back(end);
  return b;
}

size_t sentenceMove(const String& text, size_t i, bool forward, bool boundary) {
  const size_t n = text.length();
  if (forward) {
    if (i >= n) return n;
    std::vector<size_t> b = sentenceBounds(text, i);
    for (size_t v : b)
      if (v > i) return v;
    return std::min(n, paragraphEnd(text, i) + (boundary ? 0 : 1));
  }
  if (i == 0) return 0;
  std::vector<size_t> b = sentenceBounds(text, i);
  for (size_t k = b.size(); k-- > 0;)
    if (b[k] < i) return b[k];
  return boundary ? paragraphStart(text, i) : paragraphStart(text, i - 1);
}

std::optional<gfx::DoubleRect> rectOf(const TextModel& m, size_t i, bool upstream = false) {
  if (!m.rectAt) return std::nullopt;
  return m.rectAt(i, upstream);
}

// The first or last index of the line the caret at `from` is on (macOS Command+Left / Right, Home / End).
size_t lineBoundary(const TextModel& m, size_t from, bool forward) {
  const String& text = *m.text;
  std::optional<gfx::DoubleRect> line = rectOf(m, from, false);
  if (!line) return forward ? paragraphEnd(text, from) : paragraphStart(text, from);
  size_t best = from;
  int budget = kMaxScan;
  for (size_t i = from; budget-- > 0;) {
    if (forward ? i >= text.length() : i == 0) break;
    const size_t j = forward ? graphemeAfter(text, i) : graphemeBefore(text, i);
    if (text[forward ? i : j] == u'\n') break;  // a line never continues past a paragraph end
    std::optional<gfx::DoubleRect> r = rectOf(m, j, forward);
    i = j;
    if (!r) continue;
    if (!sameLine(*r, *line)) break;
    best = j;
  }
  return best;
}

// The index on the next (previous) line nearest the goal x (Blink's NextLinePosition / PreviousLinePosition); past the
// last (first) line the end (start) of the text, as macOS does.
size_t lineMove(const TextModel& m, size_t from, bool down, double& goalX) {
  const String& text = *m.text;
  std::optional<gfx::DoubleRect> start = rectOf(m, from, false);
  if (!start) return down ? text.length() : 0;
  if (std::isnan(goalX)) goalX = start->x;
  int budget = kMaxScan;
  size_t i = from;
  std::optional<gfx::DoubleRect> target;
  while (budget-- > 0 && (down ? i < text.length() : i > 0)) {
    i = down ? graphemeAfter(text, i) : graphemeBefore(text, i);
    std::optional<gfx::DoubleRect> r = rectOf(m, i, false);
    if (!r || sameLine(*r, *start)) continue;
    if (down ? r->y + r->height / 2 <= start->y + start->height / 2 : r->y + r->height / 2 >= start->y + start->height / 2)
      continue;  // another line, but on the wrong side (bidi or floats): keep looking
    target = r;
    break;
  }
  if (!target) return down ? text.length() : 0;
  size_t best = i;
  double bestDistance = std::abs(target->x - goalX);
  for (size_t j = i; budget-- > 0 && (down ? j < text.length() : j > 0);) {
    if (text[down ? j : j - 1] == u'\n' && j != i) break;
    j = down ? graphemeAfter(text, j) : graphemeBefore(text, j);
    std::optional<gfx::DoubleRect> r = rectOf(m, j, false);
    if (!r) continue;
    if (!sameLine(*r, *target)) break;
    const double d = std::abs(r->x - goalX);
    if (d < bestDistance) {
      best = j;
      bestDistance = d;
    }
  }
  return best;
}

}  // namespace

size_t graphemeAfter(const String& text, size_t index) {
  if (index >= text.length()) return text.length();
  return std::max(index + 1, unicode::nextGraphemeBoundary(text.view(), index));
}

size_t graphemeBefore(const String& text, size_t index) {
  if (index == 0 || text.isEmpty()) return 0;
  index = std::min(index, text.length());
  return std::min(index - 1, unicode::previousGraphemeBoundary(text.view(), index));
}

std::pair<size_t, size_t> wordAround(const String& text, size_t index) {
  const size_t n = text.length();
  index = std::min(index, n);
  const size_t start = paragraphStart(text, index), end = paragraphEnd(text, index);
  if (start == end) return {index, index};
  Segments seg = wordSegments(text, start, end);
  // The segment holding the index; at the end of a word (the click was past its last letter) that word.
  for (size_t k = 0; k + 1 < seg.bounds.size(); ++k) {
    const size_t a = seg.bounds[k], b = seg.bounds[k + 1];
    if (index < a || index >= b) continue;
    if (index == a && k > 0 && !isWordLike(text, a, b) && isWordLike(text, seg.bounds[k - 1], a)) return {seg.bounds[k - 1], a};
    return {a, b};
  }
  if (seg.bounds.size() >= 2) return {seg.bounds[seg.bounds.size() - 2], seg.bounds.back()};
  return {index, index};
}

std::pair<size_t, size_t> paragraphAround(const String& text, size_t index) {
  index = std::min(index, text.length());
  return {paragraphStart(text, index), paragraphEnd(text, index)};
}

size_t moveIndex(const TextModel& m, size_t from, bool forward, Granularity g, double& goalX) {
  const String& text = *m.text;
  const size_t n = text.length();
  from = std::min(from, n);
  if (g != Granularity::Line) goalX = std::numeric_limits<double>::quiet_NaN();
  switch (g) {
    case Granularity::Character:
      return forward ? graphemeAfter(text, from) : graphemeBefore(text, from);
    case Granularity::Word:
      return forward ? nextWordEnd(text, from) : previousWordStart(text, from);
    case Granularity::Sentence:
      return sentenceMove(text, from, forward, false);
    case Granularity::SentenceBoundary:
      return sentenceMove(text, from, forward, true);
    case Granularity::Line:
      return lineMove(m, from, forward, goalX);
    case Granularity::LineBoundary:
      return lineBoundary(m, from, forward);
    case Granularity::Paragraph:
      // Blink's NextParagraphPosition lands in the next paragraph; this takes its start (end) as macOS Option+Down does.
      if (forward) {
        const size_t end = paragraphEnd(text, from);
        return end >= n ? n : paragraphEnd(text, end + 1);
      }
      if (from > 0 && paragraphStart(text, from) == from) return paragraphStart(text, from - 1);
      return paragraphStart(text, from);
    case Granularity::ParagraphBoundary:
      return forward ? paragraphEnd(text, from) : paragraphStart(text, from);
    case Granularity::DocumentBoundary:
      return forward ? n : 0;
  }
  return from;
}

}  // namespace web::browser::editing
