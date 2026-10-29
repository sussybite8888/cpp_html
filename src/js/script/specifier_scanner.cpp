// Module request scanner and event handler body check (see the header).
// Pure C++.
#include "js/script/specifier_scanner.h"

#include <cstdint>
#include <deque>

#include "base/utf.h"

namespace web::js {

namespace {

enum class Kind : uint8_t { Ident, String, Punct, Number, Template, Regex, End };

struct Token {
  Kind kind = Kind::End;
  std::string text;  // identifier name, decoded string value, or punctuator
};

bool isIdentStart(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '$' || c == '_' || c == '\\' || c >= 0x80;
}
bool isIdentPart(unsigned char c) { return isIdentStart(c) || (c >= '0' && c <= '9'); }
bool isLineTerminator(unsigned char c) { return c == '\n' || c == '\r'; }

// ECMA-262 §12: after these keywords an expression starts, so `/` begins a
// regular expression literal; after any other identifier it is division.
bool keywordPrecedesExpression(const std::string& word) {
  static const char* const kWords[] = {"return", "typeof", "instanceof", "in",   "of",    "new",   "delete",
                                       "void",   "throw",  "case",       "do",   "else",  "yield", "await",
                                       "extends"};
  for (const char* w : kWords)
    if (word == w) return true;
  return false;
}

class Lexer {
 public:
  explicit Lexer(std::string_view s) : s_(s) {}

  bool failed() const { return failed_; }
  // Brackets closed that were never opened (or closed by the wrong kind).
  bool mismatched() const { return mismatched_; }
  bool balanced() const { return stack_.empty() && templates_.empty(); }

  Token next() {
    Token t = lex();
    if (t.kind == Kind::Punct && t.text.size() == 1) track(t.text[0]);
    if (t.kind != Kind::End) {
      bool afterHeader = false;  // `if (...) /re/`: the `)` ends a statement header
      if (t.kind == Kind::Punct && t.text == "(") {
        parenHeaders_.push_back(previousWord_ == "if" || previousWord_ == "while" || previousWord_ == "for" ||
                                previousWord_ == "with");
      } else if (t.kind == Kind::Punct && t.text == ")" && !parenHeaders_.empty()) {
        afterHeader = parenHeaders_.back();
        parenHeaders_.pop_back();
      }
      regexAllowed_ = t.kind == Kind::Punct ? afterHeader || !(t.text == ")" || t.text == "]" || t.text == "++" || t.text == "--")
                      : t.kind == Kind::Ident ? keywordPrecedesExpression(t.text)
                                              : false;
      previousWord_ = t.kind == Kind::Ident ? t.text : std::string();
      atLineStart_ = false;
    }
    return t;
  }

 private:
  void track(char c) {
    if (c == '(' || c == '[' || c == '{') {
      stack_.push_back(c);
    } else if (c == ')' || c == ']' || c == '}') {
      char open = c == ')' ? '(' : c == ']' ? '[' : '{';
      if (stack_.empty() || stack_.back() != open) {
        mismatched_ = true;
        return;
      }
      stack_.pop_back();
    }
  }

  bool skipTrivia() {
    while (i_ < s_.size()) {
      unsigned char c = s_[i_];
      if (isLineTerminator(c)) {
        atLineStart_ = true;
        ++i_;
      } else if (c == ' ' || c == '\t' || c == '\f' || c == '\v') {
        ++i_;
      } else if (c == '/' && i_ + 1 < s_.size() && s_[i_ + 1] == '/') {
        skipLine();
      } else if (c == '/' && i_ + 1 < s_.size() && s_[i_ + 1] == '*') {
        size_t end = s_.find("*/", i_ + 2);
        if (end == std::string_view::npos) return fail();
        for (size_t k = i_; k < end; ++k)
          if (isLineTerminator(s_[k])) atLineStart_ = true;
        i_ = end + 2;
      } else if (s_.compare(i_, 4, "<!--") == 0) {
        skipLine();  // ECMA-262 §B.1.1 SingleLineHTMLOpenComment
      } else if (atLineStart_ && s_.compare(i_, 3, "-->") == 0) {
        skipLine();  // §B.1.1 HTMLCloseComment at the start of a line
      } else if (c == 0xE2 && i_ + 2 < s_.size() && static_cast<unsigned char>(s_[i_ + 1]) == 0x80 &&
                 (static_cast<unsigned char>(s_[i_ + 2]) == 0xA8 || static_cast<unsigned char>(s_[i_ + 2]) == 0xA9)) {
        atLineStart_ = true;  // U+2028 / U+2029
        i_ += 3;
      } else {
        return true;
      }
    }
    return true;
  }

