// HTML parser unit tests (html-parser): Chrome parity cases captured by
// tests/probes/html-parser/parser.js, tokenizer streaming and character
// references, template contents and parser hooks, scripts and dynamic markup
// insertion, encoding sniffing and "change the encoding", hostile inputs.
#include <pthread.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/time.h"
#include "base/json.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "html/parser/parser_hooks.h"
#include "html/parser/template_content.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::html;

namespace {

url::URL blankURL() { return url::URL::parse(std::string_view("about:blank")); }

RefPtr<dom::Document> inertDocument() {
  dom::Document::Init init;
  init.url = blankURL();
  init.inertScripting = true;
  return dom::Document::create(init);
}

String parseDump(StringView markup, bool scripting = false, bool dsd = false) {
  RefPtr<dom::Document> doc = inertDocument();
  DocumentParseOptions options;
  options.scriptingFlag = scripting;
  options.allowDeclarativeShadowRoots = dsd;
  parseDocument(*doc, markup, options);
  return dumpTreeForTests(*doc);
}

RefPtr<dom::Element> contextElement(dom::Document& doc, const std::string& spec) {
  AtomicString ns = ns_names::kHTML;
  std::string name = spec;
  if (spec.rfind("svg ", 0) == 0) {
    ns = ns_names::kSVG;
    name = spec.substr(4);
  } else if (spec.rfind("math ", 0) == 0) {
    ns = ns_names::kMathML;
    name = spec.substr(5);
  }
  return doc.createElement(dom::QualifiedName(AtomicString::null(), AtomicString::fromUtf8(name), ns), false);
}

String fragmentDump(const std::string& context, StringView markup, bool dsd = false) {
  RefPtr<dom::Document> doc = inertDocument();
  RefPtr<dom::Element> ctx = contextElement(*doc, context);
  FragmentParseOptions options;
  options.scriptingFlag = false;
  options.allowDeclarativeShadowRoots = dsd;
  return dumpTreeForTests(*parseFragment(*ctx, markup, options));
}

const JsonValue& probe() {
  static JsonValue value = [] {
    auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/html-parser/parser.chrome.json");
    auto json = text ? JsonValue::parse(*text) : std::nullopt;
    return json ? *json : JsonValue::object();
  }();
  return value;
}

// Runs `check(markup) -> our dump` for every probe key with `prefix` and
// compares it with Chrome's dump.
void checkProbe(const std::string& prefix, const std::function<String(const std::string& rest)>& ours) {
  int cases = 0;
  for (const auto& [key, value] : probe().asObject()) {
    if (key.rfind(prefix, 0) != 0) continue;
    ++cases;
    std::string rest = key.substr(prefix.size());
    String expected = String::fromUtf8(value.asString() + (value.asString().empty() ? "" : "\n"));
    String actual = ours(rest);
    EXPECT_EQ(actual, expected) << prefix << rest;
  }
  EXPECT_TRUE(cases > 0) << "no probe cases for " << prefix;
}

std::vector<String> textChildren(const dom::Node& n) {
  std::vector<String> out;
  for (dom::Node* c = n.firstChild(); c; c = c->nextSibling())
    if (c->isTextNode()) out.push_back(static_cast<dom::CharacterData*>(c)->data());
  return out;
}

}  // namespace

// --- Chrome parity (tests/probes/html-parser/parser.chrome.json) ------------------------------

TEST(HtmlParserChrome, DocumentsMatchChrome) {
  checkProbe("doc:", [](const std::string& m) { return parseDump(String::fromUtf8(m).view()); });
}

TEST(HtmlParserChrome, FragmentsMatchChrome) {
  checkProbe("frag:", [](const std::string& rest) {
    size_t bar = rest.find('|');
    return fragmentDump(rest.substr(0, bar), String::fromUtf8(rest.substr(bar + 1)).view());
  });
}

TEST(HtmlParserChrome, DeclarativeShadowRootsMatchChrome) {
  checkProbe("dsd:", [](const std::string& m) { return parseDump(String::fromUtf8(m).view(), false, true); });
  checkProbe("dsdfrag:", [](const std::string& m) { return fragmentDump("div", String::fromUtf8(m).view(), true); });
}

TEST(HtmlParserChrome, DeclarativeShadowRootFlagsMatchChrome) {
  int cases = 0;
  for (const auto& [key, value] : probe().asObject()) {
    if (key.rfind("dsdflags:", 0) != 0) continue;
    ++cases;
    RefPtr<dom::Document> doc = inertDocument();
    DocumentParseOptions options;
    options.allowDeclarativeShadowRoots = true;
    parseDocument(*doc, String::fromUtf8(key.substr(9)).view(), options);
    JsonValue flags = JsonValue::array();
    std::function<void(const dom::Node&)> walk = [&](const dom::Node& n) {
      for (dom::Node* c = n.firstChild(); c; c = c->nextSibling()) {
        if (!c->isElementNode()) continue;
        auto* e = static_cast<dom::Element*>(c);
        if (dom::ShadowRoot* s = e->shadowRoot()) {
          JsonValue row = JsonValue::array();
          row.push(e->localName().toUtf8());
          row.push(s->isOpen() ? "open" : "closed");
          row.push(s->clonable());
          row.push(s->serializable());
          row.push(s->delegatesFocus());
          row.push(s->slotAssignment() == dom::SlotAssignmentMode::Manual ? "manual" : "named");
          flags.push(row);
          walk(*s);
        }
        if (dom::DocumentFragment* content = templateContentOf(*e)) walk(*content);
        walk(*e);
      }
    };
    walk(*doc);
    auto expected = JsonValue::parse(value.asString());
    ASSERT_TRUE(expected.has_value());
    EXPECT_EQ(flags.serialize(), expected->serialize()) << key;
  }
  EXPECT_TRUE(cases > 0);
}

