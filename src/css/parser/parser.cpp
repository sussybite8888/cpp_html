// CSS Syntax 3 §5 (editor's draft 2024, with nesting): consume a
// stylesheet's contents, an at-rule, a qualified rule, a block's contents and
// a declaration, delivering rules and declarations to a ParserHandler.
#include "css/parser/parser.h"

#include "base/string_utils.h"

namespace web::css {

namespace {

bool isImportantIdent(const Token& t) {
  return t.type == TokenType::Ident && equalIgnoringASCIICase(t.value, u"important");
}

class Parser {
 public:
  explicit Parser(ParserHandler& h) : h_(h) {}

  // §5.4.1 "consume a stylesheet's contents" (topLevel) / list of rules.
  void consumeRuleList(TokenRange& r, bool topLevel, bool nested) {
    while (true) {
      const Token& t = r.peek();
      switch (t.type) {
        case TokenType::EndOfFile: return;
        case TokenType::Whitespace: r.consume(); continue;
        case TokenType::CDO:
        case TokenType::CDC:
          if (topLevel) {
            r.consume();
            continue;
          }
          break;
        case TokenType::AtKeyword: consumeAtRule(r, nested); continue;
        default: break;
      }
      consumeQualifiedRule(r, false, nested);
    }
  }

  // §5.4.2 "consume an at-rule".
  void consumeAtRule(TokenRange& r, bool nested) {
    const Token& kw = r.consume();
    const Token* preludeBegin = r.begin();
    const Token* preludeEnd = nullptr;
    bool hasBlock = false;
    while (true) {
      const Token& t = r.peek();
      if (t.type == TokenType::Semicolon) {
        preludeEnd = r.begin();
        r.consume();
        break;
      }
      if (t.type == TokenType::EndOfFile) {
        preludeEnd = r.begin();
        break;
      }
      if (t.type == TokenType::RightBrace && nested) {
        preludeEnd = r.begin();
        break;
      }
      if (t.type == TokenType::LeftBrace) {
        preludeEnd = r.begin();
        hasBlock = true;
        break;
      }
      r.consumeComponentValue();
    }
    TokenRange prelude(r.base(), preludeBegin, preludeEnd);
    AtRuleBlock mode = h_.startAtRule(kw.value, prelude, hasBlock, inStyleRule_);
    if (hasBlock) {
      TokenRange inside = r.consumeBlock();
      handleAtRuleBlock(mode, inside, kw.offset);
    }
    h_.endAtRule();
  }

  void handleAtRuleBlock(AtRuleBlock mode, TokenRange inside, uint32_t offset) {
    if (mode == AtRuleBlock::Ignore || mode == AtRuleBlock::Statement || depth_ >= kMaxBlockNesting) {
      if (depth_ >= kMaxBlockNesting) h_.parseError(offset, "invalid");
      h_.ignoredBlock(inside);
      return;
    }
    ++depth_;
    switch (mode) {
      case AtRuleBlock::RuleList: consumeRuleList(inside, false, inStyleRule_); break;
      case AtRuleBlock::KeyframeList: consumeRuleList(inside, false, false); break;
      case AtRuleBlock::DeclarationList: consumeBlockContents(inside, false); break;
      case AtRuleBlock::StyleBlock: consumeBlockContents(inside, true); break;
      default: break;
    }
    --depth_;
  }

