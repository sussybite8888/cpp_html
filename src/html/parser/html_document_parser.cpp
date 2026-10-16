// HTMLDocumentParser driver and fragment parsing (HTML §13.2, §13.4).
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
#include "html/elements/scripting/script_runner.h"
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "dom/range.h"
#include "html/serializer.h"

namespace web::html {

// --- HTMLDocumentParser -------------------------------------------------------------------

struct HTMLDocumentParser::Impl {
  Options options;
  InputStream input;
  std::unique_ptr<Tokenizer> tokenizer;
  std::unique_ptr<TreeBuilder> builder;
  std::unique_ptr<encoding::TextDecoder> decoder;
  encoding::EncodingId encoding = encoding::EncodingId::Utf8;
  bool sniffed = false, finished = false, paused = false, stopped = false;
  int scriptNesting = 0;
  Bytes firstBytes;
  TextPosition scriptPosition;  // first character after the last <script> start tag
};

HTMLDocumentParser::HTMLDocumentParser(dom::Document& document, const Options& options) : impl_(std::make_unique<Impl>()), document_(&document) {
  registerHTMLElements();
  impl_->options = options;
  impl_->tokenizer = std::make_unique<Tokenizer>(impl_->input);
  TreeBuilderOptions tb;
  tb.scriptingEnabled = options.scriptingEnabled && document.scriptingEnabled();
  tb.executeScripts = tb.scriptingEnabled;
  impl_->builder = std::make_unique<TreeBuilder>(document, *impl_->tokenizer, tb);
  document.setParsing(true);
  document.setParserPointer(this);
}

HTMLDocumentParser::~HTMLDocumentParser() {
  if (document_->parserPointer() == this) document_->setParserPointer(nullptr);
}

void HTMLDocumentParser::appendBytes(ByteSpan bytes) {
  if (!impl_->sniffed) {
    impl_->firstBytes.insert(impl_->firstBytes.end(), bytes.begin(), bytes.end());
    if (impl_->firstBytes.size() < 1024 && !impl_->finished) {
      // Wait for more bytes unless finish() is called (small documents).
      if (impl_->firstBytes.size() < 1024) return;
    }
    SniffedEncoding sniffed = sniffEncoding(impl_->firstBytes, impl_->options.transportEncoding, false);
    impl_->encoding = sniffed.encoding;
    document_->setCharacterSet(String(encoding::encodingName(impl_->encoding)));
    impl_->decoder = std::make_unique<encoding::TextDecoder>(impl_->encoding, encoding::TextDecoder::ErrorMode::Replacement, false);
    impl_->sniffed = true;
    Bytes pending = std::move(impl_->firstBytes);
    impl_->firstBytes.clear();
    StringBuilder sb;
    impl_->decoder->decode(pending, sb, true);
    impl_->input.append(sb.view());
    pump();
    return;
  }
  StringBuilder sb;
  impl_->decoder->decode(bytes, sb, true);
  impl_->input.append(sb.view());
  pump();
}

void HTMLDocumentParser::append(StringView text) {
  impl_->sniffed = true;
  impl_->input.append(text);
  pump();
}

bool HTMLDocumentParser::insert(StringView text) {
  if (impl_->finished || impl_->stopped) return false;
  impl_->input.insertAtCurrentPosition(text);
  if (impl_->scriptNesting == 0) pump();
  return true;
}

void HTMLDocumentParser::pump() {
  if (impl_->finished || impl_->stopped || impl_->paused) return;
  while (true) {
    Token token = impl_->tokenizer->next();
    if (token.type == Token::Type::StartTag && token.name == "script")
      impl_->scriptPosition = TextPosition{static_cast<uint32_t>(impl_->input.line()), static_cast<uint32_t>(impl_->input.column())};
    TreeBuilder::Result result = impl_->builder->processToken(token);
    if (result == TreeBuilder::Result::NeedMoreInput) return;
    if (result == TreeBuilder::Result::Finished) {
      impl_->finished = true;
      // HTML §13.2.7 "the end": scripts that will execute when the document
      // has finished parsing, then DOMContentLoaded and the load steps.
      RefPtr<dom::Document> doc(document_);
      ScriptRunner::of(*document_).executeScriptsWaitingForParsing([doc] { doc->finishedParsing(); });
      return;
    }
    if (result == TreeBuilder::Result::PausedForScript) {
      // HTML §13.2.6.4.4 "an end tag whose tag name is script": prepare the
      // script element through html::ScriptRunner (wave 0 runs classic
      // scripts immediately, so no parsing-blocking script is left pending).
      if (RefPtr<dom::Element> script = impl_->builder->takeScriptToProcess()) {
        ++impl_->scriptNesting;
        ScriptRunner::of(*document_).prepareScriptElement(*script, true, impl_->scriptPosition);
        --impl_->scriptNesting;
      }
      continue;
    }
  }
}

void HTMLDocumentParser::finish() {
  if (!impl_->sniffed) {
    SniffedEncoding sniffed = sniffEncoding(impl_->firstBytes, impl_->options.transportEncoding, false);
    impl_->encoding = sniffed.encoding;
    document_->setCharacterSet(String(encoding::encodingName(impl_->encoding)));
    impl_->decoder = std::make_unique<encoding::TextDecoder>(impl_->encoding, encoding::TextDecoder::ErrorMode::Replacement, false);
    impl_->sniffed = true;
    StringBuilder sb;
    impl_->decoder->decode(impl_->firstBytes, sb, false);
    impl_->firstBytes.clear();
    impl_->input.append(sb.view());
  } else if (impl_->decoder) {
    StringBuilder sb;
    impl_->decoder->decode(ByteSpan(), sb, false);
    impl_->input.append(sb.view());
  }
  impl_->input.markEndOfFile();
  pump();
}

bool HTMLDocumentParser::isFinished() const { return impl_->finished; }
bool HTMLDocumentParser::isPaused() const { return impl_->paused; }
void HTMLDocumentParser::stop() {
  impl_->stopped = true;
  document_->setParsing(false);
}
bool HTMLDocumentParser::hasInsertionPoint() const { return !impl_->finished && impl_->scriptNesting > 0; }
int HTMLDocumentParser::scriptNestingLevel() const { return impl_->scriptNesting; }
encoding::EncodingId HTMLDocumentParser::encoding() const { return impl_->encoding; }

// --- Fragment parsing / helpers ----------------------------------------------------------------

RefPtr<dom::DocumentFragment> parseFragment(dom::Element& context, StringView markup, bool) {
  registerHTMLElements();
  dom::Document& ownerDoc = context.document();
  dom::Document& parseDoc = ownerDoc.ensureTemplateDocument();
  parseDoc.setMode(ownerDoc.mode());
  InputStream input;
  input.append(markup);
  input.markEndOfFile();
  Tokenizer tokenizer(input);
  TreeBuilderOptions options;
  options.fragment = true;
  options.contextElement = &context;
  options.executeScripts = false;
  options.scriptingEnabled = ownerDoc.scriptingEnabled();
  TreeBuilder builder(parseDoc, tokenizer, options);
  tokenizer.setLastStartTagName(context.localName().string());
  while (true) {
    Token token = tokenizer.next();
    if (builder.processToken(token) == TreeBuilder::Result::Finished) break;
    if (token.type == Token::Type::EndOfFile) break;
  }
  RefPtr<dom::DocumentFragment> fragment = ownerDoc.createDocumentFragment();
  if (dom::Element* root = builder.fragmentRoot()) {
    std::vector<RefPtr<dom::Node>> children;
    for (dom::Node* c = root->firstChild(); c; c = c->nextSibling()) children.push_back(c);
    for (auto& c : children) {
      root->removeChildInternal(*c, true);
      ownerDoc.adoptNodeInternal(*c);
      fragment->appendChildInternal(c, true);
    }
  }
  return fragment;
}

void parseDocument(dom::Document& document, StringView markup) {
  HTMLDocumentParser::Options options;
  options.scriptingEnabled = false;
  HTMLDocumentParser parser(document, options);
  parser.append(markup);
  parser.finish();
}

RefPtr<dom::Document> parseHTMLString(StringView markup, const url::URL& url) {
  dom::Document::Init init;
  init.url = url;
  init.inertScripting = true;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  parseDocument(*doc, markup);
  return doc;
}

}  // namespace web::html