TEST(HtmlParserChrome, DepthLimitMatchesBlink) {
  checkProbe("depth:", [](const std::string& n) {
    std::string markup;
    for (int i = 0, count = std::stoi(n); i < count; ++i) markup += "<div>";
    markup += "x<span>y</span>z";
    return parseDump(String::fromUtf8(markup).view());
  });
}

TEST(HtmlParserChrome, SelectedContentIsClonedFromTheSelectedOption) {
  // The parser calls the option's popping steps (ParserElementEvent::Popped);
  // "maybe clone an option into selectedcontent" is HTMLOptionElement behaviour.
  TEST_SKIP_UNTIL("html-forms-dom");
  checkProbe("selectedcontent:", [](const std::string& m) { return parseDump(String::fromUtf8(m).view()); });
}

TEST(HtmlParserChrome, ClosedDeclarativeShadowRoot) {
  RefPtr<dom::Document> doc = inertDocument();
  DocumentParseOptions options;
  options.allowDeclarativeShadowRoots = true;
  parseDocument(*doc, u"<div id=h><template shadowrootmode=closed><p>x</p></template>after</div>", options);
  dom::Element* host = doc->getElementById(AtomicString("h"));
  ASSERT_TRUE(host != nullptr);
  ASSERT_TRUE(host->authorShadowRoot() != nullptr);
  EXPECT_FALSE(host->authorShadowRoot()->isOpen());
  EXPECT_TRUE(host->authorShadowRoot()->isDeclarative());
  EXPECT_TRUE(host->shadowRoot() == nullptr);
  EXPECT_EQ(host->authorShadowRoot()->firstChild()->nodeName(), String("P"));
  EXPECT_EQ(host->childCount(), 1u);  // the template is never inserted
  // innerHTML-style fragment parsing never attaches declarative roots.
  RefPtr<dom::DocumentFragment> f = parseFragment(*host, u"<div><template shadowrootmode=open>x</template></div>");
  EXPECT_TRUE(static_cast<dom::Element*>(f->firstChild())->authorShadowRoot() == nullptr);
}

// --- tokenizer -------------------------------------------------------------------------------------

namespace {
struct TokenDump {
  std::string text;
  size_t errors = 0;
};
TokenDump tokenize(const std::vector<std::u16string>& chunks, bool errors = false) {
  InputStream input;
  Tokenizer tokenizer(input);
  tokenizer.setReportErrors(errors);
  TokenDump out;
  std::u16string chars;
  auto flush = [&] {
    if (chars.empty()) return;
    out.text += "C(" + utf16ToUtf8(chars) + ")";
    chars.clear();
  };
  auto drain = [&] {
    for (;;) {
      Token t = tokenizer.next();
      if (t.type == Token::Type::NeedMoreInput || t.type == Token::Type::EndOfFile) return t.type == Token::Type::EndOfFile;
      if (t.type == Token::Type::Character) {
        chars += t.characters.toU16();
        continue;
      }
      flush();
      switch (t.type) {
        case Token::Type::StartTag: {
          out.text += "S(" + t.name.toUtf8();
          for (const TokenAttribute& a : t.attributes) out.text += " " + a.name.toUtf8() + "=" + a.value.toUtf8();
          out.text += t.selfClosing ? "/)" : ")";
          break;
        }
        case Token::Type::EndTag: out.text += "E(" + t.name.toUtf8() + ")"; break;
        case Token::Type::Comment: out.text += "#(" + t.name.toUtf8() + ")"; break;
        case Token::Type::DOCTYPE: out.text += "D(" + t.name.toUtf8() + "," + t.publicId.toUtf8() + "," + t.systemId.toUtf8() + ")"; break;
        case Token::Type::ProcessingInstruction: out.text += "?(" + t.name.toUtf8() + "," + t.data.toUtf8() + ")"; break;
        default: break;
      }
    }
  };
  for (const std::u16string& c : chunks) {
    input.append(c);
    drain();
  }
  input.markEndOfFile();
  drain();
  flush();
  out.errors = tokenizer.errorCount();
  return out;
}
}  // namespace

TEST(HtmlTokenizer, StreamingSplitsAtEveryCharacterGiveTheSameTokens) {
  const char16_t* inputs[] = {
      u"<!DOCTYPE html PUBLIC \"-//W3C//DTD HTML 4.01//EN\" 'x'><p a=1 b='2' c=\"&amp;&notin;&#x41;&#65\">t&copy x&ampy</p>",
      u"<!-- a -- b --!><!--><![CDATA[x]]><?pi data?\?><?xml no?>",
      u"<script><!--<script>x</script>-->y</script><textarea>&lt;\r\n</textarea>",
      u"a\r\nb\rc\n\r\n<a\r\nhref=x\r>&CounterClockwiseContourIntegral;&NotNestedGreaterGreater;&nbsp&nbsp;</a>",
      u"<svg><![CDATA[a]]b]]></svg><math><mi>&#x1D49C;</mi></math>"};
  for (const char16_t* raw : inputs) {
    std::u16string in(raw);
    TokenDump whole = tokenize({in});
    for (size_t cut = 1; cut < in.size(); ++cut) {
      TokenDump split = tokenize({in.substr(0, cut), in.substr(cut)});
      ASSERT_EQ(split.text, whole.text) << "split at " << cut << " of " << utf16ToUtf8(in);
    }
    std::vector<std::u16string> perChar;
    for (char16_t c : in) perChar.emplace_back(1, c);
    EXPECT_EQ(tokenize(perChar).text, whole.text);
  }
}