  void skipLine() {
    while (i_ < s_.size() && !isLineTerminator(s_[i_])) ++i_;
  }

  bool fail() {
    failed_ = true;
    i_ = s_.size();
    return false;
  }

  // ECMA-262 §12.9.4.1 escape sequences, enough for module specifiers.
  void appendEscape(std::string& out) {
    if (i_ >= s_.size()) return;
    char c = s_[i_++];
    auto hex = [&](size_t n) -> int64_t {
      int64_t v = 0;
      for (size_t k = 0; k < n; ++k) {
        if (i_ >= s_.size()) return -1;
        char h = s_[i_++];
        int d = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
      }
      return v;
    };
    int64_t cp = -1;
    switch (c) {
      case 'n': out += '\n'; return;
      case 't': out += '\t'; return;
      case 'r': out += '\r'; return;
      case 'b': out += '\b'; return;
      case 'f': out += '\f'; return;
      case 'v': out += '\v'; return;
      case '0': out += '\0'; return;
      case '\r':
        if (i_ < s_.size() && s_[i_] == '\n') ++i_;
        return;
      case '\n': return;  // line continuation
      case 'x': cp = hex(2); break;
      case 'u':
        if (i_ < s_.size() && s_[i_] == '{') {
          ++i_;
          cp = 0;
          while (i_ < s_.size() && s_[i_] != '}' && cp >= 0 && cp <= 0x10FFFF) {
            size_t before = i_;
            int64_t d = hex(1);
            cp = d < 0 ? -1 : cp * 16 + d;
            if (d < 0) i_ = before + 1;
          }
          if (i_ < s_.size()) ++i_;
        } else {
          cp = hex(4);
        }
        break;
      default: out += c; return;
    }
    if (cp >= 0 && cp <= 0x10FFFF) appendUtf8(out, static_cast<CodePoint>(cp));
  }

  Token lexString(char quote) {
    Token t;
    t.kind = Kind::String;
    ++i_;
    while (i_ < s_.size() && s_[i_] != quote) {
      char c = s_[i_];
      if (isLineTerminator(c)) {
        fail();
        return t;
      }
      if (c == '\\') {
        ++i_;
        appendEscape(t.text);
      } else {
        t.text += c;
        ++i_;
      }
    }
    if (i_ >= s_.size()) {
      fail();
      return t;
    }
    ++i_;
    return t;
  }

  // Template characters up to the closing backquote (the template ends) or a
  // `${` (a substitution starts; its closing brace resumes the template).
  Token lexTemplateRest() {
    Token t;
    t.kind = Kind::Template;
    while (i_ < s_.size()) {
      char c = s_[i_];
      if (c == '\\') {
        i_ += 2;
      } else if (c == '`') {
        ++i_;
        return t;
      } else if (c == '$' && i_ + 1 < s_.size() && s_[i_ + 1] == '{') {
        i_ += 2;
        templates_.push_back(stack_.size());
        stack_.push_back('$');
        return t;
      } else {
        ++i_;
      }
    }
    fail();
    return t;
  }

  Token lexRegex() {
    Token t;
    t.kind = Kind::Regex;
    ++i_;
    bool inClass = false;
    while (i_ < s_.size()) {
      char c = s_[i_];
      if (isLineTerminator(c)) break;
      if (c == '\\') {
        i_ += 2;
        continue;
      }
      ++i_;
      if (c == '[') inClass = true;
      else if (c == ']') inClass = false;
      else if (c == '/' && !inClass) {
        while (i_ < s_.size() && isIdentPart(s_[i_])) ++i_;  // flags
        return t;
      }
    }
    fail();
    return t;
  }