  // §5.4.3 "consume a qualified rule". Returns false when nothing was produced.
  bool consumeQualifiedRule(TokenRange& r, bool stopAtSemicolon, bool nested) {
    const Token* preludeBegin = r.begin();
    uint32_t offset = r.peek().offset;
    while (true) {
      const Token& t = r.peek();
      if (t.type == TokenType::EndOfFile) {
        h_.parseError(offset, "invalid");
        return false;
      }
      if (t.type == TokenType::Semicolon && stopAtSemicolon) {
        h_.parseError(offset, "invalid");
        return false;
      }
      if (t.type == TokenType::RightBrace) {
        h_.parseError(t.offset, "invalid");
        if (nested) return false;
        r.consume();
        continue;
      }
      if (t.type == TokenType::LeftBrace) {
        TokenRange prelude(r.base(), preludeBegin, r.begin());
        if (startsWithCustomPropertyName(prelude)) {
          // "--foo: {...}" is a bad declaration, not a rule.
          h_.parseError(offset, "invalid");
          if (nested) {
            consumeBadDeclarationRemnants(r);
          } else {
            r.consumeBlock();
          }
          return false;
        }
        TokenRange inside = r.consumeBlock();
        if (depth_ >= kMaxBlockNesting) {
          h_.parseError(offset, "invalid");
          h_.ignoredBlock(inside);
          return true;
        }
        if (!h_.startQualifiedRule(prelude, inStyleRule_)) {
          h_.ignoredBlock(inside);
          return true;
        }
        ++depth_;
        bool saved = inStyleRule_;
        inStyleRule_ = true;
        consumeBlockContents(inside, true);
        inStyleRule_ = saved;
        --depth_;
        h_.endQualifiedRule();
        return true;
      }
      r.consumeComponentValue();
    }
  }

  static bool startsWithCustomPropertyName(TokenRange prelude) {
    prelude.consumeWhitespace();
    const Token& name = prelude.consume();
    if (name.type != TokenType::Ident || name.value.size() < 2 || name.value[0] != '-' || name.value[1] != '-')
      return false;
    prelude.consumeWhitespace();
    return prelude.peek().type == TokenType::Colon;
  }

  // §5.4.4 "consume a block's contents". allowRules = false is the
  // declaration-list form (@font-face, @page, style attributes): a token
  // sequence that is not a declaration is skipped to the next ';'.
  void consumeBlockContents(TokenRange& r, bool allowRules) {
    while (true) {
      const Token& t = r.peek();
      switch (t.type) {
        case TokenType::EndOfFile: return;
        case TokenType::Whitespace:
        case TokenType::Semicolon: r.consume(); continue;
        case TokenType::AtKeyword: consumeAtRule(r, true); continue;
        default: break;
      }
      TokenRange mark = r;
      if (consumeDeclaration(r, true, true)) continue;
      r = mark;
      if (allowRules) {
        consumeQualifiedRule(r, true, true);
      } else {
        h_.parseError(t.offset, "invalid");
        consumeBadDeclarationRemnants(r);
      }
    }
  }

  // §5.4.6 "consume a declaration". On success the declaration was delivered.
  bool consumeDeclaration(TokenRange& r, bool stopAtSemicolon, bool nested) {
    const Token& name = r.peek();
    if (name.type != TokenType::Ident) return false;
    r.consume();
    r.consumeWhitespace();
    if (r.peek().type != TokenType::Colon) return false;
    r.consume();
    r.consumeWhitespace();
    const Token* valueBegin = r.begin();
    while (true) {
      const Token& t = r.peek();
      if (t.type == TokenType::EndOfFile) break;
      if (stopAtSemicolon && t.type == TokenType::Semicolon) break;
      if (nested && t.type == TokenType::RightBrace) break;
      r.consumeComponentValue();
    }
    const Token* valueEnd = r.begin();
    if (stopAtSemicolon && r.peek().type == TokenType::Semicolon) r.consume();
    // "!important": the last two non-whitespace tokens are '!' and an ASCII
    // case-insensitive "important" ident.
    bool important = false;
    const Token* e = valueEnd;
    while (e > valueBegin && e[-1].type == TokenType::Whitespace) --e;
    if (e > valueBegin && isImportantIdent(e[-1])) {
      const Token* bang = e - 1;
      while (bang > valueBegin && bang[-1].type == TokenType::Whitespace) --bang;
      if (bang > valueBegin && bang[-1].isDelim('!')) {
        important = true;
        valueEnd = bang - 1;
      }
    }
    TokenRange value = TokenRange(r.base(), valueBegin, valueEnd).trimmed();
    // A top-level {} block mixed with other values cannot be a declaration
    // (it is a nested rule such as "a:hover {...}"); custom properties are exempt.
    bool custom = name.value.size() >= 2 && name.value[0] == '-' && name.value[1] == '-';
    bool hasBraceBlock = false, hasOther = false;
    for (TokenRange v = value; !custom && !v.atEnd();) {
      bool brace = v.peek().type == TokenType::LeftBrace;
      bool ws = v.peek().type == TokenType::Whitespace;
      v.consumeComponentValue();
      if (brace) {
        hasBraceBlock = true;
      } else if (!ws) {
        hasOther = true;
      }
    }
    if (hasBraceBlock && hasOther) return false;
    h_.declaration(name.value, value, important, name.offset);
    return true;
  }

