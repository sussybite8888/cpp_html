// CSS Syntax 3 §3.3 (preprocessing), §4 (tokenization), §3.2 (input byte stream).
#include "css/parser/tokenizer.h"

#include <cstdlib>
#include <string>
#include <unordered_map>

#include "base/string_utils.h"
#include "base/utf.h"
#include "encoding/encoding.h"

namespace web::css {

// §3.3 Preprocessing the input stream.
String preprocessInput(StringView raw) {
  StringBuilder b;
  b.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); ++i) {
    char16_t c = raw[i];
    if (c == '\r') {
      b.append(u'\n');
      if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;
    } else if (c == '\f') {
      b.append(u'\n');
    } else if (c == 0) {
      b.append(char16_t(0xFFFD));
    } else if (isLeadSurrogate(c) && i + 1 < raw.size() && isTrailSurrogate(raw[i + 1])) {
      b.append(c);
      b.append(raw[++i]);
    } else if (isSurrogate(c)) {
      b.append(char16_t(0xFFFD));
    } else {
      b.append(c);
    }
  }
  return b.releaseString();
}

namespace {

constexpr bool isNameStart(char32_t c) { return isASCIIAlpha(c) || c == '_' || c >= 0x80; }  // Blink: any non-ASCII
constexpr bool isNameChar(char32_t c) { return isNameStart(c) || isASCIIDigit(c) || c == '-'; }
constexpr bool isWhitespace(char32_t c) { return c == ' ' || c == '\t' || c == '\n'; }
constexpr bool isNonPrintable(char32_t c) { return c <= 8 || c == 0x0B || (c >= 0x0E && c <= 0x1F) || c == 0x7F; }

}  // namespace

class Tokenizer {
 public:
  Tokenizer(TokenizedText& out, bool unicodeRanges) : out_(out), s_(out.source_.view()), urange_(unicodeRanges) {}

  void run() {
    while (true) {
      Token t;
      size_t start = consumeComments();
      t.offset = static_cast<uint32_t>(start);
      consumeToken(t);
      t.length = static_cast<uint32_t>(pos_ - start);
      out_.tokens_.push_back(t);
      if (t.type == TokenType::EndOfFile) break;
    }
    matchBlocks();
  }

 private:
  // The code unit `n` ahead of the cursor; 0 means EOF (preprocessing removed U+0000).
  char32_t peek(size_t n = 0) const { return pos_ + n < s_.size() ? s_[pos_ + n] : 0; }
  bool validEscapeAt(size_t n) const { return peek(n) == '\\' && peek(n + 1) != '\n'; }
  // §4.3.9 / §4.3.8 / §4.3.10 checks on the next three code points starting at offset n.
  bool startsIdentAt(size_t n) const {
    char32_t c = peek(n);
    if (c == '-') return isNameStart(peek(n + 1)) || peek(n + 1) == '-' || validEscapeAt(n + 1);
    if (isNameStart(c)) return true;
    return validEscapeAt(n);
  }
  bool startsNumberAt(size_t n) const {
    char32_t c = peek(n);
    if (c == '+' || c == '-') c = peek(++n);
    if (isASCIIDigit(c)) return true;
    return c == '.' && isASCIIDigit(peek(n + 1));
  }

  // §4.3.2 Consume comments. Returns the offset where the next token starts.
  size_t consumeComments() {
    while (peek() == '/' && peek(1) == '*') {
      size_t end = s_.find(u"*/", pos_ + 2);
      pos_ = end == StringView::npos ? s_.size() : end + 2;
    }
    return pos_;
  }

  // Value accumulation: views into the source unless an escape forced a copy.
  void beginValue() { buf_.clear(); valueStart_ = pos_; escaped_ = false; }
  void appendRaw(char16_t c) { buf_.push_back(c); }
  StringView finishValue(size_t rawEnd) {
    if (!escaped_) return s_.substr(valueStart_, rawEnd - valueStart_);
    out_.arena_.push_back(buf_);
    return out_.arena_.back();
  }

  // §4.3.7 Consume an escaped code point (the backslash is already consumed).
  void consumeEscape() {
    escaped_ = true;
    char32_t c = peek();
    if (c == 0) { appendUtf16(buf_, 0xFFFD); return; }
    if (isASCIIHexDigit(c)) {
      uint32_t v = 0;
      for (int i = 0; i < 6 && isASCIIHexDigit(peek()); ++i) v = v * 16 + hexDigitValue(s_[pos_++]);
      if (isWhitespace(peek())) ++pos_;
      if (v == 0 || isSurrogate(v) || v > kMaxCodePoint) v = 0xFFFD;
      appendUtf16(buf_, v);
      return;
    }
    size_t i = pos_;
    appendUtf16(buf_, decodeUtf16(s_, i));
    pos_ = i;
  }

