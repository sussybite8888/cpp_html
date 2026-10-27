// Owner: shaping-ot. Emoji presentation segmentation: a hand-written equivalent of Blink's Ragel scanner
// (emoji_presentation_scanner.rl). The grammar, per UTS #51 §1.4 and ED-14..ED-17:
//   any_emoji               = TEXT_PRESENTATION | EMOJI_PRESENTATION | KEYCAP_BASE | MODIFIER_BASE | TAG_BASE | EMOJI
//   presentation_sequence   = any_emoji VS16
//   modifier_sequence       = MODIFIER_BASE MODIFIER
//   flag_sequence           = REGIONAL_INDICATOR REGIONAL_INDICATOR
//   tag_sequence            = TAG_BASE TAG_SEQUENCE+ TAG_TERM
//   keycap_sequence         = KEYCAP_BASE VS16? COMBINING_ENCLOSING_KEYCAP
//   zwj_element             = presentation_sequence | modifier_sequence | any_emoji
//   zwj_sequence            = zwj_element (ZWJ zwj_element)+
//   emoji_run               = EMOJI_PRESENTATION | TAG_BASE | MODIFIER_BASE | presentation_sequence |
//                             modifier_sequence | flag_sequence | tag_sequence | keycap_sequence | zwj_sequence |
//                             any_emoji COMBINING_ENCLOSING_CIRCLE_BACKSLASH
//   text_presentation_emoji = any_emoji VS15
// The scanner takes the longest token at each position; on a tie text_presentation_emoji (listed first) wins.
#include "fonts/shaping/emoji.h"

#include <algorithm>

#include "base/utf.h"
#include "unicode/properties.h"

namespace web::fonts {

EmojiCategory emojiCategory(uint32_t cp, FontVariantEmoji variant) {
  using C = EmojiCategory;
  if (cp == 0x20E3) return C::CombiningEnclosingKeycap;
  if (cp == 0x20E0) return C::CombiningEnclosingCircleBackslash;
  if (cp == 0x200D) return C::Zwj;
  if (cp == 0xFE0E) return C::Vs15;
  if (cp == 0xFE0F) return C::Vs16;
  if (cp == 0x1F3F4) return C::TagBase;
  if ((cp >= 0xE0030 && cp <= 0xE0039) || (cp >= 0xE0061 && cp <= 0xE007A)) return C::TagSequence;
  if (cp == 0xE007F) return C::TagTerm;
  if (unicode::isEmojiModifierBase(cp)) return C::ModifierBase;
  if (unicode::isEmojiModifier(cp)) return C::Modifier;
  if (cp >= 0x1F1E6 && cp <= 0x1F1FF) return C::RegionalIndicator;
  if ((cp >= '0' && cp <= '9') || cp == '#' || cp == '*') return C::KeycapBase;
  if (!unicode::isEmoji(cp)) return C::Other;
  if (variant == FontVariantEmoji::Text) return C::TextPresentation;
  if (variant == FontVariantEmoji::Emoji) return C::EmojiPresentation;
  return unicode::isEmojiPresentation(cp) ? C::EmojiPresentation : C::TextPresentation;
}

namespace {

using C = EmojiCategory;

bool anyEmoji(C c) {
  return c == C::TextPresentation || c == C::EmojiPresentation || c == C::KeycapBase || c == C::ModifierBase ||
         c == C::TagBase || c == C::Emoji;
}

struct Scanner {
  const std::vector<C>& cat;
  C at(size_t i) const { return i < cat.size() ? cat[i] : C::Other; }
  size_t element(size_t i) const {
    if (anyEmoji(at(i)) && at(i + 1) == C::Vs16) return 2;
    if (at(i) == C::ModifierBase && at(i + 1) == C::Modifier) return 2;
    return anyEmoji(at(i)) ? 1 : 0;
  }
  // Length of the longest emoji_run token at i (0 when none).
  size_t emojiRun(size_t i) const {
    size_t best = 0;
    C c = at(i);
    if (c == C::EmojiPresentation || c == C::TagBase || c == C::ModifierBase) best = 1;
    if (anyEmoji(c) && (at(i + 1) == C::Vs16 || at(i + 1) == C::CombiningEnclosingCircleBackslash)) best = 2;
    if (c == C::ModifierBase && at(i + 1) == C::Modifier) best = 2;
    if (c == C::RegionalIndicator && at(i + 1) == C::RegionalIndicator) best = 2;
    if (c == C::KeycapBase) {
      if (at(i + 1) == C::CombiningEnclosingKeycap) best = std::max<size_t>(best, 2);
      if (at(i + 1) == C::Vs16 && at(i + 2) == C::CombiningEnclosingKeycap) best = std::max<size_t>(best, 3);
    }
    if (c == C::TagBase) {
      size_t j = i + 1;
      while (at(j) == C::TagSequence) ++j;
      if (j > i + 1 && at(j) == C::TagTerm) best = std::max(best, j + 1 - i);
    }
    if (size_t e = element(i)) {
      size_t len = e, links = 0;
      while (at(i + len) == C::Zwj) {
        size_t next = element(i + len + 1);
        if (!next) break;
        len += 1 + next;
        ++links;
      }
      if (links) best = std::max(best, len);
    }
    return best;
  }
};

}  // namespace

std::vector<EmojiSegment> emojiSegments(StringView text, FontVariantEmoji variant) {
  std::vector<C> cat;
  std::vector<size_t> offsets;  // UTF-16 start of each code point, then the end
  for (size_t i = 0; i < text.size();) {
    offsets.push_back(i);
    cat.push_back(emojiCategory(decodeUtf16(text, i), variant));
  }
  offsets.push_back(text.size());
  std::vector<EmojiSegment> out;
  Scanner s{cat};
  for (size_t i = 0; i < cat.size();) {
    size_t emoji = s.emojiRun(i);
    size_t textPresentation = anyEmoji(cat[i]) && s.at(i + 1) == C::Vs15 ? 2 : 0;
    bool isEmoji = emoji > textPresentation;
    size_t len = isEmoji ? emoji : std::max<size_t>(textPresentation, 1);
    i += len;
    size_t end = offsets[std::min(i, cat.size())];
    if (!out.empty() && out.back().emoji == isEmoji) out.back().end = end;
    else out.push_back({end, isEmoji});
  }
  return out;
}

}  // namespace web::fonts
