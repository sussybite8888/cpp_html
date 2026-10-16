// CSS Syntax 3 §5 parsing algorithms (with nested rules per the 2024 editor's
// draft), driving a ParserHandler instead of building a generic AST.
#pragma once

#include <cstdint>

#include "base/string.h"
#include "css/parser/token_range.h"
#include "css/parser/tokenizer.h"

namespace web::css {

// What the handler wants done with an at-rule's {} block.
enum class AtRuleBlock : uint8_t { Ignore, Statement, RuleList, DeclarationList, StyleBlock /* decls + nested rules */,
                                   KeyframeList };

class ParserHandler {
 public:
  virtual ~ParserHandler() = default;
  // Returning Ignore (or Statement for a rule that has a block) skips the block
  // and calls ignoredBlock(); endAtRule() is called for every startAtRule().
  virtual AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool hasBlock, bool nested) = 0;
  virtual void endAtRule() = 0;
  // false: skip its block (ignoredBlock() then receives it; endQualifiedRule() is not called).
  virtual bool startQualifiedRule(TokenRange prelude, bool nested) = 0;
  virtual void endQualifiedRule() = 0;
  // `value` has leading/trailing whitespace and the !important suffix removed.
  virtual void declaration(StringView name, TokenRange value, bool important, uint32_t sourceOffset) = 0;
  // `what`: "invalid" (dropped rule or declaration), "empty", "extra-input", or
  // a more specific description.
  virtual void parseError(uint32_t sourceOffset, const char* what) {}
  // The contents of a block the handler declined (tooling and the conformance runner).
  virtual void ignoredBlock(TokenRange contents) {}
};

void parseStylesheet(const TokenizedText&, ParserHandler&);           // §5.3.3
void parseRuleList(TokenRange, ParserHandler&, bool nested);           // @media blocks etc.
void parseBlockContents(TokenRange, ParserHandler&);                   // §5.4.4: declarations + nested rules
bool parseSingleRule(TokenRange, ParserHandler&);                      // §5.3.5 (insertRule)
bool parseSingleDeclaration(TokenRange, ParserHandler&);               // §5.3.6 (CSS.supports(decl), setProperty)
void parseDeclarationList(TokenRange, ParserHandler&);                 // style="" attribute

// Maximum depth of nested {} blocks the parser descends into (ARCHITECTURE.md
// §2.4); deeper blocks are skipped as invalid.
inline constexpr int kMaxBlockNesting = 256;

}  // namespace web::css