  Token lex() {
    Token t;
    if (!skipTrivia() || i_ >= s_.size()) return t;
    unsigned char c = s_[i_];
    if (c == '"' || c == '\'') return lexString(static_cast<char>(c));
    if (c == '`') {
      ++i_;
      return lexTemplateRest();
    }
    if (c == '}' && !templates_.empty() && templates_.back() == stack_.size() - 1) {
      ++i_;  // the end of a substitution: the template resumes
      templates_.pop_back();
      stack_.pop_back();
      return lexTemplateRest();
    }
    if ((c >= '0' && c <= '9') || (c == '.' && i_ + 1 < s_.size() && s_[i_ + 1] >= '0' && s_[i_ + 1] <= '9')) {
      t.kind = Kind::Number;
      while (i_ < s_.size()) {
        char d = s_[i_];
        if (((d == '+' || d == '-') && (s_[i_ - 1] == 'e' || s_[i_ - 1] == 'E')) || isIdentPart(d) || d == '.') {
          ++i_;
        } else {
          break;
        }
      }
      return t;
    }
    if (isIdentStart(c)) {
      t.kind = Kind::Ident;
      while (i_ < s_.size() && isIdentPart(s_[i_])) t.text += s_[i_++];
      return t;
    }
    if (c == '/' && regexAllowed_) return lexRegex();
    t.kind = Kind::Punct;
    if ((c == '+' || c == '-') && i_ + 1 < s_.size() && s_[i_ + 1] == static_cast<char>(c)) {
      t.text = std::string(2, static_cast<char>(c));
      i_ += 2;
      return t;
    }
    t.text = std::string(1, static_cast<char>(c));
    ++i_;
    return t;
  }

  std::string_view s_;
  size_t i_ = 0;
  bool failed_ = false;
  bool mismatched_ = false;
  bool regexAllowed_ = true;
  bool atLineStart_ = true;
  std::string previousWord_;
  std::vector<bool> parenHeaders_;  // per open `(`: an if/while/for/with header
  std::vector<char> stack_;       // open brackets; '$' for a template substitution
  std::vector<size_t> templates_;  // stack_ depth of each open substitution
};

class Scanner {
 public:
  Scanner(std::string_view source, size_t limit) : lexer_(source), limit_(limit) {}

  std::vector<ScannedModuleRequest> run() {
    for (size_t i = 0; tok(i) && out_.size() < limit_; ++i) {
      discardBefore(i > 0 ? i - 1 : 0);
      const Token t = *tok(i);
      if (t.kind != Kind::Ident || (t.text != "import" && t.text != "export")) continue;
      if (isPunct(i - 1, ".") || isPunct(i - 1, "?")) continue;  // obj.import / obj?.import: a property name
      if (t.text == "import")
        scanImport(i + 1);
      else
        scanExport(i + 1);
    }
    return std::move(out_);
  }

 private:
  // Token `i`, lexed on demand; tokens behind the scan position are dropped,
  // so memory stays bounded by the lookahead (hostile sources stay cheap).
  const Token* tok(size_t i) {
    if (i < base_ || i == static_cast<size_t>(-1)) return nullptr;
    while (i >= base_ + window_.size()) {
      if (done_) return nullptr;
      Token t = lexer_.next();
      if (t.kind == Kind::End) {
        done_ = true;
        return nullptr;
      }
      window_.push_back(std::move(t));
    }
    return &window_[i - base_];
  }
  void discardBefore(size_t i) {
    while (base_ < i && !window_.empty()) {
      window_.pop_front();
      ++base_;
    }
  }
  bool isPunct(size_t i, const char* p) {
    const Token* t = tok(i);
    return t && t->kind == Kind::Punct && t->text == p;
  }
  bool isIdent(size_t i, const char* w) {
    const Token* t = tok(i);
    return t && t->kind == Kind::Ident && t->text == w;
  }
  bool isString(size_t i) {
    const Token* t = tok(i);
    return t && t->kind == Kind::String;
  }