TEST(HtmlTokenizer, CharacterReferences) {
  EXPECT_EQ(tokenize({u"&notit; &notin; &amp &AMP; &#x80; &#0; &#x110000; &#xD800; &#128512; &#X41"}).text,
            std::string("C(\xC2\xACit; \xE2\x88\x89 & & \xE2\x82\xAC \xEF\xBF\xBD \xEF\xBF\xBD \xEF\xBF\xBD \xF0\x9F\x98\x80 A)"));
  // Attribute values keep legacy references followed by '=' or alphanumerics.
  EXPECT_EQ(tokenize({u"<a href='?a=1&copy=2&copyx&copy;&lt'>"}).text, std::string("S(a href=?a=1&copy=2&copyx\xC2\xA9<)"));
  uint32_t first = 0, second = 0;
  EXPECT_EQ(Tokenizer::matchNamedEntity(u"NotEqualTilde;x", first, second), 14u);
  EXPECT_EQ(first, 0x2242u);
  EXPECT_EQ(second, 0x338u);
  EXPECT_EQ(Tokenizer::matchNamedEntity(u"zzz", first, second), 0u);
}

TEST(HtmlTokenizer, ProcessingInstructions) {
  EXPECT_EQ(tokenize({u"<?php echo 1 ?><?a?b><?xml v?><?1x><?a"}).text, std::string("?(php,echo 1 )?(a,?b)#(?xml v?)#(?1x)"));
}

TEST(HtmlTokenizer, ErrorsUseSpecCodesAndAreBounded) {
  InputStream input;
  input.append(u"<div a a>&#0;\x01</div x>");
  input.markEndOfFile();
  Tokenizer tokenizer(input);
  tokenizer.setReportErrors(true);
  while (tokenizer.next().type != Token::Type::EndOfFile) {
  }
  std::set<std::string> codes;
  for (const ParseError& e : tokenizer.errors()) codes.insert(e.code);
  EXPECT_TRUE(codes.count("duplicate-attribute"));
  EXPECT_TRUE(codes.count("null-character-reference"));
  EXPECT_TRUE(codes.count("control-character-in-input-stream"));
  EXPECT_TRUE(codes.count("end-tag-with-attributes"));
  EXPECT_EQ(tokenizer.errors().front().line, 1);
  // A hostile input records at most kMaxRecordedErrors and counts the rest.
  std::u16string bad(5000, u'\x01');
  InputStream input2;
  input2.append(bad);
  input2.markEndOfFile();
  Tokenizer t2(input2);
  t2.setReportErrors(true);
  while (t2.next().type != Token::Type::EndOfFile) {
  }
  EXPECT_EQ(t2.errors().size(), Tokenizer::kMaxRecordedErrors);
  EXPECT_EQ(t2.errorCount(), 5000u);
}

TEST(HtmlTokenizer, InsertionPointOrdersWrittenText) {
  InputStream input;
  input.append(u"<a></a><b>");
  Tokenizer tokenizer(input);
  EXPECT_EQ(tokenizer.next().name, String("a"));
  input.beginInsertionPoint();  // a script ran after <a>
  input.insertAtCurrentPosition(u"<w1>");
  input.insertAtCurrentPosition(u"<w2");  // a partial tag stays pending
  EXPECT_EQ(tokenizer.next().name, String("w1"));
  EXPECT_TRUE(tokenizer.next().type == Token::Type::NeedMoreInput);  // stops at the insertion point
  input.endInsertionPoint();
  input.append(u"<c>");
  input.markEndOfFile();
  std::string names;
  for (Token t = tokenizer.next(); t.type != Token::Type::EndOfFile; t = tokenizer.next()) names += t.name.toUtf8() + ",";
  // "<w2" continues with the input after the insertion point: "<w2<" + "/a>"
  // is one tag named "w2<", then the rest.
  EXPECT_EQ(names, std::string("w2<,b,c,"));
}

// --- tree building -----------------------------------------------------------------------------------

TEST(HtmlTreeBuilder, TemplateContentsLiveInTheTemplateDocument) {
  RefPtr<dom::Document> doc = parseHTMLString(u"<template id=t><p>x</p><span>c</span></template>", blankURL());
  dom::Element* t = doc->getElementById(AtomicString("t"));
  ASSERT_TRUE(t != nullptr);
  EXPECT_EQ(t->childCount(), 0u);
  dom::DocumentFragment* content = templateContentOf(*t);
  ASSERT_TRUE(content != nullptr);
  EXPECT_TRUE(content->isTemplateContent());
  EXPECT_TRUE(&content->document() == &doc->ensureTemplateDocument());
  EXPECT_EQ(content->childCount(), 2u);
  EXPECT_TRUE(&content->firstChild()->document() == &doc->ensureTemplateDocument());
  EXPECT_EQ(dumpTreeForTests(*doc),
            String("| <html>\n|   <head>\n|     <template>\n|       id=\"t\"\n|       content\n|         <p>\n|           \"x\"\n"
                   "|         <span>\n|           \"c\"\n|   <body>\n"));
}

namespace {
struct HookLog {
  std::vector<std::string> events;
  dom::Element* lastForm = nullptr;
};
HookLog& hookLog() {
  static HookLog log;
  return log;
}
void recordHook(dom::Element& e, ParserElementEvent event, const ParserElementEventInfo& info) {
  const char* kind = event == ParserElementEvent::Created ? "created" : event == ParserElementEvent::Popped ? "popped" : "abandoned";
  hookLog().events.push_back(std::string(kind) + ":" + e.localName().toUtf8() + (info.formElementPointer ? "+form" : "") +
                             (info.fragmentParsing ? "+fragment" : ""));
  if (info.formElementPointer) hookLog().lastForm = info.formElementPointer;
}
}  // namespace