  // §4.3.11 Consume an ident sequence, appending to buf_.
  void consumeIdentSequence() {
    while (true) {
      char32_t c = peek();
      if (isNameChar(c)) {
        appendRaw(s_[pos_++]);
      } else if (validEscapeAt(0)) {
        ++pos_;
        consumeEscape();
      } else {
        return;
      }
    }
  }

  void consumeToken(Token& t) {
    char32_t c = peek();
    if (c == 0) { t.type = TokenType::EndOfFile; return; }
    if (isWhitespace(c)) {
      while (isWhitespace(peek())) ++pos_;
      t.type = TokenType::Whitespace;
      return;
    }
    switch (c) {
      case '"': case '\'': ++pos_; consumeString(t, c); return;
      case '#':
        if (isNameChar(peek(1)) || validEscapeAt(1)) {
          ++pos_;
          t.type = TokenType::Hash;
          t.hashType = startsIdentAt(0) ? HashType::Id : HashType::Unrestricted;
          beginValue();
          consumeIdentSequence();
          t.value = finishValue(pos_);
          return;
        }
        break;
      case '(': ++pos_; t.type = TokenType::LeftParen; return;
      case ')': ++pos_; t.type = TokenType::RightParen; return;
      case '[': ++pos_; t.type = TokenType::LeftBracket; return;
      case ']': ++pos_; t.type = TokenType::RightBracket; return;
      case '{': ++pos_; t.type = TokenType::LeftBrace; return;
      case '}': ++pos_; t.type = TokenType::RightBrace; return;
      case ',': ++pos_; t.type = TokenType::Comma; return;
      case ':': ++pos_; t.type = TokenType::Colon; return;
      case ';': ++pos_; t.type = TokenType::Semicolon; return;
      case '+': case '.':
        if (startsNumberAt(0)) { consumeNumeric(t); return; }
        break;
      case '-':
        if (startsNumberAt(0)) { consumeNumeric(t); return; }
        if (peek(1) == '-' && peek(2) == '>') { pos_ += 3; t.type = TokenType::CDC; return; }
        if (startsIdentAt(0)) { consumeIdentLike(t); return; }
        break;
      case '<':
        if (peek(1) == '!' && peek(2) == '-' && peek(3) == '-') { pos_ += 4; t.type = TokenType::CDO; return; }
        break;
      case '@':
        if (startsIdentAt(1)) {
          ++pos_;
          t.type = TokenType::AtKeyword;
          beginValue();
          consumeIdentSequence();
          t.value = finishValue(pos_);
          return;
        }
        break;
      case '\\':
        if (validEscapeAt(0)) { consumeIdentLike(t); return; }
        break;  // parse error: a delim
      default:
        if (isASCIIDigit(c)) { consumeNumeric(t); return; }
        // Unicode-range tokens (the 2014 tokenizer; Blink enables them only for the unicode-range descriptor).
        if (urange_ && (c == 'u' || c == 'U') && peek(1) == '+' && (isASCIIHexDigit(peek(2)) || peek(2) == '?')) {
          pos_ += 2;
          consumeUnicodeRange(t);
          return;
        }
        if (isNameStart(c)) { consumeIdentLike(t); return; }
    }
    // Anything else: a delim token holding one code point.
    size_t i = pos_;
    t.type = TokenType::Delim;
    t.delim = decodeUtf16(s_, i);
    pos_ = i;
  }

  // §4.3.5 Consume a string token.
  void consumeString(Token& t, char32_t ending) {
    t.type = TokenType::String;
    beginValue();
    while (true) {
      char32_t c = peek();
      if (c == ending) { t.value = finishValue(pos_); ++pos_; return; }
      if (c == 0) { t.value = finishValue(pos_); return; }  // parse error: EOF in string
      if (c == '\n') { t.type = TokenType::BadString; return; }  // parse error; newline not consumed
      if (c == '\\') {
        ++pos_;
        if (peek() == 0) { escaped_ = true; continue; }
        if (peek() == '\n') { ++pos_; escaped_ = true; continue; }
        consumeEscape();
        continue;
      }
      appendRaw(s_[pos_++]);
    }
  }

