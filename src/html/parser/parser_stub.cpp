// Parser skeleton. The real tokenizer and tree builder are the html-tokenizer
// and html-tree-builder packages. This stub implements a deliberately small
// subset (tags, attributes, text, comments, doctype; implied html/head/body;
// no adoption agency, no foster parenting, no foreign content) so that
// html_render can show something and the conformance runner reports a real
// baseline. Everything else in these files is the interface contract.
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

// --- TreeBuilder (subset) ------------------------------------------------------------------

struct TreeBuilder::Impl {};

TreeBuilder::TreeBuilder(dom::Document& document, Tokenizer& tokenizer, const TreeBuilderOptions& options)
    : impl_(std::make_unique<Impl>()), document_(&document), tokenizer_(&tokenizer), options_(options) {
  if (options.fragment) {
    fragmentRoot_ = document.createElement(dom::QualifiedName::html(html_names::kHtml), true);
    openElements_.push_back(fragmentRoot_);
    mode_ = InsertionMode::InBody;
    if (options.contextElement) {
      const AtomicString& n = options.contextElement->localName();
      if (n == html_names::kTitle || n == html_names::kTextarea) tokenizer.setState(TokenizerState::RCDATA);
      else if (n == html_names::kStyle || n == html_names::kXmp || n == html_names::kIframe || n == html_names::kNoembed || n == html_names::kNoframes)
        tokenizer.setState(TokenizerState::RAWTEXT);
      else if (n == html_names::kScript) tokenizer.setState(TokenizerState::ScriptData);
      else if (n == html_names::kPlaintext) tokenizer.setState(TokenizerState::PLAINTEXT);
    }
  }
}

TreeBuilder::~TreeBuilder() = default;

bool TreeBuilder::adjustedCurrentNodeIsForeign() const {
  if (openElements_.empty()) return false;
  return !openElements_.back()->isHTMLElement();
}

RefPtr<dom::Element> TreeBuilder::takeScriptToProcess() {
  RefPtr<dom::Element> s = std::move(scriptToProcess_);
  scriptToProcess_ = nullptr;
  return s;
}

namespace {
bool isVoidElement(const AtomicString& n) {
  static const AtomicString* const kVoid[] = {&html_names::kArea, &html_names::kBase, &html_names::kBr, &html_names::kCol, &html_names::kEmbed,
                                              &html_names::kHr, &html_names::kImg, &html_names::kInput, &html_names::kLink, &html_names::kMeta,
                                              &html_names::kSource, &html_names::kTrack, &html_names::kWbr, &html_names::kParam};
  for (auto* v : kVoid)
    if (n == *v) return true;
  return false;
}
bool closesParagraph(const AtomicString& n) {
  for (const char* t : {"address", "article", "aside", "blockquote", "center", "details", "dialog", "dir", "div", "dl", "fieldset", "figcaption",
                        "figure", "footer", "header", "hgroup", "main", "menu", "nav", "ol", "p", "search", "section", "summary", "ul", "h1",
                        "h2", "h3", "h4", "h5", "h6", "pre", "listing", "form", "table", "hr", "xmp", "plaintext", "li", "dd", "dt"})
    if (n == t) return true;
  return false;
}
}  // namespace

