// InputStream, Token and Tokenizer (HTML §13.2.3.5, §13.2.5).
//
// The tokenizer is one resumable state machine: Tokenizer::next() runs
// states until a token is complete or the available input (up to the
// insertion point) runs out. Everything a state needs is kept in Impl, so a
// token can be split across network chunks and document.write() calls at
// any character. Lookahead (markup declaration open, DOCTYPE keywords, named
// character references) never consumes speculatively: when the input ends
// inside a lookahead before end-of-file, the state is left unchanged and
// next() returns NeedMoreInput.
#include "html/parser/tokenizer.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <unordered_set>

#include "base/string_utils.h"

namespace web::html {

// --- InputStream (§13.2.3.5 "preprocessing the input stream") ------------------------------

InputStream::InputStream() = default;
InputStream::~InputStream() = default;

void InputStream::append(StringView text) {
  if (!saved_.empty()) {
    // Network data goes after everything set aside at insertion points.
    saved_.front().buffer.append(text);
    return;
  }
  if (pos_ > 65536 && pos_ * 2 > buffer_.size()) discardConsumed();
  buffer_.append(text);
}

void InputStream::insertAtCurrentPosition(StringView text) {
  // With an insertion point the unconsumed text before it is buffer_[pos_..]
  // and the insertion point is buffer_'s end (§8.4.3 step 5 "insert input
  // into the input stream just before the insertion point").
  if (!saved_.empty()) {
    buffer_.append(text);
    return;
  }
  buffer_.insert(pos_, text);
}

// The unconsumed input moves aside without a copy (a document with many
// scripts would otherwise copy the rest of its input at every </script>).
void InputStream::beginInsertionPoint() {
  saved_.push_back(Saved{std::move(buffer_), pos_});
  buffer_ = std::u16string();
  pos_ = 0;
}

void InputStream::endInsertionPoint() {
  if (saved_.empty()) return;
  Saved rest = std::move(saved_.back());
  saved_.pop_back();
  if (pos_ < buffer_.size()) {
    // Written text the tokenizer has not reached yet comes first.
    std::u16string merged = buffer_.substr(pos_);
    merged.append(StringView(rest.buffer).substr(rest.pos));
    buffer_ = std::move(merged);
    pos_ = 0;
    return;
  }
  buffer_ = std::move(rest.buffer);
  pos_ = rest.pos;
}

int InputStream::peekChar() {
  if (pos_ >= buffer_.size()) return kNoCharacter;
  char16_t c = buffer_[pos_];
  if (skipNextLF_) {
    skipNextLF_ = false;
    if (c == '\n') {
      if (++pos_ >= buffer_.size()) return kNoCharacter;
      c = buffer_[pos_];
    }
  }
  return c == '\r' ? '\n' : c;
}

void InputStream::advance() {
  char16_t c = buffer_[pos_++];
  if (c == '\r') {
    skipNextLF_ = true;
    ++line_;
    column_ = 1;
  } else if (c == '\n') {
    ++line_;
    column_ = 1;
  } else {
    ++column_;
  }
}

char16_t InputStream::consume() {
  int c = peekChar();
  if (c == kNoCharacter) return 0;
  advance();
  return static_cast<char16_t>(c);
}

void InputStream::unconsume(size_t n) {
  pos_ = pos_ >= n ? pos_ - n : 0;
  skipNextLF_ = false;
}

void InputStream::advanceASCII(size_t n) {
  pos_ += n;
  column_ += static_cast<int>(n);
}

InputStream::Match InputStream::matchAhead(const char* ascii, bool ignoreCase) {
  if (peekChar() == kNoCharacter && !atEndOfFile()) return Match::NeedMoreInput;
  size_t n = std::strlen(ascii);
  for (size_t i = 0; i < n; ++i) {
    if (pos_ + i >= buffer_.size()) return atEndOfFile() || (eof_ && saved_.empty()) ? Match::No : Match::NeedMoreInput;
    char16_t c = buffer_[pos_ + i];
    char16_t want = static_cast<unsigned char>(ascii[i]);
    if (ignoreCase ? toASCIILower(c) != toASCIILower(want) : c != want) return Match::No;
  }
  return Match::Yes;
}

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

size_t InputStream::consumeRun(std::u16string& out, const bool* stops) {
  size_t start = out.size();
  size_t size = buffer_.size();
  if (skipNextLF_ && pos_ < size) {
    skipNextLF_ = false;
    if (buffer_[pos_] == '\n') ++pos_;
  }
  while (pos_ < size) {
    char16_t c = buffer_[pos_];
    if (c < 128) {
      if (stops[c]) break;
      if (c == '\n' || c == '\r') {
        out.push_back('\n');
        ++line_;
        column_ = 1;
        ++pos_;
        if (c == '\r') {
          if (pos_ < size && buffer_[pos_] == '\n')
            ++pos_;
          else if (pos_ == size)
            skipNextLF_ = true;
        }
        continue;
      }
    }
    out.push_back(c);
    ++column_;
    ++pos_;
  }
  return out.size() - start;
}

const char* InputStream::preprocessingError() const {
  if (pos_ >= buffer_.size()) return nullptr;
  char16_t c = buffer_[pos_];
  if (isLeadSurrogate(c)) {
    if (pos_ + 1 < buffer_.size() && isTrailSurrogate(buffer_[pos_ + 1])) {
      CodePoint cp = combineSurrogates(c, buffer_[pos_ + 1]);
      return isNoncharacter(cp) ? "noncharacter-in-input-stream" : nullptr;
    }
    return "surrogate-in-input-stream";
  }
  if (isTrailSurrogate(c)) {
    if (pos_ > 0 && isLeadSurrogate(buffer_[pos_ - 1])) return nullptr;
    return "surrogate-in-input-stream";
  }
  if (isNoncharacter(c)) return "noncharacter-in-input-stream";
  if (isControl(c) && !isASCIIWhitespace(c) && c != 0) return "control-character-in-input-stream";
  return nullptr;
}

// --- Token ------------------------------------------------------------------------------------

const String* Token::attribute(StringView name) const {
  for (const TokenAttribute& a : attributes)
    if (a.name == name) return &a.value;
  return nullptr;
}

// --- named character references (§13.2.5.73, generated table) --------------------------------

#include "generated/html/entity_table.inc"

namespace {

// Character of an entity name at index k, or 0 past its end (names are ASCII).
inline unsigned char entityChar(const EntityEntry& e, size_t k) {
  const char* n = e.name;
  for (size_t i = 0; i < k; ++i)
    if (!n[i]) return 0;
  return static_cast<unsigned char>(n[k]);
}

struct EntityMatch {
  enum class Status : uint8_t { Match, NoMatch, NeedMoreInput } status;
  size_t length = 0;
  const EntityEntry* entry = nullptr;
};

// "Consume the maximum number of characters possible, where the consumed
// characters are one of the identifiers in the named character references
// table": longest match over `available` characters of `text`. When the text
// ends while longer names are still possible and `final` is false, the
// caller must wait for more input.
EntityMatch longestEntityMatch(StringView text, bool final) {
  size_t lo = 0, hi = kEntityCount;
  EntityMatch result{EntityMatch::Status::NoMatch, 0, nullptr};
  for (size_t k = 0; k < kLongestEntityName; ++k) {
    if (k >= text.size()) {
      if (!final) result.status = EntityMatch::Status::NeedMoreInput;
      break;
    }
    char16_t c = text[k];
    if (c >= 0x80 || c == 0) break;
    unsigned char want = static_cast<unsigned char>(c);
    // Entries in [lo, hi) share the first k characters and are sorted by the
    // k-th (0 for names of length k, which sort first).
    size_t a = lo, b = hi;
    while (a < b) {
      size_t mid = (a + b) / 2;
      if (entityChar(kEntities[mid], k) < want)
        a = mid + 1;
      else
        b = mid;
    }
    size_t first = a;
    b = hi;
    while (a < b) {
      size_t mid = (a + b) / 2;
      if (entityChar(kEntities[mid], k) <= want)
        a = mid + 1;
      else
        b = mid;
    }
    if (first == a) break;
    lo = first;
    hi = a;
    if (entityChar(kEntities[lo], k + 1) == 0) {
      result.status = EntityMatch::Status::Match;
      result.length = k + 1;
      result.entry = &kEntities[lo];
    }
  }
  if (result.status == EntityMatch::Status::NeedMoreInput) return result;
  return result.entry ? EntityMatch{EntityMatch::Status::Match, result.length, result.entry}
                      : EntityMatch{EntityMatch::Status::NoMatch, 0, nullptr};
}

// §13.2.5.80 "numeric character reference end state": the C1 replacement table.
constexpr uint16_t kC1Replacements[32] = {0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                           0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
                                           0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                           0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};

struct StopTable {
  bool v[128] = {};
  StopTable(std::initializer_list<char> chars) {
    for (char c : chars) v[static_cast<unsigned char>(c)] = true;
  }
};
const StopTable kDataStops{'&', '<', '\0'};
const StopTable kRCDATAStops{'&', '<', '\0'};
const StopTable kRawStops{'<', '\0'};
const StopTable kPlaintextStops{'\0'};
const StopTable kDoubleQuotedStops{'"', '&', '\0'};
const StopTable kSingleQuotedStops{'\'', '&', '\0'};
const StopTable kCommentStops{'<', '-', '\0'};
const StopTable kCDATAStops{']', '\0'};

}  // namespace

size_t Tokenizer::matchNamedEntity(StringView text, uint32_t& first, uint32_t& second) {
  EntityMatch m = longestEntityMatch(text, true);
  if (m.status != EntityMatch::Status::Match) return 0;
  first = m.entry->first;
  second = m.entry->second;
  return m.length;
}

// --- Tokenizer state ---------------------------------------------------------------------------

struct Tokenizer::Impl {
  explicit Impl(Tokenizer& tokenizer) : t(tokenizer), in(tokenizer.input_) {}