  // §5.4.7 "consume the remnants of a bad declaration".
  void consumeBadDeclarationRemnants(TokenRange& r) {
    while (true) {
      const Token& t = r.peek();
      if (t.type == TokenType::EndOfFile) return;
      if (t.type == TokenType::Semicolon) {
        r.consume();
        return;
      }
      if (t.type == TokenType::RightBrace) return;
      r.consumeComponentValue();
    }
  }

  void setInStyleRule(bool v) { inStyleRule_ = v; }

 private:
  ParserHandler& h_;
  int depth_ = 0;
  bool inStyleRule_ = false;
};

// Swallows everything: used to measure a single rule before delivering it.
class NullHandler final : public ParserHandler {
 public:
  AtRuleBlock startAtRule(StringView, TokenRange, bool, bool) override { return AtRuleBlock::Ignore; }
  void endAtRule() override {}
  bool startQualifiedRule(TokenRange, bool) override { return false; }
  void endQualifiedRule() override {}
  void declaration(StringView, TokenRange, bool, uint32_t) override {}
  void parseError(uint32_t, const char*) override { errors++; }
  int errors = 0;
};

}  // namespace

// §5.3.3 "parse a stylesheet".
void parseStylesheet(const TokenizedText& text, ParserHandler& h) {
  TokenRange r = text.range();
  Parser(h).consumeRuleList(r, true, false);
}

void parseRuleList(TokenRange r, ParserHandler& h, bool nested) {
  Parser p(h);
  p.setInStyleRule(nested);
  p.consumeRuleList(r, false, nested);
}

void parseBlockContents(TokenRange r, ParserHandler& h) {
  Parser p(h);
  p.setInStyleRule(true);
  p.consumeBlockContents(r, true);
}

void parseDeclarationList(TokenRange r, ParserHandler& h) {
  Parser(h).consumeBlockContents(r, false);
}

// §5.3.5 "parse a rule": exactly one rule, surrounded by optional whitespace.
bool parseSingleRule(TokenRange r, ParserHandler& h) {
  r.consumeWhitespace();
  if (r.atEnd()) {
    h.parseError(r.peek().offset, "empty");
    return false;
  }
  TokenRange probe = r;
  NullHandler null;
  Parser dry(null);
  bool produced = true;
  if (probe.peek().type == TokenType::AtKeyword) {
    dry.consumeAtRule(probe, false);
  } else {
    produced = dry.consumeQualifiedRule(probe, false, false);
  }
  if (!produced) {
    h.parseError(r.peek().offset, "invalid");
    return false;
  }
  probe.consumeWhitespace();
  if (!probe.atEnd()) {
    h.parseError(probe.peek().offset, "extra-input");
    return false;
  }
  TokenRange rule = r.until(probe.begin());
  Parser p(h);
  if (rule.peek().type == TokenType::AtKeyword) {
    p.consumeAtRule(rule, false);
  } else {
    p.consumeQualifiedRule(rule, false, false);
  }
  return true;
}

// §5.3.6 "parse a declaration": the value runs to the end of the input.
bool parseSingleDeclaration(TokenRange r, ParserHandler& h) {
  r.consumeWhitespace();
  if (r.atEnd()) {
    h.parseError(r.peek().offset, "empty");
    return false;
  }
  uint32_t offset = r.peek().offset;
  if (!Parser(h).consumeDeclaration(r, false, false)) {
    h.parseError(offset, "invalid");
    return false;
  }
  return true;
}

}  // namespace web::css