TEST(HtmlTreeBuilder, ParserElementHooksSeeFormOwnersAndPops) {
  static bool registered = false;
  if (!registered) {
    registered = true;
    registerParserElementHook(ns_names::kHTML, AtomicString("output"), recordHook);
    registerParserElementHook(ns_names::kHTML, AtomicString("x-hooked"), recordHook);
  }
  hookLog() = HookLog{};
  RefPtr<dom::Document> doc = parseHTMLString(u"<form id=f><output></output><x-hooked></x-hooked></form><output form=f></output>"
                                              u"<template><form></form><output></output></template>",
                                              blankURL());
  std::vector<std::string> expected = {"created:output+form", "popped:output", "created:x-hooked", "popped:x-hooked",
                                       // after </form> the pointer is null; listed elements with form= never use it
                                       "created:output", "popped:output", "created:output", "popped:output"};
  EXPECT_EQ(hookLog().events.size(), expected.size());
  for (size_t i = 0; i < std::min(expected.size(), hookLog().events.size()); ++i) EXPECT_EQ(hookLog().events[i], expected[i]);
  EXPECT_TRUE(hookLog().lastForm == doc->getElementById(AtomicString("f")));
  hookLog() = HookLog{};
  IgnoredExceptionState ignored;
  RefPtr<dom::Element> ctx = doc->createElement(AtomicString("div"), ignored);
  parseFragment(*ctx, u"<output></output>");
  ASSERT_EQ(hookLog().events.size(), 2u);
  EXPECT_EQ(hookLog().events[0], std::string("created:output+fragment"));
}

TEST(HtmlTreeBuilder, DeepAndHostileInputsStayBounded) {
  // 20000 nested elements: the stack grows, the DOM stops at depth 512, and
  // scope queries stay O(1). (The time printed is mostly the DOM appending
  // ~19500 siblings under one parent: wave-0 Node::insertBeforeInternal
  // counts the children on every append.)
  std::u16string deep;
  for (int i = 0; i < 20000; ++i) deep += u"<div>";
  double t0 = monotonicNow();
  RefPtr<dom::Document> doc = parseHTMLString(deep, blankURL());
  std::printf("deep %.3f\n", monotonicNow() - t0);
  int depth = 0;
  for (dom::Node* n = doc->body(); n; n = n->firstChild()) ++depth;
  EXPECT_EQ(depth, 512);  // body + 511 nested divs (the stack is 513 deep: html, body, divs)
  // Many formatting elements and misnested end tags.
  std::u16string formatting;
  for (int i = 0; i < 3000; ++i) formatting += u"<b><i><a href=x><p>";
  formatting += u"x</a></b>";
  t0 = monotonicNow();
  doc = parseHTMLString(formatting, blankURL());
  std::printf("formatting %.3f\n", monotonicNow() - t0);
  EXPECT_TRUE(doc->body() != nullptr);
  // Thousands of attributes with duplicates are linear.
  std::u16string attrs = u"<x";
  for (int i = 0; i < 5000; ++i) attrs += u" a" + utf8ToUtf16(std::to_string(i)) + u"=1 a0=2";
  attrs += u">";
  t0 = monotonicNow();
  doc = parseHTMLString(attrs, blankURL());
  std::printf("attrs %.3f\n", monotonicNow() - t0);
  ASSERT_TRUE(doc->body()->firstElementChild() != nullptr);
  EXPECT_EQ(doc->body()->firstElementChild()->attributeCount(), 5000u);
}

namespace {
// The deepest node, counting shadow roots and template contents as levels
// (iterative: the trees under test may be deeper than the native stack).
int shadowIncludingDepth(const dom::Node& root) {
  std::vector<std::pair<const dom::Node*, int>> work{{&root, 0}};
  int deepest = 0;
  while (!work.empty()) {
    auto [node, depth] = work.back();
    work.pop_back();
    deepest = std::max(deepest, depth);
    for (const dom::Node* c = node->firstChild(); c; c = c->nextSibling()) work.push_back({c, depth + 1});
    if (!node->isElementNode()) continue;
    const auto* e = static_cast<const dom::Element*>(node);
    if (const dom::ShadowRoot* sr = e->authorShadowRoot()) work.push_back({sr, depth + 1});
    if (const dom::DocumentFragment* content = templateContentOf(*e)) work.push_back({content, depth + 1});
  }
  return deepest;
}

size_t countElements(const dom::Node& root, const char* localName) {
  size_t n = 0;
  std::vector<const dom::Node*> work{&root};
  while (!work.empty()) {
    const dom::Node* node = work.back();
    work.pop_back();
    for (const dom::Node* c = node->firstChild(); c; c = c->nextSibling()) work.push_back(c);
    if (node->isElementNode() && static_cast<const dom::Element*>(node)->localName() == localName) ++n;
  }
  return n;
}

std::u16string repeat(const char16_t* unit, int count) {
  std::u16string s;
  for (int i = 0; i < count; ++i) s += unit;
  return s;
}
}  // namespace

