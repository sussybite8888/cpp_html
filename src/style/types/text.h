// Value types of the text property group: text-indent, tab-size, text-shadow, text-emphasis, text-decoration
// thickness and underline position, hyphenation limits, text-box-edge, initial-letter (CSS Text 3/4, Text
// Decoration 3/4, CSS Inline 3, CSS Fonts 4). Owned by props-fonts-text.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/string.h"
#include "style/style_types.h"

namespace web::style {

// CSS Text 3 §9.1 text-indent: <length-percentage> && hanging? && each-line?.
struct TextIndent {
  Length length = Length::fixed(0);
  bool hanging = false, eachLine = false;
  bool operator==(const TextIndent&) const = default;
};

// CSS Text 3 §6.2 tab-size: <number [0,inf]> (multiples of the width of U+0020) | <length [0,inf]>.
struct TabSize {
  float value = 8;
  bool isLength = false;
  bool operator==(const TabSize&) const = default;
};

// CSS Text 4 §6.2 hyphenate-limit-chars: `auto` is 0 for each limit (Blink stores the same).
struct HyphenateLimitChars {
  int total = 0, before = 0, after = 0;
  bool operator==(const HyphenateLimitChars&) const = default;
};

// CSS Text Decoration 3 §4.3 text-shadow: one <color>? && <length>{2,3} (px, blur >= 0).
struct TextShadow {
  float x = 0, y = 0, blur = 0;
  StyleColor color;  // currentcolor when omitted
  bool operator==(const TextShadow&) const = default;
};
class TextShadowList {
 public:
  TextShadowList() = default;
  explicit TextShadowList(std::vector<TextShadow> shadows);
  bool empty() const { return !list_ || list_->empty(); }
  const std::vector<TextShadow>& shadows() const;
  bool operator==(const TextShadowList& o) const;

 private:
  std::shared_ptr<const std::vector<TextShadow>> list_;
};

// CSS Text Decoration 4 §5.1 text-emphasis-style: none | [ filled | open ] || [ dot | circle | double-circle |
// triangle | sesame ] | <string>.
struct TextEmphasisStyle {
  enum class Mark : uint8_t { None, Dot, Circle, DoubleCircle, Triangle, Sesame, Custom };
  Mark mark = Mark::None;
  bool open = false;
  String custom;  // Mark::Custom
  bool operator==(const TextEmphasisStyle&) const = default;
};
// text-emphasis-position: [ over | under ] && [ right | left ] (the vertical-text side matters only vertically).
struct TextEmphasisPosition {
  bool under = false, left = false;
  bool operator==(const TextEmphasisPosition&) const = default;
};
// text-underline-position: auto | [ from-font | under ] || [ left | right ].
struct TextUnderlinePosition {
  bool fromFont = false, under = false, left = false, right = false;
  bool operator==(const TextUnderlinePosition&) const = default;
};
// text-decoration-thickness: auto | from-font | <length-percentage>.
struct TextDecorationThickness {
  enum class Kind : uint8_t { Auto, FromFont, Length };
  Kind kind = Kind::Auto;
  Length length;
  bool operator==(const TextDecorationThickness&) const = default;
};

// CSS Inline 3 §4.2 text-box-edge: auto | [ text | cap | ex ] [ text | alphabetic ]?
struct TextBoxEdge {
  enum class Edge : uint8_t { Auto, Text, Cap, Ex, Alphabetic };
  Edge over = Edge::Auto, under = Edge::Auto;  // both Auto: `auto`
  bool operator==(const TextBoxEdge&) const = default;
};
// CSS Inline 3 §5 initial-letter: normal | <number [1,inf]> [ <integer [1,inf]> | drop | raise ]?
struct InitialLetter {
  enum class Mode : uint8_t { Plain, Drop, Raise };
  float size = 0;  // 0: normal
  int sink = 0;    // 0: not specified (the size rounded down)
  Mode mode = Mode::Plain;
  bool operator==(const InitialLetter&) const = default;
};

}  // namespace web::style