TreeBuilder::Result TreeBuilder::processToken(Token& token) {
  if (token.type == Token::Type::NeedMoreInput) return Result::NeedMoreInput;
  auto currentNode = [&]() -> dom::ContainerNode* {
    if (!openElements_.empty()) return openElements_.back().get();
    return document_;
  };
  auto insertElement = [&](const String& name, const std::vector<TokenAttribute>& attrs) -> RefPtr<dom::Element> {
    RefPtr<dom::Element> el = document_->createElement(dom::QualifiedName::html(AtomicString(name)), true);
    std::vector<dom::Attribute> attributes;
    for (const TokenAttribute& a : attrs) attributes.push_back({dom::QualifiedName::attribute(AtomicString(a.name)), AtomicString(a.value)});
    el->parserSetAttributes(std::move(attributes));
    currentNode()->appendChildInternal(el, true);
    return el;
  };
  auto ensureBody = [&]() {
    if (mode_ == InsertionMode::Initial || mode_ == InsertionMode::BeforeHtml) {
      RefPtr<dom::Element> html = document_->createElement(dom::QualifiedName::html(html_names::kHtml), true);
      document_->appendChildInternal(html, true);
      openElements_.push_back(html);
      mode_ = InsertionMode::BeforeHead;
    }
    if (mode_ == InsertionMode::BeforeHead || mode_ == InsertionMode::InHead) {
      if (mode_ == InsertionMode::InHead) openElements_.pop_back();
      if (!headElement_) {
        headElement_ = insertElement("head", {});
      }
      mode_ = InsertionMode::AfterHead;
    }
    if (mode_ == InsertionMode::AfterHead) {
      RefPtr<dom::Element> body = insertElement("body", {});
      openElements_.push_back(body);
      mode_ = InsertionMode::InBody;
    }
  };
  switch (token.type) {
    case Token::Type::DOCTYPE: {
      if (mode_ != InsertionMode::Initial) break;
      document_->appendChildInternal(dom::DocumentType::create(*document_, token.name.isNull() ? String::emptyString() : token.name,
                                                               token.publicId.isNull() ? String::emptyString() : token.publicId,
                                                               token.systemId.isNull() ? String::emptyString() : token.systemId),
                                     true);
      bool quirks = token.forceQuirks || token.name != "html" ||
                    (!token.publicIdMissing && (token.publicId.startsWithIgnoringASCIICase(u"-//w3c//dtd html 4.01 transitional//") ||
                                                token.publicId.startsWithIgnoringASCIICase(u"-//w3c//dtd html 4.01 frameset//")) && token.systemIdMissing) ||
                    (!token.publicIdMissing && token.publicId.startsWithIgnoringASCIICase(u"-//w3c//dtd html 3.2"));
      bool limited = !token.publicIdMissing && (token.publicId.startsWithIgnoringASCIICase(u"-//w3c//dtd xhtml 1.0 frameset//") ||
                                                token.publicId.startsWithIgnoringASCIICase(u"-//w3c//dtd xhtml 1.0 transitional//"));
      document_->setMode(quirks ? dom::DocumentMode::Quirks : limited ? dom::DocumentMode::LimitedQuirks : dom::DocumentMode::NoQuirks);
      mode_ = InsertionMode::BeforeHtml;
      break;
    }
    case Token::Type::Comment: {
      currentNode()->appendChildInternal(dom::Comment::create(*document_, token.name), true);
      break;
    }
    case Token::Type::Character: {
      if (token.allWhitespace && (mode_ == InsertionMode::Initial || mode_ == InsertionMode::BeforeHtml || mode_ == InsertionMode::BeforeHead ||
                                  mode_ == InsertionMode::AfterHead || mode_ == InsertionMode::AfterBody))
        break;
      if (mode_ == InsertionMode::Initial) {
        document_->setMode(dom::DocumentMode::Quirks);
        mode_ = InsertionMode::BeforeHtml;
      }
      if (!options_.fragment && mode_ != InsertionMode::InBody && mode_ != InsertionMode::Text && mode_ != InsertionMode::InHead) ensureBody();
      if (mode_ == InsertionMode::InHead && !token.allWhitespace) ensureBody();
      dom::ContainerNode* parent = currentNode();
      if (parent->lastChild() && parent->lastChild()->isTextNode())
        static_cast<dom::Text*>(parent->lastChild())->parserAppendData(token.characters.view());
      else
        parent->appendChildInternal(dom::Text::create(*document_, token.characters), true);
      break;
    }
    case Token::Type::StartTag: {
      AtomicString name(token.name);
      if (mode_ == InsertionMode::Initial) {
        document_->setMode(dom::DocumentMode::Quirks);
        mode_ = InsertionMode::BeforeHtml;
      }
      if (!options_.fragment) {
        if (mode_ == InsertionMode::BeforeHtml) {
          if (name == html_names::kHtml) {
            RefPtr<dom::Element> html = insertElement(token.name, token.attributes);
            openElements_.push_back(html);
            mode_ = InsertionMode::BeforeHead;
            break;
          }
          RefPtr<dom::Element> html = document_->createElement(dom::QualifiedName::html(html_names::kHtml), true);
          document_->appendChildInternal(html, true);
          openElements_.push_back(html);
          mode_ = InsertionMode::BeforeHead;
        }
        if (mode_ == InsertionMode::BeforeHead) {
          if (name == html_names::kHead) {
            headElement_ = insertElement(token.name, token.attributes);
            openElements_.push_back(headElement_);
            mode_ = InsertionMode::InHead;
            break;
          }
          headElement_ = insertElement("head", {});
          openElements_.push_back(headElement_);
          mode_ = InsertionMode::InHead;
        }
        if (mode_ == InsertionMode::InHead) {
          bool headContent = name == html_names::kTitle || name == html_names::kMeta || name == html_names::kLink || name == html_names::kStyle ||
                             name == html_names::kScript || name == html_names::kBase || name == html_names::kNoscript || name == html_names::kTemplate;
          if (!headContent) {
            openElements_.pop_back();
            mode_ = InsertionMode::AfterHead;
          }
        }
        if (mode_ == InsertionMode::AfterHead) {
          if (name == html_names::kBody || name == html_names::kFrameset) {
            RefPtr<dom::Element> body = insertElement(token.name, token.attributes);
            openElements_.push_back(body);
            mode_ = InsertionMode::InBody;
            break;
          }
          bool headContent = name == html_names::kTitle || name == html_names::kMeta || name == html_names::kLink || name == html_names::kStyle ||
                             name == html_names::kScript || name == html_names::kBase;
          if (headContent) {
            openElements_.push_back(headElement_);
            RefPtr<dom::Element> el = insertElement(token.name, token.attributes);
            openElements_.pop_back();
            if (name == html_names::kScript || name == html_names::kStyle || name == html_names::kTitle) {
              openElements_.push_back(headElement_);
              openElements_.push_back(el);
              tokenizer_->setState(name == html_names::kScript ? TokenizerState::ScriptData : name == html_names::kTitle ? TokenizerState::RCDATA : TokenizerState::RAWTEXT);
              tokenizer_->setLastStartTagName(token.name);
              originalMode_ = InsertionMode::AfterHead;
              mode_ = InsertionMode::Text;
            }
            break;
          }
          ensureBody();
        }
      }
      if (name == html_names::kHtml || name == html_names::kHead) break;  // merge attributes omitted
      if (name == html_names::kBody && mode_ == InsertionMode::InBody && !options_.fragment) break;
      if (closesParagraph(name)) {
        for (size_t i = openElements_.size(); i-- > 0;) {
          if (openElements_[i]->localName() == html_names::kP) {
            openElements_.resize(i);
            break;
          }
          if (openElements_[i]->localName() == html_names::kBody || openElements_[i]->localName() == html_names::kHtml ||
              openElements_[i]->localName() == html_names::kTable || openElements_[i]->localName() == html_names::kTd)
            break;
        }
        // <li>/<dd>/<dt> close an open sibling of the same kind.
        if (name == html_names::kLi || name == html_names::kDd || name == html_names::kDt) {
          for (size_t i = openElements_.size(); i-- > 0;) {
            const AtomicString& open = openElements_[i]->localName();
            if (open == name || (name != html_names::kLi && (open == html_names::kDd || open == html_names::kDt))) {
              openElements_.resize(i);
              break;
            }
            if (open == html_names::kUl || open == html_names::kOl || open == html_names::kDl || open == html_names::kBody || open == html_names::kDiv ||
                open == html_names::kTable)
              break;
          }
        }
      }
      if (name == html_names::kTr || name == html_names::kTd || name == html_names::kTh || name == html_names::kTbody || name == html_names::kThead ||
          name == html_names::kTfoot) {
        // Close cells/rows of the same kind; synthesize tbody for a bare <tr>.
        static const AtomicString* const kCells[] = {&html_names::kTd, &html_names::kTh};
        for (size_t i = openElements_.size(); i-- > 0;) {
          const AtomicString& open = openElements_[i]->localName();
          bool cell = open == *kCells[0] || open == *kCells[1];
          if ((name == html_names::kTd || name == html_names::kTh) && cell) {
            openElements_.resize(i);
            break;
          }
          if (name == html_names::kTr && (cell || open == html_names::kTr)) {
            openElements_.resize(i);
            if (open == html_names::kTr) break;
            continue;
          }
          if ((name == html_names::kTbody || name == html_names::kThead || name == html_names::kTfoot) &&
              (cell || open == html_names::kTr || open == html_names::kTbody || open == html_names::kThead || open == html_names::kTfoot)) {
            openElements_.resize(i);
            continue;
          }
          if (open == html_names::kTable || open == html_names::kBody) break;
        }
        if (name == html_names::kTr && !openElements_.empty() && openElements_.back()->localName() == html_names::kTable) {
          RefPtr<dom::Element> tbody = insertElement("tbody", {});
          openElements_.push_back(tbody);
        }
      }
      RefPtr<dom::Element> el = insertElement(token.name, token.attributes);
      if (isVoidElement(name) || (token.selfClosing && !el->isHTMLElement())) {
        token.selfClosingAcknowledged = true;
        break;
      }
      openElements_.push_back(el);
      if (name == html_names::kScript || name == html_names::kStyle || name == html_names::kTitle || name == html_names::kTextarea ||
          name == html_names::kXmp || name == html_names::kIframe || name == html_names::kNoembed || name == html_names::kNoframes ||
          name == html_names::kPlaintext) {
        tokenizer_->setState(name == html_names::kScript ? TokenizerState::ScriptData
                             : name == html_names::kTitle || name == html_names::kTextarea ? TokenizerState::RCDATA
                             : name == html_names::kPlaintext ? TokenizerState::PLAINTEXT
                                                                 : TokenizerState::RAWTEXT);
        tokenizer_->setLastStartTagName(token.name);
        originalMode_ = mode_;
        mode_ = InsertionMode::Text;
      }
      break;
    }
    case Token::Type::EndTag: {
      AtomicString name(token.name);
      if (mode_ == InsertionMode::Text) {
        RefPtr<dom::Element> el = openElements_.back();
        openElements_.pop_back();
        mode_ = originalMode_ == InsertionMode::AfterHead ? InsertionMode::AfterHead : originalMode_;
        if (originalMode_ == InsertionMode::AfterHead && !openElements_.empty() && openElements_.back() == headElement_) openElements_.pop_back();
        if (name == html_names::kScript && options_.executeScripts) {
          scriptToProcess_ = el;
          return Result::PausedForScript;
        }
        break;
      }
      if (name == html_names::kBody || name == html_names::kHtml) {
        if (!options_.fragment) mode_ = InsertionMode::AfterBody;
        break;
      }
      if (name == html_names::kP) {
        bool found = false;
        for (auto& e : openElements_) found |= e->localName() == html_names::kP;
        if (!found) {
          RefPtr<dom::Element> p = insertElement("p", {});
          break;
        }
      }
      if (name == html_names::kBr) {
        insertElement("br", {});
        break;
      }
      for (size_t i = openElements_.size(); i-- > 0;) {
        if (openElements_[i]->localName() == name) {
          openElements_.resize(i);
          break;
        }
        // Special elements stop the generic end tag search.
        const AtomicString& open = openElements_[i]->localName();
        if (open == html_names::kTable || open == html_names::kBody || open == html_names::kHtml || open == html_names::kTd || open == html_names::kTh ||
            open == html_names::kTr || open == html_names::kTbody)
          break;
      }
      break;
    }
    case Token::Type::EndOfFile: {
      if (!options_.fragment) ensureBody();
      openElements_.clear();
      finished_ = true;
      return Result::Finished;
    }
    case Token::Type::NeedMoreInput: return Result::NeedMoreInput;
  }
  return Result::Continue;
}

