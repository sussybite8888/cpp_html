// CSS Syntax 3 §3-§4 tokenizer, TokenRange and §9 serialization.
#include "css/parser/tokenizer.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

RefPtr<const TokenizedText> tok(const char* s) { return TokenizedText::tokenize(String::fromUtf8(s).view()); }

}  // namespace

TEST(CSSTokenizer, Preprocess) {
  EXPECT_EQ(preprocessInput(u"a\r\nb\rc\fd"), String(u"a\nb\nc\nd"));
  std::u16string raw = u"x";
  raw.push_back(0);
  raw.push_back(0xD800);   // lone surrogate
  EXPECT_EQ(preprocessInput(raw), String(u"x��"));
}

TEST(CSSTokenizer, CommentsProduceNoTokens) {
  auto t = tok("a/* c */b /* unterminated");
  ASSERT_EQ(t->tokens().size(), 4u);
  EXPECT_EQ(t->tokens()[0].value, StringView(u"a"));
  EXPECT_EQ(t->tokens()[1].value, StringView(u"b"));
  EXPECT_TRUE(t->tokens()[2].type == TokenType::Whitespace);
  EXPECT_TRUE(t->tokens().back().type == TokenType::EndOfFile);
}

TEST(CSSTokenizer, Escapes) {
  auto t = tok("\\41 B \\31 23 \\\n x\\");
  EXPECT_EQ(t->tokens()[0].value, StringView(u"AB"));    // hex escape eats one whitespace
  EXPECT_EQ(t->tokens()[2].value, StringView(u"123"));
  EXPECT_TRUE(t->tokens()[4].isDelim('\\'));           // backslash-newline is not an escape
  auto s = tok("\"a\\\nb\\\"c\\0\"");
  EXPECT_EQ(s->tokens()[0].value, StringView(u"ab\"c�"));
  auto big = tok("\\110000 \\D800");
  EXPECT_EQ(big->tokens()[0].value, StringView(u"��"));
}

TEST(CSSTokenizer, Numbers) {
  auto t = tok("12 +3.5 -.5e2 1e 7% 10px -0 1E+2x");
  const auto& k = t->tokens();
  EXPECT_TRUE(k[0].type == TokenType::Number && k[0].numericKind == NumericKind::Integer && k[0].number == 12);
  EXPECT_TRUE(k[2].hasSign && k[2].number == 3.5 && k[2].numericKind == NumericKind::Number);
  EXPECT_EQ(k[4].number, -50.0);
  EXPECT_TRUE(k[6].type == TokenType::Dimension && k[6].unit == StringView(u"e"));
  EXPECT_TRUE(k[8].type == TokenType::Percentage && k[8].number == 7);
  EXPECT_TRUE(k[10].type == TokenType::Dimension && k[10].unit == StringView(u"px"));
  EXPECT_TRUE(k[12].hasSign && k[12].number == 0);
  EXPECT_TRUE(k[14].type == TokenType::Dimension && k[14].number == 100 && k[14].unit == StringView(u"x"));
}

TEST(CSSTokenizer, UrlsAndBadTokens) {
  auto t = tok("url( a.png ) url(\"q\") url(a b) url(a\"b) u+1f 'x\ny'");
  const auto& k = t->tokens();
  EXPECT_TRUE(k[0].type == TokenType::Url && k[0].value == StringView(u"a.png"));
  EXPECT_TRUE(k[2].type == TokenType::Function && k[2].value == StringView(u"url"));
  EXPECT_TRUE(k[3].type == TokenType::String);
  EXPECT_TRUE(k[6].type == TokenType::BadUrl);
  EXPECT_TRUE(k[8].type == TokenType::BadUrl);
  // <unicode-range> tokens only on request (Blink's unicode-range descriptor and the conformance corpus).
  EXPECT_TRUE(k[10].type == TokenType::Ident && k[11].type == TokenType::Dimension);
  EXPECT_TRUE(k[13].type == TokenType::BadString);
  EXPECT_TRUE(k[14].type == TokenType::Whitespace);   // the newline is not consumed by the bad string
  auto u = TokenizedText::tokenize(u"U+4?? u+10-1f", TokenizerOptions{true});
  EXPECT_TRUE(u->tokens()[0].type == TokenType::UnicodeRange && u->tokens()[0].urangeStart == 0x400 && u->tokens()[0].urangeEnd == 0x4FF);
  EXPECT_TRUE(u->tokens()[2].urangeStart == 0x10 && u->tokens()[2].urangeEnd == 0x1F);
}

TEST(CSSTokenizer, HashCdoCdcAndBlocks) {
  auto t = tok("#a1 #1a <!-- --> f(a [b] {c}) )");
  const auto& k = t->tokens();
  EXPECT_TRUE(k[0].type == TokenType::Hash && k[0].hashType == HashType::Id);
  EXPECT_TRUE(k[2].hashType == HashType::Unrestricted);
  EXPECT_TRUE(k[4].type == TokenType::CDO && k[6].type == TokenType::CDC);
  ASSERT_TRUE(k[8].type == TokenType::Function);
  EXPECT_TRUE(k[k[8].blockEnd].type == TokenType::RightParen);
  EXPECT_EQ(k[8].blockEnd, 18u);
  TokenRange r = t->range();
  for (int i = 0; i < 8; ++i) r.consume();
  TokenRange inside = r.consumeBlock();
  EXPECT_EQ(inside.size(), 9u);
  r.consumeWhitespace();
  EXPECT_TRUE(r.peek().type == TokenType::RightParen);   // unmatched ')' is an ordinary token
  EXPECT_EQ(String(t->sourceText(k[8], k[18])), String(u"f(a [b] {c})"));
}

