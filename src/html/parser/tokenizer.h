// HTML tokenizer (HTML §13.2.5), a resumable state machine over UTF-16 input
// with every state of the standard, including the processing instruction
// states Chrome ships (§13.2.5.72-76), character references (named through
// the generated entity table with the longest-match and attribute rules,
// numeric with the C1 replacement table), parse errors with the spec's error
// codes, CDATA sections in foreign content, and the feedback hooks the tree
// builder needs (content-model states, "appropriate end tag", adjusted
// current node in foreign content).
//
// Input: InputStream holds decoded code units and implements "preprocessing
// the input stream" (§13.2.3.5: CR and CRLF become LF; surrogates, controls
// and noncharacters are reported as parse errors when error reporting is on)
// lazily, as characters are consumed, so a CR at the end of one chunk and an
// LF at the start of the next are one newline. It also implements the
// insertion point used by document.write (§13.2.6.4.8 steps 5 and 9,
// §8.4.3): beginInsertionPoint() moves the unconsumed input aside, written
// text is appended in front of it, and endInsertionPoint() splices the rest
// back. The tokenizer never reads past an insertion point; when the
// available input runs out before end-of-file, next() returns NeedMoreInput
// with the partial token kept, and resumes when more input arrives.
//
// Conformance: tests/data/html5lib-tests/tokenizer via html5lib_runner.
#pragma once

#include <memory>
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
  DecimalCharacterReferenceStart, HexadecimalCharacterReference, DecimalCharacterReference, NumericCharacterReferenceEnd,
  // §13.2.5.72-76 (processing instructions, shipped by Chrome 156).
  ProcessingInstructionOpen, ProcessingInstructionTarget, AfterProcessingInstructionTarget, ProcessingInstructionData,
  ProcessingInstructionQuestionable
};

struct TokenAttribute {
  String name;
  String value;
};

struct Token {
  enum class Type : uint8_t { DOCTYPE, StartTag, EndTag, Comment, Character, EndOfFile, NeedMoreInput, ProcessingInstruction };
  Type type = Type::Character;
  // DOCTYPE name, tag name (lowercased), comment data, processing
  // instruction target.
  String name;
  String publicId, systemId;
  bool publicIdMissing = true, systemIdMissing = true;
  bool forceQuirks = false;
  // Tags
  std::vector<TokenAttribute> attributes;
  bool selfClosing = false;
  bool selfClosingAcknowledged = false;
  // Characters: a run of characters. The tokenizer splits runs so that the
  // U+0000 characters it emits from the data and CDATA section states form
  // runs of their own: `hasNull` means the run consists of U+0000 only.
  // `allWhitespace`: every character is ASCII whitespace.
  String characters;
  bool allWhitespace = false;
  bool hasNull = false;
  // Processing instruction data.
  String data;
  // Source position (1-based) of the token's first character and of the
  // character after its last one (for a start tag: the first character of
  // the element's contents; script elements report it as their TextPosition).
  int line = 0, column = 0;
  int endLine = 0, endColumn = 0;

  const String* attribute(StringView name) const;
};

struct ParseError {
  std::string code;  // spec error code, e.g. "eof-in-tag"
  int line, column;
};

// Decoded-character buffer with the preprocessing rules of §13.2.3.5 and the
// document.write insertion point.
class InputStream {
 public:
  InputStream();
  ~InputStream();
  // Network input (or the explicit text of parseFragment): appended at the
  // very end of the stream, after any insertion point.
  void append(StringView text);
  // document.write: inserts `text` just before the insertion point. Without
  // an insertion point the text goes in front of the unconsumed input.
  void insertAtCurrentPosition(StringView text);
  void markEndOfFile() { eof_ = true; }
  // True once end-of-file was marked and every character was consumed.
  bool atEndOfFile() const { return eof_ && saved_.empty() && pos_ >= buffer_.size(); }
  bool endOfFileMarked() const { return eof_; }
  bool hasMore() const { return pos_ < buffer_.size(); }
  size_t position() const { return pos_; }
  int line() const { return line_; }
  int column() const { return column_; }
  // Raw access (no newline normalization) for lookahead.
  char16_t peek(size_t ahead = 0) const { return pos_ + ahead < buffer_.size() ? buffer_[pos_ + ahead] : 0; }
  size_t remaining() const { return buffer_.size() - pos_; }
  StringView view(size_t from, size_t to) const { return StringView(buffer_).substr(from, to - from); }
  // Consumes one character with newline normalization (0 when none).
  char16_t consume();
  void unconsume(size_t n = 1);
  void seek(size_t pos) { pos_ = pos; }
  bool lookAheadIgnoringCase(const char* ascii) const;
  bool lookAhead(const char* ascii) const;
  void discardConsumed();  // drops buffer_[0..pos_) to bound memory

