// InputStream, Token and Tokenizer (HTML §13.2.3-§13.2.5).
// Owner: html-parser (split verbatim from src/html/parser/parser_stub.cpp by w0-existing).
#include <algorithm>
#include "base/log.h"
#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "dom/range.h"
#include "html/serializer.h"

namespace web::html {

// --- InputStream --------------------------------------------------------------------------

void InputStream::append(StringView text) {
  buffer_.reserve(buffer_.size() + text.size());
  for (char16_t c : text) {
    if (c == '\r') {
      buffer_.push_back('\n');
      lastWasCR_ = true;
      continue;
    }
    if (c == '\n' && lastWasCR_) {
      lastWasCR_ = false;
      continue;
    }
    lastWasCR_ = false;
    buffer_.push_back(c);
  }
}

void InputStream::insertAtCurrentPosition(StringView text) {
  std::u16string normalized;
  for (char16_t c : text) normalized.push_back(c == '\r' ? '\n' : c);
  buffer_.insert(pos_, normalized);
}

char16_t InputStream::consume() {
  if (pos_ >= buffer_.size()) return 0;
  char16_t c = buffer_[pos_++];
  if (c == '\n') {
    ++line_;
    column_ = 1;
  } else {
    ++column_;
  }
  return c;
}

void InputStream::unconsume(size_t n) { pos_ = pos_ >= n ? pos_ - n : 0; }

bool InputStream::lookAheadIgnoringCase(const char* ascii) const {
  size_t n = std::strlen(ascii);
  if (pos_ + n > buffer_.size()) return false;
  for (size_t i = 0; i < n; ++i)
    if (toASCIILower(buffer_[pos_ + i]) != toASCIILower(static_cast<unsigned char>(ascii[i]))) return false;
  return true;
}

bool InputStream::lookAhead(const char* ascii) const {
  size_t n = std::strlen(ascii);
  if (pos_ + n > buffer_.size()) return false;
  for (size_t i = 0; i < n; ++i)
    if (buffer_[pos_ + i] != static_cast<unsigned char>(ascii[i])) return false;
  return true;
}

void InputStream::discardConsumed() {
  buffer_.erase(0, pos_);
  pos_ = 0;
}

// --- Token ----------------------------------------------------------------------------------

const String* Token::attribute(StringView name) const {
  for (const TokenAttribute& a : attributes)
    if (a.name == name) return &a.value;
  return nullptr;
}

// --- Tokenizer (subset) -------------------------------------------------------------------

#include "generated/html/entity_table.inc"

size_t Tokenizer::matchNamedEntity(StringView text, uint32_t& first, uint32_t& second) {
  // Longest prefix of `text` that is an entity name (binary search by prefix).
  size_t bestLen = 0;
  std::string candidate;
  for (size_t len = 1; len <= std::min(text.size(), kLongestEntityName); ++len) {
    char16_t c = text[len - 1];
    if (c >= 0x80) break;
    candidate.push_back(static_cast<char>(c));
    auto it = std::lower_bound(kEntities, kEntities + kEntityCount, candidate,
                               [](const EntityEntry& e, const std::string& s) { return std::string_view(e.name) < s; });
    if (it == kEntities + kEntityCount || std::string_view(it->name).substr(0, candidate.size()) != candidate) break;
    if (std::string_view(it->name) == candidate) {
      bestLen = len;
      first = it->first;
      second = it->second;
    }
  }
  return bestLen;
}

Tokenizer::Tokenizer(InputStream& input) : input_(input) {}

namespace {
void decodeEntities(StringView in, std::u16string& out, bool inAttribute) {
  for (size_t i = 0; i < in.size();) {
    if (in[i] != '&') {
      out.push_back(in[i++]);
      continue;
    }
    size_t j = i + 1;
    if (j < in.size() && in[j] == '#') {
      ++j;
      bool hex = j < in.size() && (in[j] == 'x' || in[j] == 'X');
      if (hex) ++j;
      uint32_t value = 0;
      size_t digits = 0;
      while (j < in.size() && (hex ? isASCIIHexDigit(in[j]) : isASCIIDigit(in[j]))) {
        value = value * (hex ? 16 : 10) + static_cast<uint32_t>(hexDigitValue(in[j]));
        if (value > 0x10FFFF) value = 0x110000;
        ++j;
        ++digits;
      }
      if (digits == 0) {
        out.push_back(in[i++]);
        continue;
      }
      if (j < in.size() && in[j] == ';') ++j;
      if (value == 0 || value > 0x10FFFF || isSurrogate(value)) value = 0xFFFD;
      else if (value >= 0x80 && value <= 0x9F) {
        static const uint16_t kC1[] = {0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D,
                                       0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
                                       0x0153, 0x9D, 0x017E, 0x0178};
        value = kC1[value - 0x80];
      }
      appendUtf16(out, value);
      i = j;
      continue;
    }
    uint32_t first = 0, second = 0;
    size_t len = Tokenizer::matchNamedEntity(in.substr(j), first, second);
    if (len == 0) {
      out.push_back(in[i++]);
      continue;
    }
    bool terminated = in[j + len - 1] == ';';
    if (!terminated && inAttribute && j + len < in.size() && (in[j + len] == '=' || isASCIIAlphanumeric(in[j + len]))) {
      out.push_back(in[i++]);  // legacy: leave as is
      continue;
    }
    appendUtf16(out, first);
    if (second) appendUtf16(out, second);
    i = j + len;
  }
}
}  // namespace

Token Tokenizer::next() {
  Token token;
  token.line = input_.line();
  token.column = input_.column();
  if (!input_.hasMore()) {
    token.type = input_.atEndOfFile() ? Token::Type::EndOfFile : Token::Type::NeedMoreInput;
    return token;
  }
  // RCDATA/RAWTEXT/script data/plaintext: everything up to the appropriate end tag.
  if (state_ == TokenizerState::RCDATA || state_ == TokenizerState::RAWTEXT || state_ == TokenizerState::ScriptData ||
      state_ == TokenizerState::PLAINTEXT) {
    std::u16string text;
    while (input_.hasMore()) {
      if (state_ != TokenizerState::PLAINTEXT && input_.peek() == '<' && input_.peek(1) == '/') {
        size_t k = 2;
        std::u16string name;
        while (isASCIIAlpha(input_.peek(k))) name.push_back(static_cast<char16_t>(toASCIILower(input_.peek(k++))));
        if (name == lastStartTag_.view() && (input_.peek(k) == '>' || isASCIIWhitespace(input_.peek(k)) || input_.peek(k) == '/')) break;
      }
      text.push_back(input_.consume());
    }
    if (!text.empty()) {
      token.type = Token::Type::Character;
      if (state_ == TokenizerState::RCDATA) {
        std::u16string decoded;
        decodeEntities(text, decoded, false);
        text = decoded;
      }
      token.characters = String(StringView(text));
      token.allWhitespace = std::all_of(text.begin(), text.end(), [](char16_t c) { return isASCIIWhitespace(c); });
      if (!input_.hasMore() && !input_.atEndOfFile() && state_ != TokenizerState::PLAINTEXT) {
        // Might be mid-end-tag; acceptable for the stub.
      }
      return token;
    }
    state_ = TokenizerState::Data;
  }
  char16_t c = input_.consume();
  if (c != '<') {
    std::u16string text;
    text.push_back(c);
    while (input_.hasMore() && input_.peek() != '<') text.push_back(input_.consume());
    std::u16string decoded;
    decodeEntities(text, decoded, false);
    token.type = Token::Type::Character;
    token.characters = String(StringView(decoded));
    token.allWhitespace = std::all_of(decoded.begin(), decoded.end(), [](char16_t ch) { return isASCIIWhitespace(ch); });
    return token;
  }
  // Markup.
  if (input_.lookAhead("!--")) {
    input_.consume();
    input_.consume();
    input_.consume();
    std::u16string data;
    while (input_.hasMore() && !input_.lookAhead("-->")) data.push_back(input_.consume());
    if (input_.lookAhead("-->")) {
      input_.consume();
      input_.consume();
      input_.consume();
    }
    token.type = Token::Type::Comment;
    token.name = String(StringView(data));
    return token;
  }
  if (input_.lookAheadIgnoringCase("!doctype")) {
    for (int i = 0; i < 8; ++i) input_.consume();
    std::u16string rest;
    while (input_.hasMore() && input_.peek() != '>') rest.push_back(input_.consume());
    if (input_.hasMore()) input_.consume();
    token.type = Token::Type::DOCTYPE;
    size_t i = 0;
    while (i < rest.size() && isASCIIWhitespace(rest[i])) ++i;
    size_t start = i;
    while (i < rest.size() && !isASCIIWhitespace(rest[i])) ++i;
    token.name = String(StringView(rest).substr(start, i - start)).toLowerASCII();
    // PUBLIC/SYSTEM identifiers.
    String tail = String(StringView(rest).substr(i));
    String lowerTail = tail.toLowerASCII();
    auto readQuoted = [&](size_t from, String& out) -> size_t {
      while (from < tail.length() && isASCIIWhitespace(tail[from])) ++from;
      if (from >= tail.length()) return from;
      char16_t q = tail[from];
      if (q != '"' && q != '\'') return from;
      size_t end = tail.find(q, from + 1);
      if (end == StringView::npos) end = tail.length();
      out = tail.substring(from + 1, end - from - 1);
      return end + 1;
    };
    if (size_t p = lowerTail.find(u"public"); p != StringView::npos) {
      token.publicIdMissing = false;
      size_t after = readQuoted(p + 6, token.publicId);
      if (after < tail.length()) {
        size_t q = after;
        while (q < tail.length() && isASCIIWhitespace(tail[q])) ++q;
        if (q < tail.length() && (tail[q] == '"' || tail[q] == '\'')) {
          token.systemIdMissing = false;
          readQuoted(q, token.systemId);
        }
      }
    } else if (size_t s = lowerTail.find(u"system"); s != StringView::npos) {
      token.systemIdMissing = false;
      readQuoted(s + 6, token.systemId);
    }
    return token;
  }
  if (input_.lookAhead("!") || input_.lookAhead("?")) {
    std::u16string data;
    while (input_.hasMore() && input_.peek() != '>') data.push_back(input_.consume());
    if (input_.hasMore()) input_.consume();
    token.type = Token::Type::Comment;
    token.name = String(StringView(data));
    return token;
  }
  bool endTag = false;
  if (input_.peek() == '/') {
    input_.consume();
    endTag = true;
  }
  if (!isASCIIAlpha(input_.peek())) {
    if (endTag) {
      // Bogus comment or "</>" (ignored).
      std::u16string data;
      while (input_.hasMore() && input_.peek() != '>') data.push_back(input_.consume());
      if (input_.hasMore()) input_.consume();
      if (data.empty()) return next();
      token.type = Token::Type::Comment;
      token.name = String(StringView(data));
      return token;
    }
    token.type = Token::Type::Character;
    token.characters = String("<");
    return token;
  }
  std::u16string name;
  while (input_.hasMore() && !isASCIIWhitespace(input_.peek()) && input_.peek() != '>' && input_.peek() != '/')
    name.push_back(static_cast<char16_t>(toASCIILower(input_.consume())));
  token.type = endTag ? Token::Type::EndTag : Token::Type::StartTag;
  token.name = String(StringView(name));
  // Attributes.
  while (input_.hasMore()) {
    while (input_.hasMore() && isASCIIWhitespace(input_.peek())) input_.consume();
    if (!input_.hasMore()) break;
    if (input_.peek() == '>') {
      input_.consume();
      break;
    }
    if (input_.peek() == '/') {
      input_.consume();
      if (input_.peek() == '>') {
        input_.consume();
        token.selfClosing = true;
        break;
      }
      continue;
    }
    std::u16string attrName, attrValue;
    while (input_.hasMore() && !isASCIIWhitespace(input_.peek()) && input_.peek() != '=' && input_.peek() != '>' && input_.peek() != '/')
      attrName.push_back(static_cast<char16_t>(toASCIILower(input_.consume())));
    while (input_.hasMore() && isASCIIWhitespace(input_.peek())) input_.consume();
    if (input_.peek() == '=') {
      input_.consume();
      while (input_.hasMore() && isASCIIWhitespace(input_.peek())) input_.consume();
      char16_t quote = input_.peek();
      if (quote == '"' || quote == '\'') {
        input_.consume();
        while (input_.hasMore() && input_.peek() != quote) attrValue.push_back(input_.consume());
        if (input_.hasMore()) input_.consume();
      } else {
        while (input_.hasMore() && !isASCIIWhitespace(input_.peek()) && input_.peek() != '>') attrValue.push_back(input_.consume());
      }
    }
    if (attrName.empty()) continue;
    bool duplicate = false;
    for (const TokenAttribute& a : token.attributes)
      if (a.name == StringView(attrName)) duplicate = true;
    if (!duplicate) {
      std::u16string decoded;
      decodeEntities(attrValue, decoded, true);
      token.attributes.push_back({String(StringView(attrName)), String(StringView(decoded))});
    }
  }
  return token;
}

}  // namespace web::html