  Tokenizer& t;
  InputStream& in;

  // The token being built.
  Token::Type kind = Token::Type::StartTag;
  std::u16string tagName;
  bool selfClosing = false;
  struct Attr {
    std::u16string name, value;
    bool duplicate = false;
  };
  std::vector<Attr> attrs;
  std::u16string comment;  // comment data; processing instruction data
  std::u16string doctypeName, publicId, systemId;
  bool hasDoctypeName = false, publicMissing = true, systemMissing = true, forceQuirks = false;
  std::u16string temp;  // the temporary buffer
  uint32_t charRefCode = 0;
  int tokenLine = 1, tokenColumn = 1;

  // Character output, flushed as runs before any other token.
  std::u16string chars;
  int charsLine = 1, charsColumn = 1;
  std::deque<Token> out;
  bool emittedEOF = false;

  // --- errors ---------------------------------------------------------------
  void error(const char* code) {
    if (!t.reportErrors_) return;
    ++t.errorCount_;
    if (t.errors_.size() < kMaxRecordedErrors) t.errors_.push_back({code, in.line(), in.column()});
  }
  // Consumes the current character (reporting §13.2.3.5 stream errors).
  void consume() {
    if (t.reportErrors_) {
      if (const char* e = in.preprocessingError()) error(e);
    }
    in.advance();
  }

  // --- character emission -----------------------------------------------------
  void emitChar(char16_t c) {
    if (chars.empty()) {
      charsLine = in.line();
      charsColumn = in.column();
    }
    chars.push_back(c);
  }
  void emitChars(std::u16string_view s) {
    for (char16_t c : s) emitChar(c);
  }
  void emitCodePoint(CodePoint c) {
    if (c < 0x10000) {
      emitChar(static_cast<char16_t>(c));
    } else {
      emitChar(leadSurrogate(c));
      emitChar(trailSurrogate(c));
    }
  }
  // Splits the pending characters into runs of U+0000 and runs without it.
  void flushChars() {
    if (chars.empty()) return;
    size_t i = 0;
    while (i < chars.size()) {
      bool nul = chars[i] == 0;
      size_t j = i;
      bool ws = true;
      while (j < chars.size() && (chars[j] == 0) == nul) {
        if (!isASCIIWhitespace(chars[j])) ws = false;
        ++j;
      }
      Token tok;
      tok.type = Token::Type::Character;
      tok.characters = String(StringView(chars).substr(i, j - i));
      tok.hasNull = nul;
      tok.allWhitespace = !nul && ws;
      tok.line = charsLine;
      tok.column = charsColumn;
      tok.endLine = in.line();
      tok.endColumn = in.column();
      out.push_back(std::move(tok));
      i = j;
    }
    chars.clear();
  }
  void push(Token tok) {
    flushChars();
    tok.line = tokenLine;
    tok.column = tokenColumn;
    tok.endLine = in.line();
    tok.endColumn = in.column();
    out.push_back(std::move(tok));
  }

  // --- token construction --------------------------------------------------------
  void markTokenStart() {
    tokenLine = in.line();
    tokenColumn = in.column();
  }
  void startTag(Token::Type k) {
    kind = k;
    tagName.clear();
    selfClosing = false;
    attrs.clear();
    attrNames.clear();
    hashedAttrs = 0;
  }
  void startAttribute() { attrs.emplace_back(); }
  // §13.2.5.33: leaving the attribute name state, a repeated name is a
  // duplicate-attribute parse error and the new attribute is dropped.
  void checkDuplicateAttribute() {
    if (attrs.size() < 2) return;
    Attr& last = attrs.back();
    if (attrs.size() <= 32) {
      for (size_t i = 0; i + 1 < attrs.size(); ++i)
        if (!attrs[i].duplicate && attrs[i].name == last.name) {
          last.duplicate = true;
          error("duplicate-attribute");
          return;
        }
      return;
    }
    // Many attributes: hash the names (each attribute once, so hostile
    // input stays linear).
    for (; hashedAttrs + 1 < attrs.size(); ++hashedAttrs)
      if (!attrs[hashedAttrs].duplicate) attrNames.insert(attrs[hashedAttrs].name);
    if (attrNames.count(last.name)) {
      last.duplicate = true;
      error("duplicate-attribute");
    }
  }
  std::unordered_set<std::u16string> attrNames;
  size_t hashedAttrs = 0;