  // A token that can appear in an ImportClause / NamedExports (names,
  // braces, commas, `*`, string export names), but no other import/export:
  // every scan stops early, so the work stays linear in the source.
  bool clauseToken(size_t k) {
    const Token* t = tok(k);
    if (!t) return false;
    if (t->kind == Kind::String) return true;
    if (t->kind == Kind::Ident) return t->text != "import" && t->text != "export";
    return t->kind == Kind::Punct && (t->text == "{" || t->text == "}" || t->text == "," || t->text == "*");
  }

  // ECMA-262 §16.2.2 ImportDeclaration / ImportCall.
  void scanImport(size_t i) {
    if (isPunct(i, "(")) {  // import(specifier [, options])
      if (!isString(i + 1)) return;
      ScannedModuleRequest r;
      r.specifier = tok(i + 1)->text;
      r.dynamic = true;
      size_t k = i + 2;
      if (isPunct(k, ",") && isPunct(k + 1, "{") && isIdent(k + 2, "with") && isPunct(k + 3, ":"))
        attributes(k + 4, r);
      out_.push_back(std::move(r));
      return;
    }
    if (isPunct(i, ".")) return;  // import.meta
    if (isString(i)) {            // import "specifier"
      request(i);
      return;
    }
    // import <clause> from "specifier": the clause is identifiers, `*`,
    // `as`, commas and one braced list.
    for (size_t k = i, n = 0; tok(k) && n < 4096; ++k, ++n) {
      if (isIdent(k, "from") && isString(k + 1)) {
        request(k + 1);
        return;
      }
      if (!clauseToken(k)) return;
    }
  }

  // §16.2.3 ExportDeclaration: export * [as x] from "s" / export {...} from "s".
  void scanExport(size_t i) {
    size_t k = i;
    if (isPunct(k, "*")) {
      ++k;
      if (isIdent(k, "as")) k += 2;
    } else if (isPunct(k, "{")) {
      int depth = 0;
      for (size_t n = 0; tok(k) && n < 4096; ++k, ++n) {
        if (n > 0 && !clauseToken(k)) return;
        if (isPunct(k, "{")) ++depth;
        if (isPunct(k, "}") && --depth == 0) break;
      }
      ++k;
    } else {
      return;
    }
    if (isIdent(k, "from") && isString(k + 1)) request(k + 1);
  }

  void request(size_t stringIndex) {
    ScannedModuleRequest r;
    r.specifier = tok(stringIndex)->text;
    size_t k = stringIndex + 1;
    if ((isIdent(k, "with") || isIdent(k, "assert")) && isPunct(k + 1, "{")) attributes(k + 1, r);
    out_.push_back(std::move(r));
  }

  // §16.2.2 WithClause: { key: "value", ... } (keys are names or strings).
  void attributes(size_t brace, ScannedModuleRequest& r) {
    if (!isPunct(brace, "{")) return;
    size_t k = brace + 1;
    while (tok(k + 2) && !isPunct(k, "}")) {
      if (!isPunct(k + 1, ":") || !isString(k + 2)) return;
      const Token key = *tok(k);
      if (key.kind != Kind::Ident && key.kind != Kind::String) return;
      if (key.text == "type") {
        r.type = tok(k + 2)->text;
        r.hasType = true;
      } else {
        r.otherAttributes = true;
      }
      k += 3;
      if (isPunct(k, ",")) ++k;
    }
  }

  Lexer lexer_;
  size_t limit_;
  std::deque<Token> window_;
  size_t base_ = 0;  // the index of window_.front()
  bool done_ = false;
  std::vector<ScannedModuleRequest> out_;
};

}  // namespace

std::vector<ScannedModuleRequest> scanModuleRequests(std::string_view utf8Source, size_t limit) {
  return Scanner(utf8Source, limit).run();
}

bool isSelfContainedFunctionBody(std::string_view utf8Body) {
  Lexer lexer(utf8Body);
  for (Token t = lexer.next(); t.kind != Kind::End; t = lexer.next()) {
    if (lexer.mismatched()) return false;
  }
  return !lexer.failed() && !lexer.mismatched() && lexer.balanced();
}

}  // namespace web::js
