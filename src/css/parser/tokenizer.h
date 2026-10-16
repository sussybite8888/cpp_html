// CSS Syntax 3 §3.3 (preprocessing) and §4 (tokenization).
#pragma once

#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "base/bytes.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/token.h"
#include "css/parser/token_range.h"

namespace web::css {

// §3.3: CRLF/CR/FF -> LF, U+0000 and lone surrogates -> U+FFFD.
String preprocessInput(StringView raw);

// §3.2: decodes stylesheet bytes (BOM, then the protocol encoding label, then an `@charset "x";` byte prefix,
// then the environment (referring document) encoding, else UTF-8). Labels may be empty.
String decodeStylesheet(ByteSpan bytes, std::string_view protocolEncoding = {},
                        std::string_view environmentEncoding = {}, std::string* usedEncodingName = nullptr);

struct TokenizerOptions {
  // Produce <unicode-range> tokens (the 2014 tokenizer). Blink enables them only while parsing the
  // unicode-range descriptor; the css-parsing-tests corpus expects them everywhere.
  bool unicodeRanges = false;
};

// Owns the preprocessed source, the token vector (always terminated by one
// EndOfFile token) and the arena for escape-resolved token values. Anything
// that keeps tokens alive (unparsed values, custom properties) holds a RefPtr.
class TokenizedText final : public RefCounted<TokenizedText> {
 public:
  static RefPtr<const TokenizedText> tokenize(StringView raw);   // preprocess + tokenize all + match blocks
  static RefPtr<const TokenizedText> tokenize(StringView raw, TokenizerOptions);
  const String& source() const { return source_; }
  const std::vector<Token>& tokens() const { return tokens_; }   // always ends with one EndOfFile token
  TokenRange range() const;                                       // all tokens except the final EOF
  StringView sourceText(const Token& first, const Token& last) const;  // original text spanning tokens
  StringView sourceText(const Token& t) const { return sourceText(t, t); }
  // The live TokenizedText whose token vector `range` points into (null for other storage), so values
  // that keep a token span (CSSUnparsedValue) can keep their tokens alive. Main thread only.
  static RefPtr<const TokenizedText> owning(const TokenRange& range);
  ~TokenizedText() override;

 private:
  friend class Tokenizer;
  TokenizedText() = default;
  String source_;
  std::vector<Token> tokens_;
  std::deque<std::u16string> arena_;
};

}  // namespace web::css