TEST(CSSTokenizer, SerializationRoundTrips) {
  const char* inputs[] = {"a-b -c --d e\\ f", "#x\\:y .5em 1e3 -0 +4", "url(a\\)b) \"q\\\"\" 'x'", "a/**/b 1/**/2 x(1,2)",
                          "@media\\ x{}", "--v: 3px  !important", "\\31 0px", "10\\65 3"};
  for (const char* in : inputs) {
    auto a = tok(in);
    String text = a->range().serialize();
    auto b = TokenizedText::tokenize(text.view());
    ASSERT_EQ(a->tokens().size(), b->tokens().size()) << in << " -> " << text;
    for (size_t i = 0; i < a->tokens().size(); ++i) {
      const Token &x = a->tokens()[i], &y = b->tokens()[i];
      EXPECT_TRUE(x.type == y.type && x.value == y.value && x.unit == y.unit && x.number == y.number) << in << " -> " << text;
    }
  }
}

TEST(CSSTokenizer, CorruptInputNeverCrashes) {
  std::u16string base = u"a{b:url(x) \"s\\\" 1e3px #h /* c */ U+1?? \\0 @m (x) [y] {z} } <!-- -->";
  for (size_t cut = 0; cut <= base.size(); ++cut) {
    for (char16_t junk : {u'\\', u'"', u'(', u'}', u'/', u'*', char16_t(0xD800), u'\0'}) {
      std::u16string s = base.substr(0, cut);
      s.push_back(junk);
      s += base.substr(cut);
      auto t = TokenizedText::tokenize(s, TokenizerOptions{true});
      EXPECT_TRUE(t->tokens().back().type == TokenType::EndOfFile);
      (void)t->range().serialize();
    }
  }
}

TEST(CSSTokenizer, UnicodeRangeTokensAreOptIn) {
  // Blink tokenizes <urange> only while parsing the unicode-range descriptor (Syntax 3 §4.3.? / 2014 tokenizer).
  auto plain = tok("U+0-7F");
  EXPECT_TRUE(plain->tokens()[0].type == TokenType::Ident);
  auto t = TokenizedText::tokenize(u"U+0025-00FF, u+4??, U+1F600", TokenizerOptions{.unicodeRanges = true});
  ASSERT_TRUE(t->tokens()[0].type == TokenType::UnicodeRange);
  EXPECT_EQ(t->tokens()[0].urangeStart, 0x25u);
  EXPECT_EQ(t->tokens()[0].urangeEnd, 0xFFu);
  ASSERT_TRUE(t->tokens()[3].type == TokenType::UnicodeRange);
  EXPECT_EQ(t->tokens()[3].urangeStart, 0x400u);
  EXPECT_EQ(t->tokens()[3].urangeEnd, 0x4FFu);
  EXPECT_EQ(t->tokens()[6].urangeEnd, 0x1F600u);
}

TEST(CSSTokenizer, BlockMatchingAndSourceText) {
  auto t = tok("a( b [ c ) d ] ( e");
  const Token& fn = t->tokens()[0];
  ASSERT_TRUE(fn.type == TokenType::Function);
  // A ')' inside an open '[' is an ordinary token for that block; the function closes at the later ')'? No: the '['
  // block swallows it, so the function stays open to EOF (Syntax 3 §5.4.8).
  EXPECT_EQ(t->tokens()[fn.blockEnd].type, TokenType::EndOfFile);
  EXPECT_EQ(t->sourceText(t->tokens()[0], t->tokens()[2]), StringView(u"a( b"));
  auto closed = tok("f(a (b) c)");
  EXPECT_TRUE(closed->tokens()[closed->tokens()[0].blockEnd].type == TokenType::RightParen);
  EXPECT_EQ(closed->tokens()[0].blockEnd, closed->tokens().size() - 2);
}

TEST(CSSTokenizer, NumbersKeepTheirKind) {
  auto t = tok("1 +1 -1.5 1e3 .5 1E-2 +.5e+1 1px 1% 1\\78");
  EXPECT_TRUE(t->tokens()[0].numericKind == NumericKind::Integer);
  EXPECT_TRUE(t->tokens()[2].numericKind == NumericKind::Integer);   // "+1" has an explicit sign (An+B needs it)
  EXPECT_TRUE(t->tokens()[2].hasSign);
  EXPECT_TRUE(t->tokens()[4].numericKind == NumericKind::Number);
  EXPECT_EQ(t->tokens()[6].number, 1000.0);
  EXPECT_TRUE(t->tokens()[6].numericKind == NumericKind::Number);
}