TEST(HtmlTreeBuilder, HostileNestingIsBoundedAndIterative) {
  // End-of-file inside thousands of open templates closes them in a loop
  // (it recursed once per template), checked on a 512 KB stack.
  struct Job {
    RefPtr<dom::Document> doc;
    std::u16string markup;
  } job{nullptr, repeat(u"<template>", 6000)};
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 512 * 1024);
  pthread_t thread;
  ASSERT_EQ(pthread_create(
                &thread, &attr,
                [](void* p) -> void* {
                  auto* j = static_cast<Job*>(p);
                  j->doc = parseHTMLString(j->markup, blankURL());
                  return nullptr;
                },
                &job),
            0);
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
  ASSERT_TRUE(job.doc != nullptr);
  // Template contents count against Blink's depth limit too (the template
  // element's parent takes the nodes past it): 512 elements, 512 fragments.
  EXPECT_EQ(shadowIncludingDepth(*job.doc), 1024);
  // Declarative shadow roots stop at the depth limit (deliberate deviation:
  // Blink attaches them at any depth, an unbounded shadow-including tree).
  job.doc = nullptr;
  {
    RefPtr<dom::Document> dsd = inertDocument();
    DocumentParseOptions options;
    options.allowDeclarativeShadowRoots = true;
    parseDocument(*dsd, repeat(u"<div><template shadowrootmode=open>", 3000), options);
    EXPECT_TRUE(shadowIncludingDepth(*dsd) <= 520);
    EXPECT_TRUE(shadowIncludingDepth(*dsd) >= 512);
  }
  // The adoption agency next to the top of a deep stack updates the stack
  // index in place (it rebuilt all of it: 5000 misnests over a 5000-deep
  // stack took seconds).
  double t0 = monotonicNow();
  RefPtr<dom::Document> aaa = parseHTMLString(repeat(u"<div>", 5000) + repeat(u"<b><div></b>", 5000), blankURL());
  double elapsed = monotonicNow() - t0;
  std::printf("adoption over a deep stack %.3f\n", elapsed);
  EXPECT_TRUE(elapsed < 3.0);
  EXPECT_EQ(countElements(*aaa, "b"), 10000u);  // each "</b>" leaves the emptied <b> and a new one in the <div>
}

TEST(HtmlTreeBuilder, ReconstructionMatchesChromeAndStaysBounded) {
  // Probe keys "reconstruct:<k>": every earlier <b> is recreated each time,
  // k(k+1)/2 in all, as in Chrome.
  int cases = 0;
  for (const auto& [key, value] : probe().asObject()) {
    if (key.rfind("reconstruct:", 0) != 0) continue;
    ++cases;
    std::u16string markup;
    for (int i = 0, k = std::stoi(key.substr(12)); i < k; ++i)
      markup += u"<div><b a=" + utf8ToUtf16(std::to_string(i)) + u">x</div>";
    RefPtr<dom::Document> doc = parseHTMLString(markup, blankURL());
    EXPECT_EQ(countElements(*doc, "b"), static_cast<size_t>(value.asInt())) << key;
  }
  EXPECT_TRUE(cases > 0);
  // Hostile sizes: 3000 would build 4.5 million elements; the budget (100000
  // plus 4 per token) and the 256 entries per marker scope keep it linear.
  std::u16string hostile;
  for (int i = 0; i < 3000; ++i) hostile += u"<div><b a=" + utf8ToUtf16(std::to_string(i)) + u">x</div>";
  RefPtr<dom::Document> doc = parseHTMLString(hostile, blankURL());
  size_t bs = countElements(*doc, "b");
  EXPECT_TRUE(bs >= 3000 && bs <= 100000 + 4 * 4 * 3000 + 3000);
  EXPECT_EQ(doc->body()->childElementCount(), 3000u);
}

TEST(HtmlTreeBuilder, TextIsOneNodePerRunAcrossChunks) {
  RefPtr<dom::Document> doc = inertDocument();
  HTMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  HTMLDocumentParser parser(*doc, options);
  parser.append(u"<p>ab");
  parser.append(u"cd&am");
  parser.append(u"p;ef");
  parser.finish();
  dom::Element* p = doc->body()->firstElementChild();
  ASSERT_TRUE(p != nullptr);
  std::vector<String> texts = textChildren(*p);
  ASSERT_EQ(texts.size(), 1u);
  EXPECT_EQ(texts[0], String("abcd&ef"));
  // Chrome 156 no longer splits long text nodes at 65536 characters
  // (probe keys "textnodes:<n>").
  int cases = 0;
  for (const auto& [key, value] : probe().asObject()) {
    if (key.rfind("textnodes:", 0) != 0) continue;
    ++cases;
    doc = parseHTMLString(u"<p>" + std::u16string(static_cast<size_t>(std::stoi(key.substr(10))), u'a'), blankURL());
    EXPECT_EQ(textChildren(*doc->body()->firstElementChild()).size(), static_cast<size_t>(value.asInt())) << key;
  }
  EXPECT_TRUE(cases > 0);
}

// --- scripts, the driver and dynamic markup insertion ---------------------------------------------

namespace {

class TestHost final : public dom::DocumentHost {
 public:
  TestHost() : fetcher_(loop_) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return nullptr; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }
  EventLoop loop_;

 private:
  loader::ResourceFetcher fetcher_;
};

// Classic scripts "WRITE:<markup>" call document.write(markup), "WRITE+:a+b"
// writes "ab" (as document.write('a' + 'b'), so the prescan cannot see the
// markup), "RECURSE" writes another RECURSE script; every run is logged.
class WritingScriptHost final : public dom::ScriptHost {
 public:
  std::vector<std::string> runs;
  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document& doc, const String& source, const url::URL&, int, bool) override {
    runs.push_back(source.toUtf8());
    if (source.startsWith(u"WRITE:")) {
      ExceptionState es;
      documentWrite(doc, {source.substring(6)}, false, nullptr, es);
    }
    if (source.startsWith(u"WRITE+:")) {
      std::u16string joined;
      String parts = source.substring(7);
      for (char16_t c : parts.view())
        if (c != u'+') joined.push_back(c);
      ExceptionState es;
      documentWrite(doc, {String(StringView(joined))}, false, nullptr, es);
    }
    if (source == String("RECURSE")) {
      ExceptionState es;
      documentWrite(doc, {u"<script>RECURSE</script>"}, false, nullptr, es);
    }
    if (source.startsWith(u"OPEN")) {
      ExceptionState es;
      documentOpen(doc, nullptr, es);
    }
    return true;
  }
  void fetchModuleGraph(dom::Document&, const dom::ModuleSource&, const dom::ModuleFetchOptions&,
                        std::function<void(RefPtr<dom::ModuleScript>)> ready) override {
    if (ready) ready(nullptr);
  }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript&) override {}
  void registerImportMap(dom::Document&, const String&, const url::URL&) override {}
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString&, const String&, const url::URL&, int) override {
    return nullptr;
  }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
};