// --- Test dump --------------------------------------------------------------------------------

String dumpTreeForTests(const dom::Node& root, int indent) {
  StringBuilder out;
  auto line = [&](int depth, const String& text) {
    out.append("| ");
    for (int i = 0; i < depth; ++i) out.append("  ");
    out.append(text);
    out.append(u'\n');
  };
  std::function<void(const dom::Node&, int)> dump = [&](const dom::Node& node, int depth) {
    for (const dom::Node* c = node.firstChild(); c; c = c->nextSibling()) {
      switch (c->nodeType()) {
        case dom::NodeType::Element: {
          const auto* e = static_cast<const dom::Element*>(c);
          String name = e->localName().string();
          if (e->namespaceURI() == ns_names::kSVG) name = "svg " + name;
          else if (e->namespaceURI() == ns_names::kMathML) name = "math " + name;
          line(depth, "<" + name + ">");
          std::vector<const dom::Attribute*> attrs;
          for (const dom::Attribute& a : e->attributes()) attrs.push_back(&a);
          std::sort(attrs.begin(), attrs.end(), [](const dom::Attribute* a, const dom::Attribute* b) { return a->name.toString() < b->name.toString(); });
          for (const dom::Attribute* a : attrs) {
            String an = a->name.localName().string();
            if (a->name.namespaceURI() == ns_names::kXLink) an = "xlink " + an;
            else if (a->name.namespaceURI() == ns_names::kXML) an = "xml " + an;
            else if (a->name.namespaceURI() == ns_names::kXMLNS) an = "xmlns " + an;
            line(depth + 1, an + "=\"" + a->value.string() + "\"");
          }
          if (e->isHTMLElement() && e->localName() == html_names::kTemplate) {
            line(depth + 1, "content");
            // template contents live in a fragment: the html-tree-builder package wires this
          }
          if (const dom::ShadowRoot* sr = e->authorShadowRoot()) {
            line(depth + 1, "shadow-root (" + String(sr->isOpen() ? "open" : "closed") + ")");
            dump(*sr, depth + 2);
          }
          dump(*c, depth + 1);
          break;
        }
        case dom::NodeType::Text:
        case dom::NodeType::CDATASection:
          line(depth, "\"" + static_cast<const dom::CharacterData*>(c)->data() + "\"");
          break;
        case dom::NodeType::Comment:
          line(depth, "<!-- " + static_cast<const dom::CharacterData*>(c)->data() + " -->");
          break;
        case dom::NodeType::DocumentType: {
          const auto* dt = static_cast<const dom::DocumentType*>(c);
          String s = "<!DOCTYPE " + dt->name();
          if (!dt->publicId().isEmpty() || !dt->systemId().isEmpty()) s = s + " \"" + dt->publicId() + "\" \"" + dt->systemId() + "\"";
          line(depth, s + ">");
          break;
        }
        default: break;
      }
    }
  };
  dump(root, indent);
  return out.releaseString();
}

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
    TreeBuilder::Result result = impl_->builder->processToken(token);
    if (result == TreeBuilder::Result::NeedMoreInput) return;
    if (result == TreeBuilder::Result::Finished) {
      impl_->finished = true;
      document_->finishedParsing();
      return;
    }
    if (result == TreeBuilder::Result::PausedForScript) {
      RefPtr<dom::Element> script = impl_->builder->takeScriptToProcess();
      // Script execution: handled by the html-scripting package through
      // dom::ScriptHost (the "prepare the script element" steps). The stub
      // runs inline classic scripts synchronously.
      if (script && document_->scriptingEnabled()) {
        dom::ScriptHost* host = document_->scriptHost();
        const AtomicString& type = script->getAttribute(dom::QualifiedName::attribute(AtomicString("type")));
        const AtomicString& src = script->getAttribute(dom::QualifiedName::attribute(AtomicString("src")));
        bool classic = type.isNull() || type.isEmpty() || type.equalsIgnoringASCIICase(u"text/javascript") || type.equalsIgnoringASCIICase(u"module") == false;
        if (host && src.isNull() && classic && !type.equalsIgnoringASCIICase(u"module")) {
          ++impl_->scriptNesting;
          host->runClassicScript(*document_, script->textContent(), document_->url(), false);
          --impl_->scriptNesting;
        }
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

std::optional<encoding::EncodingId> prescanForEncoding(ByteSpan bytes) {
  // Simplified prescan: find <meta charset=...> or content="...charset=..." in the first 1024 bytes.
  std::string head(asStringView(bytes.subspan(0, std::min<size_t>(bytes.size(), 1024))));
  std::string lower = toASCIILowerString(head);
  size_t pos = 0;
  while ((pos = lower.find("<meta", pos)) != std::string::npos) {
    size_t end = lower.find('>', pos);
    std::string tag = lower.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    size_t cs = tag.find("charset");
    if (cs != std::string::npos) {
      size_t eq = tag.find('=', cs);
      if (eq != std::string::npos) {
        size_t s = eq + 1;
        while (s < tag.size() && isASCIIWhitespace(static_cast<unsigned char>(tag[s]))) ++s;
        char quote = 0;
        if (s < tag.size() && (tag[s] == '"' || tag[s] == '\'')) quote = tag[s++];
        size_t e = s;
        while (e < tag.size() && (quote ? tag[e] != quote : !(isASCIIWhitespace(static_cast<unsigned char>(tag[e])) || tag[e] == ';' || tag[e] == '/' || tag[e] == '>')))
          ++e;
        std::string label = tag.substr(s, e - s);
        if (auto enc = encoding::encodingForLabel(std::string_view(label))) {
          if (*enc == encoding::EncodingId::Utf16be || *enc == encoding::EncodingId::Utf16le) return encoding::EncodingId::Utf8;
          if (*enc == encoding::EncodingId::XUserDefined) return encoding::EncodingId::Windows1252;
          return enc;
        }
      }
    }
    pos = end == std::string::npos ? lower.size() : end;
  }
  return std::nullopt;
}

SniffedEncoding sniffEncoding(ByteSpan firstBytes, std::optional<encoding::EncodingId> transport, bool) {
  size_t bomLen = 0;
  if (auto bom = encoding::sniffBOM(firstBytes, &bomLen)) return {*bom, SniffedEncoding::Confidence::Certain};
  if (transport) return {*transport, SniffedEncoding::Confidence::Certain};
  if (auto meta = prescanForEncoding(firstBytes)) return {*meta, SniffedEncoding::Confidence::Tentative};
  // Chrome's default for unlabelled documents in an English locale.
  return {encoding::EncodingId::Windows1252, SniffedEncoding::Confidence::Tentative};
}

// --- Serializer (skeleton) --------------------------------------------------------------------

String escapeString(StringView text, bool attributeMode) {
  StringBuilder sb;
  for (char16_t c : text) {
    switch (c) {
      case '&': sb.append("&amp;"); break;
      case 0xA0: sb.append("&nbsp;"); break;
      case '"':
        if (attributeMode) sb.append("&quot;");
        else sb.append(c);
        break;
      case '<':
        if (!attributeMode) sb.append("&lt;");
        else sb.append(c);
        break;
      case '>':
        if (!attributeMode) sb.append("&gt;");
        else sb.append(c);
        break;
      default: sb.append(c);
    }
  }
  return sb.releaseString();
}

namespace {
void serializeInto(const dom::Node& node, StringBuilder& out, const SerializeOptions& options, bool includeSelf);

void serializeChildren(const dom::Node& node, StringBuilder& out, const SerializeOptions& options) {
  for (const dom::Node* c = node.firstChild(); c; c = c->nextSibling()) serializeInto(*c, out, options, true);
}

void serializeInto(const dom::Node& node, StringBuilder& out, const SerializeOptions& options, bool includeSelf) {
  switch (node.nodeType()) {
    case dom::NodeType::Element: {
      const auto* e = static_cast<const dom::Element*>(&node);
      String tag = e->isHTMLElement() || e->isSVGElement() || e->isMathMLElement() ? e->localName().string() : e->tagQName().toString();
      if (includeSelf) {
        out.append(u'<');
        out.append(tag);
        for (const dom::Attribute& a : e->attributes()) {
          out.append(u' ');
          const auto& ns = a.name.namespaceURI();
          if (ns.isNull()) out.append(a.name.localName().string());
          else if (ns == ns_names::kXML) out.append("xml:" + a.name.localName().string());
          else if (ns == ns_names::kXMLNS) out.append(a.name.localName() == "xmlns" ? String("xmlns") : "xmlns:" + a.name.localName().string());
          else if (ns == ns_names::kXLink) out.append("xlink:" + a.name.localName().string());
          else out.append(a.name.toString());
          out.append("=\"");
          out.append(escapeString(a.value.view(), true));
          out.append(u'"');
        }
        out.append(u'>');
        if (e->isHTMLElement() && isVoidElement(e->localName())) return;
      }
      if (const dom::ShadowRoot* sr = e->authorShadowRoot(); sr && (options.serializableShadowRoots && sr->serializable())) {
        out.append("<template shadowrootmode=\"");
        out.append(sr->isOpen() ? "open" : "closed");
        out.append("\">");
        serializeChildren(*sr, out, options);
        out.append("</template>");
      }
      serializeChildren(node, out, options);
      if (includeSelf) {
        out.append("</");
        out.append(tag);
        out.append(u'>');
      }
      break;
    }
    case dom::NodeType::Text: {
      const auto* t = static_cast<const dom::Text*>(&node);
      const dom::Element* parent = node.parentElement();
      bool raw = parent && parent->isHTMLElement() &&
                 (parent->localName() == html_names::kStyle || parent->localName() == html_names::kScript || parent->localName() == html_names::kXmp ||
                  parent->localName() == html_names::kIframe || parent->localName() == html_names::kNoembed || parent->localName() == html_names::kNoframes ||
                  parent->localName() == html_names::kPlaintext);
      out.append(raw ? t->data() : escapeString(t->data().view(), false));
      break;
    }
    case dom::NodeType::Comment: out.append("<!--" + static_cast<const dom::CharacterData*>(&node)->data() + "-->"); break;
    case dom::NodeType::ProcessingInstruction: {
      const auto* pi = static_cast<const dom::ProcessingInstruction*>(&node);
      out.append("<?" + pi->target() + " " + pi->data() + ">");
      break;
    }
    case dom::NodeType::DocumentType: out.append("<!DOCTYPE " + static_cast<const dom::DocumentType*>(&node)->name() + ">"); break;
    case dom::NodeType::Document:
    case dom::NodeType::DocumentFragment: serializeChildren(node, out, options); break;
    default: break;
  }
}
}  // namespace

String serializeFragment(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  serializeChildren(node, out, options);
  return out.releaseString();
}

String serializeNode(const dom::Node& node, const SerializeOptions& options) {
  StringBuilder out;
  serializeInto(node, out, options, true);
  return out.releaseString();
}

String serializeXML(const dom::Node& node, bool, ExceptionState&) { return serializeNode(node); }

String innerHTML(const dom::Element& element) { return serializeFragment(element); }

void setInnerHTML(dom::Element& element, const String& markup, ExceptionState&) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(element, markup.view());
  dom::Node& target = element.isHTMLElement() && element.localName() == html_names::kTemplate ? element : element;
  target.replaceAllChildren(frag);
}

String outerHTML(const dom::Element& element) { return serializeNode(element); }

void setOuterHTML(dom::Element& element, const String& markup, ExceptionState& es) {
  dom::ContainerNode* parent = element.parentNode();
  if (!parent) return;
  if (parent->isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "This element's parent is of type '#document', which is not an element node.");
    return;
  }
  dom::Element* context = parent->isElementNode() ? static_cast<dom::Element*>(parent) : nullptr;
  RefPtr<dom::Element> body;
  if (!context) {
    body = element.document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    context = body.get();
  }
  RefPtr<dom::DocumentFragment> frag = parseFragment(*context, markup.view());
  parent->replaceChild(frag, element, es);
}