  void emitTag() {
    Token tok;
    tok.type = kind;
    tok.name = String(StringView(tagName));
    if (kind == Token::Type::StartTag) {
      tok.selfClosing = selfClosing;
      tok.attributes.reserve(attrs.size());
      for (Attr& a : attrs)
        if (!a.duplicate) tok.attributes.push_back({String(StringView(a.name)), String(StringView(a.value))});
      t.lastStartTag_ = tagName;
    } else {
      if (!attrs.empty()) error("end-tag-with-attributes");
      if (selfClosing) error("end-tag-with-trailing-solidus");
    }
    attrs.clear();
    attrNames.clear();
    hashedAttrs = 0;
    push(std::move(tok));
  }
  void startComment() {
    kind = Token::Type::Comment;
    comment.clear();
  }
  void emitComment() {
    Token tok;
    tok.type = Token::Type::Comment;
    tok.name = String(StringView(comment));
    push(std::move(tok));
  }
  void startDoctype() {
    kind = Token::Type::DOCTYPE;
    doctypeName.clear();
    publicId.clear();
    systemId.clear();
    hasDoctypeName = false;
    publicMissing = systemMissing = true;
    forceQuirks = false;
  }
  void emitDoctype() {
    Token tok;
    tok.type = Token::Type::DOCTYPE;
    if (hasDoctypeName) tok.name = String(StringView(doctypeName));
    tok.publicIdMissing = publicMissing;
    tok.systemIdMissing = systemMissing;
    if (!publicMissing) tok.publicId = String(StringView(publicId));
    if (!systemMissing) tok.systemId = String(StringView(systemId));
    tok.forceQuirks = forceQuirks;
    push(std::move(tok));
  }
  void emitProcessingInstruction() {
    Token tok;
    tok.type = Token::Type::ProcessingInstruction;
    tok.name = String(StringView(temp));
    tok.data = String(StringView(comment));
    push(std::move(tok));
  }
  void emitEOF() {
    Token tok;
    tok.type = Token::Type::EndOfFile;
    push(std::move(tok));
    emittedEOF = true;
  }

  bool appropriateEndTag() const { return !t.lastStartTag_.empty() && tagName == t.lastStartTag_; }
  bool charRefInAttribute() const {
    return t.returnState_ == TokenizerState::AttributeValueDoubleQuoted || t.returnState_ == TokenizerState::AttributeValueSingleQuoted ||
           t.returnState_ == TokenizerState::AttributeValueUnquoted;
  }
  // "Flush code points consumed as a character reference".
  void flushCharRef() {
    if (charRefInAttribute())
      attrs.back().value.append(temp);
    else
      emitChars(temp);
  }

