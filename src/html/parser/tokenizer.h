// HTML tokenizer (HTML §13.2.5), a pull-based state machine over UTF-16
// input with the full set of 80 states, character reference handling with
// the generated named-entity table, parse error reporting, and the
// tree-builder feedback hooks (RCDATA/RAWTEXT/script data/PLAINTEXT states,
// "adjusted current node" for foreign content, last start tag name).
//
// Input: InputStream holds decoded code units and supports insertion at the
// current position (document.write) and "pause on EOF" for streaming (the
// tokenizer returns Token::Type::NeedMoreInput when the buffer ends in the
// middle of a token and more input may arrive). Preprocessing (CR/CRLF ->
// LF, U+0000 handling, surrogate/control/noncharacter parse errors) happens
// in the stream.
//
// Conformance: tests/data/html5lib-tests/tokenizer via html5lib_runner.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "base/string.h"

namespace web::html {

enum class TokenizerState : uint8_t {
  Data, RCDATA, RAWTEXT, ScriptData, PLAINTEXT, TagOpen, EndTagOpen, TagName, RCDATALessThanSign, RCDATAEndTagOpen,
  RCDATAEndTagName, RAWTEXTLessThanSign, RAWTEXTEndTagOpen, RAWTEXTEndTagName, ScriptDataLessThanSign, ScriptDataEndTagOpen,
  ScriptDataEndTagName, ScriptDataEscapeStart, ScriptDataEscapeStartDash, ScriptDataEscaped, ScriptDataEscapedDash,
  ScriptDataEscapedDashDash, ScriptDataEscapedLessThanSign, ScriptDataEscapedEndTagOpen, ScriptDataEscapedEndTagName,
  ScriptDataDoubleEscapeStart, ScriptDataDoubleEscaped, ScriptDataDoubleEscapedDash, ScriptDataDoubleEscapedDashDash,
  ScriptDataDoubleEscapedLessThanSign, ScriptDataDoubleEscapeEnd, BeforeAttributeName, AttributeName, AfterAttributeName,
  BeforeAttributeValue, AttributeValueDoubleQuoted, AttributeValueSingleQuoted, AttributeValueUnquoted,
  AfterAttributeValueQuoted, SelfClosingStartTag, BogusComment, MarkupDeclarationOpen, CommentStart, CommentStartDash, Comment,
  CommentLessThanSign, CommentLessThanSignBang, CommentLessThanSignBangDash, CommentLessThanSignBangDashDash, CommentEndDash,
  CommentEnd, CommentEndBang, DOCTYPE, BeforeDOCTYPEName, DOCTYPEName, AfterDOCTYPEName, AfterDOCTYPEPublicKeyword,
  BeforeDOCTYPEPublicIdentifier, DOCTYPEPublicIdentifierDoubleQuoted, DOCTYPEPublicIdentifierSingleQuoted,
  AfterDOCTYPEPublicIdentifier, BetweenDOCTYPEPublicAndSystemIdentifiers, AfterDOCTYPESystemKeyword,
  BeforeDOCTYPESystemIdentifier, DOCTYPESystemIdentifierDoubleQuoted, DOCTYPESystemIdentifierSingleQuoted,
  AfterDOCTYPESystemIdentifier, BogusDOCTYPE, CDATASection, CDATASectionBracket, CDATASectionEnd, CharacterReference,
  NamedCharacterReference, AmbiguousAmpersand, NumericCharacterReference, HexadecimalCharacterReferenceStart,
  DecimalCharacterReferenceStart, HexadecimalCharacterReference, DecimalCharacterReference, NumericCharacterReferenceEnd
};

struct TokenAttribute {
  String name;
  String value;
};

struct Token {
  enum class Type : uint8_t { DOCTYPE, StartTag, EndTag, Comment, Character, EndOfFile, NeedMoreInput };
  Type type = Type::Character;
  // DOCTYPE
  String name;  // also tag name (lowercased) and comment data
  String publicId, systemId;
  bool publicIdMissing = true, systemIdMissing = true;
  bool forceQuirks = false;
  // Tags
  std::vector<TokenAttribute> attributes;
  bool selfClosing = false;
  bool selfClosingAcknowledged = false;
  // Characters: a run of characters (coalesced); whitespace-only runs are
  // flagged so the tree builder can split them cheaply.
  String characters;
  bool allWhitespace = false;
  bool hasNull = false;
  // Source position of the token start (1-based) for error reporting/devtools.
  int line = 0, column = 0;

  const String* attribute(StringView name) const;
};

struct ParseError {
  std::string code;  // html5lib / spec error code, e.g. "eof-in-tag"
  int line, column;
};

// Decoded-character buffer with the preprocessing rules of §13.2.3.
class InputStream {
 public:
  void append(StringView text);          // network / document.write at end
  void insertAtCurrentPosition(StringView text);  // document.write while parsing
  void markEndOfFile() { eof_ = true; }
  bool atEndOfFile() const { return eof_; }
  bool hasMore() const { return pos_ < buffer_.size(); }
  size_t position() const { return pos_; }
  int line() const { return line_; }
  int column() const { return column_; }
  // Internal cursor access for the tokenizer.
  char16_t peek(size_t ahead = 0) const { return pos_ + ahead < buffer_.size() ? buffer_[pos_ + ahead] : 0; }
  size_t remaining() const { return buffer_.size() - pos_; }
  StringView view(size_t from, size_t to) const { return StringView(buffer_).substr(from, to - from); }
  char16_t consume();
  void unconsume(size_t n = 1);
  void seek(size_t pos) { pos_ = pos; }
  bool lookAheadIgnoringCase(const char* ascii) const;
  bool lookAhead(const char* ascii) const;
  void discardConsumed();  // drops buffer_[0..pos_) to bound memory

 private:
  std::u16string buffer_;
  size_t pos_ = 0;
  int line_ = 1, column_ = 1;
  bool eof_ = false;
  bool lastWasCR_ = false;
};

class Tokenizer {
 public:
  explicit Tokenizer(InputStream& input);
  // Produces the next token. Returns Type::NeedMoreInput if the input is
  // exhausted without EOF; Type::EndOfFile exactly once after EOF.
  Token next();
  TokenizerState state() const { return state_; }
  void setState(TokenizerState s) { state_ = s; }
  // The tree builder sets this after emitting a start tag whose end tag the
  // tokenizer must recognise as "appropriate" (RCDATA/RAWTEXT/script data).
  void setLastStartTagName(const String& name) { lastStartTag_ = name; }
  // Foreign content: character references in attribute values and the
  // "adjusted current node" affect only the tree builder, but the tokenizer
  // needs to know whether to treat `<![CDATA[` as CDATA.
  void setInForeignContent(bool v) { inForeignContent_ = v; }
  const std::vector<ParseError>& errors() const { return errors_; }
  void clearErrors() { errors_.clear(); }
  // Named character reference lookup used by the tokenizer and by tests:
  // longest prefix match in `text` (without '&'); returns match length and
  // the one or two code points. Legacy names without ';' are matched too.
  static size_t matchNamedEntity(StringView text, uint32_t& first, uint32_t& second);

 private:
  struct Impl;
  InputStream& input_;
  TokenizerState state_ = TokenizerState::Data;
  TokenizerState returnState_ = TokenizerState::Data;
  String lastStartTag_;
  bool inForeignContent_ = false;
  std::vector<ParseError> errors_;
  Token current_;
  std::u16string temporary_;
  uint32_t characterReferenceCode_ = 0;
  friend struct Impl;
};

}  // namespace web::html