void insertAdjacentHTML(dom::Element& element, const String& where, const String& markup, ExceptionState& es) {
  String w = where.toLowerASCII();
  dom::ContainerNode* context = nullptr;
  if (w == "beforebegin" || w == "afterend") {
    context = element.parentNode();
    if (!context || context->isDocumentNode()) {
      es.throwDOMException(DOMExceptionCode::NoModificationAllowedError, "The element has no parent.");
      return;
    }
  } else if (w == "afterbegin" || w == "beforeend") {
    context = &element;
  } else {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + where + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.");
    return;
  }
  dom::Element* ctx = context->isElementNode() ? static_cast<dom::Element*>(context) : nullptr;
  RefPtr<dom::Element> body;
  if (!ctx) {
    body = element.document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    ctx = body.get();
  }
  RefPtr<dom::DocumentFragment> frag = parseFragment(*ctx, markup.view());
  if (w == "beforebegin") element.parentNode()->insertBefore(frag, &element, es);
  else if (w == "afterbegin") element.insertBefore(frag, element.firstChild(), es);
  else if (w == "beforeend") element.appendChild(frag, es);
  else element.parentNode()->insertBefore(frag, element.nextSibling(), es);
}

void setHTMLUnsafe(dom::Element& element, const String& markup) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(element, markup.view(), true);
  element.replaceAllChildren(frag);
}

String getHTML(const dom::Element& element, const SerializeOptions& options) { return serializeFragment(element, options); }
String shadowRootInnerHTML(const dom::ShadowRoot& root) { return serializeFragment(root); }
void setShadowRootInnerHTML(dom::ShadowRoot& root, const String& markup, ExceptionState&) {
  RefPtr<dom::DocumentFragment> frag = parseFragment(root.host(), markup.view());
  root.replaceAllChildren(frag);
}

RefPtr<dom::DocumentFragment> createContextualFragment(dom::Range& range, const String& markup, ExceptionState&) {
  dom::Node* node = range.startContainer();
  dom::Element* element = node->isElementNode() ? static_cast<dom::Element*>(node) : node->parentElement();
  RefPtr<dom::Element> body;
  if (!element || (element->isHTMLElement() && element->localName() == html_names::kHtml)) {
    body = node->document().createElement(dom::QualifiedName::html(html_names::kBody), false);
    element = body.get();
  }
  return parseFragment(*element, markup.view());
}

}  // namespace web::html