  // §4.3.12 Consume a number (sets number, numericKind, hasSign).
  void consumeNumber(Token& t) {
    size_t start = pos_;
    bool isNumber = false;
    if (peek() == '+' || peek() == '-') { t.hasSign = true; ++pos_; }
    while (isASCIIDigit(peek())) ++pos_;
    if (peek() == '.' && isASCIIDigit(peek(1))) {
      isNumber = true;
      pos_ += 1;
      while (isASCIIDigit(peek())) ++pos_;
    }
    if ((peek() == 'e' || peek() == 'E') &&
        (isASCIIDigit(peek(1)) || ((peek(1) == '+' || peek(1) == '-') && isASCIIDigit(peek(2))))) {
      isNumber = true;
      pos_ += 2;
      while (isASCIIDigit(peek())) ++pos_;
    }
    std::string repr;
    repr.reserve(pos_ - start);
    for (size_t i = start; i < pos_; ++i) repr.push_back(static_cast<char>(s_[i]));
    t.number = std::strtod(repr.c_str(), nullptr);  // §4.3.13 (strtod gives the correctly rounded value)
    t.numericKind = isNumber ? NumericKind::Number : NumericKind::Integer;
  }

  // §4.3.3 Consume a numeric token.
  void consumeNumeric(Token& t) {
    consumeNumber(t);
    if (startsIdentAt(0)) {
      t.type = TokenType::Dimension;
      beginValue();
      consumeIdentSequence();
      t.unit = finishValue(pos_);
    } else if (peek() == '%') {
      ++pos_;
      t.type = TokenType::Percentage;
    } else {
      t.type = TokenType::Number;
    }
  }

  // §4.3.4 Consume an ident-like token.
  void consumeIdentLike(Token& t) {
    beginValue();
    consumeIdentSequence();
    t.value = finishValue(pos_);
    if (peek() == '(') {
      ++pos_;
      t.type = TokenType::Function;
      if (equalIgnoringASCIICase(t.value, u"url")) {
        while (isWhitespace(peek()) && isWhitespace(peek(1))) ++pos_;
        char32_t c = isWhitespace(peek()) ? peek(1) : peek();
        if (c != '"' && c != '\'') consumeUrl(t);
      }
      return;
    }
    t.type = TokenType::Ident;
  }

  // §4.3.6 Consume a url token.
  void consumeUrl(Token& t) {
    t.type = TokenType::Url;
    while (isWhitespace(peek())) ++pos_;
    beginValue();
    while (true) {
      char32_t c = peek();
      if (c == ')') { t.value = finishValue(pos_); ++pos_; return; }
      if (c == 0) { t.value = finishValue(pos_); return; }  // parse error: EOF in url
      if (isWhitespace(c)) {
        size_t end = pos_;
        while (isWhitespace(peek())) ++pos_;
        if (peek() == ')' || peek() == 0) {
          t.value = finishValue(end);
          if (peek() == ')') ++pos_;
          return;
        }
        consumeBadUrlRemnants(t);
        return;
      }
      if (c == '"' || c == '\'' || c == '(' || isNonPrintable(c)) { consumeBadUrlRemnants(t); return; }
      if (c == '\\') {
        if (!validEscapeAt(0)) { consumeBadUrlRemnants(t); return; }
        ++pos_;
        consumeEscape();
        continue;
      }
      appendRaw(s_[pos_++]);
    }
  }

  // §4.3.14 Consume the remnants of a bad url.
  void consumeBadUrlRemnants(Token& t) {
    t.type = TokenType::BadUrl;
    t.value = StringView();
    while (true) {
      char32_t c = peek();
      if (c == 0) return;
      if (c == ')') { ++pos_; return; }
      if (validEscapeAt(0)) { pos_ += 2; continue; }  // skips the escaped code unit (an escape never ends the url)
      ++pos_;
    }
  }

  // CSS Syntax 3 (2014) §4.3.7 Consume a unicode-range token (after "U+").
  void consumeUnicodeRange(Token& t) {
    t.type = TokenType::UnicodeRange;
    uint32_t start = 0, end = 0;
    int digits = 0;
    while (digits < 6 && isASCIIHexDigit(peek())) { start = start * 16 + hexDigitValue(s_[pos_++]); ++digits; }
    end = start;
    bool question = false;
    while (digits < 6 && peek() == '?') { start *= 16; end = end * 16 + 15; ++digits; ++pos_; question = true; }
    if (!question && peek() == '-' && isASCIIHexDigit(peek(1))) {
      ++pos_;
      end = 0;
      for (int i = 0; i < 6 && isASCIIHexDigit(peek()); ++i) end = end * 16 + hexDigitValue(s_[pos_++]);
    }
    t.urangeStart = start;
    t.urangeEnd = end;
  }

