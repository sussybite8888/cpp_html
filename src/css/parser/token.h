// CSS tokens (CSS Syntax 3 §4). Produced by css/parser/tokenizer.h; every view
// in a Token points into the owning TokenizedText (source or escape arena).
#pragma once

#include <cstdint>
#include <string_view>

#include "base/string.h"

namespace web::css {

enum class TokenType : uint8_t {
  Ident, Function, AtKeyword, Hash, String, BadString, Url, BadUrl, Delim, Number, Percentage, Dimension,
  UnicodeRange, Whitespace, CDO, CDC, Colon, Semicolon, Comma, LeftBracket, RightBracket, LeftParen, RightParen,
  LeftBrace, RightBrace, EndOfFile };
enum class HashType : uint8_t { Unrestricted, Id };
enum class NumericKind : uint8_t { Integer, Number };

struct Token {
  TokenType type = TokenType::EndOfFile;
  HashType hashType = HashType::Unrestricted;
  NumericKind numericKind = NumericKind::Integer;
  bool hasSign = false;          // explicit leading + or - (An+B and urange need it)
  char32_t delim = 0;            // Delim code point
  double number = 0;             // Number / Percentage / Dimension value
  uint32_t urangeStart = 0, urangeEnd = 0;
  StringView value;              // Ident, Function name (without "("), AtKeyword name, Hash, String, Url (escapes resolved)
  StringView unit;               // Dimension unit (escapes resolved, original case)
  uint32_t offset = 0, length = 0;  // code-unit range in TokenizedText::source()
  uint32_t blockEnd = 0;         // for Function/LeftParen/LeftBracket/LeftBrace: index of matching close (or EOF index)

  bool is(TokenType t) const { return type == t; }
  bool isDelim(char32_t c) const { return type == TokenType::Delim && delim == c; }
  bool opensBlock() const {
    return type == TokenType::Function || type == TokenType::LeftParen || type == TokenType::LeftBracket ||
           type == TokenType::LeftBrace;
  }
  bool isNumeric() const {
    return type == TokenType::Number || type == TokenType::Percentage || type == TokenType::Dimension;
  }
};

// ASCII case-insensitive comparison of `s` with a lowercase ASCII literal.
inline bool identEquals(StringView s, std::string_view lowerAscii) {
  if (s.size() != lowerAscii.size()) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    char16_t c = s[i];
    if (c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c + 32);
    if (c != static_cast<unsigned char>(lowerAscii[i])) return false;
  }
  return true;
}

// The closing token type that ends a block opened by `open` (EndOfFile if none).
constexpr TokenType closingTokenFor(TokenType open) {
  switch (open) {
    case TokenType::Function:
    case TokenType::LeftParen: return TokenType::RightParen;
    case TokenType::LeftBracket: return TokenType::RightBracket;
    case TokenType::LeftBrace: return TokenType::RightBrace;
    default: return TokenType::EndOfFile;
  }
}

}  // namespace web::css