struct ScriptedDocument {
  TestHost host;
  WritingScriptHost scripts;
  RefPtr<dom::Document> doc;
  ScriptedDocument() {
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("https://example.com/"));
    init.host = &host;
    doc = dom::Document::create(init);
    doc->setScriptHost(&scripts);
  }
  ~ScriptedDocument() {
    host.loop_.clear();
    doc->setScriptHost(nullptr);
  }
  String body() { return dumpTreeForTests(*doc->body(), 0); }
};

}  // namespace

TEST(HtmlDocumentWrite, WritesGoBeforeTheInsertionPoint) {
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<body><i>1</i><script>WRITE:<b>2</b><script>WRITE:<u>3</u></script><s>4</s></script><em>5</em>");
    parser.finish();
  }
  // The first script's data ends at the first "</script>". It writes
  // "<b>2</b><script>WRITE:<u>3</u>": the written <script> is still open at
  // the insertion point, so its data continues with the input after the
  // first script ("<s>4</s>") up to the second "</script>" (HTML §8.4.3 step
  // 6 stops the nested tokenizer at the insertion point; §13.2.6.4.8 step 9
  // restores it). That script then writes "<u>3</u><s>4</s>".
  EXPECT_EQ(s.body(), String("| <i>\n|   \"1\"\n| <script>\n|   \"WRITE:<b>2</b><script>WRITE:<u>3</u>\"\n"
                             "| <b>\n|   \"2\"\n| <script>\n|   \"WRITE:<u>3</u><s>4</s>\"\n| <u>\n|   \"3\"\n| <s>\n|   \"4\"\n"
                             "| <em>\n|   \"5\"\n"));
  ASSERT_EQ(s.scripts.runs.size(), 2u);
  // A script written by a script runs nested, before the rest of the input.
  ScriptedDocument t;
  {
    HTMLDocumentParser parser(*t.doc, HTMLDocumentParser::Options{});
    parser.append(u"<body><script>WRITE:<script>WRITE:<i>a</i></script><b>b</b></script><u>c</u>");
    parser.finish();
  }
  // "</script>" ends the first script's data at the inner end tag, so the
  // first script writes "<script>WRITE:<i>a</i>"; that script's data then
  // runs on to the next "</script>" ("<b>b</b>" from the network input).
  EXPECT_EQ(t.body(), String("| <script>\n|   \"WRITE:<script>WRITE:<i>a</i>\"\n| <script>\n|   \"WRITE:<i>a</i><b>b</b>\"\n"
                             "| <i>\n|   \"a\"\n| <b>\n|   \"b\"\n| <u>\n|   \"c\"\n"));
}

TEST(HtmlDocumentWrite, PartialMarkupContinuesWithTheRestOfTheInput) {
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<body><script>WRITE:<a href='x</script> y'>z</a>");
    parser.finish();
  }
  // The written "<a href='x" is completed by the input after the script.
  EXPECT_EQ(s.body(), String("| <script>\n|   \"WRITE:<a href='x\"\n| <a>\n|   href=\"x y\"\n|   \"z\"\n"));
}

TEST(HtmlDocumentWrite, OpenWriteCloseAfterParsingReplacesTheDocument) {
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<!DOCTYPE html><p>old");
    parser.finish();
  }
  EXPECT_TRUE(activeParser(*s.doc) == nullptr);
  ExceptionState es;
  // An implicit open: no insertion point after the parser finished.
  documentWrite(*s.doc, {u"<p>new"}, true, nullptr, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(s.doc->readyState() == dom::DocumentReadyState::Loading);
  documentWrite(*s.doc, {u"<b>more</b>"}, false, nullptr, es);
  documentClose(*s.doc, es);
  EXPECT_EQ(dumpTreeForTests(*s.doc),
            String("| <html>\n|   <head>\n|   <body>\n|     <p>\n|       \"new\n\"\n|       <b>\n|         \"more\"\n"));
  EXPECT_TRUE(s.doc->inQuirksMode());  // open() resets to no-quirks; no DOCTYPE was written
}

TEST(HtmlDocumentWrite, CountersAndXMLDocumentsThrow) {
  ScriptedDocument s;
  ExceptionState es;
  s.doc->incrementThrowOnDynamicMarkupInsertionCounter();
  documentWrite(*s.doc, {u"x"}, false, nullptr, es);
  EXPECT_TRUE(es.hadException());
  EXPECT_TRUE(es.code() == DOMExceptionCode::InvalidStateError);
  s.doc->decrementThrowOnDynamicMarkupInsertionCounter();
  // The ignore-destructive-writes counter drops writes that would open().
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<p>kept");
    parser.finish();
  }
  s.doc->incrementIgnoreDestructiveWritesCounter();
  ExceptionState es2;
  documentWrite(*s.doc, {u"<p>dropped"}, false, nullptr, es2);
  EXPECT_FALSE(es2.hadException());
  EXPECT_TRUE(s.doc->body()->textContent() == String("kept"));
  s.doc->decrementIgnoreDestructiveWritesCounter();
  dom::Document::Init init;
  init.type = dom::DocumentType_::XML;
  init.contentType = "application/xml";
  RefPtr<dom::Document> xml = dom::Document::create(init);
  ExceptionState es3;
  documentOpen(*xml, nullptr, es3);
  EXPECT_TRUE(es3.hadException());
}

TEST(HtmlDocumentWrite, OpenDuringParsingIsIgnoredAndScriptsSeeTheirLines) {
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<body>\n<script>OPEN</script><p>after");
    parser.finish();
  }
  // document.open() from a parser-executed script is ignored (§8.4.1 step 5).
  EXPECT_TRUE(s.doc->body() != nullptr);
  EXPECT_TRUE(s.doc->body()->textContent().contains(u"after"));
}

