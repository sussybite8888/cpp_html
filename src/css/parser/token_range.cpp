// TokenRange cursor (CSS Syntax 3 §5.4 component values) and token-sequence
// serialization (CSS Syntax 3 §9).
#include "css/parser/token_range.h"

#include <cmath>

#include "base/string_utils.h"
#include "base/utf.h"
#include "css/om/serialize.h"

namespace web::css {

namespace {
const Token& eofToken() {
  static const Token t;
  return t;
}
}  // namespace

const Token& TokenRange::peek(size_t n) const {
  if (begin_ + n < end_) return begin_[n];
  return eofToken();
}

const Token& TokenRange::consume() {
  if (atEnd()) return eofToken();
  return *begin_++;
}

const Token& TokenRange::consumeIncludingWhitespace() {
  const Token& t = consume();
  consumeWhitespace();
  return t;
}

void TokenRange::consumeWhitespace() {
  while (begin_ < end_ && begin_->type == TokenType::Whitespace) ++begin_;
}

TokenRange TokenRange::blockContents(const Token& open) const {
  const Token* close = base_ + open.blockEnd;
  if (close > end_ || close <= &open) close = end_;
  return TokenRange(base_, &open + 1, close);
}

TokenRange TokenRange::consumeBlock() {
  if (atEnd() || !begin_->opensBlock()) return TokenRange(base_, begin_, begin_);
  const Token& open = *begin_;
  TokenRange inside = blockContents(open);
  begin_ = inside.end_ < end_ ? inside.end_ + 1 : end_;
  return inside;
}

TokenRange TokenRange::consumeComponentValue() {
  const Token* start = begin_;
  if (atEnd()) return TokenRange(base_, start, start);
  if (begin_->opensBlock()) {
    consumeBlock();
  } else {
    ++begin_;
  }
  return TokenRange(base_, start, begin_);
}

TokenRange TokenRange::trimmed() const {
  TokenRange r = *this;
  r.consumeWhitespace();
  while (r.end_ > r.begin_ && (r.end_ - 1)->type == TokenType::Whitespace) --r.end_;
  return r;
}

namespace {

bool isNameCodePoint(char32_t c) {
  return isASCIIAlphanumeric(c) || c == '-' || c == '_' || c >= 0x80;
}

// Hash values and dimension units: escape anything that is not a name code
// point (an unrestricted hash may start with a digit).
void serializeName(StringView s, StringBuilder& out) {
  size_t i = 0;
  while (i < s.size()) {
    CodePoint c = decodeUtf16(s, i);
    if (c == 0) {
      out.append(char16_t(0xFFFD));
    } else if (isNameCodePoint(c)) {
      out.appendCodePoint(c);
    } else if (c < 0x20 || c == 0x7F) {
      appendEscapedCodePoint(c, out);
    } else {
      out.append(u'\\');
      out.appendCodePoint(c);
    }
  }
}

void appendNumber(const Token& t, StringBuilder& out) {
  double v = t.number;
  if (t.hasSign && v >= 0 && !std::signbit(v)) out.append(u'+');
  if (t.numericKind == NumericKind::Integer && std::fabs(v) < 9007199254740992.0) {
    if (v == 0 && std::signbit(v)) out.append(u'-');   // "-0" keeps its sign as written
    out.appendNumber(static_cast<int64_t>(v));
  } else {
    out.appendLatin1(ecmaScriptNumberToString(v));
  }
}

}  // namespace

void serializeToken(const Token& t, StringBuilder& out) {
  switch (t.type) {
    case TokenType::Ident: serializeIdentifier(t.value, out); break;
    case TokenType::Function:
      serializeIdentifier(t.value, out);
      out.append(u'(');
      break;
    case TokenType::AtKeyword:
      out.append(u'@');
      serializeIdentifier(t.value, out);
      break;
    case TokenType::Hash:
      out.append(u'#');
      if (t.hashType == HashType::Id) {
        serializeIdentifier(t.value, out);
      } else {
        serializeName(t.value, out);
      }
      break;
    case TokenType::String: serializeString(t.value, out); break;
    case TokenType::BadString: out.append("\"\n"); break;
    case TokenType::Url: {
      // CSS Syntax §4.3.6: only whitespace, quotes, parens, backslash and non-printables need escaping.
      out.append("url(");
      size_t i = 0;
      while (i < t.value.size()) {
        CodePoint c = decodeUtf16(t.value, i);
        if (c <= 0x20 || c == 0x7F || (c >= 0x0E && c <= 0x1F)) {
          appendEscapedCodePoint(c, out);
        } else {
          if (c == '"' || c == '\'' || c == '(' || c == ')' || c == '\\') out.append(u'\\');
          out.appendCodePoint(c);
        }
      }
      out.append(u')');
      break;
    }
    case TokenType::BadUrl: out.append("url(\\)"); break;
    case TokenType::Delim: out.appendCodePoint(t.delim); break;
    case TokenType::Number: appendNumber(t, out); break;
    case TokenType::Percentage:
      appendNumber(t, out);
      out.append(u'%');
      break;
    case TokenType::Dimension: {
      appendNumber(t, out);
      // A unit such as "e3" would re-tokenize as an exponent.
      StringView u = t.unit;
      if (!u.empty() && (u[0] == 'e' || u[0] == 'E') && u.size() > 1 &&
          (isASCIIDigit(u[1]) || ((u[1] == '+' || u[1] == '-') && u.size() > 2 && isASCIIDigit(u[2])))) {
        appendEscapedCodePoint(u[0], out);
        serializeName(u.substr(1), out);
      } else {
        serializeIdentifier(u, out);
      }
      break;
    }
    case TokenType::UnicodeRange:
      out.append("U+");
      out.appendLatin1(toHex(t.urangeStart, 1, false));
      if (t.urangeEnd != t.urangeStart) {
        out.append(u'-');
        out.appendLatin1(toHex(t.urangeEnd, 1, false));
      }
      break;
    case TokenType::Whitespace: out.append(u' '); break;
    case TokenType::CDO: out.append("<!--"); break;
    case TokenType::CDC: out.append("-->"); break;
    case TokenType::Colon: out.append(u':'); break;
    case TokenType::Semicolon: out.append(u';'); break;
    case TokenType::Comma: out.append(u','); break;
    case TokenType::LeftBracket: out.append(u'['); break;
    case TokenType::RightBracket: out.append(u']'); break;
    case TokenType::LeftParen: out.append(u'('); break;
    case TokenType::RightParen: out.append(u')'); break;
    case TokenType::LeftBrace: out.append(u'{'); break;
    case TokenType::RightBrace: out.append(u'}'); break;
    case TokenType::EndOfFile: break;
  }
}

namespace {

// CSS Syntax 3 §9: pairs of adjacent tokens that need a comment between them.
bool needsComment(const Token& a, const Token& b) {
  auto bIs = [&](std::initializer_list<TokenType> types) {
    for (TokenType t : types)
      if (b.type == t) return true;
    return false;
  };
  const bool bIdentLike = bIs({TokenType::Ident, TokenType::Function, TokenType::Url, TokenType::BadUrl});
  const bool bNumeric = bIs({TokenType::Number, TokenType::Percentage, TokenType::Dimension});
  switch (a.type) {
    case TokenType::Ident:
      return bIdentLike || bNumeric || b.isDelim('-') || b.type == TokenType::CDC || b.type == TokenType::LeftParen;
    case TokenType::AtKeyword:
    case TokenType::Hash:
    case TokenType::Dimension:
      return bIdentLike || bNumeric || b.isDelim('-') || b.type == TokenType::CDC;
    case TokenType::Number:
      return bIdentLike || bNumeric || b.isDelim('%') || b.isDelim('-');
    case TokenType::Delim:
      switch (a.delim) {
        case '#':
        case '-': return bIdentLike || bNumeric || b.isDelim('-');
        case '@': return bIdentLike || b.isDelim('-');
        case '.':
        case '+': return bNumeric;
        case '/': return b.isDelim('*');
        default: return false;
      }
    default: return false;
  }
}

}  // namespace

String TokenRange::serialize() const {
  StringBuilder out;
  for (const Token* t = begin_; t < end_; ++t) {
    if (t > begin_ && needsComment(t[-1], *t)) out.append("/**/");
    serializeToken(*t, out);
  }
  return out.releaseString();
}

}  // namespace web::css