  // --- document.write insertion point (§13.2.6.4.8, §8.4.3) ---------------
  // "Let the insertion point be just before the next input character": the
  // unconsumed input is set aside; text written afterwards is tokenized
  // before it. Calls nest (scripts run from document.write).
  void beginInsertionPoint();
  // "Let the insertion point have the value of the old insertion point":
  // the set-aside input follows whatever written text is still unconsumed.
  void endInsertionPoint();
  bool hasInsertionPoint() const { return !saved_.empty(); }
  int insertionPointDepth() const { return static_cast<int>(saved_.size()); }

  // --- tokenizer interface ---------------------------------------------------
  static constexpr int kNoCharacter = -1;
  // The next input character after newline normalization, or kNoCharacter
  // when the available input (up to the insertion point) is exhausted.
  int peekChar();
  // Consumes the character peekChar() returned.
  void advance();
  // Lookahead of an ASCII pattern at the current position.
  enum class Match : uint8_t { Yes, No, NeedMoreInput };
  Match matchAhead(const char* ascii, bool ignoreCase);
  // Consumes `n` characters known to be plain ASCII (after matchAhead).
  void advanceASCII(size_t n);
  // Appends ordinary characters to `out` until one in `stops` (ASCII only)
  // or a CR/LF/surrogate/control the slow path must see. Returns the count.
  size_t consumeRun(std::u16string& out, const bool* stops);
  // Input stream parse errors (§13.2.3.5) for the character at the cursor.
  const char* preprocessingError() const;

 private:
  std::u16string buffer_;
  size_t pos_ = 0;
  // Input set aside at insertion points: the buffer (moved, not copied) and
  // its read position.
  struct Saved {
    std::u16string buffer;
    size_t pos = 0;
  };
  std::vector<Saved> saved_;
  int line_ = 1, column_ = 1;
  bool eof_ = false;
  bool skipNextLF_ = false;  // a CR was consumed; a following LF belongs to it
};

class Tokenizer {
 public:
  explicit Tokenizer(InputStream& input);
  ~Tokenizer();
  // Produces the next token. Returns Type::NeedMoreInput if the input is
  // exhausted without EOF; Type::EndOfFile exactly once after EOF.
  Token next();
  TokenizerState state() const { return state_; }
  void setState(TokenizerState s) { state_ = s; }
  // "The tag name of the last start tag to have been emitted from this
  // tokenizer" (§13.2.5 appropriate end tag token). Set by tests; the
  // tokenizer records every start tag it emits.
  void setLastStartTagName(const String& name) { lastStartTag_ = name.toU16(); }
  // The tree builder reports whether the adjusted current node is an element
  // outside the HTML namespace (markup declaration open state, CDATA).
  void setInForeignContent(bool v) { inForeignContent_ = v; }
  // Parse error collection is off by default (documents do not need it);
  // at most kMaxRecordedErrors are kept, the rest are only counted.
  void setReportErrors(bool v) { reportErrors_ = v; }
  static constexpr size_t kMaxRecordedErrors = 1000;
  const std::vector<ParseError>& errors() const { return errors_; }
  size_t errorCount() const { return errorCount_; }
  void clearErrors() { errors_.clear(); errorCount_ = 0; }
  // Named character reference lookup used by the tokenizer and by tests:
  // longest prefix match in `text` (without '&'); returns match length and
  // the one or two code points. Legacy names without ';' are matched too.
  static size_t matchNamedEntity(StringView text, uint32_t& first, uint32_t& second);

 private:
  struct Impl;
  friend struct Impl;
  InputStream& input_;
  TokenizerState state_ = TokenizerState::Data;
  TokenizerState returnState_ = TokenizerState::Data;
  std::u16string lastStartTag_;
  bool inForeignContent_ = false;
  bool reportErrors_ = false;
  std::vector<ParseError> errors_;
  size_t errorCount_ = 0;
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::html