  void run();
  // State bodies that need lookahead or several steps.
  bool namedCharacterReference(int c);
  void numericCharacterReferenceEnd();
};

Tokenizer::Tokenizer(InputStream& input) : input_(input), impl_(std::make_unique<Impl>(*this)) {}
Tokenizer::~Tokenizer() = default;

Token Tokenizer::next() {
  Impl& s = *impl_;
  if (s.out.empty()) {
    if (s.emittedEOF) {
      Token eof;
      eof.type = Token::Type::EndOfFile;
      return eof;
    }
    s.run();
    if (s.out.empty()) {
      Token more;
      more.type = Token::Type::NeedMoreInput;
      return more;
    }
  }
  Token tok = std::move(s.out.front());
  s.out.pop_front();
  return tok;
}

// --- the state machine (§13.2.5.1 - §13.2.5.80) ----------------------------------------------

// Plain blocks (not do-while), so `continue` restarts the state loop.
#define SWITCH_TO(s)              \
  {                               \
    consume();                    \
    t.state_ = TokenizerState::s; \
    continue;                     \
  }
#define RECONSUME_IN(s)           \
  {                               \
    t.state_ = TokenizerState::s; \
    continue;                     \
  }

void Tokenizer::Impl::run() {
  using S = TokenizerState;
  const bool fast = !t.reportErrors_;
  for (;;) {
    if (!out.empty()) return;
    int c = in.peekChar();
    bool eof = false;
    if (c == InputStream::kNoCharacter) {
      if (!in.atEndOfFile()) {
        // Suspend at the end of the available input (or the insertion
        // point); the numeric end state needs no input character.
        if (t.state_ != S::NumericCharacterReferenceEnd) {
          flushChars();
          return;
        }
      } else {
        eof = true;
      }
    }
    switch (t.state_) {
      // §13.2.5.1
      case S::Data:
        if (eof) {
          emitEOF();
          return;
        }
        if (c == '&') {
          t.returnState_ = S::Data;
          SWITCH_TO(CharacterReference);
        }
        if (c == '<') {
          markTokenStart();
          SWITCH_TO(TagOpen);
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0);
          consume();
          continue;
        }
        if (fast) {
          if (chars.empty()) {
            charsLine = in.line();
            charsColumn = in.column();
          }
          if (in.consumeRun(chars, kDataStops.v)) continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.2
      case S::RCDATA:
        if (eof) {
          emitEOF();
          return;
        }
        if (c == '&') {
          t.returnState_ = S::RCDATA;
          SWITCH_TO(CharacterReference);
        }
        if (c == '<') SWITCH_TO(RCDATALessThanSign);
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          consume();
          continue;
        }
        if (fast) {
          if (chars.empty()) {
            charsLine = in.line();
            charsColumn = in.column();
          }
          if (in.consumeRun(chars, kRCDATAStops.v)) continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.3, §13.2.5.4
      case S::RAWTEXT:
      case S::ScriptData:
        if (eof) {
          emitEOF();
          return;
        }
        if (c == '<') {
          if (t.state_ == S::RAWTEXT) SWITCH_TO(RAWTEXTLessThanSign);
          SWITCH_TO(ScriptDataLessThanSign);
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          consume();
          continue;
        }
        if (fast) {
          if (chars.empty()) {
            charsLine = in.line();
            charsColumn = in.column();
          }
          if (in.consumeRun(chars, kRawStops.v)) continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.5
      case S::PLAINTEXT:
        if (eof) {
          emitEOF();
          return;
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          consume();
          continue;
        }
        if (fast) {
          if (chars.empty()) {
            charsLine = in.line();
            charsColumn = in.column();
          }
          if (in.consumeRun(chars, kPlaintextStops.v)) continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.6
      case S::TagOpen:
        if (eof) {
          error("eof-before-tag-name");
          emitChar('<');
          emitEOF();
          return;
        }
        if (c == '!') SWITCH_TO(MarkupDeclarationOpen);
        if (c == '/') SWITCH_TO(EndTagOpen);
        if (isASCIIAlpha(c)) {
          startTag(Token::Type::StartTag);
          RECONSUME_IN(TagName);
        }
        if (c == '?') {
          // Processing instructions (Chrome 156; HTML §13.2.5.6 U+003F).
          temp.clear();
          SWITCH_TO(ProcessingInstructionOpen);
        }
        error("invalid-first-character-of-tag-name");
        emitChar('<');
        RECONSUME_IN(Data);

      // §13.2.5.7
      case S::EndTagOpen:
        if (eof) {
          error("eof-before-tag-name");
          emitChars(u"</");
          emitEOF();
          return;
        }
        if (isASCIIAlpha(c)) {
          startTag(Token::Type::EndTag);
          RECONSUME_IN(TagName);
        }
        if (c == '>') {
          error("missing-end-tag-name");
          SWITCH_TO(Data);
        }
        error("invalid-first-character-of-tag-name");
        startComment();
        RECONSUME_IN(BogusComment);

      // §13.2.5.8
      case S::TagName:
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        switch (c) {
          case '\t':
          case '\n':
          case '\f':
          case ' ':
            SWITCH_TO(BeforeAttributeName);
          case '/':
            SWITCH_TO(SelfClosingStartTag);
          case '>':
            consume();
            t.state_ = S::Data;
            emitTag();
            continue;
          case 0:
            error("unexpected-null-character");
            tagName.push_back(0xFFFD);
            consume();
            continue;
          default:
            tagName.push_back(static_cast<char16_t>(toASCIILower(c)));
            consume();
            continue;
        }

      // §13.2.5.9, §13.2.5.12
      case S::RCDATALessThanSign:
      case S::RAWTEXTLessThanSign: {
        bool rc = t.state_ == S::RCDATALessThanSign;
        if (!eof && c == '/') {
          temp.clear();
          if (rc) SWITCH_TO(RCDATAEndTagOpen);
          SWITCH_TO(RAWTEXTEndTagOpen);
        }
        emitChar('<');
        if (rc) RECONSUME_IN(RCDATA);
        RECONSUME_IN(RAWTEXT);
      }

      // §13.2.5.10, §13.2.5.13, §13.2.5.16, §13.2.5.24
      case S::RCDATAEndTagOpen:
      case S::RAWTEXTEndTagOpen:
      case S::ScriptDataEndTagOpen:
      case S::ScriptDataEscapedEndTagOpen: {
        S state = t.state_;
        if (!eof && isASCIIAlpha(c)) {
          startTag(Token::Type::EndTag);
          markTokenStart();
          t.state_ = state == S::RCDATAEndTagOpen      ? S::RCDATAEndTagName
                     : state == S::RAWTEXTEndTagOpen   ? S::RAWTEXTEndTagName
                     : state == S::ScriptDataEndTagOpen ? S::ScriptDataEndTagName
                                                        : S::ScriptDataEscapedEndTagName;
          continue;
        }
        emitChars(u"</");
        t.state_ = state == S::RCDATAEndTagOpen      ? S::RCDATA
                   : state == S::RAWTEXTEndTagOpen   ? S::RAWTEXT
                   : state == S::ScriptDataEndTagOpen ? S::ScriptData
                                                      : S::ScriptDataEscaped;
        continue;
      }

      // §13.2.5.11, §13.2.5.14, §13.2.5.17, §13.2.5.25
      case S::RCDATAEndTagName:
      case S::RAWTEXTEndTagName:
      case S::ScriptDataEndTagName:
      case S::ScriptDataEscapedEndTagName: {
        S state = t.state_;
        if (!eof) {
          if (isASCIIWhitespace(c) && c != '\r' && appropriateEndTag()) SWITCH_TO(BeforeAttributeName);
          if (c == '/' && appropriateEndTag()) SWITCH_TO(SelfClosingStartTag);
          if (c == '>' && appropriateEndTag()) {
            consume();
            t.state_ = S::Data;
            emitTag();
            continue;
          }
          if (isASCIIAlpha(c)) {
            tagName.push_back(static_cast<char16_t>(toASCIILower(c)));
            temp.push_back(static_cast<char16_t>(c));
            consume();
            continue;
          }
        }
        emitChars(u"</");
        emitChars(temp);
        t.state_ = state == S::RCDATAEndTagName      ? S::RCDATA
                   : state == S::RAWTEXTEndTagName   ? S::RAWTEXT
                   : state == S::ScriptDataEndTagName ? S::ScriptData
                                                      : S::ScriptDataEscaped;
        continue;
      }

      // §13.2.5.15
      case S::ScriptDataLessThanSign:
        if (!eof && c == '/') {
          temp.clear();
          SWITCH_TO(ScriptDataEndTagOpen);
        }
        if (!eof && c == '!') {
          emitChars(u"<!");
          SWITCH_TO(ScriptDataEscapeStart);
        }
        emitChar('<');
        RECONSUME_IN(ScriptData);

      // §13.2.5.18
      case S::ScriptDataEscapeStart:
        if (!eof && c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataEscapeStartDash);
        }
        RECONSUME_IN(ScriptData);

      // §13.2.5.19
      case S::ScriptDataEscapeStartDash:
        if (!eof && c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataEscapedDashDash);
        }
        RECONSUME_IN(ScriptData);

      // §13.2.5.20
      case S::ScriptDataEscaped:
        if (eof) {
          error("eof-in-script-html-comment-like-text");
          emitEOF();
          return;
        }
        if (c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataEscapedDash);
        }
        if (c == '<') SWITCH_TO(ScriptDataEscapedLessThanSign);
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          consume();
          continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.21, §13.2.5.22
      case S::ScriptDataEscapedDash:
      case S::ScriptDataEscapedDashDash:
        if (eof) {
          error("eof-in-script-html-comment-like-text");
          emitEOF();
          return;
        }
        if (c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataEscapedDashDash);
        }
        if (c == '<') SWITCH_TO(ScriptDataEscapedLessThanSign);
        if (c == '>' && t.state_ == S::ScriptDataEscapedDashDash) {
          emitChar('>');
          SWITCH_TO(ScriptData);
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          SWITCH_TO(ScriptDataEscaped);
        }
        emitChar(static_cast<char16_t>(c));
        SWITCH_TO(ScriptDataEscaped);

      // §13.2.5.23
      case S::ScriptDataEscapedLessThanSign:
        if (!eof && c == '/') {
          temp.clear();
          SWITCH_TO(ScriptDataEscapedEndTagOpen);
        }
        if (!eof && isASCIIAlpha(c)) {
          temp.clear();
          emitChar('<');
          RECONSUME_IN(ScriptDataDoubleEscapeStart);
        }
        emitChar('<');
        RECONSUME_IN(ScriptDataEscaped);

      // §13.2.5.26, §13.2.5.31
      case S::ScriptDataDoubleEscapeStart:
      case S::ScriptDataDoubleEscapeEnd: {
        bool start = t.state_ == S::ScriptDataDoubleEscapeStart;
        if (!eof && ((isASCIIWhitespace(c) && c != '\r') || c == '/' || c == '>')) {
          bool isScript = temp == u"script";
          emitChar(static_cast<char16_t>(c));
          consume();
          if (start)
            t.state_ = isScript ? S::ScriptDataDoubleEscaped : S::ScriptDataEscaped;
          else
            t.state_ = isScript ? S::ScriptDataEscaped : S::ScriptDataDoubleEscaped;
          continue;
        }
        if (!eof && isASCIIAlpha(c)) {
          temp.push_back(static_cast<char16_t>(toASCIILower(c)));
          emitChar(static_cast<char16_t>(c));
          consume();
          continue;
        }
        if (start) RECONSUME_IN(ScriptDataEscaped);
        RECONSUME_IN(ScriptDataDoubleEscaped);
      }

      // §13.2.5.27
      case S::ScriptDataDoubleEscaped:
        if (eof) {
          error("eof-in-script-html-comment-like-text");
          emitEOF();
          return;
        }
        if (c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataDoubleEscapedDash);
        }
        if (c == '<') {
          emitChar('<');
          SWITCH_TO(ScriptDataDoubleEscapedLessThanSign);
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          consume();
          continue;
        }
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.28, §13.2.5.29
      case S::ScriptDataDoubleEscapedDash:
      case S::ScriptDataDoubleEscapedDashDash:
        if (eof) {
          error("eof-in-script-html-comment-like-text");
          emitEOF();
          return;
        }
        if (c == '-') {
          emitChar('-');
          SWITCH_TO(ScriptDataDoubleEscapedDashDash);
        }
        if (c == '<') {
          emitChar('<');
          SWITCH_TO(ScriptDataDoubleEscapedLessThanSign);
        }
        if (c == '>' && t.state_ == S::ScriptDataDoubleEscapedDashDash) {
          emitChar('>');
          SWITCH_TO(ScriptData);
        }
        if (c == 0) {
          error("unexpected-null-character");
          emitChar(0xFFFD);
          SWITCH_TO(ScriptDataDoubleEscaped);
        }
        emitChar(static_cast<char16_t>(c));
        SWITCH_TO(ScriptDataDoubleEscaped);

