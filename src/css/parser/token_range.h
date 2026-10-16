// TokenRange: a half-open [begin, end) cursor over tokens of one
// TokenizedText, with component-value and block helpers (CSS Syntax 3 §5.4)
// and token-sequence serialization (CSS Syntax 3 §9).
#pragma once

#include <cstddef>
#include <vector>

#include "base/string.h"
#include "css/parser/token.h"

namespace web::css {

class TokenRange {
 public:
  TokenRange() = default;
  // `base` is the first token of the owning vector: Token::blockEnd indexes are
  // relative to it.
  TokenRange(const Token* base, const Token* begin, const Token* end) : base_(base), begin_(begin), end_(end) {}
  explicit TokenRange(const std::vector<Token>& tokens)
      : base_(tokens.data()), begin_(tokens.data()), end_(tokens.data() + tokens.size()) {}

  const Token* begin() const { return begin_; }
  const Token* end() const { return end_; }
  const Token* base() const { return base_; }
  bool atEnd() const { return begin_ >= end_; }
  size_t size() const { return atEnd() ? 0 : static_cast<size_t>(end_ - begin_); }

  // The n-th token from the cursor, or a static EndOfFile token past the end.
  const Token& peek(size_t n = 0) const;
  const Token& consume();
  const Token& consumeIncludingWhitespace();   // consume() then consumeWhitespace()
  void consumeWhitespace();
  // At an opening token (Function, '(', '[', '{'): returns the tokens inside
  // and advances past the matching close (or to the end when unclosed).
  TokenRange consumeBlock();
  // Consumes one component value (a preserved token or a whole block) and
  // returns its tokens (including the opening and closing tokens of a block).
  TokenRange consumeComponentValue();
  // The tokens of the block opened at `open` (exclusive of open and close).
  TokenRange blockContents(const Token& open) const;
  // The range from the cursor up to (not including) `t`.
  TokenRange until(const Token* t) const { return TokenRange(base_, begin_, t < end_ ? t : end_); }
  // A copy with leading and trailing whitespace tokens removed.
  TokenRange trimmed() const;

  // CSS Syntax 3 §9 serialization: the tokens' text, with comments inserted
  // between tokens whose concatenation would tokenize differently.
  String serialize() const;

 private:
  const Token* base_ = nullptr;
  const Token* begin_ = nullptr;
  const Token* end_ = nullptr;
};

// Serializes one token (escaping as CSSOM requires for identifiers/strings).
void serializeToken(const Token&, StringBuilder&);

}  // namespace web::css