TEST(HtmlDocumentWrite, RecursiveWritesStopAtChromesDepth) {
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.append(u"<body><script>RECURSE</script><p>after");
    parser.finish();
  }
  // The parser-run script writes at depth 1, the script it writes at depth
  // 2, ...: the write at depth 22 is dropped (Blink's kCMaxWriteRecursionDepth
  // is 21), so 22 scripts ran and parsing went on.
  EXPECT_EQ(s.scripts.runs.size(), 22u);
  EXPECT_EQ(s.doc->body()->childElementCount(), 23u);
  EXPECT_EQ(s.doc->body()->lastElementChild()->textContent(), String("after"));
  // The guard resets once the outermost write returns.
  ExceptionState es;
  s.scripts.runs.clear();
  documentWrite(*s.doc, {u"<script>WRITE:<i>x</i></script>"}, false, nullptr, es);  // implicit open()
  EXPECT_EQ(s.scripts.runs.size(), 1u);
  documentClose(*s.doc, es);
  EXPECT_EQ(dumpTreeForTests(*s.doc),
            String("| <html>\n|   <head>\n|     <script>\n|       \"WRITE:<i>x</i>\"\n|   <body>\n|     <i>\n|       \"x\"\n"));
}

TEST(HtmlDocumentWrite, OpenWhileLoadingReplacesTheParserWithoutReadinessEvents) {
  ScriptedDocument s;
  std::vector<std::string> states;
  s.doc->addEventListener(AtomicString("readystatechange"), adoptRef(new dom::NativeEventListener([&](dom::Event&) {
                            states.push_back(s.doc->readyState() == dom::DocumentReadyState::Loading       ? "loading"
                                             : s.doc->readyState() == dom::DocumentReadyState::Interactive ? "interactive"
                                                                                                           : "complete");
                          })));
  HTMLDocumentParser network(*s.doc, HTMLDocumentParser::Options{});
  network.append(u"<!DOCTYPE html><title>old</title><p>partial");
  // document.open() from a task (not from a parser-run script) while the
  // document is still loading: Chrome detaches the network parser without
  // the "interactive"/"complete" readiness changes of "abort a parser".
  ExceptionState es;
  documentOpen(*s.doc, nullptr, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(states.empty());
  EXPECT_TRUE(activeParser(*s.doc) != &network);
  EXPECT_TRUE(network.isFinished());
  EXPECT_TRUE(s.doc->firstChild() == nullptr);
  network.append(u"<b>late network data is dropped</b>");
  network.finish();
  documentWrite(*s.doc, {u"<!DOCTYPE html><p>new"}, false, nullptr, es);
  documentClose(*s.doc, es);
  EXPECT_EQ(dumpTreeForTests(*s.doc), String("| <!DOCTYPE html>\n| <html>\n|   <head>\n|   <body>\n|     <p>\n|       \"new\"\n"));
  EXPECT_FALSE(s.doc->inQuirksMode());
  EXPECT_TRUE(activeParser(*s.doc) == nullptr);
  // window.stop()-style aborts do fire them, and later open()/write() calls
  // do nothing (§8.4.1 step 7, §8.4.3 step 3).
  ScriptedDocument t;
  HTMLDocumentParser stopped(*t.doc, HTMLDocumentParser::Options{});
  stopped.append(u"<p>a");
  stopped.stop();
  EXPECT_TRUE(t.doc->readyState() == dom::DocumentReadyState::Complete);
  documentWrite(*t.doc, {u"<p>ignored"}, false, nullptr, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(t.doc->body()->textContent(), String("a"));
}

TEST(HtmlDocumentParser, TimeBudgetYieldsAndFinishesFromTheEventLoop) {
  ScriptedDocument s;
  std::u16string big;
  for (int i = 0; i < 3000; ++i) big += u"<p class=c>item <b>bold</b></p>";
  HTMLDocumentParser::Options options;
  options.timeBudget = 0;  // yield after every 256 tokens
  HTMLDocumentParser parser(*s.doc, options);
  parser.append(big);
  parser.finish();
  EXPECT_FALSE(parser.isFinished());
  s.host.loop_.runUntilIdle(5);
  EXPECT_TRUE(parser.isFinished());
  EXPECT_EQ(s.doc->body()->childElementCount(), 3000u);
  EXPECT_TRUE(s.doc->readyState() != dom::DocumentReadyState::Loading);
}

// --- encoding --------------------------------------------------------------------------------------

namespace {
encoding::EncodingId parseBytesEncoding(const std::string& bytes, size_t chunk, String* text = nullptr,
                                        std::optional<encoding::EncodingId> transport = std::nullopt) {
  RefPtr<dom::Document> doc = inertDocument();
  HTMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  options.transportEncoding = transport;
  encoding::EncodingId id;
  {
    HTMLDocumentParser parser(*doc, options);
    for (size_t i = 0; i < bytes.size(); i += chunk)
      parser.appendBytes(ByteSpan(reinterpret_cast<const uint8_t*>(bytes.data()) + i, std::min(chunk, bytes.size() - i)));
    parser.finish();
    id = parser.encoding();
  }
  if (text) *text = doc->body() ? doc->body()->textContent() : String();
  EXPECT_EQ(doc->characterSet(), String(encoding::encodingName(id)));
  return id;
}
}  // namespace

TEST(HtmlEncoding, PrescanAndMetaContent) {
  auto pre = [](const char* s) { return prescanForEncoding(asBytes(std::string(s))); };
  EXPECT_TRUE(pre("<meta charset=\"utf-16le\">") == encoding::EncodingId::Utf8);
  EXPECT_TRUE(pre("<meta charset=x-user-defined>") == encoding::EncodingId::Windows1252);
  EXPECT_TRUE(pre("<meta charset=bogus><meta charset=koi8-r>") == encoding::EncodingId::Koi8R);
  EXPECT_TRUE(pre("<!-- <meta charset=koi8-r> --><meta http-equiv=content-type content='text/html;charset=shift_jis'>") ==
              encoding::EncodingId::ShiftJis);
  EXPECT_FALSE(pre("<meta content='text/html;charset=shift_jis'>").has_value());  // no pragma
  EXPECT_FALSE(pre("<meta charset=euc-jp").has_value());                          // runs out of bytes
  EXPECT_TRUE(extractEncodingFromMetaContent(StringView(u"text/html; charset = \"ISO-8859-2\"")) == encoding::EncodingId::Iso88592);
  EXPECT_FALSE(extractEncodingFromMetaContent(StringView(u"charset='utf-8")).has_value());
}

TEST(HtmlEncoding, DetectorApproximationAndChunkedSniffing) {
  std::string utf8 = "<p>caf\xC3\xA9 " + std::string(5000, 'a');
  std::string latin1 = "<p>caf\xE9 " + std::string(5000, 'a');
  EXPECT_TRUE(looksLikeUTF8(asBytes(utf8)));
  EXPECT_FALSE(looksLikeUTF8(asBytes(latin1)));
  EXPECT_FALSE(looksLikeUTF8(asBytes(std::string("plain ascii"))));
  EXPECT_TRUE(looksLikeUTF8(asBytes(std::string("ab\xE2\x82"))));  // truncated at the end of the sample
  String text;
  EXPECT_TRUE(parseBytesEncoding(utf8, 7, &text) == encoding::EncodingId::Utf8);
  EXPECT_TRUE(text.startsWith(u"café "));
  EXPECT_TRUE(parseBytesEncoding(latin1, 100000, &text) == encoding::EncodingId::Windows1252);
  EXPECT_TRUE(text.startsWith(u"café "));
  // BOM and transport encodings are certain; a late <meta> is ignored.
  EXPECT_TRUE(parseBytesEncoding(std::string("\xFF\xFE<\0p\0>\0x\0", 10), 3) == encoding::EncodingId::Utf16le);
  EXPECT_TRUE(parseBytesEncoding("<p>x<meta charset=koi8-r>", 2, nullptr, encoding::EncodingId::Iso88592) ==
              encoding::EncodingId::Iso88592);
}

TEST(HtmlEncoding, LateMetaChangesTheEncoding) {
  // All bytes so far are ASCII: the decoder is switched on the fly.
  std::string onTheFly = "<!--" + std::string(3000, 'x') + "--><meta charset=iso-8859-2><p>\xB1";
  String text;
  EXPECT_TRUE(parseBytesEncoding(onTheFly, 512, &text) == encoding::EncodingId::Iso88592);
  EXPECT_EQ(text, String(u"ą"));
  // A non-ASCII byte before the declaration decodes differently: reparse.
  std::string restart = "<title>\xB1</title><!--" + std::string(3000, 'x') + "--><meta charset=iso-8859-2><p>\xB1";
  RefPtr<dom::Document> doc = inertDocument();
  HTMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  {
    HTMLDocumentParser parser(*doc, options);
    parser.appendBytes(asBytes(restart));
    parser.finish();
    EXPECT_TRUE(parser.encoding() == encoding::EncodingId::Iso88592);
  }
  EXPECT_EQ(doc->title(), String(u"ą"));
  EXPECT_EQ(doc->body()->textContent(), String(u"ą"));
  // A UTF-16 declaration in an ASCII-compatible stream means UTF-8.
  EXPECT_TRUE(parseBytesEncoding("<meta charset=utf-16><p>\xC3\xA9", 1000, &text) == encoding::EncodingId::Utf8);
  // §13.2.6.4.4 meta steps 1-2: a charset attribute that names no encoding
  // falls back to the http-equiv pragma (beyond the prescan's 1024 bytes).
  std::string pragma = "<!--" + std::string(1100, 'x') +
                       "--><meta charset=bogus http-equiv=Content-Type content='text/html; charset=iso-8859-2'><p>\xB1";
  EXPECT_TRUE(parseBytesEncoding(pragma, 64, &text) == encoding::EncodingId::Iso88592);
  EXPECT_EQ(text, String(u"ą"));
}

TEST(HtmlEncoding, MetaWrittenByAScriptChangesTheEncoding) {
  // html5lib-tests encoding/scripted/tests1.dat: the <meta> comes from
  // document.write('<meta charset="ISO-8859-' + '2">'), so the prescan misses
  // it; every byte so far is ASCII, so the decoder changes on the fly
  // (§13.2.3.4 step 5) although a script ran.
  {
    ScriptedDocument s;
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.appendBytes(asBytes(std::string("<!DOCTYPE HTML>\n<script>WRITE+:<meta charset=\"ISO-8859-+2\"></script>")));
    parser.finish();
    EXPECT_TRUE(parser.encoding() == encoding::EncodingId::Iso88592);
    EXPECT_EQ(s.doc->characterSet(), String("ISO-8859-2"));
    EXPECT_EQ(s.scripts.runs.size(), 1u);
  }
  // Streaming: the bytes after the switch decode with the new encoding.
  ScriptedDocument s;
  {
    HTMLDocumentParser parser(*s.doc, HTMLDocumentParser::Options{});
    parser.appendBytes(asBytes("<!DOCTYPE HTML>\n<!--" + std::string(5000, 'x') + "-->\n<script>WRITE+:<meta charset=\"ISO-8859-+2\"></script>"));
    parser.appendBytes(asBytes(std::string("<p>\xB1")));
    parser.finish();
    EXPECT_TRUE(parser.encoding() == encoding::EncodingId::Iso88592);
  }
  EXPECT_EQ(s.doc->body()->textContent(), String(u"ą"));
}