      // §13.2.5.30
      case S::ScriptDataDoubleEscapedLessThanSign:
        if (!eof && c == '/') {
          temp.clear();
          emitChar('/');
          SWITCH_TO(ScriptDataDoubleEscapeEnd);
        }
        RECONSUME_IN(ScriptDataDoubleEscaped);

      // §13.2.5.32
      case S::BeforeAttributeName:
        if (eof) RECONSUME_IN(AfterAttributeName);
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '/' || c == '>') RECONSUME_IN(AfterAttributeName);
        if (c == '=') {
          error("unexpected-equals-sign-before-attribute-name");
          startAttribute();
          attrs.back().name.push_back('=');
          SWITCH_TO(AttributeName);
        }
        startAttribute();
        RECONSUME_IN(AttributeName);

      // §13.2.5.33
      case S::AttributeName:
        if (eof || c == '\t' || c == '\n' || c == '\f' || c == ' ' || c == '/' || c == '>') {
          checkDuplicateAttribute();
          RECONSUME_IN(AfterAttributeName);
        }
        if (c == '=') {
          checkDuplicateAttribute();
          SWITCH_TO(BeforeAttributeValue);
        }
        if (c == 0) {
          error("unexpected-null-character");
          attrs.back().name.push_back(0xFFFD);
          consume();
          continue;
        }
        if (c == '"' || c == '\'' || c == '<') error("unexpected-character-in-attribute-name");
        attrs.back().name.push_back(static_cast<char16_t>(toASCIILower(c)));
        consume();
        continue;

      // §13.2.5.34
      case S::AfterAttributeName:
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '/') SWITCH_TO(SelfClosingStartTag);
        if (c == '=') SWITCH_TO(BeforeAttributeValue);
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitTag();
          continue;
        }
        startAttribute();
        RECONSUME_IN(AttributeName);

      // §13.2.5.35
      case S::BeforeAttributeValue:
        if (!eof && (c == '\t' || c == '\n' || c == '\f' || c == ' ')) {
          consume();
          continue;
        }
        if (!eof && c == '"') SWITCH_TO(AttributeValueDoubleQuoted);
        if (!eof && c == '\'') SWITCH_TO(AttributeValueSingleQuoted);
        if (!eof && c == '>') {
          error("missing-attribute-value");
          consume();
          t.state_ = S::Data;
          emitTag();
          continue;
        }
        RECONSUME_IN(AttributeValueUnquoted);

      // §13.2.5.36, §13.2.5.37
      case S::AttributeValueDoubleQuoted:
      case S::AttributeValueSingleQuoted: {
        bool dq = t.state_ == S::AttributeValueDoubleQuoted;
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        if (c == (dq ? '"' : '\'')) SWITCH_TO(AfterAttributeValueQuoted);
        if (c == '&') {
          t.returnState_ = t.state_;
          SWITCH_TO(CharacterReference);
        }
        if (c == 0) {
          error("unexpected-null-character");
          attrs.back().value.push_back(0xFFFD);
          consume();
          continue;
        }
        if (fast && in.consumeRun(attrs.back().value, dq ? kDoubleQuotedStops.v : kSingleQuotedStops.v)) continue;
        attrs.back().value.push_back(static_cast<char16_t>(c));
        consume();
        continue;
      }

      // §13.2.5.38
      case S::AttributeValueUnquoted:
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        switch (c) {
          case '\t':
          case '\n':
          case '\f':
          case ' ':
            SWITCH_TO(BeforeAttributeName);
          case '&':
            t.returnState_ = S::AttributeValueUnquoted;
            SWITCH_TO(CharacterReference);
          case '>':
            consume();
            t.state_ = S::Data;
            emitTag();
            continue;
          case 0:
            error("unexpected-null-character");
            attrs.back().value.push_back(0xFFFD);
            consume();
            continue;
          case '"':
          case '\'':
          case '<':
          case '=':
          case '`':
            error("unexpected-character-in-unquoted-attribute-value");
            [[fallthrough]];
          default:
            attrs.back().value.push_back(static_cast<char16_t>(c));
            consume();
            continue;
        }

      // §13.2.5.39
      case S::AfterAttributeValueQuoted:
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') SWITCH_TO(BeforeAttributeName);
        if (c == '/') SWITCH_TO(SelfClosingStartTag);
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitTag();
          continue;
        }
        error("missing-whitespace-between-attributes");
        RECONSUME_IN(BeforeAttributeName);

      // §13.2.5.40
      case S::SelfClosingStartTag:
        if (eof) {
          error("eof-in-tag");
          emitEOF();
          return;
        }
        if (c == '>') {
          selfClosing = true;
          consume();
          t.state_ = S::Data;
          emitTag();
          continue;
        }
        error("unexpected-solidus-in-tag");
        RECONSUME_IN(BeforeAttributeName);

      // §13.2.5.41
      case S::BogusComment:
        if (eof) {
          emitComment();
          emitEOF();
          return;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitComment();
          continue;
        }
        if (c == 0) {
          error("unexpected-null-character");
          comment.push_back(0xFFFD);
          consume();
          continue;
        }
        comment.push_back(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.42
      case S::MarkupDeclarationOpen: {
        InputStream::Match m = in.matchAhead("--", false);
        if (m == InputStream::Match::NeedMoreInput) {
          flushChars();
          return;
        }
        if (m == InputStream::Match::Yes) {
          in.advanceASCII(2);
          startComment();
          t.state_ = S::CommentStart;
          continue;
        }
        m = in.matchAhead("DOCTYPE", true);
        if (m == InputStream::Match::NeedMoreInput) {
          flushChars();
          return;
        }
        if (m == InputStream::Match::Yes) {
          in.advanceASCII(7);
          t.state_ = S::DOCTYPE;
          continue;
        }
        m = in.matchAhead("[CDATA[", false);
        if (m == InputStream::Match::NeedMoreInput) {
          flushChars();
          return;
        }
        if (m == InputStream::Match::Yes) {
          in.advanceASCII(7);
          if (t.inForeignContent_) {
            t.state_ = S::CDATASection;
            continue;
          }
          error("cdata-in-html-content");
          startComment();
          comment = u"[CDATA[";
          t.state_ = S::BogusComment;
          continue;
        }
        error("incorrectly-opened-comment");
        startComment();
        t.state_ = S::BogusComment;
        continue;
      }

      // §13.2.5.43
      case S::CommentStart:
        if (!eof && c == '-') SWITCH_TO(CommentStartDash);
        if (!eof && c == '>') {
          error("abrupt-closing-of-empty-comment");
          consume();
          t.state_ = S::Data;
          emitComment();
          continue;
        }
        RECONSUME_IN(Comment);

      // §13.2.5.44
      case S::CommentStartDash:
        if (eof) {
          error("eof-in-comment");
          emitComment();
          emitEOF();
          return;
        }
        if (c == '-') SWITCH_TO(CommentEnd);
        if (c == '>') {
          error("abrupt-closing-of-empty-comment");
          consume();
          t.state_ = S::Data;
          emitComment();
          continue;
        }
        comment.push_back('-');
        RECONSUME_IN(Comment);

      // §13.2.5.45
      case S::Comment:
        if (eof) {
          error("eof-in-comment");
          emitComment();
          emitEOF();
          return;
        }
        if (c == '<') {
          comment.push_back('<');
          SWITCH_TO(CommentLessThanSign);
        }
        if (c == '-') SWITCH_TO(CommentEndDash);
        if (c == 0) {
          error("unexpected-null-character");
          comment.push_back(0xFFFD);
          consume();
          continue;
        }
        if (fast && in.consumeRun(comment, kCommentStops.v)) continue;
        comment.push_back(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.46
      case S::CommentLessThanSign:
        if (!eof && c == '!') {
          comment.push_back('!');
          SWITCH_TO(CommentLessThanSignBang);
        }
        if (!eof && c == '<') {
          comment.push_back('<');
          consume();
          continue;
        }
        RECONSUME_IN(Comment);

      // §13.2.5.47
      case S::CommentLessThanSignBang:
        if (!eof && c == '-') SWITCH_TO(CommentLessThanSignBangDash);
        RECONSUME_IN(Comment);

      // §13.2.5.48
      case S::CommentLessThanSignBangDash:
        if (!eof && c == '-') SWITCH_TO(CommentLessThanSignBangDashDash);
        RECONSUME_IN(CommentEndDash);

      // §13.2.5.49
      case S::CommentLessThanSignBangDashDash:
        if (!eof && c != '>') error("nested-comment");
        RECONSUME_IN(CommentEnd);

      // §13.2.5.50
      case S::CommentEndDash:
        if (eof) {
          error("eof-in-comment");
          emitComment();
          emitEOF();
          return;
        }
        if (c == '-') SWITCH_TO(CommentEnd);
        comment.push_back('-');
        RECONSUME_IN(Comment);

      // §13.2.5.51
      case S::CommentEnd:
        if (eof) {
          error("eof-in-comment");
          emitComment();
          emitEOF();
          return;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitComment();
          continue;
        }
        if (c == '!') SWITCH_TO(CommentEndBang);
        if (c == '-') {
          comment.push_back('-');
          consume();
          continue;
        }
        comment.append(u"--");
        RECONSUME_IN(Comment);

      // §13.2.5.52
      case S::CommentEndBang:
        if (eof) {
          error("eof-in-comment");
          emitComment();
          emitEOF();
          return;
        }
        if (c == '-') {
          comment.append(u"--!");
          SWITCH_TO(CommentEndDash);
        }
        if (c == '>') {
          error("incorrectly-closed-comment");
          consume();
          t.state_ = S::Data;
          emitComment();
          continue;
        }
        comment.append(u"--!");
        RECONSUME_IN(Comment);

      // §13.2.5.53
      case S::DOCTYPE:
        if (eof) {
          error("eof-in-doctype");
          startDoctype();
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') SWITCH_TO(BeforeDOCTYPEName);
        if (c == '>') RECONSUME_IN(BeforeDOCTYPEName);
        error("missing-whitespace-before-doctype-name");
        RECONSUME_IN(BeforeDOCTYPEName);

      // §13.2.5.54
      case S::BeforeDOCTYPEName:
        if (eof) {
          error("eof-in-doctype");
          startDoctype();
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '>') {
          error("missing-doctype-name");
          startDoctype();
          forceQuirks = true;
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        startDoctype();
        hasDoctypeName = true;
        if (c == 0) {
          error("unexpected-null-character");
          doctypeName.push_back(0xFFFD);
        } else {
          doctypeName.push_back(static_cast<char16_t>(toASCIILower(c)));
        }
        SWITCH_TO(DOCTYPEName);

      // §13.2.5.55
      case S::DOCTYPEName:
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') SWITCH_TO(AfterDOCTYPEName);
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        if (c == 0) {
          error("unexpected-null-character");
          doctypeName.push_back(0xFFFD);
        } else {
          doctypeName.push_back(static_cast<char16_t>(toASCIILower(c)));
        }
        consume();
        continue;

      // §13.2.5.56
      case S::AfterDOCTYPEName: {
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        InputStream::Match pub = in.matchAhead("PUBLIC", true);
        if (pub == InputStream::Match::NeedMoreInput) {
          flushChars();
          return;
        }
        if (pub == InputStream::Match::Yes) {
          in.advanceASCII(6);
          t.state_ = S::AfterDOCTYPEPublicKeyword;
          continue;
        }
        InputStream::Match sys = in.matchAhead("SYSTEM", true);
        if (sys == InputStream::Match::NeedMoreInput) {
          flushChars();
          return;
        }
        if (sys == InputStream::Match::Yes) {
          in.advanceASCII(6);
          t.state_ = S::AfterDOCTYPESystemKeyword;
          continue;
        }
        error("invalid-character-sequence-after-doctype-name");
        forceQuirks = true;
        RECONSUME_IN(BogusDOCTYPE);
      }

      // §13.2.5.57, §13.2.5.63
      case S::AfterDOCTYPEPublicKeyword:
      case S::AfterDOCTYPESystemKeyword: {
        bool pub = t.state_ == S::AfterDOCTYPEPublicKeyword;
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          if (pub) SWITCH_TO(BeforeDOCTYPEPublicIdentifier);
          SWITCH_TO(BeforeDOCTYPESystemIdentifier);
        }
        if (c == '"' || c == '\'') {
          error(pub ? "missing-whitespace-after-doctype-public-keyword" : "missing-whitespace-after-doctype-system-keyword");
          if (pub) {
            publicMissing = false;
            publicId.clear();
            if (c == '"') SWITCH_TO(DOCTYPEPublicIdentifierDoubleQuoted);
            SWITCH_TO(DOCTYPEPublicIdentifierSingleQuoted);
          }
          systemMissing = false;
          systemId.clear();
          if (c == '"') SWITCH_TO(DOCTYPESystemIdentifierDoubleQuoted);
          SWITCH_TO(DOCTYPESystemIdentifierSingleQuoted);
        }
        if (c == '>') {
          error(pub ? "missing-doctype-public-identifier" : "missing-doctype-system-identifier");
          forceQuirks = true;
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        error(pub ? "missing-quote-before-doctype-public-identifier" : "missing-quote-before-doctype-system-identifier");
        forceQuirks = true;
        RECONSUME_IN(BogusDOCTYPE);
      }

      // §13.2.5.58, §13.2.5.64
      case S::BeforeDOCTYPEPublicIdentifier:
      case S::BeforeDOCTYPESystemIdentifier: {
        bool pub = t.state_ == S::BeforeDOCTYPEPublicIdentifier;
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '"' || c == '\'') {
          if (pub) {
            publicMissing = false;
            publicId.clear();
            if (c == '"') SWITCH_TO(DOCTYPEPublicIdentifierDoubleQuoted);
            SWITCH_TO(DOCTYPEPublicIdentifierSingleQuoted);
          }
          systemMissing = false;
          systemId.clear();
          if (c == '"') SWITCH_TO(DOCTYPESystemIdentifierDoubleQuoted);
          SWITCH_TO(DOCTYPESystemIdentifierSingleQuoted);
        }
        if (c == '>') {
          error(pub ? "missing-doctype-public-identifier" : "missing-doctype-system-identifier");
          forceQuirks = true;
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        error(pub ? "missing-quote-before-doctype-public-identifier" : "missing-quote-before-doctype-system-identifier");
        forceQuirks = true;
        RECONSUME_IN(BogusDOCTYPE);
      }

      // §13.2.5.59, §13.2.5.60, §13.2.5.65, §13.2.5.66
      case S::DOCTYPEPublicIdentifierDoubleQuoted:
      case S::DOCTYPEPublicIdentifierSingleQuoted:
      case S::DOCTYPESystemIdentifierDoubleQuoted:
      case S::DOCTYPESystemIdentifierSingleQuoted: {
        bool pub = t.state_ == S::DOCTYPEPublicIdentifierDoubleQuoted || t.state_ == S::DOCTYPEPublicIdentifierSingleQuoted;
        char16_t quote = (t.state_ == S::DOCTYPEPublicIdentifierDoubleQuoted || t.state_ == S::DOCTYPESystemIdentifierDoubleQuoted) ? '"' : '\'';
        std::u16string& id = pub ? publicId : systemId;
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == quote) {
          if (pub) SWITCH_TO(AfterDOCTYPEPublicIdentifier);
          SWITCH_TO(AfterDOCTYPESystemIdentifier);
        }
        if (c == 0) {
          error("unexpected-null-character");
          id.push_back(0xFFFD);
          consume();
          continue;
        }
        if (c == '>') {
          error(pub ? "abrupt-doctype-public-identifier" : "abrupt-doctype-system-identifier");
          forceQuirks = true;
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        id.push_back(static_cast<char16_t>(c));
        consume();
        continue;
      }

      // §13.2.5.61, §13.2.5.62
      case S::AfterDOCTYPEPublicIdentifier:
      case S::BetweenDOCTYPEPublicAndSystemIdentifiers: {
        bool after = t.state_ == S::AfterDOCTYPEPublicIdentifier;
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          if (after) SWITCH_TO(BetweenDOCTYPEPublicAndSystemIdentifiers);
          consume();
          continue;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        if (c == '"' || c == '\'') {
          if (after) error("missing-whitespace-between-doctype-public-and-system-identifiers");
          systemMissing = false;
          systemId.clear();
          if (c == '"') SWITCH_TO(DOCTYPESystemIdentifierDoubleQuoted);
          SWITCH_TO(DOCTYPESystemIdentifierSingleQuoted);
        }
        error("missing-quote-before-doctype-system-identifier");
        forceQuirks = true;
        RECONSUME_IN(BogusDOCTYPE);
      }

      // §13.2.5.67
      case S::AfterDOCTYPESystemIdentifier:
        if (eof) {
          error("eof-in-doctype");
          forceQuirks = true;
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ') {
          consume();
          continue;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        error("unexpected-character-after-doctype-system-identifier");
        RECONSUME_IN(BogusDOCTYPE);

      // §13.2.5.68
      case S::BogusDOCTYPE:
        if (eof) {
          emitDoctype();
          emitEOF();
          return;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitDoctype();
          continue;
        }
        if (c == 0) error("unexpected-null-character");
        consume();
        continue;

      // §13.2.5.69
      case S::CDATASection:
        if (eof) {
          error("eof-in-cdata");
          emitEOF();
          return;
        }
        if (c == ']') SWITCH_TO(CDATASectionBracket);
        if (fast && c != 0) {
          if (chars.empty()) {
            charsLine = in.line();
            charsColumn = in.column();
          }
          if (in.consumeRun(chars, kCDATAStops.v)) continue;
        }
        // U+0000 is passed through; the tree builder replaces it in foreign content.
        emitChar(static_cast<char16_t>(c));
        consume();
        continue;

      // §13.2.5.70
      case S::CDATASectionBracket:
        if (!eof && c == ']') SWITCH_TO(CDATASectionEnd);
        emitChar(']');
        RECONSUME_IN(CDATASection);

      // §13.2.5.71
      case S::CDATASectionEnd:
        if (!eof && c == ']') {
          emitChar(']');
          consume();
          continue;
        }
        if (!eof && c == '>') SWITCH_TO(Data);
        emitChars(u"]]");
        RECONSUME_IN(CDATASection);

      // §13.2.5.72 character reference state
      case S::CharacterReference:
        temp.assign(u"&");
        if (!eof && isASCIIAlphanumeric(c)) RECONSUME_IN(NamedCharacterReference);
        if (!eof && c == '#') {
          temp.push_back('#');
          SWITCH_TO(NumericCharacterReference);
        }
        flushCharRef();
        t.state_ = t.returnState_;
        continue;

      // §13.2.5.73
      case S::NamedCharacterReference:
        if (!namedCharacterReference(eof ? InputStream::kNoCharacter : c)) {
          flushChars();
          return;
        }
        continue;

      // §13.2.5.74
      case S::AmbiguousAmpersand:
        if (!eof && isASCIIAlphanumeric(c)) {
          if (charRefInAttribute())
            attrs.back().value.push_back(static_cast<char16_t>(c));
          else
            emitChar(static_cast<char16_t>(c));
          consume();
          continue;
        }
        if (!eof && c == ';') error("unknown-named-character-reference");
        t.state_ = t.returnState_;
        continue;

      // §13.2.5.75
      case S::NumericCharacterReference:
        charRefCode = 0;
        if (!eof && (c == 'x' || c == 'X')) {
          temp.push_back(static_cast<char16_t>(c));
          SWITCH_TO(HexadecimalCharacterReferenceStart);
        }
        RECONSUME_IN(DecimalCharacterReferenceStart);

      // §13.2.5.76, §13.2.5.77
      case S::HexadecimalCharacterReferenceStart:
      case S::DecimalCharacterReferenceStart: {
        bool hex = t.state_ == S::HexadecimalCharacterReferenceStart;
        if (!eof && (hex ? isASCIIHexDigit(c) : isASCIIDigit(c))) {
          if (hex) RECONSUME_IN(HexadecimalCharacterReference);
          RECONSUME_IN(DecimalCharacterReference);
        }
        error("absence-of-digits-in-numeric-character-reference");
        flushCharRef();
        t.state_ = t.returnState_;
        continue;
      }

      // §13.2.5.78, §13.2.5.79
      case S::HexadecimalCharacterReference:
      case S::DecimalCharacterReference: {
        bool hex = t.state_ == S::HexadecimalCharacterReference;
        if (!eof && (hex ? isASCIIHexDigit(c) : isASCIIDigit(c))) {
          // Saturate above the Unicode range so huge numbers stay "outside".
          if (charRefCode <= 0x10FFFF) charRefCode = charRefCode * (hex ? 16 : 10) + static_cast<uint32_t>(hexDigitValue(c));
          consume();
          continue;
        }
        if (!eof && c == ';') SWITCH_TO(NumericCharacterReferenceEnd);
        error("missing-semicolon-after-character-reference");
        RECONSUME_IN(NumericCharacterReferenceEnd);
      }

      // §13.2.5.80
      case S::NumericCharacterReferenceEnd:
        numericCharacterReferenceEnd();
        continue;

      // §13.2.5.72 (PI) processing instruction open state.
      case S::ProcessingInstructionOpen:
        if (eof) {
          error("eof-in-processing-instruction");
          emitEOF();
          return;
        }
        if (isASCIIAlpha(c) || c == '_') RECONSUME_IN(ProcessingInstructionTarget);
        error("invalid-first-character-of-processing-instruction-target");
        // "Convert the temporary buffer to a comment": "?" + the buffer.
        startComment();
        comment = u"?" + temp;
        RECONSUME_IN(BogusComment);

      // processing instruction target state.
      case S::ProcessingInstructionTarget:
        if (eof) {
          error("eof-in-processing-instruction");
          emitEOF();
          return;
        }
        if (c == '\t' || c == '\n' || c == '\f' || c == ' ' || c == '?' || c == '>') {
          if (equalIgnoringASCIICase(StringView(temp), u"xml") || equalIgnoringASCIICase(StringView(temp), u"xml-stylesheet")) {
            error("disallowed-processing-instruction-target");
            startComment();
            comment = u"?" + temp;
            RECONSUME_IN(BogusComment);
          }
          kind = Token::Type::ProcessingInstruction;
          comment.clear();  // the data
          RECONSUME_IN(AfterProcessingInstructionTarget);
        }
        if (isASCIIAlphanumeric(c) || c == '-' || c == '_') {
          temp.push_back(static_cast<char16_t>(c));
          consume();
          continue;
        }
        error("invalid-processing-instruction-target");
        startComment();
        comment = u"?" + temp;
        RECONSUME_IN(BogusComment);

      // after processing instruction target state.
      case S::AfterProcessingInstructionTarget:
        if (!eof && (c == '\t' || c == '\n' || c == '\f' || c == ' ')) {
          consume();
          continue;
        }
        RECONSUME_IN(ProcessingInstructionData);

      // processing instruction data state.
      case S::ProcessingInstructionData:
        if (eof) {
          error("eof-in-processing-instruction");
          emitEOF();
          return;
        }
        if (c == '?') SWITCH_TO(ProcessingInstructionQuestionable);
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitProcessingInstruction();
          continue;
        }
        if (c == 0) {
          error("unexpected-null-character");
          comment.push_back(0xFFFD);
        } else {
          comment.push_back(static_cast<char16_t>(c));
        }
        consume();
        continue;

      // processing instruction questionable state.
      case S::ProcessingInstructionQuestionable:
        if (eof) {
          error("eof-in-processing-instruction");
          emitEOF();
          return;
        }
        if (c == '>') {
          consume();
          t.state_ = S::Data;
          emitProcessingInstruction();
          continue;
        }
        comment.push_back('?');
        RECONSUME_IN(ProcessingInstructionData);
    }
  }
}

#undef SWITCH_TO
#undef RECONSUME_IN

// §13.2.5.73 named character reference state. Returns false when the decision
// needs input that has not arrived yet (nothing is consumed then).
bool Tokenizer::Impl::namedCharacterReference(int) {
  bool final = in.endOfFileMarked() && !in.hasInsertionPoint();
  // The lookahead sees the raw characters up to the end of the current
  // segment; entity names are ASCII, so newline normalization is moot.
  StringView avail = in.view(in.position(), in.position() + in.remaining());
  EntityMatch m = longestEntityMatch(avail, final);
  if (m.status == EntityMatch::Status::NeedMoreInput) return false;
  if (m.status == EntityMatch::Status::NoMatch) {
    flushCharRef();
    t.state_ = TokenizerState::AmbiguousAmpersand;
    return true;
  }
  bool semicolon = m.entry->name[m.length - 1] == ';';
  if (charRefInAttribute() && !semicolon) {
    if (m.length >= avail.size() && !final) return false;  // need the next character
    char16_t next = m.length < avail.size() ? avail[m.length] : 0;
    if (m.length < avail.size() && (next == '=' || isASCIIAlphanumeric(next))) {
      // "For historical reasons": the reference is left as written.
      temp.append(avail.substr(0, m.length));
      in.advanceASCII(m.length);
      flushCharRef();
      t.state_ = t.returnState_;
      return true;
    }
  }
  in.advanceASCII(m.length);
  if (!semicolon) error("missing-semicolon-after-character-reference");
  temp.clear();
  appendUtf16(temp, m.entry->first);
  if (m.entry->second) appendUtf16(temp, m.entry->second);
  flushCharRef();
  t.state_ = t.returnState_;
  return true;
}

// §13.2.5.80 numeric character reference end state.
void Tokenizer::Impl::numericCharacterReferenceEnd() {
  uint32_t code = charRefCode;
  if (code == 0) {
    error("null-character-reference");
    code = 0xFFFD;
  } else if (code > 0x10FFFF) {
    error("character-reference-outside-unicode-range");
    code = 0xFFFD;
  } else if (isSurrogate(code)) {
    error("surrogate-character-reference");
    code = 0xFFFD;
  } else if (isNoncharacter(code)) {
    error("noncharacter-character-reference");
  } else if (code == 0x0D || (isControl(code) && !isASCIIWhitespace(code))) {
    error("control-character-reference");
    if (code >= 0x80 && code <= 0x9F) code = kC1Replacements[code - 0x80];
  }
  temp.clear();
  appendUtf16(temp, code);
  flushCharRef();
  t.state_ = t.returnState_;
}

}  // namespace web::html
