// Owner: shaping-ot. Emoji presentation segmentation (UTS #51), as Blink's SymbolsIterator runs it over the
// emoji_presentation_scanner grammar (third_party/blink/renderer/platform/fonts/emoji_presentation_scanner.rl):
// emoji presentation sequences (VS16), modifier sequences, flags, keycaps, tag sequences, ZWJ sequences and
// the circle-backslash sequence take emoji presentation; VS15 sequences and everything else text.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "base/string.h"
#include "fonts/font_database.h"

namespace web::fonts {

// The scanner's character classes (UTF16RagelIterator::EmojiSegmentationCategory).
enum class EmojiCategory : uint8_t {
  Emoji, TextPresentation, EmojiPresentation, ModifierBase, Modifier, RegionalIndicator, KeycapBase,
  CombiningEnclosingKeycap, CombiningEnclosingCircleBackslash, Zwj, Vs15, Vs16, TagBase, TagSequence, TagTerm, Other,
};
// `font-variant-emoji: text | emoji` turns emoji characters without a selector into text / emoji presentation.
EmojiCategory emojiCategory(uint32_t cp, FontVariantEmoji variant = FontVariantEmoji::Normal);

struct EmojiSegment {
  size_t end;   // UTF-16 offset where the segment ends
  bool emoji;   // emoji presentation (Blink FontFallbackPriority::kEmojiEmoji) or text
};
// Consecutive runs of emoji / text presentation covering all of `text`.
std::vector<EmojiSegment> emojiSegments(StringView text, FontVariantEmoji variant = FontVariantEmoji::Normal);

}  // namespace web::fonts
