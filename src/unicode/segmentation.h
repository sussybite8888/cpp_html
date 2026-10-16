// Text segmentation (UAX #29): grapheme clusters, words, sentences.
// Grapheme clusters drive caret movement, selection granularity, text-emphasis
// marks, letter-spacing and first-letter; words drive double-click selection,
// word-spacing and Intl.Segmenter.
#pragma once

#include <cstddef>
#include <vector>

#include "base/string.h"

namespace web::unicode {

// Returns the code-unit indices where grapheme cluster boundaries occur,
// starting with 0 and ending with text.size() (both always included).
std::vector<size_t> graphemeBoundaries(StringView text);
// Boundary after the cluster that contains index i (i < size).
size_t nextGraphemeBoundary(StringView text, size_t i);
size_t previousGraphemeBoundary(StringView text, size_t i);
bool isGraphemeBoundary(StringView text, size_t i);

std::vector<size_t> wordBoundaries(StringView text);
std::vector<size_t> sentenceBoundaries(StringView text);
// True when the segment [start,end) is "word-like" (contains letters/numbers)
// per Intl.Segmenter's isWordLike.
bool isWordLike(StringView text, size_t start, size_t end);

}  // namespace web::unicode