  // Pairs every block-opening token with its matching close (CSS Syntax 3 §5.4.8: a closing token of another
  // type inside a block is an ordinary component value). Unclosed blocks end at the EOF token.
  void matchBlocks() {
    std::vector<uint32_t> stack;
    auto& tokens = out_.tokens_;
    for (uint32_t i = 0; i < tokens.size(); ++i) {
      Token& t = tokens[i];
      if (t.opensBlock()) {
        stack.push_back(i);
      } else if (!stack.empty() && t.type == closingTokenFor(tokens[stack.back()].type)) {
        tokens[stack.back()].blockEnd = i;
        stack.pop_back();
      }
    }
    uint32_t eof = static_cast<uint32_t>(tokens.size() - 1);
    for (uint32_t i : stack) tokens[i].blockEnd = eof;
  }

  TokenizedText& out_;
  StringView s_;
  bool urange_;
  size_t pos_ = 0;
  std::u16string buf_;
  size_t valueStart_ = 0;
  bool escaped_ = false;
};

namespace {
std::unordered_map<const Token*, const TokenizedText*>& liveTexts() {
  static auto* map = new std::unordered_map<const Token*, const TokenizedText*>();
  return *map;
}
}  // namespace

TokenizedText::~TokenizedText() { liveTexts().erase(tokens_.data()); }

RefPtr<const TokenizedText> TokenizedText::owning(const TokenRange& range) {
  auto it = liveTexts().find(range.base());
  return it == liveTexts().end() ? nullptr : RefPtr<const TokenizedText>(it->second);
}

RefPtr<const TokenizedText> TokenizedText::tokenize(StringView raw) { return tokenize(raw, TokenizerOptions{}); }

RefPtr<const TokenizedText> TokenizedText::tokenize(StringView raw, TokenizerOptions options) {
  RefPtr<TokenizedText> text = adoptRef(new TokenizedText());
  text->source_ = preprocessInput(raw);
  text->tokens_.reserve(text->source_.length() / 3 + 2);
  Tokenizer(*text, options.unicodeRanges).run();
  liveTexts()[text->tokens_.data()] = text.get();
  return text;
}

TokenRange TokenizedText::range() const {
  return TokenRange(tokens_.data(), tokens_.data(), tokens_.data() + tokens_.size() - 1);
}

StringView TokenizedText::sourceText(const Token& first, const Token& last) const {
  if (last.offset + last.length < first.offset) return StringView();
  return source_.view().substr(first.offset, last.offset + last.length - first.offset);
}

// CSS Syntax 3 §3.2 Determine the fallback encoding, then decode.
String decodeStylesheet(ByteSpan bytes, std::string_view protocolEncoding, std::string_view environmentEncoding,
                        std::string* usedEncodingName) {
  size_t bomLength = 0;
  std::optional<encoding::EncodingId> enc = encoding::sniffBOM(bytes, &bomLength);
  if (!enc && !protocolEncoding.empty()) enc = encoding::encodingForLabel(protocolEncoding);
  if (!enc) {
    // `@charset "<label>";` as an exact byte pattern at the very start (at most 1024 bytes scanned).
    static constexpr std::string_view kPrefix = "@charset \"";
    if (bytes.size() > kPrefix.size() &&
        std::string_view(reinterpret_cast<const char*>(bytes.data()), kPrefix.size()) == kPrefix) {
      for (size_t i = kPrefix.size(); i + 1 < bytes.size() && i < 1024; ++i) {
        if (bytes[i] == '"') {
          if (bytes[i + 1] != ';') break;
          std::string_view label(reinterpret_cast<const char*>(bytes.data()) + kPrefix.size(), i - kPrefix.size());
          enc = encoding::encodingForLabel(label);
          // UTF-16 labels found this way mean UTF-8 (the bytes cannot be UTF-16 if they matched ASCII).
          if (enc && (*enc == encoding::EncodingId::Utf16le || *enc == encoding::EncodingId::Utf16be))
            enc = encoding::EncodingId::Utf8;
          break;
        }
      }
    }
  }
  if (!enc && !environmentEncoding.empty()) enc = encoding::encodingForLabel(environmentEncoding);
  encoding::EncodingId id = enc.value_or(encoding::EncodingId::Utf8);
  if (usedEncodingName) *usedEncodingName = encoding::encodingName(id);
  return encoding::decode(bytes, id);
}

}  // namespace web::css
