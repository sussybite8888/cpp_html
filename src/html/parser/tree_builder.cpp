// TreeBuilder (HTML §13.2.6).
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
#include "html/parser/html_parser.h"
#include "html/parser/tokenizer.h"
#include "html/parser/tree_builder.h"
#include "dom/range.h"
#include "html/serializer.h"

namespace web::html {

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
            if (!openElements_.empty() && openElements_.back() == headElement_) openElements_.pop_back();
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
      // HTML §13.2.6.4.4 "in head": an end tag whose tag name is "head" pops
      // the head element and switches to "after head".
      if (name == html_names::kHead && mode_ == InsertionMode::InHead) {
        if (!openElements_.empty() && openElements_.back() == headElement_) openElements_.pop_back();
        mode_ = InsertionMode::AfterHead;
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

}  // namespace web::html
